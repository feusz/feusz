// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/readcsv.h"

#include "core/datapath.h"
#include "core/dates.h"
#include "core/error.h"
#include "core/pyrepr.h"

#include <QHash>
#include <QLocale>
#include <QRegularExpression>

#include <cmath>
#include <limits>

namespace feusz {

// --------------------------------------------------------------------------
// Python csv module (Modules/_csv.c, parse_process_char)

std::vector<QStringList> parsePythonCsv(const QString& text, QChar delimiter, QChar quote,
                                        bool skipInitialSpace) {
    enum State { StartRecord, StartField, InField, InQuotedField, QuoteInQuotedField, EatCrnl };
    std::vector<QStringList> rows;
    QStringList fields;
    QString field;
    State state = StartRecord;
    int lineNo = 0;

    auto saveField = [&] {
        fields << field;
        field.clear();
    };
    auto endRecord = [&] {
        rows.push_back(fields);
        fields.clear();
    };
    // returns true at the end of a record
    auto process = [&](std::optional<QChar> ch) -> bool {
        const bool eol = !ch;
        const QChar c = ch.value_or(QChar());
        const bool nl = !eol && (c == QLatin1Char('\n') || c == QLatin1Char('\r'));
        switch (state) {
        case StartRecord:
            if (eol)
                return true; // empty line: []
            if (nl) {
                state = EatCrnl;
                return false;
            }
            state = StartField;
            [[fallthrough]];
        case StartField:
            if (nl || eol) {
                saveField();
                state = eol ? StartRecord : EatCrnl;
                return eol;
            }
            if (c == quote)
                state = InQuotedField;
            else if (c == QLatin1Char(' ') && skipInitialSpace)
                ;
            else if (c == delimiter)
                saveField();
            else {
                field += c;
                state = InField;
            }
            return false;
        case InField:
            if (nl || eol) {
                saveField();
                state = eol ? StartRecord : EatCrnl;
                return eol;
            }
            if (c == delimiter) {
                saveField();
                state = StartField;
            } else {
                field += c;
            }
            return false;
        case InQuotedField:
            if (eol)
                return false;
            if (c == quote)
                state = QuoteInQuotedField;
            else
                field += c;
            return false;
        case QuoteInQuotedField:
            if (!eol && c == quote) {
                field += c; // "" is "
                state = InQuotedField;
            } else if (!eol && c == delimiter) {
                saveField();
                state = StartField;
            } else if (nl || eol) {
                saveField();
                state = eol ? StartRecord : EatCrnl;
                return eol;
            } else {
                field += c;
                state = InField;
            }
            return false;
        case EatCrnl:
            if (nl)
                return false;
            if (eol) {
                state = StartRecord;
                return true;
            }
            throw Error(QStringLiteral("Error in line %1: new-line character seen in unquoted "
                                       "field")
                            .arg(lineNo));
        }
        return false;
    };

    qsizetype start = 0;
    while (start < text.size()) {
        const qsizetype nl = text.indexOf(QLatin1Char('\n'), start);
        const qsizetype end = nl < 0 ? text.size() : nl + 1;
        ++lineNo;
        for (qsizetype i = start; i < end; ++i)
            process(text[i]);
        if (process(std::nullopt))
            endRecord();
        start = end;
    }
    // end of data inside a quoted field: Python returns what it has
    if (!field.isEmpty() || state == InQuotedField) {
        saveField();
        endRecord();
    }
    return rows;
}

// --------------------------------------------------------------------------
// Veusz ReadCSV

namespace {

struct NextValue {};

const double kNaN = std::numeric_limits<double>::quiet_NaN();

// (Feusz, Veusz #126) words written for missing values: NaN in numeric and
// date columns, where Veusz takes them for headers, and they do not make
// a column text before its type is known
bool isMissingWord(const QString& val) {
    const QString t = val.trimmed();
    return t == QLatin1String("None") || t == QLatin1String("none") ||
           t == QLatin1String("null") || t == QLatin1String("NULL");
}

class CsvReader {
public:
    explicit CsvReader(const CsvOptions& p)
        : m_p(p), m_locale(p.numericLocale), m_datere(dateFormatToRegex(p.dateFormat)) {
        if (!m_datere.isValid())
            throw Error(QStringLiteral("Invalid date regular expression"));
    }

    void readData(const QString& text) {
        if (m_p.delimiter.size() != 1)
            throw Error(QStringLiteral("\"delimiter\" must be a 1-character string"));
        if (m_p.textDelimiter.size() != 1)
            throw Error(QStringLiteral("\"quotechar\" must be a 1-character string"));
        const std::vector<QStringList> rows =
            parsePythonCsv(text, m_p.delimiter[0], m_p.textDelimiter[0], m_p.skipWhitespace);

        std::vector<QStringList> lines;
        if (m_p.readRows) {
            // _FileReaderRows: columns of the whole file
            qsizetype maxlength = 0;
            for (const QStringList& r : rows)
                maxlength = std::max(maxlength, r.size());
            for (qsizetype c = 0; c < maxlength; ++c) {
                QStringList col;
                for (const QStringList& r : rows)
                    col << (c < r.size() ? r[c] : QString());
                lines.push_back(col);
            }
        } else {
            // _FileReaderCols: rows padded to the longest so far
            qsizetype maxlen = 0;
            for (QStringList r : rows) {
                maxlen = std::max(maxlen, r.size());
                while (r.size() < maxlen)
                    r << QString();
                lines.push_back(r);
            }
        }

        for (size_t li = size_t(std::max(0, m_p.rowsIgnore)); li < lines.size(); ++li) {
            const QStringList& line = lines[li];
            for (int colnum = 0; colnum < line.size(); ++colnum) {
                try {
                    handleVal(colnum, line[colnum]);
                } catch (const NextValue&) {
                }
            }
        }
    }

    // Veusz setData()
    std::map<QString, std::shared_ptr<const Dataset>> datasets() const {
        std::map<QString, std::shared_ptr<const Dataset>> out;
        for (const auto& [name, values] : m_data) {
            if (name.contains(QChar(0)))
                continue;
            std::vector<QVariantList> cols;
            std::vector<bool> present;
            for (const QString& k : {name, name + QChar(0) + QStringLiteral("+-"),
                                     name + QChar(0) + QStringLiteral("+"),
                                     name + QChar(0) + QStringLiteral("-")}) {
                auto it = m_data.find(k);
                present.push_back(it != m_data.end());
                cols.push_back(it != m_data.end() ? it->second : QVariantList{});
            }
            qsizetype maxlen = 0;
            for (size_t i = 0; i < cols.size(); ++i)
                if (present[i])
                    maxlen = std::max(maxlen, cols[i].size());
            for (size_t i = 0; i < cols.size(); ++i)
                if (present[i])
                    while (cols[i].size() < maxlen)
                        cols[i] << kNaN;

            const QString type = m_nametypes.value(name);
            if (type == QLatin1String("string")) {
                QStringList strings;
                for (const QVariant& v : cols[0])
                    strings << (v.metaType().id() == QMetaType::QString ? v.toString()
                                                                         : pyReprFloat(v.toDouble()));
                out[name] = std::make_shared<DatasetText>(strings);
                continue;
            }
            auto numeric = [&](size_t i) -> std::optional<Column> {
                if (!present[i])
                    return std::nullopt;
                Column c;
                for (const QVariant& v : cols[i]) {
                    if (v.metaType().id() != QMetaType::Double)
                        throw Error(QStringLiteral("Could not convert data of '%1' to numbers")
                                        .arg(name));
                    c.push_back(v.toDouble());
                }
                return c;
            };
            if (type == QLatin1String("date"))
                out[name] = std::make_shared<DatasetDateTime>(*numeric(0));
            else // Dataset(data, serr=+-, perr=+, nerr=-)
                out[name] = std::make_shared<Dataset1D>(*numeric(0), numeric(1), numeric(3),
                                                        numeric(2));
        }
        return out;
    }

private:
    static QString pyStrip(const QString& s) { return s.trimmed(); }

    QString generateName(int column) const {
        return QStringLiteral("%1%2%3%4")
            .arg(m_p.prefix, m_p.readRows ? QStringLiteral("row") : QStringLiteral("col"))
            .arg(column + 1)
            .arg(m_p.suffix);
    }

    // returns (type, name)
    std::pair<QString, QString> getNameAndColType(int colnum, const QString& colval) {
        QString name = pyStrip(colval);
        if (name == QLatin1String("+") || name == QLatin1String("-") ||
            name == QLatin1String("+-")) {
            int prevcol = colnum - 1;
            while (prevcol >= 0) {
                if (!m_colnames.contains(prevcol))
                    break;
                const QString n = m_colnames.value(prevcol);
                if (!n.isEmpty() && n.back() != QLatin1Char('+') && n.back() != QLatin1Char('-')) {
                    name = n + QChar(0) + name;
                    QString& prevtype = m_coltypes[size_t(prevcol)];
                    if (prevtype == QLatin1String("unknown"))
                        prevtype = QStringLiteral("float");
                    else if (prevtype != QLatin1String("float"))
                        break;
                    return {QStringLiteral("float"), name};
                }
                --prevcol;
            }
            name = generateName(colnum);
        }
        static const std::pair<const char*, const char*> typecodes[] = {
            {"(string)", "string"}, {"(text)", "string"},   {"(date)", "date"},
            {"(time)", "date"},     {"(float)", "float"},   {"(numeric)", "float"},
            {"(number)", "float"}};
        QString dtype = QStringLiteral("unknown");
        for (const auto& [code, type] : typecodes) {
            if (name.endsWith(QLatin1String(code))) {
                dtype = QLatin1String(type);
                name = pyStrip(name.chopped(qsizetype(qstrlen(code))));
                break;
            }
        }
        return {dtype, m_p.prefix + name + m_p.suffix};
    }

    void setNameAndType(int colnum, const QString& name, QString coltype) {
        // (Veusz gives columns with the same header one dataset, mixing
        // their values: Veusz #427. Feusz names a second one name_2, but a
        // header naming its own column again, as in files of repeated
        // blocks, still continues it.)
        QString colname = name;
        for (int n = 2;; ++n) {
            bool taken = false;
            for (auto it = m_colnames.cbegin(); it != m_colnames.cend(); ++it)
                taken = taken || (it.key() != colnum && it.value() == colname);
            if (!taken)
                break;
            colname = QStringLiteral("%1_%2").arg(name).arg(n);
        }
        while (size_t(colnum) >= m_coltypes.size())
            m_coltypes.emplace_back();
        if (m_nametypes.contains(colname))
            coltype = m_nametypes.value(colname);
        else
            m_nametypes.insert(colname, coltype);
        m_coltypes[size_t(colnum)] = coltype;
        m_colnames.insert(colnum, colname);
        m_colignore.insert(colnum, m_p.headerIgnore);
        m_colblanks.insert(colnum, 0);
        m_data.try_emplace(colname);
    }

    std::optional<double> toDate(const QString& val) const {
        return dateFromFormatMatch(m_datere.match(val));
    }

    QString guessType(const QString& val) const {
        bool ok = false;
        m_locale.toDouble(val, &ok);
        if (ok)
            return QStringLiteral("float");
        return toDate(val) ? QStringLiteral("date") : QStringLiteral("string");
    }

    void newValueInBlankColumn(int colnum, const QString& col) {
        if (m_p.headerMode == QLatin1String("1st")) {
            const auto [type, name] = getNameAndColType(colnum, col);
            setNameAndType(colnum, pyStrip(name), type);
            throw NextValue();
        }
        if (m_p.headerMode == QLatin1String("none") || isMissingWord(col)) {
            setNameAndType(colnum, generateName(colnum),
                           isMissingWord(col) ? QStringLiteral("unknown") : guessType(col));
            return;
        }
        const QString dtype = guessType(col);
        if (dtype == QLatin1String("string")) {
            const auto [type, name] = getNameAndColType(colnum, col);
            setNameAndType(colnum, pyStrip(name), type);
            throw NextValue();
        }
        setNameAndType(colnum, generateName(colnum), dtype);
    }

    void newUnknownDataValue(int colnum, const QString& col) {
        if (pyStrip(col).isEmpty()) {
            if (m_p.blanksAreData)
                ++m_colblanks[colnum];
            throw NextValue();
        }
        if (isMissingWord(col)) {
            m_colmissing[colnum] << col;
            throw NextValue();
        }
        const QString dtype = guessType(col);
        const QString name = m_colnames.value(colnum);
        m_nametypes.insert(name, dtype);
        m_coltypes[size_t(colnum)] = dtype;
        for (int i = 0; i < m_colblanks.value(colnum); ++i)
            m_data[name] << (dtype == QLatin1String("string") ? QVariant(QString()) : QVariant(kNaN));
        m_colblanks.insert(colnum, 0);
        for (const QString& word : m_colmissing.take(colnum))
            m_data[name] << (dtype == QLatin1String("string") ? QVariant(word) : QVariant(kNaN));
    }

public:
    // columns of missing values only: numeric
    void finish() {
        for (auto it = m_colmissing.cbegin(); it != m_colmissing.cend(); ++it)
            for (qsizetype i = 0; i < it.value().size(); ++i)
                m_data[m_colnames.value(it.key())] << kNaN;
        m_colmissing.clear();
    }

private:

    void handleFailedConversion(int colnum, const QString& col) {
        if (pyStrip(col).isEmpty()) {
            if (m_p.blanksAreData)
                m_data[m_colnames.value(colnum)] << kNaN;
        } else if (m_p.headerMode == QLatin1String("1st")) {
            m_data[m_colnames.value(colnum)] << kNaN;
        } else {
            const auto [type, name] = getNameAndColType(colnum, col);
            setNameAndType(colnum, pyStrip(name), type);
        }
    }

    void handleVal(int colnum, const QString& col) {
        if (!m_colnames.contains(colnum)) {
            if (pyStrip(col).isEmpty()) {
                // (Veusz skips blanks before a column's first value even
                // when they are data, which moves the column's values up:
                // Veusz #331, #846. Without headers the column is named
                // now, so that its blanks count.)
                if (!(m_p.blanksAreData && m_p.headerMode == QLatin1String("none")))
                    return;
                setNameAndType(colnum, generateName(colnum), QStringLiteral("unknown"));
            } else {
                newValueInBlankColumn(colnum, col);
            }
        }
        if (m_colignore.value(colnum) > 0) {
            --m_colignore[colnum];
            return;
        }
        if (m_coltypes[size_t(colnum)] == QLatin1String("unknown"))
            newUnknownDataValue(colnum, col);

        const QString ctype = m_coltypes[size_t(colnum)];
        QVariant v;
        if (ctype == QLatin1String("float")) {
            bool ok = false;
            const double d = m_locale.toDouble(col, &ok);
            if (ok)
                v = d;
        } else if (ctype == QLatin1String("date")) {
            if (const auto d = toDate(col))
                v = *d;
        } else if (ctype == QLatin1String("string")) {
            v = col;
        } else {
            throw Error(QStringLiteral("Invalid type in CSV reader"));
        }
        if (!v.isValid() && ctype != QLatin1String("string") && isMissingWord(col))
            v = kNaN;
        if (v.isValid())
            m_data[m_colnames.value(colnum)] << v;
        else
            handleFailedConversion(colnum, col);
    }

    const CsvOptions& m_p;
    QLocale m_locale;
    QRegularExpression m_datere;
    QHash<int, QString> m_colnames;
    std::vector<QString> m_coltypes;
    QHash<QString, QString> m_nametypes;
    QHash<int, int> m_colignore, m_colblanks;
    QHash<int, QStringList> m_colmissing;
    std::map<QString, QVariantList> m_data;
};

// (Feusz, dataset hierarchy H5) a folder name for a key value
QString folderForValue(QString v) {
    v.replace(QLatin1Char('/'), QLatin1Char('_'));
    v.remove(QLatin1Char('`'));
    v = v.trimmed();
    if (v.isEmpty())
        return QStringLiteral("_");
    if (v == QLatin1String(".") || v == QLatin1String(".."))
        return QStringLiteral("_") + v;
    return v;
}

// the rows `rows` of a 1D dataset (those there)
std::shared_ptr<const Dataset> selectRows(const Dataset& ds, const std::vector<size_t>& rows) {
    auto pick = [&](const Column& c) {
        Column out;
        for (size_t i : rows)
            if (i < c.size())
                out.push_back(c[i]);
        return out;
    };
    auto pickOpt = [&](const std::optional<Column>& c) -> std::optional<Column> {
        if (!c)
            return std::nullopt;
        return pick(*c);
    };
    if (const auto* d = dynamic_cast<const DatasetDateTime*>(&ds))
        return std::make_shared<DatasetDateTime>(pick(d->data()));
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        QStringList out;
        for (size_t i : rows)
            if (qsizetype(i) < t->data().size())
                out << t->data()[qsizetype(i)];
        return std::make_shared<DatasetText>(out);
    }
    if (const auto* n = dynamic_cast<const Dataset1D*>(&ds))
        return Dataset1D::raw(pick(n->data()), pickOpt(n->serr()), pickOpt(n->nerr()),
                              pickOpt(n->perr()));
    return nullptr;
}

std::map<QString, std::shared_ptr<const Dataset>>
splitByColumn(std::map<QString, std::shared_ptr<const Dataset>> read, const QString& keyName) {
    const auto it = read.find(keyName);
    if (it == read.end())
        throw Error(QStringLiteral("No column '%1' to split by").arg(keyName));
    const std::shared_ptr<const Dataset> key = it->second;
    read.erase(it);
    // the key's values, as folder names, in the order they first come
    std::vector<QString> values;
    if (const auto* t = dynamic_cast<const DatasetText*>(key.get())) {
        for (const QString& v : t->data())
            values.push_back(folderForValue(v));
    } else if (const auto* n = dynamic_cast<const Dataset1D*>(key.get())) {
        for (double v : n->data())
            values.push_back(folderForValue(std::isfinite(v) ? QString::number(v, 'g', 15)
                                                             : QStringLiteral("nan")));
    } else if (const auto* d = dynamic_cast<const DatasetDateTime*>(key.get())) {
        for (double v : d->data())
            values.push_back(folderForValue(dateFloatToString(v)));
    } else {
        throw Error(QStringLiteral("Cannot split by column '%1'").arg(keyName));
    }
    std::vector<QString> order;
    std::map<QString, std::vector<size_t>> groups;
    for (size_t i = 0; i < values.size(); ++i) {
        auto& g = groups[values[i]];
        if (g.empty())
            order.push_back(values[i]);
        g.push_back(i);
    }
    std::map<QString, std::shared_ptr<const Dataset>> out;
    for (const auto& [name, ds] : read) {
        if (!selectRows(*ds, {})) { // (not 1D: as it is)
            out[name] = ds;
            continue;
        }
        for (const QString& v : order)
            out[datapath::joined(datapath::joined(datapath::folderOf(name), v),
                                 datapath::leafOf(name))] = selectRows(*ds, groups[v]);
    }
    return out;
}

} // namespace

std::map<QString, std::shared_ptr<const Dataset>> readCsv(const QString& text,
                                                          const CsvOptions& options) {
    if (options.headerMode != QLatin1String("multi") && options.headerMode != QLatin1String("1st") &&
        options.headerMode != QLatin1String("none"))
        throw Error(QStringLiteral("Invalid headermode"));
    CsvReader r(options);
    r.readData(text);
    r.finish();
    if (options.splitColumn.trimmed().isEmpty())
        return r.datasets();
    return splitByColumn(r.datasets(), options.prefix + options.splitColumn.trimmed() +
                                           options.suffix);
}

} // namespace feusz
