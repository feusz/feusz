// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/simpleread.h"

#include "core/arrayshape.h"
#include "core/dates.h"
#include "core/error.h"
#include "core/readcsv.h"
#include "core/vszreader.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace feusz {

std::optional<double> pyFloatFromString(const QString& text) {
    // Python float(): optional whitespace, sign, inf/nan or a decimal
    // literal with single underscores between digits.
    static const QRegularExpression number(QStringLiteral(
        R"(^[+-]?(?:(?:\d(?:_?\d)*)(?:\.(?:\d(?:_?\d)*)?)?|\.\d(?:_?\d)*)(?:[eE][+-]?\d(?:_?\d)*)?$)"));
    const QString s = text.trimmed();
    const QString lower = s.toLower();
    const bool neg = lower.startsWith(QLatin1Char('-'));
    const QString body = (lower.startsWith(QLatin1Char('-')) || lower.startsWith(QLatin1Char('+')))
                             ? lower.mid(1)
                             : lower;
    if (body == QLatin1String("nan"))
        return std::numeric_limits<double>::quiet_NaN();
    if (body == QLatin1String("inf") || body == QLatin1String("infinity"))
        return neg ? -std::numeric_limits<double>::infinity()
                   : std::numeric_limits<double>::infinity();
    if (!number.match(s).hasMatch())
        return std::nullopt;
    bool ok = false;
    const double v = QLocale::c().toDouble(QString(s).remove(QLatin1Char('_')), &ok);
    if (ok)
        return v;
    // syntactically valid: overflow gives +-inf, underflow +-0
    if (std::isinf(v))
        return v;
    return neg ? -0.0 : 0.0;
}

namespace {

enum class DataType { Unknown, Float, String, Date };

DataType datatypeFromName(const QString& n) {
    // Veusz datatype_name_convert
    if (n == QLatin1String("float") || n == QLatin1String("numeric") || n == QLatin1String("number"))
        return DataType::Float;
    if (n == QLatin1String("text") || n == QLatin1String("string"))
        return DataType::String;
    if (n == QLatin1String("date") || n == QLatin1String("time"))
        return DataType::Date;
    return DataType::Unknown;
}

// Veusz string_re: a quoted Python string (optionally u-prefixed)
const QRegularExpression& stringRe() {
    static const QRegularExpression re(QStringLiteral(
        R"(^(?:u?""|u?".*?[^\\]"|u?''|u?'.*?[^\\]')$)"));
    return re;
}

// Veusz guessDataType()
DataType guessDataType(const QString& val) {
    if (pyFloatFromString(val))
        return DataType::Float;
    if (stringRe().match(val).hasMatch())
        return DataType::String;
    if (isDateTime(val))
        return DataType::Date;
    return DataType::String;
}

// ast.literal_eval('u' + val) for a quoted string
QString evalStringLiteral(const QString& val) {
    QString conv = val;
    if (!conv.startsWith(QLatin1Char('u')))
        conv.prepend(QLatin1Char('u'));
    try {
        const auto st = parseCommandScript(QStringLiteral("f(%1)").arg(conv));
        if (st.size() == 1 && st[0].isLiteralCall && st[0].args.size() == 1 &&
            st[0].args[0].keyword.isEmpty() &&
            st[0].args[0].value.metaType().id() == QMetaType::QString)
            return st[0].args[0].value.toString();
    } catch (const ScriptSyntaxError&) {
    }
    return val;
}

// Values read for one column of one dataset.
struct ColumnValues {
    Column numbers;      // float and date data
    QStringList strings; // text data
    qsizetype size() const { return qsizetype(numbers.size()) + strings.size(); }
    void truncate(qsizetype n) {
        if (qsizetype(numbers.size()) > n)
            numbers.resize(size_t(n));
        if (strings.size() > n)
            strings.resize(n);
    }
};

using ColumnMap = QHash<QString, ColumnValues>; // "name\0col" -> values

// Tokens of a data line (Veusz Stream).
class Stream {
public:
    virtual ~Stream() = default;
    explicit Stream(const QString& text) {
        // io.StringIO iteration: lines keep their '\n'
        qsizetype start = 0;
        while (start < text.size()) {
            qsizetype nl = text.indexOf(QLatin1Char('\n'), start);
            const qsizetype end = nl < 0 ? text.size() : nl + 1;
            m_lines << text.mid(start, end - start);
            start = end;
        }
    }

    // Veusz Stream.newLine(): read and split the next (continued) line.
    virtual bool newLine() {
        static const QRegularExpression findRe(QStringLiteral(
            R"(`.+?`[^ \t\n\r#!%;]*|u?""|u?".*?[^\\]"|u?''|u?'.*?[^\\]'|[#!%;](?=descriptor)|[#!%;].*|[^ \t\n\r#!%;]+)"));
        while (true) {
            if (m_next >= m_lines.size())
                return false;
            const QString& line = m_lines[m_next++];
            auto it = findRe.globalMatch(line);
            while (it.hasNext()) {
                const QString tok = it.next().captured(0);
                if (!QStringLiteral("#!%;").contains(tok[0]))
                    remaining << tok;
            }
            if (!remaining.isEmpty() && remaining.last() == QLatin1String("\\"))
                remaining.removeLast();
            else
                return true;
        }
    }

    std::optional<QString> nextColumn() {
        if (remaining.isEmpty())
            return std::nullopt;
        return remaining.takeFirst();
    }
    void flushLine() { remaining.clear(); }

    QStringList remaining;

private:
    QStringList m_lines;
    qsizetype m_next = 0;
};

// Veusz CSVStream
class CsvStream final : public Stream {
public:
    explicit CsvStream(const DataSource& s) : Stream(QString()), m_locale(s.locale) {
        if (s.delimiter.size() != 1)
            throw Error(QStringLiteral("\"delimiter\" must be a 1-character string"));
        if (s.textDelimiter.size() != 1)
            throw Error(QStringLiteral("\"quotechar\" must be a 1-character string"));
        m_rows = parsePythonCsv(s.text, s.delimiter[0], s.textDelimiter[0], false);
        m_convert = s.locale != QLatin1String("en_US");
    }

    bool newLine() override {
        if (m_row >= m_rows.size())
            return false;
        QStringList line = m_rows[m_row++];
        while (!line.isEmpty() && line.first().isEmpty())
            line.removeFirst();
        for (const QString& t : line) {
            bool ok = false;
            const double v = m_convert ? m_locale.toDouble(t, &ok) : 0.0;
            remaining << (ok ? pyFormatE(v) : t);
        }
        return true;
    }

private:
    std::vector<QStringList> m_rows;
    size_t m_row = 0;
    QLocale m_locale;
    bool m_convert = false;
};

std::unique_ptr<Stream> makeStream(const DataSource& s) {
    if (s.csv)
        return std::make_unique<CsvStream>(s);
    return std::make_unique<Stream>(s.text);
}

// One named part of a descriptor (Veusz DescriptorPart).
struct DescriptorPart {
    QString name;
    DataType datatype = DataType::Unknown;
    QStringList columns; // "D", "+-", "+", "-" or ","
    bool single = true;
    int startIndex = 1, stopIndex = 1;
    int errorCount = 0;

    QString indexedName(int index, std::optional<int> block) const {
        QString n = single ? name : QStringLiteral("%1_%2").arg(name).arg(index);
        if (block)
            n += QStringLiteral("_%1").arg(*block);
        return n;
    }

    void readFromStream(Stream& stream, ColumnMap& data, std::optional<int> block = {}) {
        for (int index = startIndex; index <= stopIndex; ++index) {
            const QString n = indexedName(index, block);
            for (const QString& col : columns) {
                const std::optional<QString> val = stream.nextColumn();
                if (!val)
                    return;
                ColumnValues& values = data[n + QChar(0) + col];
                if (datatype == DataType::Unknown)
                    datatype = guessDataType(*val);
                switch (datatype) {
                case DataType::Float: {
                    const std::optional<double> f = pyFloatFromString(*val);
                    if (!f)
                        ++errorCount;
                    values.numbers.push_back(f ? *f : std::numeric_limits<double>::quiet_NaN());
                    break;
                }
                case DataType::String:
                    values.strings << (stringRe().match(*val).hasMatch() ? evalStringLiteral(*val)
                                                                         : *val);
                    break;
                case DataType::Date:
                    values.numbers.push_back(dateStringToDate(*val));
                    break;
                case DataType::Unknown:
                    break;
                }
            }
        }
    }

    void setOutput(ColumnMap& data, SimpleReadResult& out, std::optional<int> block,
                   const QString& prefix, const QString& suffix, bool blockFolders) const {
        if (datatype == DataType::Unknown)
            return;
        for (int index = startIndex; index <= stopIndex; ++index) {
            const QString n = indexedName(index, block);
            auto key = [&](const char* c) { return n + QChar(0) + QLatin1String(c); };
            if (!data.contains(key("D")))
                break;
            ColumnValues* cols[4] = {&data[key("D")], nullptr, nullptr, nullptr}; // D + - +-
            const char* errs[3] = {"+", "-", "+-"};
            for (int i = 0; i < 3; ++i)
                if (data.contains(key(errs[i])))
                    cols[i + 1] = &data[key(errs[i])];
            qsizetype minlength = std::numeric_limits<qsizetype>::max();
            for (ColumnValues* c : cols)
                if (c)
                    minlength = std::min(minlength, c->size());
            for (ColumnValues* c : cols)
                if (c)
                    c->truncate(minlength);

            std::shared_ptr<const Dataset> ds;
            auto opt = [](ColumnValues* c) {
                return c ? std::optional<Column>(c->numbers) : std::nullopt;
            };
            switch (datatype) {
            case DataType::Float:
                ds = std::make_shared<Dataset1D>(cols[0]->numbers, opt(cols[3]), opt(cols[2]),
                                                 opt(cols[1]));
                break;
            case DataType::Date:
                ds = std::make_shared<DatasetDateTime>(cols[0]->numbers);
                break;
            case DataType::String:
                ds = std::make_shared<DatasetText>(cols[0]->strings);
                break;
            case DataType::Unknown:
                break;
            }
            // (Feusz, dataset hierarchy H2) a block's folder, after the
            // folders of the prefix: "run/block1/p_x"
            if (block && blockFolders) {
                const qsizetype cut = prefix.lastIndexOf(QLatin1Char('/')) + 1;
                out.datasets[prefix.left(cut) + QStringLiteral("block%1/").arg(*block) +
                             prefix.mid(cut) + indexedName(index, std::nullopt) + suffix] = ds;
            } else {
                out.datasets[prefix + n + suffix] = ds;
            }
        }
    }
};

// Veusz interpretDescriptor()
std::vector<DescriptorPart> interpretDescriptor(const QString& descr) {
    static const QRegularExpression splitRe(
        QStringLiteral(R"(`[^`]*`|[ ,]|\([a-z]+?\)|\+-|\+|-|\[.*?\])"));
    static const QRegularExpression rangeRe(QStringLiteral(R"(^\[(-?[0-9]+)?:(-?[0-9]+)?\]$)"));

    // re.split with a capturing group: text between and separators
    const QString s = descr.trimmed();
    QStringList tokens;
    qsizetype pos = 0;
    auto it = splitRe.globalMatch(s);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (m.capturedStart() > pos)
            tokens << s.mid(pos, m.capturedStart() - pos);
        tokens << m.captured(0);
        pos = m.capturedEnd();
    }
    if (pos < s.size())
        tokens << s.mid(pos);
    tokens.removeAll(QString());
    tokens << QStringLiteral("DUMMY");

    std::vector<DescriptorPart> parts;
    std::optional<QString> name;
    DataType datatype = DataType::Unknown;
    // the index range, if given ([1:5]). (A flag and values rather than an
    // optional pair: GCC 11 warns that the optional's pair "may be used
    // uninitialized".)
    bool hasRange = false;
    int rangeStart = 0, rangeStop = 0;
    QStringList columns;
    for (qsizetype i = 0; i < tokens.size(); ++i) {
        QString token = tokens[i];
        const QString prev = i > 0 ? tokens[i - 1] : QString();
        if (token == QLatin1String(" ")) {
            if (i > 0 && prev == QLatin1String(","))
                columns << QStringLiteral(",");
            continue;
        }
        if (token == QLatin1String(",")) {
            if (i == 0 || prev == QLatin1String(",") || prev == QLatin1String(" "))
                columns << QStringLiteral(",");
            continue;
        }
        if (token.startsWith(QLatin1Char('(')) && token.endsWith(QLatin1Char(')')) &&
            datatypeFromName(token.mid(1, token.size() - 2)) != DataType::Unknown) {
            datatype = datatypeFromName(token.mid(1, token.size() - 2));
            continue;
        }
        if (token == QLatin1String("+") || token == QLatin1String("-") ||
            token == QLatin1String("+-")) {
            columns << token;
            continue;
        }
        const QRegularExpressionMatch m = rangeRe.match(token);
        if (m.hasMatch()) {
            const int start = m.capturedLength(1) ? m.captured(1).toInt() : 1;
            const int stop = m.capturedLength(2) ? m.captured(2).toInt() : 999999999;
            hasRange = true;
            rangeStart = start;
            rangeStop = stop;
            continue;
        }
        if (token.size() >= 2 && token.startsWith(QLatin1Char('`')) && token.endsWith(QLatin1Char('`')))
            token = token.mid(1, token.size() - 2);
        if (name) {
            DescriptorPart p;
            p.name = *name;
            p.datatype = datatype;
            p.columns = columns;
            p.single = !hasRange;
            if (hasRange) {
                p.startIndex = rangeStart;
                p.stopIndex = rangeStop;
            }
            parts.push_back(std::move(p));
            datatype = DataType::Unknown;
            hasRange = false;
            columns.clear();
        }
        columns << QStringLiteral("D");
        name = token;
    }
    return parts;
}

DescriptorPart autoPart(size_t n) {
    DescriptorPart p;
    p.name = QString::number(n + 1);
    p.columns = {QStringLiteral("D")};
    return p;
}

} // namespace

int checkOrder(const Column& v) {
    for (double x : v)
        if (!std::isfinite(x))
            return 0;
    bool asc = true, desc = true;
    for (size_t i = 1; i < v.size(); ++i) {
        const double d = v[i] - v[i - 1];
        asc = asc && d > 0;
        desc = desc && d < 0;
    }
    return asc ? 1 : desc ? -1 : 0;
}

std::map<QString, std::shared_ptr<const Dataset>> read2D(const QStringList& names,
                                                         const QString& text,
                                                         const Read2DOptions& options) {
    DataSource s;
    s.text = text;
    return read2D(names, s, options);
}

namespace {

// Veusz SimpleReadND builds nested Python lists; leaves are lines.
struct NDNode {
    bool leaf = false;
    Column values;
    std::vector<NDNode> children;
};

// numpy.array(): the shape of a rectangular nesting
std::vector<qsizetype> ndShape(const NDNode& n) {
    if (n.leaf)
        return {qsizetype(n.values.size())};
    std::vector<qsizetype> s{qsizetype(n.children.size())};
    if (n.children.empty())
        return s;
    const std::vector<qsizetype> sub = ndShape(n.children.front());
    // (each child once: twice would double the time with every dimension)
    for (auto c = n.children.begin() + 1; c != n.children.end(); ++c)
        if (ndShape(*c) != sub)
            throw Error(QStringLiteral("Could not convert data to n-D matrix"));
    s.insert(s.end(), sub.begin(), sub.end());
    return s;
}

void ndFlatten(const NDNode& n, Column& out, int& leaves) {
    if (n.leaf) {
        out.insert(out.end(), n.values.begin(), n.values.end());
        ++leaves;
    } else {
        for (const NDNode& c : n.children)
            ndFlatten(c, out, leaves);
    }
}

} // namespace

std::map<QString, std::shared_ptr<const Dataset>> readND(const QString& name,
                                                         const DataSource& source,
                                                         const ReadNDOptions& options) {
    std::unique_ptr<Stream> sp = makeStream(source);
    Stream& stream = *sp;
    ReadNDOptions p = options;

    NDNode vals;
    std::vector<int> dimstack;
    int dimidx = 0;
    while (stream.newLine()) {
        const QStringList cols = stream.remaining;
        if (!cols.isEmpty()) {
            const QString c = cols[0].toLower();
            if (c == QLatin1String("transpose")) {
                p.transpose = true;
                stream.flushLine();
                continue;
            }
            if (c == QLatin1String("shape")) {
                std::vector<qsizetype> sizes;
                for (qsizetype i = 1; i < cols.size(); ++i) {
                    bool ok = false;
                    sizes.push_back(qsizetype(cols[i].trimmed().toLongLong(&ok)));
                    if (!ok)
                        throw Error(QStringLiteral("invalid shape value '%1'").arg(cols[i]));
                }
                p.shape = sizes;
                stream.flushLine();
                continue;
            }
        }
        Column line;
        for (const QString& v : cols) {
            const std::optional<double> f = pyFloatFromString(v);
            if (!f)
                throw Error(QStringLiteral("Could not interpret number '%1'").arg(v));
            line.push_back(*f);
        }
        stream.flushLine();

        if (!line.empty()) {
            if (dimidx != int(dimstack.size())) {
                // insert new dimensions, if required
                if (dimidx < 0 &&
                    dimstack.size() + size_t(-(qint64(dimidx))) + 2 > maxDimensions)
                    throw Error(QStringLiteral("too many blank lines together: arrays have at "
                                               "most %1 dimensions")
                                    .arg(maxDimensions));
                while (dimidx < 0) {
                    dimstack.insert(dimstack.begin(), 0);
                    ++dimidx;
                    NDNode wrap;
                    wrap.children.push_back(std::move(vals));
                    vals = std::move(wrap);
                }
                // move to next value at current level
                dimstack[size_t(dimidx)] += 1;
                for (size_t i = size_t(dimidx) + 1; i < dimstack.size(); ++i)
                    dimstack[i] = 0;
                dimidx = int(dimstack.size());
            }
            NDNode* v = &vals;
            for (int s : dimstack) {
                if (v->leaf)
                    throw Error(QStringLiteral("Could not convert data to n-D matrix"));
                while (size_t(s) >= v->children.size())
                    v->children.emplace_back();
                v = &v->children[size_t(s)];
            }
            if (v->leaf)
                throw Error(QStringLiteral("Could not convert data to n-D matrix"));
            NDNode leaf;
            leaf.leaf = true;
            leaf.values = std::move(line);
            v->children.push_back(std::move(leaf));
        } else if (!vals.children.empty()) {
            --dimidx;
        }
    }

    Column flat;
    int leaves = 0;
    std::vector<qsizetype> shape;
    if (p.shape) {
        // flattened, to allow free-form input with the shape option
        ndFlatten(vals, flat, leaves);
        if (leaves == 0)
            throw Error(QStringLiteral("need at least one array to concatenate"));
        shape = {qsizetype(flat.size())};
    } else {
        shape = ndShape(vals);
        ndFlatten(vals, flat, leaves);
    }
    // for 1d data, an extra dimension is sometimes added
    if (shape.size() == 2 && shape[0] == 1)
        shape = {shape[1]};

    if (p.shape) {
        std::vector<qsizetype> newshape = *p.shape;
        std::vector<qsizetype> others; // (all but the -1 to work out)
        int unknown = -1;
        for (size_t i = 0; i < newshape.size(); ++i) {
            if (newshape[i] == -1 && unknown < 0)
                unknown = int(i);
            else
                others.push_back(newshape[i]);
        }
        const qsizetype known = arraySize(others).value_or(0);
        if (unknown >= 0 && known > 0 && qsizetype(flat.size()) % known == 0)
            newshape[size_t(unknown)] = qsizetype(flat.size()) / known;
        // (a negative size left, as in "-1 -4", is refused too)
        const auto total = arraySize(newshape);
        if (newshape.empty() || !total || *total != qsizetype(flat.size()))
            throw Error(QStringLiteral("cannot reshape array of size %1").arg(flat.size()));
        shape = newshape;
    }

    if (p.transpose && shape.size() > 1) {
        // numpy.transpose(): reverse the axes
        const size_t nd = shape.size();
        std::vector<qsizetype> newshape(shape.rbegin(), shape.rend());
        std::vector<qsizetype> stride(nd, 1), newstride(nd, 1);
        for (size_t i = nd - 1; i > 0; --i) {
            stride[i - 1] = stride[i] * shape[i];
            newstride[i - 1] = newstride[i] * newshape[i];
        }
        Column out(flat.size());
        for (size_t idx = 0; idx < flat.size(); ++idx) {
            qsizetype rest = qsizetype(idx), newidx = 0;
            for (size_t d = 0; d < nd; ++d) {
                const qsizetype i = rest / stride[d];
                rest %= stride[d];
                newidx += i * newstride[nd - 1 - d];
            }
            out[size_t(newidx)] = flat[idx];
        }
        flat = std::move(out);
        shape = std::move(newshape);
    }

    std::map<QString, std::shared_ptr<const Dataset>> out;
    out[p.prefix + name + p.suffix] = std::make_shared<DatasetND>(shape, std::move(flat));
    return out;
}

std::map<QString, std::shared_ptr<const Dataset>> read2D(const QStringList& names,
                                                         const DataSource& source,
                                                         const Read2DOptions& options) {
    std::map<QString, std::shared_ptr<const Dataset>> out;
    std::unique_ptr<Stream> sp = makeStream(source);
    Stream& stream = *sp;
    auto number = [](const QString& v, const QString& what) {
        const std::optional<double> f = pyFloatFromString(v);
        if (!f)
            throw Error(what);
        return *f;
    };
    for (const QString& name : names) {
        Read2DOptions p = options;
        std::optional<Column> xedge, yedge, xcent, ycent;
        std::vector<Column> rows; // highest y first in the text: inserted at the front

        auto rangeParam = [&](const QStringList& cols, const QString& attr) {
            const QString err = QStringLiteral("%1 is not two numerical values").arg(attr);
            if (cols.size() < 3)
                throw Error(err);
            return Dataset2D::Range(number(cols[1], err), number(cols[2], err));
        };
        auto numList = [&](const QStringList& cols, const QString& attr) {
            Column g;
            for (qsizetype i = 1; i < cols.size(); ++i)
                g.push_back(number(cols[i],
                                   QStringLiteral("%1 is not a list of numerical values").arg(attr)));
            if (checkOrder(g) == 0)
                throw Error(QStringLiteral("%1 are not ascending or descending").arg(attr));
            return g;
        };

        while (stream.newLine()) {
            const QStringList cols = stream.remaining;
            if (cols.isEmpty()) {
                if (!rows.empty())
                    break;
                continue;
            }
            const QString c = cols[0].toLower();
            bool param = true;
            if (c == QLatin1String("xrange"))
                p.xrange = rangeParam(cols, c);
            else if (c == QLatin1String("yrange"))
                p.yrange = rangeParam(cols, c);
            else if (c == QLatin1String("xedge"))
                xedge = numList(cols, c);
            else if (c == QLatin1String("yedge"))
                yedge = numList(cols, c);
            else if (c == QLatin1String("xcent"))
                xcent = numList(cols, c);
            else if (c == QLatin1String("ycent"))
                ycent = numList(cols, c);
            else if (c == QLatin1String("invertrows"))
                p.invertRows = true;
            else if (c == QLatin1String("invertcols"))
                p.invertCols = true;
            else if (c == QLatin1String("transpose"))
                p.transpose = true;
            else if (c == QLatin1String("gridatedge"))
                p.gridAtEdge = true;
            else
                param = false;
            stream.flushLine();
            if (param)
                continue;
            Column line;
            for (const QString& v : cols)
                line.push_back(number(v, QStringLiteral("Could not interpret number '%1'").arg(v)));
            rows.insert(rows.begin(), std::move(line));
        }

        if (p.gridAtEdge) {
            if (xedge || yedge || xcent || ycent)
                throw Error(QStringLiteral("x|y grid|cent are incompatible with gridatedge"));
            xcent = rows.empty() ? Column{} : rows.back();
            Column yc;
            std::vector<Column> inner;
            for (size_t i = 0; i + 1 < rows.size(); ++i) {
                yc.push_back(rows[i].empty() ? std::numeric_limits<double>::quiet_NaN()
                                             : rows[i][0]);
                inner.emplace_back(rows[i].begin() + (rows[i].empty() ? 0 : 1), rows[i].end());
            }
            ycent = std::move(yc);
            rows = std::move(inner);
        }
        if (rows.empty())
            throw Error(QStringLiteral("No data could be imported for dataset"));
        for (const Column& r : rows)
            if (r.size() != rows.front().size())
                throw Error(QStringLiteral("Could not convert data to 2D matrix"));

        if (p.invertCols)
            for (Column& r : rows)
                std::reverse(r.begin(), r.end());
        if (p.invertRows)
            std::reverse(rows.begin(), rows.end());
        if (p.transpose) {
            std::vector<Column> t(rows.front().size(), Column(rows.size()));
            for (size_t y = 0; y < rows.size(); ++y)
                for (size_t x = 0; x < rows[y].size(); ++x)
                    t[x][y] = rows[y][x];
            rows = std::move(t);
            std::swap(xedge, yedge);
            std::swap(xcent, ycent);
        }

        // descending coordinates: flip them and the data
        auto fix = [&](std::optional<Column>& v, const char* attr, bool xaxis) {
            if (!v)
                return;
            const int order = checkOrder(*v);
            if (order == 0)
                throw Error(QStringLiteral("%1 must be ascending or descending").arg(QLatin1String(attr)));
            if (order == -1) {
                std::reverse(v->begin(), v->end());
                if (xaxis)
                    for (Column& r : rows)
                        std::reverse(r.begin(), r.end());
                else
                    std::reverse(rows.begin(), rows.end());
            }
        };
        fix(xedge, "xedge", true);
        fix(xcent, "xcent", true);
        fix(yedge, "yedge", false);
        fix(ycent, "ycent", false);

        const size_t ny = rows.size(), nx = rows.empty() ? 0 : rows.front().size();
        if ((xedge && xedge->size() != nx + 1) || (yedge && yedge->size() != ny + 1))
            throw Error(QStringLiteral("xedge and yedge lengths must be data shape+1"));
        if ((xcent && xcent->size() != nx) || (ycent && ycent->size() != ny))
            throw Error(QStringLiteral("xcent and ycent lengths must be data shape"));

        out[p.prefix + name + p.suffix] = std::make_shared<Dataset2D>(
            std::move(rows), p.xrange, p.yrange, std::move(xedge), std::move(yedge),
            std::move(xcent), std::move(ycent));
    }
    return out;
}

SimpleReadResult simpleRead(const QString& descriptor, const QString& text,
                            const SimpleReadOptions& options) {
    static const QRegularExpression textStart(QStringLiteral("^[A-Za-z]"));
    std::vector<DescriptorPart> parts = interpretDescriptor(descriptor);
    bool autodescr = descriptor.trimmed().isEmpty();
    ColumnMap data;
    Stream stream(text);
    std::vector<DescriptorPart> allparts;
    // parts are referenced by index into allparts so that descriptor
    // lines can append new ones
    std::vector<size_t> current;
    for (auto& p : parts) {
        current.push_back(allparts.size());
        allparts.push_back(std::move(p));
    }
    std::vector<int> blocks; // insertion ordered

    if (options.useBlocks) {
        int block = 1;
        auto hasBlock = [&](int b) { return std::find(blocks.begin(), blocks.end(), b) != blocks.end(); };
        while (stream.newLine()) {
            const QStringList& line = stream.remaining;
            if (line.isEmpty() || line[0].toLower() == QLatin1String("no")) {
                if (hasBlock(block))
                    ++block;
            } else {
                for (size_t i : current)
                    allparts[i].readFromStream(stream, data, block);
                if (autodescr) {
                    while (!stream.remaining.isEmpty()) {
                        DescriptorPart p = autoPart(current.size());
                        p.readFromStream(stream, data, block);
                        current.push_back(allparts.size());
                        allparts.push_back(std::move(p));
                    }
                }
                if (!hasBlock(block))
                    blocks.push_back(block);
            }
            stream.flushLine();
        }
    } else {
        while (stream.newLine()) {
            const QStringList& line = stream.remaining;
            if (!line.isEmpty() && line[0] == QLatin1String("descriptor")) {
                current.clear();
                for (auto& p : interpretDescriptor(line.mid(1).join(QLatin1Char(' ')))) {
                    current.push_back(allparts.size());
                    allparts.push_back(std::move(p));
                }
                autodescr = false;
            } else if (options.ignoreText && !line.isEmpty() &&
                       textStart.match(line[0]).hasMatch() && !current.empty() &&
                       allparts[current[0]].datatype != DataType::String &&
                       line[0] != QLatin1String("inf") && line[0] != QLatin1String("nan")) {
                // skip text line
            } else {
                for (size_t i : current)
                    allparts[i].readFromStream(stream, data);
                if (autodescr) {
                    while (!stream.remaining.isEmpty()) {
                        DescriptorPart p = autoPart(current.size());
                        p.readFromStream(stream, data);
                        current.push_back(allparts.size());
                        allparts.push_back(std::move(p));
                    }
                }
            }
            stream.flushLine();
        }
    }

    SimpleReadResult out;
    QString prefix = options.prefix;
    // ((Feusz, dataset hierarchy H2) a prefix that is only folders, "run/",
    // keeps the names "col1"...)
    if (autodescr && prefix.mid(prefix.lastIndexOf(QLatin1Char('/')) + 1).isEmpty() &&
        options.suffix.isEmpty())
        prefix += QStringLiteral("col");
    std::vector<std::optional<int>> outBlocks;
    if (options.useBlocks)
        for (int b : blocks)
            outBlocks.emplace_back(b);
    else
        outBlocks.emplace_back(std::nullopt);
    for (const auto& b : outBlocks)
        for (const DescriptorPart& p : allparts)
            p.setOutput(data, out, b, prefix, options.suffix, options.blockFolders);
    for (const DescriptorPart& p : allparts)
        out.invalidConversions[p.name] = p.errorCount;
    return out;
}

} // namespace feusz
