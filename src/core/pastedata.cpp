// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/pastedata.h"

#include "core/datapath.h"
#include "core/dataset.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"

#include <QLocale>

#include <cmath>

namespace feusz {

bool pastedNumber(const QString& cell, QChar decimalPoint, double* value) {
    QString t = cell.trimmed();
    if (t.isEmpty())
        return false;
    if (decimalPoint != QLatin1Char('.')) {
        // (a "." would be a thousands separator there: not a number)
        if (t.contains(QLatin1Char('.')))
            return false;
        t.replace(decimalPoint, QLatin1Char('.'));
    }
    bool ok = false;
    const double v = QLocale::c().toDouble(t, &ok);
    if (ok && value)
        *value = v;
    return ok;
}

namespace {

bool isDate(const QString& cell) {
    return !cell.trimmed().isEmpty() && std::isfinite(dateStringToDate(cell.trimmed()));
}

QString cellAt(const QList<QStringList>& rows, qsizetype row, qsizetype column) {
    return column < rows[row].size() ? rows[row][column] : QString();
}

PastedColumn::Type columnType(const QList<QStringList>& rows, qsizetype first, qsizetype column,
                              QChar decimalPoint) {
    bool numbers = true, dates = true, any = false;
    for (qsizetype r = first; r < rows.size(); ++r) {
        const QString c = cellAt(rows, r, column);
        if (c.trimmed().isEmpty())
            continue;
        any = true;
        numbers = numbers && pastedNumber(c, decimalPoint);
        dates = dates && isDate(c);
    }
    if (!any || numbers)
        return PastedColumn::Type::Numeric;
    return dates ? PastedColumn::Type::Date : PastedColumn::Type::Text;
}

// the role a header name gives a column after data column `data`
PastedColumn::Role roleOf(const QString& name, const QString& data) {
    const QString n = name.trimmed();
    if (n == QLatin1String("+-") || n == QStringLiteral("±"))
        return PastedColumn::Role::SymErr;
    if (n == QLatin1String("+"))
        return PastedColumn::Role::PosErr;
    if (n == QLatin1String("-"))
        return PastedColumn::Role::NegErr;
    if (!data.isEmpty())
        for (const char* suffix : {"_err", " err", "_error", " error"})
            if (n.compare(data + QLatin1String(suffix), Qt::CaseInsensitive) == 0)
                return PastedColumn::Role::SymErr;
    return PastedColumn::Role::Data;
}

} // namespace

PastePlan guessPaste(const QList<QStringList>& rows, const Document& doc, QChar decimalPoint,
                     std::optional<bool> header) {
    PastePlan plan;
    qsizetype columns = 0;
    for (const QStringList& row : rows)
        columns = std::max(columns, row.size());
    if (rows.isEmpty() || columns == 0)
        return plan;
    if (header) {
        plan.header = *header && rows.size() > 1;
    } else if (rows.size() > 1) {
        // names: no number or date in the first row, and one below
        bool names = true;
        for (const QString& c : rows.front())
            names = names && !pastedNumber(c, decimalPoint) && !isDate(c);
        bool valuesBelow = false;
        for (qsizetype c = 0; names && c < columns; ++c)
            valuesBelow =
                valuesBelow || columnType(rows, 1, c, decimalPoint) != PastedColumn::Type::Text;
        plan.header = names && valuesBelow;
    }
    const qsizetype first = plan.header ? 1 : 0;
    QStringList taken;
    QString data; // the last data column's name, if numeric
    for (qsizetype c = 0; c < columns; ++c) {
        PastedColumn col;
        col.type = columnType(rows, first, c, decimalPoint);
        const QString given = plan.header ? cellAt(rows, 0, c).trimmed() : QString();
        if (plan.header && col.type == PastedColumn::Type::Numeric && c > 0)
            col.role = roleOf(given, data);
        if (col.role != PastedColumn::Role::Data && data.isEmpty())
            col.role = PastedColumn::Role::Data; // (no numeric column before)
        if (col.role != PastedColumn::Role::Data) {
            col.name = given;
            plan.columns.push_back(col);
            continue;
        }
        // a unique name: NAME, NAME_2, ...
        QString base = given;
        base.remove(QLatin1Char('`'));
        base = datapath::canonical(base); // (a name datasets can have)
        if (base.isEmpty())
            base = QStringLiteral("pasted");
        QString name = base;
        for (int i = 2; taken.contains(name) || doc.datasets().count(name); ++i)
            name = QStringLiteral("%1_%2").arg(base).arg(i);
        taken << name;
        col.name = name;
        data = col.type == PastedColumn::Type::Numeric ? name : QString();
        plan.columns.push_back(col);
    }
    return plan;
}

std::map<QString, std::shared_ptr<const Dataset>> pastedDatasets(const QList<QStringList>& rows,
                                                                 const PastePlan& plan,
                                                                 const Document& doc,
                                                                 QChar decimalPoint) {
    const qsizetype first = plan.header ? 1 : 0;
    const qsizetype length = std::max<qsizetype>(rows.size() - first, 0);
    auto numbers = [&](size_t column) {
        Column out(size_t(length), std::nan(""));
        for (qsizetype r = 0; r < length; ++r)
            pastedNumber(cellAt(rows, first + r, qsizetype(column)), decimalPoint, &out[size_t(r)]);
        return out;
    };
    struct Numeric {
        Column data;
        std::optional<Column> serr, nerr, perr;
    };
    std::map<QString, Numeric> numeric;
    std::map<QString, std::shared_ptr<const Dataset>> out;
    QString data; // the numeric data column errors join
    for (size_t c = 0; c < plan.columns.size(); ++c) {
        const PastedColumn& col = plan.columns[c];
        if (col.role != PastedColumn::Role::Data) {
            if (data.isEmpty() || col.type != PastedColumn::Type::Numeric)
                continue;
            Numeric& n = numeric[data];
            (col.role == PastedColumn::Role::SymErr   ? n.serr
             : col.role == PastedColumn::Role::PosErr ? n.perr
                                                      : n.nerr) = numbers(c);
            continue;
        }
        // Veusz validateDatasetName(), and (Feusz) the names of folders
        if (const QString why = datapath::nameProblem(col.name); !why.isEmpty())
            throw Error(QStringLiteral("'%1' is not a valid dataset name: %2").arg(col.name, why));
        const QString name = datapath::canonical(col.name);
        if (out.count(name) || numeric.count(name))
            throw Error(QStringLiteral("The name '%1' is used twice").arg(name));
        if (doc.datasets().count(name))
            throw Error(QStringLiteral("A dataset '%1' exists already").arg(name));
        data.clear();
        if (col.type == PastedColumn::Type::Numeric) {
            numeric[name].data = numbers(c);
            data = name;
        } else if (col.type == PastedColumn::Type::Date) {
            Column v(size_t(length), std::nan(""));
            for (qsizetype r = 0; r < length; ++r)
                v[size_t(r)] = dateStringToDate(cellAt(rows, first + r, qsizetype(c)).trimmed());
            out[name] = std::make_shared<DatasetDateTime>(std::move(v));
        } else {
            QStringList v;
            for (qsizetype r = 0; r < length; ++r)
                v << cellAt(rows, first + r, qsizetype(c));
            out[name] = std::make_shared<DatasetText>(v);
        }
    }
    for (auto& [name, n] : numeric)
        out[name] = std::make_shared<Dataset1D>(std::move(n.data), std::move(n.serr),
                                                std::move(n.nerr), std::move(n.perr));
    return out;
}

} // namespace feusz
