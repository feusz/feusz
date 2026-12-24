// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/importplugins.h"

#include "core/arrayshape.h"
#include "core/error.h"
#include "core/inflate.h"
#include "core/linkedfile.h"
#include "core/pyrepr.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <numeric>
#include <optional>

namespace feusz {

namespace {

// (compiled once: these split every line of a file)
const QRegularExpression& whitespaceRe() {
    static const QRegularExpression re(QStringLiteral("\\s+"));
    return re;
}

const QString kQdp = QStringLiteral("QDP import");
const QString kNpy = QStringLiteral("Numpy NPY import");
const QString kNpz = QStringLiteral("Numpy NPZ import");
const QString kBinary = QStringLiteral("Binary import");
const QString kGnuplot2D = QStringLiteral("Gnuplot 2D data import plugin");

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Python float() of a word (without underscores)
std::optional<double> pyFloat(QString s) {
    s = s.trimmed().toLower();
    QString body = s;
    double sign = 1;
    if (body.startsWith(QLatin1Char('+')) || body.startsWith(QLatin1Char('-'))) {
        if (body.startsWith(QLatin1Char('-')))
            sign = -1;
        body = body.mid(1);
    }
    if (body == QLatin1String("nan"))
        return kNaN;
    if (body == QLatin1String("inf") || body == QLatin1String("infinity"))
        return sign * std::numeric_limits<double>::infinity();
    QLocale c = QLocale::c();
    c.setNumberOptions(QLocale::RejectGroupSeparator);
    bool ok = false;
    const double v = c.toDouble(s, &ok);
    if (!ok)
        return std::nullopt;
    return v;
}

QString fieldString(const QVariantMap& fields, const QString& name, const QString& def) {
    return fields.contains(name) ? fields.value(name).toString() : def;
}

double fieldDouble(const QVariantMap& fields, const QString& name, double def) {
    if (!fields.contains(name))
        return def;
    bool ok = false;
    const double v = fields.value(name).toDouble(&ok);
    if (!ok)
        throw Error(QStringLiteral("Field '%1' should be a number").arg(name));
    return v;
}

bool fieldBool(const QVariantMap& fields, const QString& name, bool def) {
    return fields.contains(name) ? pyTruth(fields.value(name)) : def;
}

QByteArray readBinaryFile(const QString& filename) {
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly))
        throw Error(QStringLiteral("Cannot open '%1': %2").arg(filename, f.errorString()));
    return f.readAll();
}

// the lines of a text file as Python iterates over them (without their
// ends)
QStringList textLines(const QString& text) {
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    for (QString& l : lines)
        if (l.endsWith(QLatin1Char('\r')))
            l.chop(1);
    return lines;
}

// --------------------------------------------------------------------------
// QDP (Veusz QdpFile)

class QdpFile {
public:
    explicit QdpFile(QStringList colnames) : m_colnames(std::move(colnames)) {}

    void importFile(const QString& filename, const QString& encoding, const QString& dirname,
                    int depth = 0) {
        QStringList contline;
        bool haveCont = false;
        QStringList lastp;
        for (QString line : textLines(readTextFile(filename, encoding))) {
            // strip comments
            if (const qsizetype c = line.indexOf(QLatin1Char('!')); c >= 0)
                line.truncate(c);
            if (line.startsWith(QLatin1Char('@'))) {
                // read another file (ignored if it cannot be read)
                const QString fname = QDir(dirname).filePath(line.mid(1).trimmed());
                if (depth < 16 && QFileInfo(fname).isFile()) {
                    try {
                        importFile(fname, QStringLiteral("utf_8"), dirname, depth + 1);
                    } catch (const Error&) {
                    }
                }
                continue;
            }
            QStringList p = line.toLower().split(whitespaceRe(),
                                                  Qt::SkipEmptyParts);
            if (haveCont) {
                p = contline + p;
                haveCont = false;
            }
            if (!p.isEmpty() && p.last().endsWith(QLatin1Char('-'))) {
                p.last().chop(1);
                contline = p;
                haveCont = true;
                continue;
            }
            if (p.isEmpty())
                continue;
            const QString& v0 = p[0];
            if (v0.isEmpty() || QStringLiteral("0123456789-.").contains(v0[0]))
                handleNum(p);
            else if (v0 == QLatin1String("no"))
                handleNO(p, lastp);
            else if (v0 == QLatin1String("read"))
                handleRead(p);
            else if (v0.startsWith(QLatin1String("sk")))
                handleSkip(p);
            else if (v0.startsWith(QLatin1String("dg")))
                handleDataGroup(p);
            else if (v0.startsWith(QLatin1Char('x')) || v0.startsWith(QLatin1String("ya")))
                handleAxis(p);
            lastp = p;
        }
    }

    // Veusz pushData2D(), then pushData()
    ImportedDatasets results() {
        pushData2D();
        pushData();
        return std::move(m_out);
    }

private:
    // a value of a column: one number, or with its errors
    using Value = std::vector<double>;
    using ColumnValues = std::optional<std::vector<Value>>; // nullopt: used in 2D data

    QString mode(size_t ds) const {
        auto it = m_colmodes.find(int(ds) + 1);
        return it == m_colmodes.end() ? QString() : it->second;
    }

    void handleRead(const QStringList& p) {
        QString m;
        if (p.size() > 1 && p[1].startsWith(QLatin1Char('t')))
            m = QStringLiteral("terr");
        else if (p.size() > 1 && p[1].startsWith(QLatin1Char('s')))
            m = QStringLiteral("serr");
        else
            throw Error(QStringLiteral("read command takes terr/serr"));
        for (qsizetype i = 2; i < p.size(); ++i) {
            bool ok = false;
            const int c = p[i].toInt(&ok);
            if (!ok)
                throw Error(
                    QStringLiteral("read command takes list of columns separated by spaces"));
            m_colmodes[c] = m;
        }
    }

    void handleSkip(const QStringList& p) {
        const QString a = p.size() > 1 ? p[1].left(1) : QString();
        if (a == QLatin1String("o"))
            m_skipmode = QStringLiteral("off");
        else if (a == QLatin1String("s"))
            m_skipmode = QStringLiteral("single");
        else if (a == QLatin1String("d"))
            m_skipmode = QStringLiteral("double");
        else
            throw Error(QStringLiteral("skip command takes single/double/off"));
    }

    void newGroup() {
        pushData();
        m_data.clear();
        ++m_dataindex;
    }

    void handleNO(const QStringList& p, const QStringList& lastp) {
        if (m_skipmode == QLatin1String("none")) {
            addNans(size_t(p.size()));
        } else if (m_skipmode == QLatin1String("single")) {
            newGroup();
        } else if (m_skipmode == QLatin1String("double")) {
            if (!lastp.isEmpty() && lastp[0] == QLatin1String("no"))
                newGroup();
            else
                addNans(size_t(p.size()));
        }
    }

    void append(size_t ds, Value v) {
        if (ds >= m_data.size())
            m_data.resize(ds + 1, std::vector<Value>{});
        if (m_data[ds])
            m_data[ds]->push_back(std::move(v));
    }

    void addNans(size_t num) {
        size_t col = 0, ds = 0;
        while (col < num || ds < m_data.size()) {
            const QString m = mode(ds);
            const size_t n = m == QLatin1String("serr") ? 2 : m == QLatin1String("terr") ? 3 : 1;
            append(ds, Value(n, kNaN));
            col += n;
            ++ds;
        }
    }

    void handleNum(const QStringList& p) {
        std::vector<double> nums;
        for (const QString& n : p) {
            if (n == QLatin1String("no")) {
                nums.push_back(kNaN);
                continue;
            }
            const auto v = pyFloat(n);
            if (!v)
                throw Error(QStringLiteral("Cannot convert '%1' to numbers")
                                .arg(p.join(QLatin1Char(' '))));
            nums.push_back(*v);
        }
        size_t col = 0, ds = 0;
        while (col < nums.size()) {
            const QString m = mode(ds);
            const size_t n = m == QLatin1String("serr") ? 2 : m == QLatin1String("terr") ? 3 : 1;
            if (col + n > nums.size())
                throw Error(QStringLiteral("Too few values for the error columns"));
            append(ds, Value(nums.begin() + qsizetype(col), nums.begin() + qsizetype(col + n)));
            col += n;
            ++ds;
        }
    }

    void handleDataGroup(const QStringList& p) {
        if (p.size() != 6)
            return; // (the renaming form is not supported, as in Veusz)
        std::array<int, 5> v{};
        for (int i = 0; i < 5; ++i) {
            bool ok = false;
            v[size_t(i)] = p[i + 1].toInt(&ok);
            if (!ok)
                throw Error(QStringLiteral("invalid 2d datagroup command"));
        }
        // (groups are counted from 1, and name their dataset)
        if (v[0] < 1)
            throw Error(QStringLiteral("invalid 2d datagroup command"));
        m_datagroup2d.push_back(v);
    }

    void handleAxis(const QStringList& p) {
        const auto lo = p.size() > 3 ? pyFloat(p[2]) : std::nullopt;
        const auto hi = p.size() > 3 ? pyFloat(p[3]) : std::nullopt;
        if (!lo || !hi)
            throw Error(QStringLiteral("invalid axis range"));
        m_axis2d[p[0].startsWith(QLatin1Char('y')) ? 1 : 0] = std::pair(*lo, *hi);
    }

    QString nameFor(size_t index, const QString& fallback) const {
        return qsizetype(index) < m_colnames.size() ? m_colnames[qsizetype(index)] : fallback;
    }

    void pushData2D() {
        for (const auto& [num, r1, c1, r2, c2] : m_datagroup2d) {
            std::vector<Column> rows;
            for (qsizetype c = qsizetype(c1) - 1; c < c2; ++c) {
                if (c < 0 || size_t(c) >= m_data.size() || !m_data[size_t(c)])
                    throw Error(QStringLiteral("Invalid 2D data in file"));
                const std::vector<Value>& col = *m_data[size_t(c)];
                Column row;
                // Python's slice [r1 - 1:r2]
                const qsizetype n = qsizetype(col.size());
                const qsizetype from = std::clamp<qsizetype>(qsizetype(r1) - 1, 0, n);
                const qsizetype to = std::clamp<qsizetype>(r2, 0, n);
                for (qsizetype i = from; i < to; ++i) {
                    if (col[size_t(i)].size() != 1)
                        throw Error(QStringLiteral("Invalid 2D data in file"));
                    row.push_back(col[size_t(i)][0]);
                }
                rows.push_back(std::move(row));
                m_data[size_t(c)].reset(); // used
            }
            const qsizetype ny = qsizetype(rows.size());
            const qsizetype nx = rows.empty() ? 0 : qsizetype(rows[0].size());
            std::optional<Dataset2D::Range> rx, ry;
            if (m_axis2d[0]) {
                const auto [minval, pixsize] = *m_axis2d[0];
                rx = Dataset2D::Range(minval - pixsize * 0.5,
                                      minval + (double(nx) - 0.5) * pixsize);
            }
            if (m_axis2d[1]) {
                const auto [minval, pixsize] = *m_axis2d[1];
                ry = Dataset2D::Range(minval - pixsize * 0.5,
                                      minval + (double(ny) - 0.5) * pixsize);
            }
            const QString name = nameFor(size_t(num - 1), QStringLiteral("vec2d%1").arg(num));
            m_out[name] = std::make_shared<Dataset2D>(std::move(rows), rx, ry, std::nullopt,
                                                      std::nullopt, std::nullopt, std::nullopt);
        }
    }

    void pushData() {
        for (size_t i = 0; i < m_data.size(); ++i) {
            if (!m_data[i])
                continue;
            QString name = nameFor(i, QStringLiteral("vec%1").arg(i + 1));
            if (m_skipmode == QLatin1String("single") || m_skipmode == QLatin1String("double"))
                name += QLatin1Char('_') + QString::number(m_dataindex);
            const std::vector<Value>& vals = *m_data[i];
            const size_t width = vals.empty() ? 1 : vals[0].size();
            Column data, e1, e2;
            for (const Value& v : vals) {
                if (v.size() != width)
                    throw Error(QStringLiteral("Inconsistent error columns in file"));
                data.push_back(v[0]);
                if (width > 1)
                    e1.push_back(v[1]);
                if (width > 2)
                    e2.push_back(v[2]);
            }
            if (width == 1) {
                m_out[name] = std::make_shared<Dataset1D>(std::move(data));
            } else if (width == 2) {
                m_out[name] = std::make_shared<Dataset1D>(std::move(data), std::move(e1));
            } else {
                // the larger as positive error
                Column p(e1.size()), n(e1.size());
                for (size_t k = 0; k < e1.size(); ++k) {
                    p[k] = e1[k] < e2[k] ? e2[k] : e1[k];
                    n[k] = e1[k] < e2[k] ? e1[k] : e2[k];
                }
                m_out[name] =
                    std::make_shared<Dataset1D>(std::move(data), std::nullopt, n, p);
            }
        }
    }

    QStringList m_colnames;
    std::map<int, QString> m_colmodes;
    QString m_skipmode = QStringLiteral("none");
    std::vector<ColumnValues> m_data;
    int m_dataindex = 1;
    std::vector<std::array<int, 5>> m_datagroup2d;
    std::array<std::optional<std::pair<double, double>>, 2> m_axis2d;
    ImportedDatasets m_out;
};

ImportedDatasets importQdp(const QString& filename, const QString& encoding,
                           const QVariantMap& fields) {
    QStringList names;
    QVariantList items;
    if (fields.contains(QStringLiteral("names"))) {
        if (!pySequence(fields.value(QStringLiteral("names")), &items))
            throw Error(QStringLiteral("Field 'names' should be a list of names"));
        for (const QVariant& v : items)
            if (const QString n = v.toString().trimmed(); !n.isEmpty())
                names << n;
    }
    QdpFile qdp(names);
    qdp.importFile(filename, encoding, QFileInfo(filename).absolutePath());
    return qdp.results();
}

// --------------------------------------------------------------------------
// Numpy NPY and NPZ files

struct NpyArray {
    std::vector<qsizetype> shape;
    Column values;               // numeric arrays, in C order
    std::optional<QStringList> texts; // string arrays
    QString descr;                    // the dtype, as numpy writes it ("<f8")
    bool dates = false;               // datetime64: `values` are Veusz dates
};

// Howard Hinnant's days_from_civil(): days from 1970-01-01 to the date
qint64 daysFromCivil(qint64 y, qint64 m, qint64 d) {
    y -= m <= 2;
    const qint64 era = (y >= 0 ? y : y - 399) / 400;
    const qint64 yoe = y - era * 400;
    const qint64 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const qint64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// Veusz cnvtImportNumpyArray() for datetime64 values: numpy's
// N.array(val - offsetdate_np, dtype='timedelta64[s]').astype(float64),
// the seconds from 2009-01-01 (rounded down), with NaT as numpy's
// -2**63. `unit` is numpy's ("ms", "10s"); nullopt for an unknown one.
std::optional<double> npDatetimeToVeusz(qint64 v, const QString& unit) {
    static const QRegularExpression unitRe(
        QStringLiteral("^(\\d*)(Y|M|W|D|h|m|s|ms|us|ns|ps|fs|as)$"));
    const auto m = unitRe.match(unit);
    if (!m.hasMatch())
        return std::nullopt;
    if (v == std::numeric_limits<qint64>::min())
        return double(v); // NaT
    const qint64 mult = m.captured(1).isEmpty() ? 1 : m.captured(1).toLongLong();
    v *= mult;
    const QString u = m.captured(2);
    auto floorDiv = [](qint64 a, qint64 b) {
        return a / b - ((a % b != 0) && ((a < 0) != (b < 0)));
    };
    const qint64 offsetMinutes = daysFromCivil(2009, 1, 1) * 1440;
    // units of a minute or more: subtracted in minutes (numpy's common unit)
    qint64 minutes = 0;
    if (u == QLatin1String("Y"))
        minutes = daysFromCivil(1970 + v, 1, 1) * 1440;
    else if (u == QLatin1String("M"))
        minutes = daysFromCivil(1970 + floorDiv(v, 12), v - floorDiv(v, 12) * 12 + 1, 1) * 1440;
    else if (u == QLatin1String("W"))
        minutes = v * 7 * 1440;
    else if (u == QLatin1String("D"))
        minutes = v * 1440;
    else if (u == QLatin1String("h"))
        minutes = v * 60;
    else if (u == QLatin1String("m"))
        minutes = v;
    else {
        static const QHash<QString, qint64> perSecond{{QStringLiteral("s"), 1},
                                                      {QStringLiteral("ms"), 1000},
                                                      {QStringLiteral("us"), 1000000},
                                                      {QStringLiteral("ns"), 1000000000},
                                                      {QStringLiteral("ps"), 1000000000000},
                                                      {QStringLiteral("fs"), 1000000000000000},
                                                      {QStringLiteral("as"), 1000000000000000000}};
        const qint64 f = perSecond.value(u);
        // (wrapping as numpy's int64 arithmetic does)
        const qint64 off = qint64(quint64(offsetMinutes) * 60u * quint64(f));
        return double(floorDiv(qint64(quint64(v) - quint64(off)), f));
    }
    return double((minutes - offsetMinutes) * 60);
}

// the value of key `key` in the header's dict, as text
QString headerValue(const QString& header, const QString& key) {
    const QRegularExpression re(
        QStringLiteral("['\"]%1['\"]\\s*:\\s*(\\([^)]*\\)|'[^']*'|\"[^\"]*\"|\\w+)")
            .arg(QRegularExpression::escape(key)));
    const auto m = re.match(header);
    if (!m.hasMatch())
        throw Error(QStringLiteral("Not the correct format file"));
    return m.captured(1);
}

// one npy element of type T, byte-swapped if the file's order differs
template <typename T>
T npyLoad(const char* p, bool swap) {
    std::array<char, sizeof(T)> b;
    std::memcpy(b.data(), p, sizeof(T));
    if (swap)
        std::reverse(b.begin(), b.end());
    T v;
    std::memcpy(&v, b.data(), sizeof(T));
    return v;
}

// How much a compressed file may grow. Deflate makes data up to 1032 times
// smaller, so a small file could otherwise use up the memory. (Real data
// that shrink as much are nearly all the same value.)
class GrowthLimit {
public:
    explicit GrowthLimit(qsizetype fileSize)
        : m_unpacked(std::max(512 * mib, maxRatio * double(fileSize))),
          m_decoded(std::max(2048 * mib, maxRatio * double(fileSize))) {}
    // the members' bytes, and the arrays made of them
    void addUnpacked(qsizetype size) { take(m_unpacked, double(size)); }
    void addDecoded(qsizetype count, qsizetype elementSize) {
        take(m_decoded, double(count) * double(elementSize));
    }

private:
    static constexpr double mib = 1024 * 1024;
    static constexpr double maxRatio = 200;
    static void take(double& left, double size) {
        left -= size;
        if (left < 0)
            throw Error(QStringLiteral("The arrays are too large for the size of the compressed "
                                       "file. If this is correct, save them uncompressed, with "
                                       "numpy.savez()"));
    }
    double m_unpacked, m_decoded; // (left)
};

// `limit`: for data from a compressed file
NpyArray parseNpy(const QByteArray& bytes, GrowthLimit* limit = nullptr) {
    if (bytes.size() < 10 || !bytes.startsWith("\x93NUMPY"))
        throw Error(QStringLiteral("Not the correct format file"));
    const int major = uchar(bytes[6]);
    qsizetype headerLen = 0, start = 0;
    if (major == 1) {
        headerLen = qFromLittleEndian<quint16>(bytes.constData() + 8);
        start = 10;
    } else if (major == 2 || major == 3) {
        if (bytes.size() < 12)
            throw Error(QStringLiteral("Not the correct format file"));
        headerLen = qsizetype(qFromLittleEndian<quint32>(bytes.constData() + 8));
        start = 12;
    } else {
        throw Error(QStringLiteral("Unsupported NPY version %1").arg(major));
    }
    if (start + headerLen > bytes.size())
        throw Error(QStringLiteral("Not the correct format file"));
    const QString header = major == 3 ? QString::fromUtf8(bytes.mid(start, headerLen))
                                      : QString::fromLatin1(bytes.mid(start, headerLen));
    QString descr = headerValue(header, QStringLiteral("descr"));
    descr = descr.mid(1, descr.size() - 2);
    const bool fortran = headerValue(header, QStringLiteral("fortran_order")) ==
                         QLatin1String("True");
    NpyArray a;
    a.descr = descr;
    QString shape = headerValue(header, QStringLiteral("shape"));
    shape = shape.mid(1, shape.size() - 2);
    for (const QString& s : shape.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        bool ok = false;
        const qsizetype n = s.trimmed().toLongLong(&ok);
        if (!ok || n < 0)
            throw Error(QStringLiteral("Not the correct format file"));
        a.shape.push_back(n);
    }
    const auto elements = arraySize(a.shape);
    if (!elements)
        throw Error(QStringLiteral("The shape of the array is too large"));
    const qsizetype count = *elements;

    // dtype: byte order, kind and size
    static const QRegularExpression dtypeRe(QStringLiteral("^([<>|=]?)([fiubUSM])(\\d+)(.*)$"));
    const auto m = dtypeRe.match(descr);
    if (!m.hasMatch())
        throw Error(QStringLiteral("Unsupported array type"));
    const bool big = m.captured(1) == QLatin1String(">");
    const QChar kind = m.captured(2)[0];
    const int size = m.captured(3).toInt();
    if (kind == QLatin1Char('M') && size != 8)
        throw Error(QStringLiteral("Unsupported array type"));
    const qsizetype itemBytes = kind == QLatin1Char('U') ? qsizetype(size) * 4 : size;
    const char* data = bytes.constData() + start + headerLen;
    if (itemBytes <= 0 || (bytes.size() - start - headerLen) / itemBytes < count)
        throw Error(QStringLiteral("The file is shorter than its array"));
    if (limit) {
        const bool text = kind == QLatin1Char('U') || kind == QLatin1Char('S');
        limit->addDecoded(count, text ? 64 + 2 * itemBytes : qsizetype(sizeof(double)));
    }

    // the index in the file of element i (in C order)
    auto fileIndex = [&](qsizetype i) {
        if (!fortran || a.shape.size() < 2)
            return i;
        qsizetype idx = 0, stride = 1;
        std::vector<qsizetype> sub(a.shape.size());
        for (size_t d = a.shape.size(); d-- > 0;) {
            sub[d] = i % a.shape[d];
            i /= a.shape[d];
        }
        for (size_t d = 0; d < a.shape.size(); ++d) {
            idx += sub[d] * stride;
            stride *= a.shape[d];
        }
        return idx;
    };
    const bool swap = big != (QSysInfo::ByteOrder == QSysInfo::BigEndian);
    // fixed-size loads: a runtime-sized buffer made GCC 15 warn (-Wstringop-overflow)
    auto number = [&](const char* p) -> double {
        switch (kind.unicode()) {
        case 'f':
            if (size == 4)
                return npyLoad<float>(p, swap);
            if (size == 8)
                return npyLoad<double>(p, swap);
            break;
        case 'b':
            if (size == 1)
                return p[0] ? 1 : 0;
            break;
        case 'i':
            switch (size) {
            case 1: return npyLoad<qint8>(p, swap);
            case 2: return npyLoad<qint16>(p, swap);
            case 4: return npyLoad<qint32>(p, swap);
            case 8: return double(npyLoad<qint64>(p, swap));
            default: break;
            }
            break;
        case 'u':
            switch (size) {
            case 1: return npyLoad<quint8>(p, swap);
            case 2: return npyLoad<quint16>(p, swap);
            case 4: return npyLoad<quint32>(p, swap);
            case 8: return double(npyLoad<quint64>(p, swap));
            default: break;
            }
            break;
        default:
            break;
        }
        throw Error(QStringLiteral("Unsupported array type"));
    };

    if (kind == QLatin1Char('U') || kind == QLatin1Char('S')) {
        QStringList texts;
        for (qsizetype i = 0; i < count; ++i) {
            const char* p = data + fileIndex(i) * itemBytes;
            QString s;
            if (kind == QLatin1Char('S')) {
                QByteArray b(p, itemBytes);
                while (!b.isEmpty() && b.back() == '\0')
                    b.chop(1);
                // Python str() of bytes (for plain text)
                s = QStringLiteral("b'%1'").arg(QString::fromLatin1(b));
            } else {
                for (int k = 0; k < size; ++k) {
                    char buf[4];
                    std::memcpy(buf, p + 4 * k, 4);
                    if (big != (QSysInfo::ByteOrder == QSysInfo::BigEndian))
                        std::reverse(buf, buf + 4);
                    char32_t ch;
                    std::memcpy(&ch, buf, 4);
                    if (ch == 0)
                        break;
                    s += QString::fromUcs4(&ch, 1);
                }
            }
            texts << s;
        }
        a.texts = texts;
        return a;
    }
    if (size > 8)
        throw Error(QStringLiteral("Unsupported array type"));
    if (kind == QLatin1Char('M')) {
        // datetime64[unit]: int64 counts of the unit from 1970
        QString unit = m.captured(4);
        if (!unit.startsWith(QLatin1Char('[')) || !unit.endsWith(QLatin1Char(']')))
            throw Error(QStringLiteral("Unsupported array type"));
        unit = unit.mid(1).chopped(1);
        a.values.resize(size_t(count));
        a.dates = true;
        for (qsizetype i = 0; i < count; ++i) {
            char buf[8];
            std::memcpy(buf, data + fileIndex(i) * 8, 8);
            if (big != (QSysInfo::ByteOrder == QSysInfo::BigEndian))
                std::reverse(buf, buf + 8);
            qint64 v;
            std::memcpy(&v, buf, 8);
            const auto d = npDatetimeToVeusz(v, unit);
            if (!d)
                throw Error(QStringLiteral("Unsupported array type"));
            a.values[size_t(i)] = *d;
        }
        return a;
    }
    a.values.resize(size_t(count));
    for (qsizetype i = 0; i < count; ++i)
        a.values[size_t(i)] = number(data + fileIndex(i) * size);
    return a;
}

// Veusz cnvtImportNumpyArray()
std::shared_ptr<const Dataset> numpyDataset(const NpyArray& a, bool errorsin2d) {
    if (a.texts)
        return std::make_shared<DatasetText>(*a.texts);
    if (a.dates)
        return std::make_shared<DatasetDateTime>(a.values);
    const size_t ndim = a.shape.size();
    if (ndim == 1)
        return std::make_shared<Dataset1D>(a.values);
    if (ndim == 2) {
        const qsizetype rows = a.shape[0], cols = a.shape[1];
        auto column = [&](qsizetype c) {
            Column out(static_cast<size_t>(rows));
            for (qsizetype r = 0; r < rows; ++r)
                out[size_t(r)] = a.values[size_t(r * cols + c)];
            return out;
        };
        if (errorsin2d && cols == 2)
            return std::make_shared<Dataset1D>(column(0), column(1));
        if (errorsin2d && cols == 3)
            return std::make_shared<Dataset1D>(column(0), std::nullopt, column(2), column(1));
        std::vector<Column> out;
        for (qsizetype r = 0; r < rows; ++r)
            out.emplace_back(a.values.begin() + r * cols, a.values.begin() + (r + 1) * cols);
        return std::make_shared<Dataset2D>(std::move(out), std::nullopt, std::nullopt,
                                           std::nullopt, std::nullopt, std::nullopt,
                                           std::nullopt);
    }
    return std::make_shared<DatasetND>(a.shape, a.values);
}

// the little-endian unsigned integer of sizeof(T) bytes at `at` in `b`,
// which the caller has checked holds them. (Byte by byte: GCC's
// -Warray-bounds cannot see that check and warns that qFromLittleEndian()
// reads past the 1-byte buffer an empty QByteArray points to.)
template <typename T>
T littleEndianAt(const QByteArray& b, qsizetype at) {
    T v = 0;
    for (qsizetype i = qsizetype(sizeof(T)) - 1; i >= 0; --i)
        v = T(v << 8) | T(uchar(b.at(at + i)));
    return v;
}

// the members of a ZIP file (stored or deflated)
std::map<QString, QByteArray> zipMembers(const QByteArray& zip, GrowthLimit& limit) {
    auto u16 = [&](qsizetype at) {
        if (at < 0 || at + 2 > zip.size())
            throw Error(QStringLiteral("File is not in NPZ format"));
        return qsizetype(littleEndianAt<quint16>(zip, at));
    };
    auto u32 = [&](qsizetype at) {
        if (at < 0 || at + 4 > zip.size())
            throw Error(QStringLiteral("File is not in NPZ format"));
        return qsizetype(littleEndianAt<quint32>(zip, at));
    };
    // (ZIP64 values: offsets and sizes within the file, or at most
    // `limit`)
    auto u64 = [&](qsizetype at, quint64 limit = 0) {
        if (at < 0 || at + 8 > zip.size())
            throw Error(QStringLiteral("File is not in NPZ format"));
        const quint64 v = littleEndianAt<quint64>(zip, at);
        if (v > std::max(limit, quint64(zip.size())))
            throw Error(QStringLiteral("File is not in NPZ format"));
        return qsizetype(v);
    };
    // the end of central directory record, searched from the end
    qsizetype eocd = -1;
    for (qsizetype i = zip.size() - 22; i >= 0 && i >= zip.size() - 22 - 65535; --i)
        if (u32(i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0)
        throw Error(QStringLiteral("File is not in NPZ format"));
    qsizetype entries = u16(eocd + 10);
    qsizetype at = u32(eocd + 16);
    // ZIP64 (APPNOTE 4.3.14-15; Python's zipfile writes it for files
    // over 2 GB, or with more than 65535 members): the record its locator,
    // just before the end record, points to
    if ((entries == 0xffff || at == 0xffffffff) && eocd >= 20 && u32(eocd - 20) == 0x07064b50) {
        const qsizetype z64 = u64(eocd - 12);
        if (u32(z64) != 0x06064b50)
            throw Error(QStringLiteral("File is not in NPZ format"));
        entries = u64(z64 + 32);
        at = u64(z64 + 48);
    }
    // all the sizes are checked before anything is unpacked
    struct Member {
        QString name;
        qsizetype dataAt, csize, usize;
        quint32 crc;
        bool deflated;
    };
    std::vector<Member> members;
    qsizetype stored = 0;
    for (qsizetype e = 0; e < entries; ++e) {
        if (u32(at) != 0x02014b50)
            throw Error(QStringLiteral("File is not in NPZ format"));
        const qsizetype method = u16(at + 10);
        const quint32 crc = quint32(u32(at + 16));
        qsizetype csize = u32(at + 20), usize = u32(at + 24);
        const qsizetype nameLen = u16(at + 28), extraLen = u16(at + 30),
                        commentLen = u16(at + 32);
        qsizetype local = u32(at + 42);
        const QString name = QString::fromUtf8(zip.mid(at + 46, nameLen));
        // ZIP64: the sizes and offset too large for 32 bits, in that
        // order, in the extra field of ID 1 (APPNOTE 4.5.3)
        if (csize == 0xffffffff || usize == 0xffffffff || local == 0xffffffff) {
            bool found = false;
            for (qsizetype x = at + 46 + nameLen; x + 4 <= at + 46 + nameLen + extraLen;
                 x += 4 + u16(x + 2)) {
                if (u16(x) != 1)
                    continue;
                qsizetype p = x + 4;
                for (qsizetype* v : {&usize, &csize, &local})
                    if (*v == 0xffffffff) {
                        // (the data, once inflated, may be larger than
                        // the file)
                        *v = u64(p,
                                 v == &usize ? quint64(std::numeric_limits<qsizetype>::max()) : 0);
                        p += 8;
                    }
                found = true;
                break;
            }
            if (!found)
                throw Error(QStringLiteral("File is not in NPZ format"));
        }
        at += 46 + nameLen + extraLen + commentLen;
        // stored, or deflated (numpy.savez_compressed())
        if (method != 0 && method != 8)
            throw Error(QStringLiteral("NPZ files compressed this way are not supported"));
        if (u32(local) != 0x04034b50)
            throw Error(QStringLiteral("File is not in NPZ format"));
        const qsizetype dataAt = local + 30 + u16(local + 26) + u16(local + 28);
        if (dataAt + csize > zip.size())
            throw Error(QStringLiteral("File is not in NPZ format"));
        // (members do not share data, which would multiply them)
        stored += csize;
        if (stored > zip.size())
            throw Error(QStringLiteral("File is not in NPZ format"));
        limit.addUnpacked(usize);
        members.push_back({name, dataAt, csize, usize, crc, method == 8});
    }
    std::map<QString, QByteArray> out;
    for (const Member& m : members) {
        QByteArray data = zip.mid(m.dataAt, m.csize);
        if (m.deflated)
            data = inflateRaw(data, m.usize);
        if (data.size() != m.usize || crc32(data) != m.crc)
            throw Error(QStringLiteral("File is not in NPZ format"));
        out[m.name] = data;
    }
    return out;
}

ImportedDatasets importNpy(const QString& filename, const QVariantMap& fields) {
    const QString name = fieldString(fields, QStringLiteral("name"), QString()).trimmed();
    if (name.isEmpty())
        throw Error(QStringLiteral("Please provide a name for the dataset"));
    return {{name, numpyDataset(parseNpy(readBinaryFile(filename)),
                                fieldBool(fields, QStringLiteral("errorsin2d"), true))}};
}

ImportedDatasets importNpz(const QString& filename, const QVariantMap& fields) {
    const bool errorsin2d = fieldBool(fields, QStringLiteral("errorsin2d"), true);
    ImportedDatasets out;
    const QByteArray zip = readBinaryFile(filename);
    GrowthLimit limit(zip.size());
    for (const auto& [member, bytes] : zipMembers(zip, limit)) {
        // numpy names the arrays by their members without ".npy"
        const QString name =
            member.endsWith(QLatin1String(".npy")) ? member.chopped(4) : member;
        out[name] = numpyDataset(parseNpy(bytes, &limit), errorsin2d);
    }
    return out;
}

// --------------------------------------------------------------------------
// Binary files (Veusz ImportPluginBinary)

ImportedDatasets importBinary(const QString& filename, const QVariantMap& fields) {
    const QString name = fieldString(fields, QStringLiteral("name"), QString()).trimmed();
    if (name.isEmpty())
        throw Error(QStringLiteral("Please provide a name for the dataset"));
    const QString type = fieldString(fields, QStringLiteral("datatype"), QStringLiteral("float64"));
    static const QRegularExpression typeRe(QStringLiteral("^(float|int|uint)(8|16|32|64)$"));
    const auto m = typeRe.match(type);
    if (!m.hasMatch() || type == QLatin1String("float8") || type == QLatin1String("float16"))
        throw Error(QStringLiteral("Unknown data type '%1'").arg(type));
    const bool big = fieldString(fields, QStringLiteral("endian"), QStringLiteral("little")) ==
                     QLatin1String("big");
    const qsizetype offset = qsizetype(fieldDouble(fields, QStringLiteral("offset"), 0));
    const qsizetype length = qsizetype(fieldDouble(fields, QStringLiteral("length"), -1));
    if (offset < 0)
        throw Error(QStringLiteral("The offset must not be negative"));
    const int size = m.captured(2).toInt() / 8;
    const QChar kind = m.captured(1) == QLatin1String("float")  ? QLatin1Char('f')
                       : m.captured(1) == QLatin1String("int") ? QLatin1Char('i')
                                                                : QLatin1Char('u');
    const QByteArray bytes = readBinaryFile(filename);
    const qsizetype available = std::max<qsizetype>(0, bytes.size() - offset) / size;
    const qsizetype count = length < 0 ? available : std::min(length, available);
    // as an NPY array of that type
    QByteArray npy("\x93NUMPY\x01\x00", 8);
    const QByteArray header = QStringLiteral("{'descr': '%1%2%3', 'fortran_order': False, "
                                             "'shape': (%4,), }\n")
                                  .arg(big ? QLatin1Char('>') : QLatin1Char('<'))
                                  .arg(kind)
                                  .arg(size)
                                  .arg(count)
                                  .toLatin1();
    char len[2];
    qToLittleEndian<quint16>(quint16(header.size()), len);
    npy.append(len, 2);
    npy.append(header);
    npy.append(bytes.mid(offset, count * size));
    return {{name, numpyDataset(parseNpy(npy), false)}};
}

// --------------------------------------------------------------------------
// Gnuplot 2D data (Veusz ImportPluginGnuplot2D)

ImportedDatasets importGnuplot2D(const QString& filename, const QString& encoding,
                                 const QVariantMap& fields) {
    const double sub = fieldDouble(fields, QStringLiteral("subtract"), 0);
    const double mult = fieldDouble(fields, QStringLiteral("mult"), 1);
    std::vector<std::vector<std::array<double, 3>>> blocks;
    std::vector<std::array<double, 3>> block;
    for (const QString& line : textLines(readTextFile(filename, encoding))) {
        const QStringList f =
            line.split(whitespaceRe(), Qt::SkipEmptyParts);
        if (f.isEmpty()) {
            if (!block.empty())
                blocks.push_back(std::move(block));
            block.clear();
            continue;
        }
        if (f[0].contains(QLatin1Char('#')))
            continue;
        if (f.size() < 3)
            throw Error(QStringLiteral("Too few columns in file"));
        std::array<double, 3> v{};
        for (int i = 0; i < 3; ++i) {
            const auto x = pyFloat(f[i]);
            if (!x)
                throw Error(QStringLiteral("Non-numeric data in file"));
            v[size_t(i)] = *x;
        }
        // (it has no place in the grid)
        if (std::isnan(v[0]) || std::isnan(v[1]))
            throw Error(QStringLiteral("The position of a point in the file is not a number"));
        v[2] = (v[2] - sub) * mult;
        block.push_back(v);
    }
    if (!block.empty())
        blocks.push_back(std::move(block));
    if (blocks.empty())
        throw Error(QStringLiteral("No data in file"));
    const size_t perBlock = blocks[0].size();
    std::vector<std::array<double, 3>> all;
    for (const auto& b : blocks) {
        if (b.size() != perBlock)
            throw Error(QStringLiteral("The blocks of the file differ in length"));
        all.insert(all.end(), b.begin(), b.end());
    }
    // numpy lexsort([x, y]): by y, then x, keeping the order of equals
    std::vector<size_t> ind(all.size());
    std::iota(ind.begin(), ind.end(), size_t(0));
    std::stable_sort(ind.begin(), ind.end(), [&](size_t a, size_t b) {
        return all[a][1] != all[b][1] ? all[a][1] < all[b][1] : all[a][0] < all[b][0];
    });
    std::vector<Column> rows(blocks.size());
    for (size_t k = 0; k < ind.size(); ++k)
        rows[k / perBlock].push_back(all[ind[k]][2]);
    auto range = [&](size_t c) {
        double lo = all[0][c], hi = all[0][c];
        for (const auto& v : all) {
            lo = std::min(lo, v[c]);
            hi = std::max(hi, v[c]);
        }
        return Dataset2D::Range(lo, hi);
    };
    return {{fieldString(fields, QStringLiteral("name"), QStringLiteral("name")),
             std::make_shared<Dataset2D>(std::move(rows), range(0), range(1), std::nullopt,
                                         std::nullopt, std::nullopt, std::nullopt)}};
}

} // namespace

bool hasImportPlugin(const QString& name) {
    return name == kQdp || name == kNpy || name == kNpz || name == kBinary || name == kGnuplot2D;
}

static ImportedDatasets importUnguarded(const QString& name, const QString& filename,
                                        const QString& encoding, const QVariantMap& fields) {
    if (name == kQdp)
        return importQdp(filename, encoding, fields);
    if (name == kNpy)
        return importNpy(filename, fields);
    if (name == kNpz)
        return importNpz(filename, fields);
    if (name == kBinary)
        return importBinary(filename, fields);
    if (name == kGnuplot2D)
        return importGnuplot2D(filename, encoding, fields);
    throw Error(QStringLiteral("Unknown import plugin '%1'").arg(name));
}

ImportedDatasets importWithPlugin(const QString& name, const QString& filename,
                                  const QString& encoding, const QVariantMap& fields) {
    try {
        return importUnguarded(name, filename, encoding, fields);
    } catch (const std::bad_alloc&) {
        throw Error(QStringLiteral("There is not enough memory to import '%1'").arg(filename));
    }
}

const std::vector<ImportPluginInfo>& importPlugins() {
    using K = ImportPluginField::Kind;
    const auto field = [](K kind, const char* name, const char* descr, QVariant def) {
        ImportPluginField f;
        f.kind = kind;
        f.name = QLatin1String(name);
        f.descr = QString::fromUtf8(descr);
        f.defaultValue = std::move(def);
        return f;
    };
    const QString jeremy = QStringLiteral("Jeremy Sanders");
    const ImportPluginField errorsin2d =
        field(K::Bool, "errorsin2d",
              "Treat 2 and 3 column 2D arrays as\ndata with error bars", true);
    static const std::vector<ImportPluginInfo> plugins = [&] {
        std::vector<ImportPluginInfo> v;
        v.push_back({kNpy, jeremy,
                     QStringLiteral("Reads a 1D/2D numeric dataset from a Numpy NPY file"),
                     {QStringLiteral(".npy")},
                     {field(K::Text, "name", "Dataset name", QString()), errorsin2d}});
        v.push_back({kNpz, jeremy, QStringLiteral("Reads datasets from a Numpy NPZ file."),
                     {QStringLiteral(".npz")},
                     {errorsin2d}});
        v.push_back({kQdp, jeremy, QStringLiteral("Reads datasets from QDP files"),
                     {QStringLiteral(".qdp")},
                     {field(K::TextMulti, "names", "Vector name list ",
                            QVariant::fromValue(PyTuple{{QString()}}))}});
        ImportPluginField datatype =
            field(K::Combo, "datatype", "Data type", QStringLiteral("float64"));
        datatype.items = QStringLiteral("float32 float64 int8 int16 int32 int64 uint8 uint16 "
                                        "uint32 uint64")
                             .split(QLatin1Char(' '));
        ImportPluginField endian =
            field(K::Combo, "endian", "Endian (byte order)", QStringLiteral("little"));
        endian.items = {QStringLiteral("little"), QStringLiteral("big")};
        ImportPluginField offset = field(K::Int, "offset", "Offset (bytes)", 0);
        offset.minimum = 0;
        v.push_back({kBinary, jeremy, QStringLiteral("Reads numerical binary files."),
                     {QStringLiteral(".bin")},
                     {field(K::Text, "name", "Dataset name", QString()), datatype, endian, offset,
                      field(K::Int, "length", "Length (values)", -1)}});
        v.push_back({kGnuplot2D, QStringLiteral("Joerg Meyer, j.meyer@chem.leidenuniv.nl"),
                     QStringLiteral("Reads data in Gnuplot 2D format from a text file."),
                     {QStringLiteral(".data"), QStringLiteral(".elbow")},
                     {field(K::Text, "name", "Dataset name", QStringLiteral("name")),
                      field(K::Float, "subtract", "Offset to subtract", 0.0),
                      field(K::Float, "mult", "Multiplication factor", 1.0)}});
        return v;
    }();
    return plugins;
}

namespace {

// Python's str() of a shape tuple: "(3,)", "(2, 3)"
QString shapeText(const std::vector<qsizetype>& shape) {
    QStringList parts;
    for (qsizetype n : shape)
        parts << QString::number(n);
    return parts.size() == 1 ? QStringLiteral("(%1,)").arg(parts[0])
                             : QStringLiteral("(%1)").arg(parts.join(QStringLiteral(", ")));
}

// numpy's dtype names: "<f8" is float64
QString dtypeName(const QString& descr) {
    static const QRegularExpression re(QStringLiteral("^[<>|=]?([fiubUS])(\\d+)$"));
    const auto m = re.match(descr);
    if (!m.hasMatch())
        return descr;
    const int size = m.captured(2).toInt();
    switch (m.captured(1)[0].unicode()) {
    case 'f':
        return QStringLiteral("float%1").arg(size * 8);
    case 'i':
        return QStringLiteral("int%1").arg(size * 8);
    case 'u':
        return QStringLiteral("uint%1").arg(size * 8);
    case 'b':
        return QStringLiteral("bool");
    default:
        return descr;
    }
}

// An array's values, nested in brackets by dimension (like numpy's str(),
// without its alignment; more than 1000 values are summarised by the
// first and last three along each axis)
QString arrayText(const NpyArray& a) {
    const qsizetype count = a.texts ? a.texts->size() : qsizetype(a.values.size());
    const bool summarise = count > 1000;
    const bool isFloat = a.descr.contains(QLatin1Char('f'));
    const auto item = [&](qsizetype i) {
        if (a.texts)
            return QStringLiteral("'%1'").arg((*a.texts)[i]);
        const double v = a.values[size_t(i)];
        if (!isFloat)
            return QString::number(v, 'f', 0);
        if (std::isnan(v))
            return QStringLiteral("nan");
        if (std::isinf(v))
            return v > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");
        if (v == std::floor(v) && std::abs(v) < 1e16)
            return QString::number(v, 'f', 0) + QLatin1Char('.');
        return QString::number(v, 'g', 8);
    };
    if (a.shape.empty())
        return count > 0 ? item(0) : QString();
    // elements of dimension `d` from element `start`, `stride` apart
    std::function<QString(size_t, qsizetype)> text = [&](size_t d, qsizetype start) -> QString {
        qsizetype stride = 1;
        for (size_t e = d + 1; e < a.shape.size(); ++e)
            stride *= a.shape[e];
        const qsizetype n = a.shape[d];
        QStringList parts;
        for (qsizetype i = 0; i < n; ++i) {
            if (summarise && n > 6 && i == 3) {
                parts << QStringLiteral("...");
                i = n - 4;
                continue;
            }
            parts << (d + 1 == a.shape.size() ? item(start + i * stride)
                                              : text(d + 1, start + i * stride));
        }
        const QString sep = d + 1 == a.shape.size()
                                ? QStringLiteral(" ")
                                : QString(qsizetype(a.shape.size() - d - 1), QLatin1Char('\n')) +
                                      QString(qsizetype(d + 1), QLatin1Char(' '));
        return QLatin1Char('[') + parts.join(sep) + QLatin1Char(']');
    };
    return text(0, 0);
}

// Veusz ImportPluginBinary.getPreview(): a hex dump
ImportPluginPreview binaryPreview(const QString& filename) {
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly))
        return {QStringLiteral("Cannot read file (%1)").arg(f.errorString()), false};
    const QByteArray data = f.readAll();
    QStringList lines{QStringLiteral("File length: %1 bytes").arg(data.size())};
    for (qsizetype i = 0; i < std::min<qsizetype>(65536, data.size()); i += 16) {
        QString hex, chars;
        for (qsizetype j = i; j < std::min(i + 16, data.size()); ++j) {
            const uchar c = uchar(data[j]);
            hex += QStringLiteral("%1 ").arg(c, 2, 16, QLatin1Char('0')).toUpper();
            chars += (c <= 32 || c > 127) ? QLatin1Char('.') : QLatin1Char(char(c));
        }
        lines << QStringLiteral("%1  ").arg(i, 4, 16, QLatin1Char('0')).toUpper() + hex +
                     QStringLiteral("  ") + chars;
    }
    return {lines.join(QLatin1Char('\n')), true};
}

} // namespace

ImportPluginPreview importPluginPreview(const QString& name, const QString& filename,
                                        const QString& encoding, const QVariantMap&) {
    if (name == kBinary)
        return binaryPreview(filename);
    if (name == kNpy || name == kNpz) {
        QByteArray bytes;
        try {
            bytes = readBinaryFile(filename);
        } catch (const Error&) {
            return {QStringLiteral("Cannot read file"), false};
        }
        // (numpy.load() reads either)
        const bool zip = bytes.startsWith("PK");
        try {
            if (name == kNpy) {
                if (zip)
                    return {QStringLiteral("Not an NPY file"), false};
                const NpyArray a = parseNpy(bytes);
                return {QStringLiteral("Array shape: %1\nArray datatype: %2 (%3)\n")
                                .arg(shapeText(a.shape), a.descr, dtypeName(a.descr)) +
                            arrayText(a),
                        true};
            }
            if (!zip) {
                parseNpy(bytes); // (throws if not NPY either)
                return {QStringLiteral("Not an NPZ file"), false};
            }
            QStringList lines;
            GrowthLimit limit(bytes.size());
            for (const auto& [member, data] : zipMembers(bytes, limit)) {
                const NpyArray a = parseNpy(data, &limit);
                lines << QStringLiteral("Name: %1")
                             .arg(member.endsWith(QLatin1String(".npy")) ? member.chopped(4)
                                                                         : member);
                lines << QStringLiteral(" Shape: %1").arg(shapeText(a.shape));
                lines << QStringLiteral(" Datatype: %1 (%2)").arg(a.descr, dtypeName(a.descr));
                lines << QString();
            }
            return {lines.join(QLatin1Char('\n')), true};
        } catch (const Error&) {
            return {QStringLiteral("Cannot read file"), false};
        } catch (const std::bad_alloc&) {
            return {QStringLiteral("Cannot read file"), false};
        }
    }
    // Veusz ImportPlugin.getPreview(): the start of the text
    if (!hasImportPlugin(name))
        return {};
    try {
        return {readTextFile(filename, encoding, 4096 * 4).left(4096), true};
    } catch (const Error& e) {
        return {e.message(), false};
    }
}

} // namespace feusz
