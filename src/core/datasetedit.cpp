// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/datasetedit.h"

#include "core/datasetrename.h"
#include "core/dates.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/linkedfile.h"
#include "core/pyrepr.h"

#include <QLocale>

#include <algorithm>
#include <cmath>

namespace feusz {

namespace {

// Python "%g"
QString pyG(double v) {
    if (std::isnan(v))
        return QStringLiteral("nan");
    if (std::isinf(v))
        return v > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");
    return QString::asprintf("%g", v);
}

double toDouble(const QVariant& v) {
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? d : std::nan("");
}

// Python str()
QString pyStr(const QVariant& v) {
    return v.metaType().id() == QMetaType::QString ? v.toString() : pyRepr(v);
}

// Veusz column_descriptions of 1D numeric datasets
const char* const kColumnLabels[] = {"Data", "Sym. errors", "Neg. errors", "Pos. errors"};

// Veusz DatasetHistoGenerator.linkedInformation()
QString histogramInformation(const HistogramParams& p) {
    QString bins;
    QVariantList bp;
    if (p.binmanual.isValid() && !p.binmanual.isNull())
        bins = QStringLiteral("manual bins");
    else if (pySequence(p.binparams, &bp) && bp.size() >= 3)
        bins = QStringLiteral("%1 bins from %2 to %3")
                   .arg(bp[0].toLongLong())
                   .arg(pyStr(bp[1]), pyStr(bp[2]));
    return QStringLiteral("Histogram of '%1' with %2").arg(p.expr, bins);
}

QString shapeText(const Dataset& ds) {
    if (const auto* d = dynamic_cast<const Dataset2D*>(&ds))
        return QStringLiteral("%1×%2").arg(d->rowCount()).arg(d->columnCount());
    if (const auto* d = dynamic_cast<const DatasetND*>(&ds)) {
        QStringList dims;
        for (qsizetype s : d->shape())
            dims << QString::number(s);
        return dims.join(QStringLiteral("×"));
    }
    return QString::number(ds.size());
}

using Columns = std::array<std::optional<Column>, 4>;

Columns columnsOf(const Dataset1D& d) {
    return {d.data(), d.serr(), d.nerr(), d.perr()};
}

std::shared_ptr<const Dataset> fromColumns(Columns c) {
    return Dataset1D::raw(std::move(*c[0]), std::move(c[1]), std::move(c[2]), std::move(c[3]));
}

template <typename List> void insertRows(List& list, qsizetype row, qsizetype count) {
    using T = typename List::value_type;
    list.insert(list.begin() + std::clamp<qsizetype>(row, 0, qsizetype(list.size())),
                size_t(std::max<qsizetype>(count, 0)), T());
}

template <typename List> void deleteRows(List& list, qsizetype row, qsizetype count) {
    const qsizetype n = qsizetype(list.size());
    const qsizetype first = std::clamp<qsizetype>(row, 0, n);
    const qsizetype last = std::clamp<qsizetype>(row + count, first, n);
    list.erase(list.begin() + first, list.begin() + last);
}

void checkRow(qsizetype row, qsizetype size) {
    if (row < 0 || row > size)
        throw Error(QStringLiteral("Row out of range"));
}

} // namespace

bool datasetEditable(const Dataset& ds) {
    if (dynamic_cast<const DerivedDataset*>(&ds) || dynamic_cast<const DatasetRange*>(&ds))
        return false;
    return dynamic_cast<const Dataset1D*>(&ds) || dynamic_cast<const DatasetText*>(&ds) ||
           dynamic_cast<const DatasetDateTime*>(&ds) || dynamic_cast<const Dataset2D*>(&ds);
}

bool datasetCanUnlink(const DatasetEntry& entry) {
    const Dataset* ds = entry.dataset.get();
    if (entry.link)
        return true;
    if (dynamic_cast<const DatasetHistoBins*>(ds) || dynamic_cast<const DatasetHistoValues*>(ds))
        return false;
    return dynamic_cast<const DerivedDataset*>(ds) || dynamic_cast<const DatasetRange*>(ds);
}

DatasetAppearance datasetAppearance(const Document& doc, const QString& name,
                                    const std::set<QString>* used) {
    DatasetAppearance a;
    const auto it = doc.datasets().find(name);
    if (it == doc.datasets().end())
        return a;
    const DatasetEntry& e = it->second;
    // (a derived dataset knows its kind before it is computed)
    const Dataset& ds = *e.dataset;
    using Kind = DatasetAppearance::Kind;
    if (ds.dimensions() == 2)
        a.kind = Kind::Grid;
    else if (ds.dimensions() != 1)
        a.kind = Kind::ND;
    else if (ds.dataType() == QLatin1String("text"))
        a.kind = Kind::Text;
    else if (ds.dataType() == QLatin1String("date"))
        a.kind = Kind::Date;
    a.linked = e.link != nullptr;
    a.derived = dynamic_cast<const DerivedDataset*>(&ds) || dynamic_cast<const DatasetRange*>(&ds);
    if (dynamic_cast<const DerivedDataset*>(&ds))
        a.broken = !doc.evaluationLog(name).isEmpty();
    if (const auto* d1 = dynamic_cast<const Dataset1D*>(doc.evaluated(name).get()))
        a.errors = d1->serr() || d1->nerr() || d1->perr();
    a.used = used ? used->count(name) > 0 : !datasetReferences(doc, name).empty();
    return a;
}

QString datasetLinkedInformation(const Document& doc, const QString& name) {
    const auto it = doc.datasets().find(name);
    if (it == doc.datasets().end())
        return {};
    const DatasetEntry& e = it->second;
    const Dataset* ds = e.dataset.get();
    if (const auto* r = dynamic_cast<const DatasetRange*>(ds)) {
        // Veusz DatasetRange.linkedInformation()
        QStringList text = {QStringLiteral("Linked range dataset")};
        const QVariant* parts[] = {&r->ranges().data, &r->ranges().serr, &r->ranges().nerr,
                                   &r->ranges().perr};
        for (int i = 0; i < 4; ++i) {
            QVariantList v;
            if (pySequence(*parts[i], &v) && v.size() == 2)
                text << QStringLiteral("%1: %2:%3")
                            .arg(QLatin1String(kColumnLabels[i]), pyG(toDouble(v[0])),
                                 pyG(toDouble(v[1])));
        }
        return text.join(QLatin1Char('\n'));
    }
    if (const auto* x = dynamic_cast<const DatasetExpression*>(ds)) {
        // Veusz DatasetExpression.linkedInformation()
        QVariantList param;
        const bool parametric = pySequence(x->parametric(), &param) && param.size() == 3;
        QStringList text = {parametric ? QStringLiteral("Linked parametric dataset")
                                       : QStringLiteral("Linked expression dataset")};
        const QString* parts[] = {&x->parts().data, &x->parts().serr, &x->parts().nerr,
                                  &x->parts().perr};
        for (int i = 0; i < 4; ++i)
            if (!parts[i]->isEmpty())
                text << QStringLiteral("%1: %2").arg(QLatin1String(kColumnLabels[i]), *parts[i]);
        if (parametric)
            text << QStringLiteral("where t goes from %1:%2 in %3 steps")
                        .arg(pyG(toDouble(param[0])), pyG(toDouble(param[1])))
                        .arg(param[2].toLongLong());
        return text.join(QLatin1Char('\n'));
    }
    if (const auto* f = dynamic_cast<const Dataset2DXYFunc*>(ds)) {
        QVariantList xs, ys;
        pySequence(f->xstep(), &xs);
        pySequence(f->ystep(), &ys);
        QStringList steps;
        for (const QVariantList* s : {&xs, &ys})
            for (int i = 0; i < 3; ++i)
                steps << pyG(i < s->size() ? toDouble((*s)[i]) : std::nan(""));
        return QStringLiteral("Linked 2D function: x=%1:%2:%3, y=%4:%5:%6, z=%7")
            .arg(steps[0], steps[1], steps[2], steps[3], steps[4], steps[5], f->expr());
    }
    if (const auto* f = dynamic_cast<const Dataset2DExpression*>(ds))
        return QStringLiteral("Linked 2D expression: %1").arg(f->expr());
    if (const auto* f = dynamic_cast<const Dataset2DXYZExpression*>(ds))
        return QStringLiteral("Linked 2D function: x=%1, y=%2, z=%3")
            .arg(f->exprX(), f->exprY(), f->exprZ());
    if (const auto* h = dynamic_cast<const DatasetHistoBins*>(ds))
        return histogramInformation(*h->params()) + QStringLiteral(" (bin positions)");
    if (const auto* h = dynamic_cast<const DatasetHistoValues*>(ds))
        return histogramInformation(*h->params()) + QStringLiteral(" (bin values)");
    if (const auto* f = dynamic_cast<const DatasetFiltered*>(ds))
        return QStringLiteral("Filtered '%1' using '%2'").arg(f->input(), f->params()->expr);
    if (const auto* p = dynamic_cast<const DatasetPluginOutput*>(ds)) {
        // Veusz Dataset1DPlugin & co. linkedInformation()
        QStringList fields;
        const QVariantMap& fs = p->call().fields;
        for (auto i = fs.constBegin(); i != fs.constEnd(); ++i)
            fields << QStringLiteral("%1: %2").arg(i.key(), pyStr(i.value()));
        const auto values = doc.evaluated(name);
        return QStringLiteral("%1 plugin dataset (fields %2), size %3")
            .arg(p->call().plugin, fields.join(QStringLiteral(", ")),
                 values ? shapeText(*values) : QStringLiteral("0"));
    }
    // Veusz DatasetBase.linkedInformation()
    if (e.link)
        return QStringLiteral("Linked file: %1").arg(e.link->filename());
    return QStringLiteral("Linked file: None");
}

std::shared_ptr<const Dataset> datasetCopy(const Document& doc, const QString& name) {
    std::shared_ptr<const Dataset> values = doc.evaluated(name);
    // (e.g. DatasetRange.returnCopy(): a Dataset of the values)
    if (const auto* d = dynamic_cast<const Dataset1D*>(values.get()))
        return std::make_shared<Dataset1D>(d->data(), d->serr(), d->nerr(), d->perr());
    return values;
}

namespace datasetedit {

int columnCount(const Dataset& ds) {
    return dynamic_cast<const Dataset1D*>(&ds) ? 4 : 1;
}

std::shared_ptr<const Dataset> withValues(const Dataset& ds, const std::vector<CellEdit>& edits) {
    if (!datasetEditable(ds))
        throw Error(QStringLiteral("The dataset cannot be edited"));
    if (const auto* grid = dynamic_cast<const Dataset2D*>(&ds)) {
        auto rows = grid->rows();
        for (const auto& [col, row, value] : edits) {
            if (row < 0 || row >= grid->rowCount() || col < 0 || col >= grid->columnCount())
                throw Error(QStringLiteral("Index out of range"));
            rows[size_t(row)][size_t(col)] = toDouble(value);
        }
        const auto& x = grid->xAxis();
        const auto& y = grid->yAxis();
        return std::make_shared<Dataset2D>(std::move(rows), x.range, y.range, x.edge, y.edge,
                                           x.cent, y.cent);
    }
    qsizetype length = ds.size();
    for (const auto& e : edits) {
        if (e.column < 0 || e.column >= columnCount(ds) || e.row < 0)
            throw Error(QStringLiteral("Index out of range"));
        length = std::max(length, e.row + 1);
    }
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        QStringList data = t->data();
        data.resize(length);
        for (const auto& e : edits)
            data[e.row] = e.value.toString();
        return std::make_shared<DatasetText>(std::move(data));
    }
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&ds)) {
        Column data = t->data();
        data.resize(size_t(length));
        for (const auto& e : edits)
            data[size_t(e.row)] = toDouble(e.value);
        return std::make_shared<DatasetDateTime>(std::move(data));
    }
    Columns c = columnsOf(dynamic_cast<const Dataset1D&>(ds));
    for (auto& col : c)
        if (col)
            col->resize(size_t(length));
    for (const auto& [column, row, value] : edits) {
        auto& col = c[size_t(column)];
        if (!col)
            col.emplace(size_t(length), 0.);
        double v = toDouble(value);
        if (column == 1 || column == 3)
            v = std::abs(v);
        else if (column == 2 && v != 0)
            v = -std::abs(v);
        (*col)[size_t(row)] = v;
    }
    // (Feusz, Veusz #640) an error column edited to no errors at all is
    // taken away: one made by a value typed by mistake, then cleared
    for (const auto& e : edits)
        if (e.column >= 1 && e.column <= 3)
            if (auto& col = c[size_t(e.column)];
                col && std::all_of(col->begin(), col->end(),
                                   [](double v) { return v == 0 || std::isnan(v); }))
                col.reset();
    return fromColumns(std::move(c));
}

std::shared_ptr<const Dataset> withValue(const Dataset& ds, int column, qsizetype row,
                                         const QVariant& value) {
    if (ds.dimensions() != 1)
        throw Error(QStringLiteral("Expected a one-dimensional dataset"));
    checkRow(row, ds.size());
    return withValues(ds, {{column, row, value}});
}

std::shared_ptr<const Dataset> withRowsInserted(const Dataset& ds, qsizetype row, qsizetype count) {
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        QStringList data = t->data();
        for (qsizetype i = 0; i < count; ++i)
            data.insert(std::clamp<qsizetype>(row, 0, data.size()), QString());
        return std::make_shared<DatasetText>(data);
    }
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&ds)) {
        Column data = t->data();
        insertRows(data, row, count);
        return std::make_shared<DatasetDateTime>(std::move(data));
    }
    const auto* d = dynamic_cast<const Dataset1D*>(&ds);
    if (!d || !datasetEditable(ds))
        throw Error(QStringLiteral("Rows cannot be inserted into the dataset"));
    Columns c = columnsOf(*d);
    for (auto& col : c)
        if (col)
            insertRows(*col, row, count);
    return fromColumns(std::move(c));
}

std::shared_ptr<const Dataset> withRowsDeleted(const Dataset& ds, qsizetype row, qsizetype count) {
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        QStringList data = t->data();
        const qsizetype first = std::clamp<qsizetype>(row, 0, data.size());
        data.remove(first, std::clamp<qsizetype>(count, 0, data.size() - first));
        return std::make_shared<DatasetText>(data);
    }
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&ds)) {
        Column data = t->data();
        deleteRows(data, row, count);
        return std::make_shared<DatasetDateTime>(std::move(data));
    }
    const auto* d = dynamic_cast<const Dataset1D*>(&ds);
    if (!d || !datasetEditable(ds))
        throw Error(QStringLiteral("Rows cannot be deleted from the dataset"));
    Columns c = columnsOf(*d);
    for (auto& col : c)
        if (col)
            deleteRows(*col, row, count);
    return fromColumns(std::move(c));
}

std::vector<qsizetype> sortOrder(const Dataset& key, int column, bool descending) {
    std::vector<qsizetype> order(size_t(key.size()));
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = qsizetype(i);
    if (const auto* t = dynamic_cast<const DatasetText*>(&key)) {
        const QStringList& v = t->data();
        std::stable_sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) {
            const int c = QString::localeAwareCompare(v[a], v[b]);
            return descending ? c > 0 : c < 0;
        });
        return order;
    }
    const Column* v = nullptr;
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&key))
        v = &t->data();
    else if (const auto* d = dynamic_cast<const Dataset1D*>(&key)) {
        const std::optional<Column>* cols[] = {nullptr, &d->serr(), &d->nerr(), &d->perr()};
        v = column == 0 ? &d->data() : column > 0 && column < 4 && *cols[column] ? &**cols[column] : nullptr;
    }
    if (!v)
        throw Error(QStringLiteral("The dataset cannot be sorted by this column"));
    std::stable_sort(order.begin(), order.end(), [&](qsizetype a, qsizetype b) {
        const double x = (*v)[size_t(a)], y = (*v)[size_t(b)];
        if (std::isnan(x) || std::isnan(y))
            return !std::isnan(x) && std::isnan(y); // (NaN last either way)
        return descending ? x > y : x < y;
    });
    return order;
}

std::shared_ptr<const Dataset> withRowsOrdered(const Dataset& ds,
                                               const std::vector<qsizetype>& order) {
    if (qsizetype(order.size()) != ds.size())
        throw Error(QStringLiteral("The datasets differ in length"));
    auto reorder = [&](const Column& c) {
        Column out(c.size());
        for (size_t i = 0; i < order.size(); ++i)
            out[i] = c[size_t(order[i])];
        return out;
    };
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        QStringList out;
        for (qsizetype i : order)
            out << t->data()[i];
        return std::make_shared<DatasetText>(out);
    }
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&ds))
        return std::make_shared<DatasetDateTime>(reorder(t->data()));
    const auto* d = dynamic_cast<const Dataset1D*>(&ds);
    if (!d || !datasetEditable(ds))
        throw Error(QStringLiteral("The dataset cannot be sorted"));
    Columns c = columnsOf(*d);
    for (auto& col : c)
        if (col)
            *col = reorder(*col);
    return fromColumns(std::move(c));
}

std::optional<Kind1D> kindOf(const Dataset& ds) {
    if (!datasetEditable(ds) || ds.dimensions() != 1)
        return std::nullopt;
    if (dynamic_cast<const DatasetText*>(&ds))
        return Kind1D::Text;
    if (dynamic_cast<const DatasetDateTime*>(&ds))
        return Kind1D::Date;
    if (dynamic_cast<const Dataset1D*>(&ds))
        return Kind1D::Numeric;
    return std::nullopt;
}

std::shared_ptr<const Dataset> withKind(const Dataset& ds, Kind1D kind) {
    const auto from = kindOf(ds);
    if (!from)
        throw Error(QStringLiteral("The dataset's type cannot be changed"));
    if (*from == kind)
        return nullptr;
    const double nan = std::nan("");
    // the values as numbers (seconds for dates) or as texts
    Column numbers;
    QStringList texts;
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        texts = t->data();
        for (const QString& s : texts) {
            if (kind == Kind1D::Date) {
                numbers.push_back(dateStringToDate(s));
            } else {
                bool ok = false;
                double v = QLocale::c().toDouble(s.trimmed(), &ok);
                if (!ok)
                    v = QLocale().toDouble(s.trimmed(), &ok);
                numbers.push_back(ok ? v : nan);
            }
        }
    } else {
        if (const auto* d = dynamic_cast<const DatasetDateTime*>(&ds))
            numbers = d->data();
        else
            numbers = dynamic_cast<const Dataset1D&>(ds).data();
        for (double v : numbers) {
            if (std::isnan(v)) {
                texts << QString();
            } else if (*from == Kind1D::Date) {
                texts << dateFloatToString(v);
            } else {
                // (as the editor shows it, unless that loses digits: then
                // the shortest text that gives the number back)
                QString s = uiFloatToString(v);
                bool ok = false;
                if (QLocale::c().toDouble(s, &ok) != v || !ok)
                    s = QString::number(v, 'g', QLocale::FloatingPointShortest);
                texts << s;
            }
        }
    }
    switch (kind) {
    case Kind1D::Text:
        return std::make_shared<DatasetText>(texts);
    case Kind1D::Date:
        return std::make_shared<DatasetDateTime>(numbers);
    case Kind1D::Numeric:
        break;
    }
    return std::make_shared<Dataset1D>(numbers);
}

std::shared_ptr<const Dataset> with2DValue(const Dataset2D& ds, qsizetype row, qsizetype column,
                                           double value) {
    if (row < 0 || row >= ds.rowCount() || column < 0 || column >= ds.columnCount())
        throw Error(QStringLiteral("Index out of range"));
    std::vector<Column> rows = ds.rows();
    rows[size_t(row)][size_t(column)] = value;
    const auto& x = ds.xAxis();
    const auto& y = ds.yAxis();
    return std::make_shared<Dataset2D>(std::move(rows), x.range, y.range, x.edge, y.edge, x.cent,
                                       y.cent);
}

} // namespace datasetedit

QVariant OperationDatasetEdit::apply(Document& doc) {
    if (const QString key = doc.datasetKey(m_name); !key.isEmpty())
        m_name = key;
    const auto it = doc.datasets().find(m_name);
    if (it == doc.datasets().end())
        throw Error(QStringLiteral("No dataset '%1'").arg(m_name));
    m_old = it->second;
    DatasetEntry e = it->second;
    e.dataset = m_new;
    doc.replaceDatasetEntry(m_name, e);
    return {};
}

void OperationDatasetEdit::revert(Document& doc) {
    doc.replaceDatasetEntry(m_name, m_old);
}

QVariant OperationDatasetUnlink::apply(Document& doc) {
    if (const QString key = doc.datasetKey(m_name); !key.isEmpty())
        m_name = key;
    const auto it = doc.datasets().find(m_name);
    if (it == doc.datasets().end())
        throw Error(QStringLiteral("No dataset '%1'").arg(m_name));
    DatasetEntry e = it->second;
    if (e.link)
        e.link = nullptr;
    else if (datasetCanUnlink(e))
        e.dataset = datasetCopy(doc, m_name);
    else
        throw Error(QStringLiteral("Dataset '%1' cannot be unlinked").arg(m_name));
    m_old = it->second;
    doc.replaceDatasetEntry(m_name, e);
    return {};
}

void OperationDatasetUnlink::revert(Document& doc) {
    doc.replaceDatasetEntry(m_name, m_old);
}

} // namespace feusz
