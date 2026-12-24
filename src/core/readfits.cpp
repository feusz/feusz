// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/readfits.h"

#include "core/arrayimport.h"
#include "core/arrayshape.h"
#include "core/error.h"

#include <QFile>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace feusz {

namespace {

constexpr qsizetype kBlock = 2880;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// --------------------------------------------------------------------------
// Reading the file

struct Card {
    QString keyword;
    QVariant value; // QString, bool, qlonglong, double or None
};

struct Hdu {
    std::vector<Card> cards;
    QHash<QString, qsizetype> index; // of each keyword's first card
    bool primary = false;
    QString xtension; // for extensions: IMAGE, BINTABLE, TABLE, ...
    std::vector<qsizetype> naxis;
    qsizetype dataStart = 0, dataSize = 0;

    std::optional<QVariant> get(const QString& key) const {
        const auto it = index.constFind(key);
        if (it == index.constEnd())
            return std::nullopt;
        return cards[size_t(*it)].value;
    }
    void add(const QString& key, const QVariant& value) {
        if (!index.contains(key))
            index.insert(key, qsizetype(cards.size()));
        cards.push_back({key, value});
    }
    double number(const QString& key, double def) const {
        const auto v = get(key);
        bool ok = false;
        const double d = v ? v->toDouble(&ok) : 0;
        return ok ? d : def;
    }
    std::optional<qint64> wholeNumber(const QString& key) const {
        const auto v = get(key);
        if (!v || v->metaType().id() != QMetaType::LongLong)
            return std::nullopt;
        return v->toLongLong();
    }
    qsizetype integer(const QString& key, qsizetype def) const {
        return qsizetype(wholeNumber(key).value_or(def));
    }
    // The columns of a table. (Each needs cards of its own, so a larger
    // TFIELDS is not true)
    qsizetype fields() const {
        return std::min(integer(QStringLiteral("TFIELDS"), 0), qsizetype(cards.size()));
    }
    bool isImage() const { return primary || xtension == QLatin1String("IMAGE"); }
    bool isTable() const {
        return xtension == QLatin1String("BINTABLE") || xtension == QLatin1String("TABLE");
    }
    // astropy HDU.name
    QString name() const {
        if (const auto n = get(QStringLiteral("EXTNAME")); n && n->isValid())
            return n->toString().trimmed();
        return primary ? QStringLiteral("PRIMARY") : QString();
    }
};

// the value of a header card (FITS standard 4.0 section 4.2)
QVariant cardValue(const QString& field) {
    const QString f = field.trimmed();
    if (f.startsWith(QLatin1Char('\''))) {
        QString s;
        for (qsizetype i = 1; i < f.size(); ++i) {
            if (f[i] == QLatin1Char('\'')) {
                if (i + 1 < f.size() && f[i + 1] == QLatin1Char('\'')) {
                    s += QLatin1Char('\'');
                    ++i;
                    continue;
                }
                break;
            }
            s += f[i];
        }
        // trailing spaces are not significant
        while (s.endsWith(QLatin1Char(' ')))
            s.chop(1);
        return s;
    }
    QString v = f.section(QLatin1Char('/'), 0, 0).trimmed();
    if (v == QLatin1String("T"))
        return true;
    if (v == QLatin1String("F"))
        return false;
    bool ok = false;
    const qlonglong i = v.toLongLong(&ok);
    if (ok)
        return i;
    v.replace(QLatin1Char('D'), QLatin1Char('E')).replace(QLatin1Char('d'), QLatin1Char('e'));
    const double d = QLocale::c().toDouble(v, &ok);
    if (ok)
        return d;
    return {};
}

std::vector<Hdu> readHdus(const QByteArray& file) {
    std::vector<Hdu> out;
    qsizetype pos = 0;
    while (pos + kBlock <= file.size()) {
        Hdu h;
        h.primary = out.empty();
        bool end = false;
        while (!end) {
            if (pos + kBlock > file.size())
                throw Error(QStringLiteral("Not a FITS file: a header has no END"));
            for (qsizetype c = 0; c < 36 && !end; ++c) {
                const QString card = QString::fromLatin1(file.mid(pos + c * 80, 80));
                const QString key = card.left(8).trimmed();
                if (key == QLatin1String("END")) {
                    end = true;
                } else if (!key.isEmpty() && card.mid(8, 2) == QLatin1String("= ")) {
                    h.add(key, cardValue(card.mid(10)));
                } else if (!key.isEmpty()) {
                    // commentary keywords (COMMENT, HISTORY, ...)
                    h.add(key, card.mid(8).trimmed());
                }
            }
            pos += kBlock;
        }
        if (out.empty() && h.get(QStringLiteral("SIMPLE")) != std::optional<QVariant>(true))
            throw Error(QStringLiteral("Not a FITS file"));
        if (!h.primary)
            h.xtension = h.get(QStringLiteral("XTENSION")).value_or(QVariant()).toString();
        const qsizetype n = h.integer(QStringLiteral("NAXIS"), 0);
        // (each axis has a card)
        if (n < 0 || n > qsizetype(h.cards.size()))
            throw Error(QStringLiteral("Invalid NAXIS %1 in FITS file").arg(n));
        for (qsizetype i = 1; i <= n; ++i)
            h.naxis.push_back(h.integer(QStringLiteral("NAXIS%1").arg(i), 0));
        const qsizetype bitpix = h.integer(QStringLiteral("BITPIX"), 8);
        if (bitpix != 8 && bitpix != 16 && bitpix != 32 && bitpix != 64 && bitpix != -32 &&
            bitpix != -64)
            throw Error(QStringLiteral("Invalid BITPIX %1").arg(bitpix));
        // (axes reversed, as the arrays are read)
        const auto elements = arraySize({h.naxis.rbegin(), h.naxis.rend()});
        const qsizetype pcount = h.primary ? 0 : h.integer(QStringLiteral("PCOUNT"), 0);
        const qsizetype gcount = h.primary ? 1 : h.integer(QStringLiteral("GCOUNT"), 1);
        h.dataStart = pos;
        // (sizes from the file: checked before anything is computed with
        // them, as a negative size would go back in the file)
        if (!elements || pcount < 0 || gcount < 0)
            throw Error(QStringLiteral("Invalid data size in FITS file"));
        const qsizetype available = file.size() - pos;
        const qsizetype count = n > 0 ? *elements : 0;
        if (pcount > available || count > available - pcount ||
            (count + pcount > 0 &&
             gcount > available / (std::abs(bitpix) / 8) / (count + pcount)))
            throw Error(QStringLiteral("The FITS file is shorter than its data"));
        h.dataSize = std::abs(bitpix) / 8 * gcount * (pcount + count);
        pos += (h.dataSize + kBlock - 1) / kBlock * kBlock;
        out.push_back(std::move(h));
    }
    if (out.empty())
        throw Error(QStringLiteral("Not a FITS file"));
    return out;
}

// Veusz getFITSHduNames()
QStringList hduNames(const std::vector<Hdu>& hdus) {
    QStringList names;
    for (size_t i = 0; i < hdus.size(); ++i) {
        QString name = hdus[i].name();
        if (name.isEmpty()) {
            name = QStringLiteral("hdu%1").arg(i);
            while (names.contains(name))
                name += QLatin1Char('~');
        } else {
            name = name.toLower();
            if (const auto ver = hdus[i].get(QStringLiteral("EXTVER")))
                name += QString::number(ver->toLongLong());
            if (names.contains(name)) {
                int k = 2;
                while (names.contains(name + QString::number(k)))
                    ++k;
                name += QString::number(k);
            }
        }
        names << name;
    }
    return names;
}

QByteArray readFile(const QString& filename) {
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly))
        throw Error(QStringLiteral("Cannot open '%1': %2").arg(filename, f.errorString()));
    return f.readAll();
}

// --------------------------------------------------------------------------
// Arrays

using Array = ImportArray;

// a big-endian number of FITS type `code` (BITPIX or TFORM letter)
double bigEndianValue(const char* p, char code) {
    switch (code) {
    case 'B': return quint8(*p);
    case 'L': return *p == 'T' ? 1 : 0;
    case 'I': return qFromBigEndian<qint16>(p);
    case 'J': return qFromBigEndian<qint32>(p);
    case 'K': return double(qFromBigEndian<qint64>(p));
    case 'E': {
        const quint32 u = qFromBigEndian<quint32>(p);
        float f;
        std::memcpy(&f, &u, 4);
        return f;
    }
    case 'D': {
        const quint64 u = qFromBigEndian<quint64>(p);
        double d;
        std::memcpy(&d, &u, 8);
        return d;
    }
    default: return kNaN;
    }
}

// Is the number at `p` the integer that stands for undefined values
// (BLANK, TNULLn)? It is compared as stored, before any scaling.
bool isNull(const char* p, char code, const std::optional<qint64>& null) {
    if (!null)
        return false;
    switch (code) {
    case 'B': return quint8(*p) == *null;
    case 'I': return qFromBigEndian<qint16>(p) == *null;
    case 'J': return qFromBigEndian<qint32>(p) == *null;
    case 'K': return qFromBigEndian<qint64>(p) == *null;
    default: return false; // (floating point has NaN)
    }
}

// astropy ImageHDU.data: the image with BSCALE and BZERO applied, and
// undefined pixels as NaN, axes reversed; nullopt if there is none
std::optional<Array> imageData(const QByteArray& file, const Hdu& h) {
    if (h.naxis.empty())
        return std::nullopt;
    const qsizetype bitpix = h.integer(QStringLiteral("BITPIX"), 8);
    const char code = bitpix == 8 ? 'B' : bitpix == 16 ? 'I' : bitpix == 32 ? 'J'
                    : bitpix == 64 ? 'K' : bitpix == -32 ? 'E' : bitpix == -64 ? 'D' : 0;
    if (!code)
        throw Error(QStringLiteral("Invalid BITPIX %1").arg(bitpix));
    Array a;
    a.shape.assign(h.naxis.rbegin(), h.naxis.rend());
    const double scale = h.number(QStringLiteral("BSCALE"), 1);
    const double zero = h.number(QStringLiteral("BZERO"), 0);
    const qsizetype size = std::abs(bitpix) / 8;
    // (GCOUNT may make the data smaller than the axes)
    const qsizetype n = arraySize(a.shape).value_or(-1);
    if (n < 0 || n > h.dataSize / size)
        throw Error(QStringLiteral("The FITS file is shorter than its data"));
    const std::optional<qint64> null = h.wholeNumber(QStringLiteral("BLANK"));
    a.values.resize(size_t(n));
    for (qsizetype i = 0; i < n; ++i) {
        const char* p = file.constData() + h.dataStart + i * size;
        a.values[size_t(i)] =
            isNull(p, code, null) ? kNaN : bigEndianValue(p, code) * scale + zero;
    }
    return a;
}

struct TableColumn {
    QString name; // as in the file
    Array data;
    bool valid = true; // a type Veusz can import
};

// astropy table columns (FITS standard 4.0 section 7.2 and 7.3). Unlike
// Veusz, undefined numbers (TNULLn) are NaN in all of them: astropy keeps
// TNULLn itself in binary tables, and gives 0 for integers in ASCII ones.
std::vector<TableColumn> tableColumns(const QByteArray& file, const Hdu& h) {
    std::vector<TableColumn> out;
    if (h.naxis.size() != 2)
        return out;
    const qsizetype rowBytes = h.naxis[0], rows = h.naxis[1];
    if (rowBytes > 0 && rows > h.dataSize / rowBytes)
        throw Error(QStringLiteral("The FITS file is shorter than its data"));
    const auto tooWide = [] {
        return Error(QStringLiteral("The columns of a FITS table do not fit its rows"));
    };
    const qsizetype fields = h.fields();
    const bool ascii = h.xtension == QLatin1String("TABLE");
    const char* base = file.constData() + h.dataStart;
    qsizetype offset = 0; // binary tables: of the column in a row
    static const QRegularExpression binForm(QStringLiteral("^\\s*(\\d*)([A-Za-z])"));
    static const QRegularExpression asciiForm(QStringLiteral("^\\s*([AIFED])(\\d+)"));
    for (qsizetype f = 1; f <= fields; ++f) {
        TableColumn col;
        col.name = h.get(QStringLiteral("TTYPE%1").arg(f)).value_or(QVariant()).toString();
        const QString form =
            h.get(QStringLiteral("TFORM%1").arg(f)).value_or(QVariant()).toString();
        const double scale = h.number(QStringLiteral("TSCAL%1").arg(f), 1);
        const double zero = h.number(QStringLiteral("TZERO%1").arg(f), 0);
        const QString nullKey = QStringLiteral("TNULL%1").arg(f);
        if (ascii) {
            const auto m = asciiForm.match(form);
            const qsizetype start = h.integer(QStringLiteral("TBCOL%1").arg(f), 1) - 1;
            if (!m.hasMatch() || start < 0) {
                col.valid = false;
                out.push_back(std::move(col));
                continue;
            }
            const QChar code = m.captured(1)[0];
            const qsizetype width = m.captured(2).toLongLong();
            if (width > rowBytes || start > rowBytes - width)
                throw tooWide();
            col.data.shape = {rows};
            QStringList texts;
            const QString null = h.get(nullKey).value_or(QVariant()).toString().trimmed();
            for (qsizetype r = 0; r < rows; ++r) {
                const QString cell =
                    QString::fromLatin1(base + r * rowBytes + start, width).trimmed();
                if (code == QLatin1Char('A')) {
                    texts << cell;
                } else {
                    QString c = cell;
                    c.replace(QLatin1Char('D'), QLatin1Char('E'));
                    bool ok = false;
                    const double v = QLocale::c().toDouble(c, &ok);
                    // (an empty cell is no number either)
                    col.data.values.push_back(ok && cell != null ? v * scale + zero : kNaN);
                }
            }
            if (code == QLatin1Char('A'))
                col.data.texts = texts;
            out.push_back(std::move(col));
            continue;
        }
        const auto m = binForm.match(form);
        if (!m.hasMatch()) {
            col.valid = false;
            out.push_back(std::move(col));
            continue;
        }
        const qsizetype repeat = m.captured(1).isEmpty() ? 1 : m.captured(1).toLongLong();
        const char code = char(m.captured(2).toUpper()[0].toLatin1());
        // (at least a bit each; the bytes are checked below)
        if (repeat > rowBytes * 8)
            throw tooWide();
        static const QHash<char, qsizetype> sizes{{'L', 1}, {'B', 1}, {'I', 2}, {'J', 4},
                                                   {'K', 8}, {'A', 1}, {'E', 4}, {'D', 8},
                                                   {'C', 8}, {'M', 16}, {'P', 8}, {'Q', 16}};
        const qsizetype bytes = code == 'X' ? (repeat + 7) / 8 : sizes.value(code, 0) * repeat;
        const qsizetype at = offset;
        if (bytes > rowBytes - offset)
            throw tooWide();
        offset += bytes;
        if (code == 'A') {
            QStringList texts;
            for (qsizetype r = 0; r < rows; ++r) {
                QByteArray b(base + r * rowBytes + at, repeat);
                if (const qsizetype z = b.indexOf('\0'); z >= 0)
                    b.truncate(z);
                QString s = QString::fromLatin1(b);
                while (s.endsWith(QLatin1Char(' ')))
                    s.chop(1);
                texts << s;
            }
            col.data.shape = {rows};
            col.data.texts = texts;
        } else if (code == 'X') {
            col.data.shape = repeat == 1 ? std::vector<qsizetype>{rows}
                                         : std::vector<qsizetype>{rows, repeat};
            for (qsizetype r = 0; r < rows; ++r)
                for (qsizetype k = 0; k < repeat; ++k) {
                    const uchar byte = uchar(base[r * rowBytes + at + k / 8]);
                    col.data.values.push_back((byte >> (7 - k % 8)) & 1);
                }
        } else if (QByteArrayLiteral("LBIJKED").contains(code)) {
            const qsizetype size = sizes.value(code);
            const std::optional<qint64> null = h.wholeNumber(nullKey);
            col.data.shape = repeat == 1 ? std::vector<qsizetype>{rows}
                                         : std::vector<qsizetype>{rows, repeat};
            for (qsizetype r = 0; r < rows; ++r)
                for (qsizetype k = 0; k < repeat; ++k) {
                    const char* p = base + r * rowBytes + at + k * size;
                    const double v = isNull(p, code, null) ? kNaN : bigEndianValue(p, code);
                    col.data.values.push_back(code == 'L' ? v : v * scale + zero);
                }
        } else {
            col.valid = false; // complex numbers, variable-length arrays
        }
        out.push_back(std::move(col));
    }
    return out;
}

// --------------------------------------------------------------------------
// Veusz OperationDataImportFITS

using Options = QVariantMap;

// Veusz hduVeuszAttrs(): VEUSZ header keywords "[COLUMN:] KEY=VALUE"
std::pair<Options, std::map<QString, Options>> hduVeuszAttrs(const Hdu& hdu) {
    static const QRegularExpression re(
        QStringLiteral("^(?:([a-zA-Z0-9_]+)[ ]*:)?[ ]*([a-zA-Z0-9_]+)[ ]*=[ ]*(.*)$"));
    Options attrs;
    std::map<QString, Options> colattrs;
    for (const Card& c : hdu.cards) {
        if (c.keyword.toLower() != QLatin1String("veusz") ||
            c.value.metaType().id() != QMetaType::QString)
            continue;
        const auto m = re.match(c.value.toString());
        if (!m.hasMatch())
            continue;
        const QString col = m.captured(1).toLower(), key = m.captured(2).toLower();
        const QVariant val = literalOrText(m.captured(3).trimmed());
        if (!col.isEmpty())
            colattrs[col][key] = val;
        else
            attrs[key] = val;
    }
    return {attrs, colattrs};
}

class FitsImport {
public:
    FitsImport(const QByteArray& file, const FitsImportParams& params)
        : m_file(file), m_params(params), m_hdus(readHdus(file)), m_names(hduNames(m_hdus)),
          m_arrayParams{params.namemap, params.slices, params.twodranges, params.twodAsOned} {}

    ImportedDatasets run() {
        for (const QString& item : m_params.items) {
            QStringList parts;
            for (const QString& p : item.split(QLatin1Char('/')))
                if (!p.trimmed().isEmpty())
                    parts << p.trimmed();
            if (parts.isEmpty()) {
                for (size_t i = 0; i < m_hdus.size(); ++i)
                    walkHdu(m_hdus[i], QLatin1Char('/') + m_names[qsizetype(i)]);
                continue;
            }
            const qsizetype idx = m_names.indexOf(parts[0]);
            if (idx < 0)
                throw Error(QStringLiteral("Cannot find HDU '%1' in FITS file").arg(parts[0]));
            const Hdu& hdu = m_hdus[size_t(idx)];
            if (parts.size() == 1)
                walkHdu(hdu, QLatin1Char('/') + parts[0]);
            else if (parts.size() == 2)
                readTableColumn(hduVeuszAttrs(hdu), tableColumns(m_file, hdu),
                                QStringLiteral("/%1/%2").arg(parts[0], parts[1]));
            else
                throw Error(QStringLiteral("Too many parts in FITS dataset name"));
        }
        return m_import.finish();
    }

private:

    // Veusz getImageWCS()
    void imageWCS(const Hdu& hdu, const QString& dsname, Options& attr) const {
        if (hdu.naxis.size() != 2)
            return;
        QString mode = QStringLiteral("linear_wcs");
        if (m_params.wcsmodes.contains(dsname))
            mode = m_params.wcsmodes.value(dsname).toString();
        if (attr.contains(QStringLiteral("wcsmode")))
            mode = attr.value(QStringLiteral("wcsmode")).toString();
        std::array<std::optional<double>, 6> wcs;
        const char* const keys[] = {"CRVAL1", "CRPIX1", "CDELT1", "CRVAL2", "CRPIX2", "CDELT2"};
        bool missing = false;
        for (size_t i = 0; i < 6; ++i) {
            const auto v = hdu.get(QString::fromLatin1(keys[i]));
            bool ok = false;
            const double d = v ? v->toDouble(&ok) : 0;
            if (v && ok)
                wcs[i] = d;
            else
                missing = true;
        }
        const double nx = double(hdu.naxis[0]), ny = double(hdu.naxis[1]);
        std::optional<std::pair<double, double>> rx, ry;
        if (mode == QLatin1String("pixel") || (missing && mode.contains(QLatin1String("wcs")))) {
        } else if (mode == QLatin1String("fraction")) {
            rx = ry = std::pair(0.0, 1.0);
        } else if (mode == QLatin1String("pixel_wcs")) {
            rx = std::pair(nx - *wcs[1], 0 - *wcs[1]);
            ry = std::pair(0 - *wcs[4], ny - *wcs[4]);
        } else if (mode == QLatin1String("linear_wcs")) {
            rx = std::pair((0.5 - *wcs[1]) * *wcs[2] + *wcs[0],
                           (nx + 0.5 - *wcs[1]) * *wcs[2] + *wcs[0]);
            ry = std::pair((0.5 - *wcs[4]) * *wcs[5] + *wcs[3],
                           (ny + 0.5 - *wcs[4]) * *wcs[5] + *wcs[3]);
        } else {
            throw Error(QStringLiteral("Invalid WCS mode"));
        }
        if (rx && !attr.contains(QStringLiteral("xrange")))
            attr[QStringLiteral("xrange")] = QVariantList{rx->first, rx->second};
        if (ry && !attr.contains(QStringLiteral("yrange")))
            attr[QStringLiteral("yrange")] = QVariantList{ry->first, ry->second};
    }

    // the table's column that dataset "/hdu/column" names; the table as
    // read once for all of them (hduVeuszAttrs() and tableColumns())
    void readTableColumn(const std::pair<Options, std::map<QString, Options>>& attrs,
                         const std::vector<TableColumn>& columns, const QString& dsname) {
        const QString colname = dsname.section(QLatin1Char('/'), -1).trimmed().toLower();
        Options attr = attrs.first;
        if (auto it = attrs.second.find(colname); it != attrs.second.end())
            attr.insert(it->second);
        for (const TableColumn& c : columns)
            if (c.name.toLower() == colname) {
                if (c.valid)
                    m_import.add(c.data, attr, dsname);
                return;
            }
        throw Error(QStringLiteral("Key '%1' does not exist in FITS table").arg(colname));
    }

    void walkHdu(const Hdu& hdu, const QString& dsname) {
        if (hdu.isImage()) {
            auto data = imageData(m_file, hdu);
            if (!data)
                return;
            Options attr = hduVeuszAttrs(hdu).first;
            imageWCS(hdu, dsname, attr);
            m_import.add(std::move(*data), attr, dsname);
        } else if (hdu.isTable()) {
            const auto attrs = hduVeuszAttrs(hdu);
            const std::vector<TableColumn> columns = tableColumns(m_file, hdu);
            for (const TableColumn& c : columns)
                readTableColumn(attrs, columns,
                                QStringLiteral("%1/%2").arg(dsname, c.name.toLower()));
        }
    }

    const QByteArray& m_file;
    const FitsImportParams& m_params;
    std::vector<Hdu> m_hdus;
    QStringList m_names;
    ArrayImportParams m_arrayParams;
    ArrayImport m_import{m_arrayParams};
};

} // namespace

ImportedDatasets importFits(const QString& filename, const FitsImportParams& params) {
    const QByteArray file = readFile(filename);
    return FitsImport(file, params).run();
}

namespace {

// Veusz convertFITSDataFormat(): "numeric", "text" or "invalid" for a
// TFORM code, and the number of values in each row
std::pair<QString, qsizetype> fitsDataFormat(const QString& format) {
    static const QRegularExpression re(
        QStringLiteral("^([0-9]*)([A-Za-z])([0-9]*)(\\.[0-9]+)?$"));
    const auto m = re.match(format);
    if (!m.hasMatch())
        return {QStringLiteral("invalid"), 1};
    bool ok = false;
    qsizetype n = m.captured(1).toLongLong(&ok);
    if (!ok)
        n = 1;
    const QString code = m.captured(2).toUpper();
    if (code == QLatin1String("A") && m.captured(3).isEmpty())
        return {QStringLiteral("text"), 1}; // (one text a row)
    if (QStringLiteral("LXBIJKED").contains(code))
        return {QStringLiteral("numeric"), n};
    return {QStringLiteral("invalid"), n};
}

} // namespace

ImportTreeNode fitsTree(const QString& filename) {
    // Veusz dialog_fits.constructTree()
    const std::vector<Hdu> hdus = readHdus(readFile(filename));
    const QStringList names = hduNames(hdus);
    ImportTreeNode root;
    root.name = root.fullName = QStringLiteral("/");
    for (size_t i = 0; i < hdus.size(); ++i) {
        const Hdu& hdu = hdus[i];
        const QString name = names[qsizetype(i)];
        ImportTreeNode node;
        node.name = QStringLiteral("%1 [%2]").arg(name).arg(i);
        node.fullName = QLatin1Char('/') + name;
        const auto [attrs, colattrs] = hduVeuszAttrs(hdu);
        if (hdu.isImage()) {
            // (astropy's shape: the last axis first)
            if (hdu.naxis.empty()) {
                node.type = ImportTreeNode::Type::Empty;
            } else {
                node.type = ImportTreeNode::Type::Data;
                node.dataType = QStringLiteral("numeric");
                node.rawType = hdu.get(QStringLiteral("BITPIX")).value_or(QVariant()).toString();
                node.shape.assign(hdu.naxis.rbegin(), hdu.naxis.rend());
                node.attrs = attrs;
            }
        } else if (hdu.isTable()) {
            node.type = ImportTreeNode::Type::Table;
            node.shape = {hdu.naxis.size() == 2 ? hdu.naxis[1] : 0};
            const qsizetype fields = hdu.fields();
            for (qsizetype f = 1; f <= fields; ++f) {
                ImportTreeNode col;
                col.type = ImportTreeNode::Type::Data;
                const auto text = [&](const char* key) {
                    return hdu.get(QLatin1String(key) + QString::number(f))
                        .value_or(QVariant())
                        .toString();
                };
                col.name = text("TTYPE").toLower();
                col.fullName = QStringLiteral("/%1/%2").arg(name, col.name);
                col.rawType = text("TFORM").trimmed();
                const auto [type, len] = fitsDataFormat(col.rawType);
                col.dataType = type;
                col.shape = node.shape;
                if (len != 1)
                    col.shape.push_back(len);
                if (const auto it = colattrs.find(col.name); it != colattrs.end())
                    col.attrs = it->second;
                node.children.push_back(std::move(col));
            }
        } else {
            continue;
        }
        root.children.push_back(std::move(node));
    }
    return root;
}

QStringList fitsHduNames(const QString& filename) {
    return hduNames(readHdus(readFile(filename)));
}

qsizetype fitsHduIndex(const QString& filename, const QVariant& hdu) {
    const std::vector<Hdu> hdus = readHdus(readFile(filename));
    const qsizetype n = qsizetype(hdus.size());
    if (hdu.metaType().id() == QMetaType::LongLong || hdu.metaType().id() == QMetaType::Int) {
        qsizetype i = qsizetype(hdu.toLongLong());
        if (i < 0)
            i += n;
        return i >= 0 && i < n ? i : -1;
    }
    for (qsizetype i = 0; i < n; ++i)
        if (hdus[size_t(i)].name().compare(hdu.toString().trimmed(), Qt::CaseInsensitive) == 0)
            return i;
    return -1;
}

} // namespace feusz
