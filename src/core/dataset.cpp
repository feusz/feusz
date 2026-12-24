// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/dataset.h"

#include "core/arrayshape.h"
#include "core/dates.h"
#include "core/error.h"
#include "core/pyrepr.h"

#include <QRegularExpression>

#include <cmath>
#include <algorithm>
#include <charconv>

namespace feusz {

QString pyFormatE(double v) {
    if (std::isnan(v))
        return QStringLiteral("nan");
    if (std::isinf(v))
        return v > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");
    char buf[64];
    // Keep the familiar six decimal places where sufficient, extending
    // the mantissa whenever the shortest round-trip needs more digits.
    auto end = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific).ptr;
    const auto exponent = std::find(buf, end, 'e');
    if (exponent - buf < (std::signbit(v) ? 9 : 8))
        end = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific, 6).ptr;
    return QString::fromLatin1(buf, end - buf);
}

QString datasetNameToDescriptorName(const QString& name) {
    static const QRegularExpression plain(QStringLiteral("^[0-9A-Za-z_]+$"));
    return plain.match(name).hasMatch() ? name : QStringLiteral("`%1`").arg(name);
}

namespace {

void checkLength(const Column& data, const std::optional<Column>& err) {
    if (err && err->size() != data.size())
        throw Error(QStringLiteral("Lengths of error data do not match data"));
}

std::optional<Column> absColumn(std::optional<Column> c, bool negative) {
    if (c)
        for (double& v : *c)
            v = negative ? -std::fabs(v) : std::fabs(v);
    return c;
}

} // namespace

// --------------------------------------------------------------------------
// Dataset1D

Dataset1D::Dataset1D(Column data, std::optional<Column> serr, std::optional<Column> nerr,
                     std::optional<Column> perr)
    : Dataset1D(Raw{}, std::move(data), absColumn(std::move(serr), false),
                absColumn(std::move(nerr), true), absColumn(std::move(perr), false)) {}

std::shared_ptr<const Dataset1D> Dataset1D::raw(Column data, std::optional<Column> serr,
                                                std::optional<Column> nerr,
                                                std::optional<Column> perr) {
    return std::shared_ptr<const Dataset1D>(
        new Dataset1D(Raw{}, std::move(data), std::move(serr), std::move(nerr), std::move(perr)));
}

Dataset1D::Dataset1D(Raw, Column data, std::optional<Column> serr, std::optional<Column> nerr,
                     std::optional<Column> perr)
    : m_data(std::move(data)), m_serr(std::move(serr)), m_nerr(std::move(nerr)),
      m_perr(std::move(perr)) {
    for (const auto* e : {&m_serr, &m_nerr, &m_perr})
        checkLength(m_data, *e);
}

// Veusz Dataset.saveDataDumpToText()
QString Dataset1D::saveText(const QString& name) const {
    if (m_data.empty() || name.contains(QLatin1Char('`')) || name.isEmpty()) {
        const auto literal = [](const Column& data) {
            QStringList values;
            for (double v : data)
                values << pyReprFloat(v);
            return QLatin1Char('[') + values.join(QStringLiteral(", ")) + QLatin1Char(']');
        };
        QStringList args{pyReprString(name), literal(m_data)};
        if (m_serr)
            args << QStringLiteral("symerr=") + literal(*m_serr);
        if (m_nerr)
            args << QStringLiteral("negerr=") + literal(*m_nerr);
        if (m_perr)
            args << QStringLiteral("poserr=") + literal(*m_perr);
        return QStringLiteral("SetData(%1)\n").arg(args.join(QStringLiteral(", ")));
    }
    QString descriptor = datasetNameToDescriptorName(name) + QStringLiteral("(numeric)");
    if (m_serr)
        descriptor += QStringLiteral(",+-");
    if (m_perr)
        descriptor += QStringLiteral(",+");
    if (m_nerr)
        descriptor += QStringLiteral(",-");

    // datasetAsText(fmt='%e', join=' '): columns data, serr, perr, nerr
    std::vector<const Column*> cols{&m_data};
    for (const auto* e : {&m_serr, &m_perr, &m_nerr})
        if (*e)
            cols.push_back(&**e);
    QString text = QStringLiteral("ImportString(%1,'''\n").arg(pyReprString(descriptor));
    for (size_t row = 0; row < m_data.size(); ++row) {
        for (size_t c = 0; c < cols.size(); ++c) {
            if (c)
                text += QLatin1Char(' ');
            text += pyFormatE((*cols[c])[row]);
        }
        text += QLatin1Char('\n');
    }
    text += QStringLiteral("''')\n");
    return text;
}

// --------------------------------------------------------------------------
// DatasetRange

std::optional<Column> DatasetRange::evaluate(int numsteps, const QVariant& range) {
    if (!range.isValid())
        return std::nullopt;
    QVariantList mm;
    if (!pySequence(range, &mm) || mm.size() != 2)
        throw Error(QStringLiteral("Range must be a (start, stop) pair"));
    bool ok1 = false, ok2 = false;
    const double minval = mm[0].toDouble(&ok1);
    const double maxval = mm[1].toDouble(&ok2);
    if (!ok1 || !ok2 || mm[0].metaType().id() == QMetaType::QString ||
        mm[1].metaType().id() == QMetaType::QString)
        throw Error(QStringLiteral("Range values must be numbers"));
    if (numsteps < 1)
        throw Error(QStringLiteral("Number of steps must be at least 1"));
    Column vals(static_cast<size_t>(numsteps));
    if (numsteps == 1) {
        vals[0] = minval;
    } else {
        // N.arange(numsteps)*delta + minval
        const double delta = (maxval - minval) / double(numsteps - 1);
        for (int i = 0; i < numsteps; ++i)
            vals[size_t(i)] = double(i) * delta + minval;
    }
    return vals;
}

Column DatasetRange::dataRange(int numsteps, const QVariant& range) {
    std::optional<Column> values = evaluate(numsteps, range);
    if (!values) // (None: for the error bars only)
        throw Error(QStringLiteral("Range must be a (start, stop) pair"));
    return std::move(*values);
}

DatasetRange::DatasetRange(int numsteps, Ranges ranges)
    : Dataset1D(Raw{}, dataRange(numsteps, ranges.data), evaluate(numsteps, ranges.serr),
                evaluate(numsteps, ranges.nerr), evaluate(numsteps, ranges.perr)),
      m_numsteps(numsteps), m_ranges(std::move(ranges)) {}

// Veusz DatasetRange.saveDataRelationToText()
QString DatasetRange::saveText(const QString& name) const {
    QStringList parts{pyReprString(name), QString::number(m_numsteps), pyRepr(m_ranges.data)};
    if (m_ranges.serr.isValid())
        parts << QStringLiteral("symerr=") + pyRepr(m_ranges.serr);
    if (m_ranges.perr.isValid())
        parts << QStringLiteral("poserr=") + pyRepr(m_ranges.perr);
    if (m_ranges.nerr.isValid())
        parts << QStringLiteral("negerr=") + pyRepr(m_ranges.nerr);
    parts << QStringLiteral("linked=True");
    return QStringLiteral("SetDataRange(%1)\n").arg(parts.join(QStringLiteral(", ")));
}

// --------------------------------------------------------------------------
// Dataset2D

namespace {

// Veusz regularGrid(): are the values equally spaced?
bool regularGrid(const Column& v) {
    if (v.size() < 2)
        return false;
    const double d0 = v[1] - v[0];
    for (size_t i = 1; i < v.size(); ++i)
        if (!(std::fabs((v[i] - v[i - 1]) - d0) < d0 * 1e-5))
            return false;
    return true;
}

Dataset2D::Axis makeAxis(std::optional<Dataset2D::Range> range, std::optional<Column> edge,
                         std::optional<Column> cent, qsizetype npix) {
    if (edge && regularGrid(*edge)) {
        range = Dataset2D::Range(edge->front(), edge->back());
        edge.reset();
    }
    if (cent && regularGrid(*cent)) {
        const double delta = 0.5 * ((*cent)[1] - (*cent)[0]);
        range = Dataset2D::Range(cent->front() - delta, cent->back() + delta);
        cent.reset();
    }
    Dataset2D::Axis a;
    // (drawing takes a coordinate for each column or row)
    if (range) {
        a.range = range;
    } else if (edge) {
        if (qsizetype(edge->size()) != npix + 1)
            throw Error(QStringLiteral("A grid of %1 pixels needs %2 edges, not %3")
                            .arg(npix)
                            .arg(npix + 1)
                            .arg(qsizetype(edge->size())));
        a.edge = std::move(edge);
    } else if (cent) {
        if (qsizetype(cent->size()) != npix)
            throw Error(QStringLiteral("A grid of %1 pixels needs as many centres, not %2")
                            .arg(npix)
                            .arg(qsizetype(cent->size())));
        a.cent = std::move(cent);
    }
    else
        a.range = Dataset2D::Range(0, double(npix));
    return a;
}

QString axisSaveText(const Dataset2D::Axis& a, QChar axis) {
    auto list = [](const Column& c) {
        QStringList s;
        for (double v : c)
            s << pyFormatE(v);
        return s.join(QLatin1Char(' '));
    };
    if (a.cent)
        return QStringLiteral("%1cent %2\n").arg(axis, list(*a.cent));
    if (a.edge)
        return QStringLiteral("%1edge %2\n").arg(axis, list(*a.edge));
    return QStringLiteral("%1range %2 %3\n")
        .arg(axis, pyFormatE(a.range->first), pyFormatE(a.range->second));
}

} // namespace

Dataset2D::Dataset2D(std::vector<Column> rows, std::optional<Range> xrange,
                     std::optional<Range> yrange, std::optional<Column> xedge,
                     std::optional<Column> yedge, std::optional<Column> xcent,
                     std::optional<Column> ycent)
    : m_rows(std::move(rows)) {
    for (const Column& r : m_rows)
        if (r.size() != m_rows.front().size())
            throw Error(QStringLiteral("Could not convert data to 2D matrix"));
    m_x = makeAxis(xrange, std::move(xedge), std::move(xcent), columnCount());
    m_y = makeAxis(yrange, std::move(yedge), std::move(ycent), rowCount());
}

// Veusz Dataset2D.saveDataDumpToText()
QString Dataset2D::saveText(const QString& name) const {
    QString text = QStringLiteral("ImportString2D(%1, '''\n").arg(pyReprString(name));
    text += axisSaveText(m_x, QLatin1Char('x'));
    text += axisSaveText(m_y, QLatin1Char('y'));
    // datasetAsText(): rows backwards, so the lowest y comes last
    for (auto it = m_rows.rbegin(); it != m_rows.rend(); ++it) {
        QStringList vals;
        for (double v : *it)
            vals << pyFormatE(v);
        text += vals.join(QLatin1Char(' ')) + QLatin1Char('\n');
    }
    text += QStringLiteral("''')\n");
    return text;
}

// --------------------------------------------------------------------------
// DatasetND

DatasetND::DatasetND(std::vector<qsizetype> shape, Column data)
    : m_shape(std::move(shape)), m_data(std::move(data)) {
    const auto n = arraySize(m_shape);
    if (m_shape.empty() || !n || *n != qsizetype(m_data.size()))
        throw Error(QStringLiteral("Could not convert data to nD numpy array."));
}

namespace {

// Veusz DatasetNDBase.datasetAsText(fmt='%e', join=' ') (fmtrecurse)
QString ndText(const std::vector<qsizetype>& shape, size_t dim, const Column& data,
               qsizetype& offset) {
    if (dim + 1 == shape.size()) {
        QStringList vals;
        for (qsizetype i = 0; i < shape[dim]; ++i)
            vals << pyFormatE(data[size_t(offset++)]);
        return vals.join(QLatin1Char(' '));
    }
    QStringList out;
    for (qsizetype i = 0; i < shape[dim]; ++i)
        out << ndText(shape, dim + 1, data, offset);
    out << QString();
    return out.join(QLatin1Char('\n'));
}

} // namespace

// Veusz DatasetND.saveDataDumpToText()
QString DatasetND::saveText(const QString& name) const {
    QString text = QStringLiteral("ImportStringND(%1, '''\n").arg(pyReprString(name));
    if (m_shape[0] == 1) {
        QStringList dims;
        for (qsizetype d : m_shape)
            dims << QString::number(d);
        text += QStringLiteral("shape %1\n").arg(dims.join(QLatin1Char(' ')));
    }
    qsizetype offset = 0;
    text += ndText(m_shape, 0, m_data, offset);
    text += QStringLiteral("''')\n");
    return text;
}

// --------------------------------------------------------------------------
// DatasetText

// Veusz DatasetText.saveDataDumpToText()
QString DatasetText::saveText(const QString& name) const {
    QString text = QStringLiteral("SetDataText(%1, [\n").arg(pyReprString(name));
    for (const QString& line : m_data)
        text += QStringLiteral("    %1,\n").arg(pyReprString(line));
    text += QStringLiteral("])\n");
    return text;
}

// --------------------------------------------------------------------------
// DatasetDateTime

// Veusz DatasetDateTime.saveDataDumpToText()
QString DatasetDateTime::saveText(const QString& name) const {
    const QString descriptor = datasetNameToDescriptorName(name) + QStringLiteral("(date)");
    QString text = QStringLiteral("ImportString(%1,'''\n").arg(pyReprString(descriptor));
    for (double v : m_data)
        text += dateFloatToString(v) + QLatin1Char('\n');
    text += QStringLiteral("''')\n");
    return text;
}

} // namespace feusz
