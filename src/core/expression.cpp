// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/expression.h"

#include "core/datapath.h"
#include "core/document.h"
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>
#include <vector>

namespace feusz {

namespace {
// (atomic: workers read it while drawing; review 9eb892f #12)
std::atomic<ExpressionEvaluator*> g_evaluator{nullptr};
// EvaluatorScope's, on this thread
thread_local bool g_overridden = false;
thread_local ExpressionEvaluator* g_override = nullptr;
} // namespace

void setExpressionEvaluator(ExpressionEvaluator* evaluator) { g_evaluator = evaluator; }

EvaluatorScope::EvaluatorScope(ExpressionEvaluator* evaluator)
    : m_wasOverridden(g_overridden), m_previous(g_override) {
    g_overridden = true;
    g_override = evaluator;
}
EvaluatorScope::~EvaluatorScope() {
    g_overridden = m_wasOverridden;
    g_override = m_previous;
}

QStringList ExpressionEvaluator::toolsPlugin(Document&, const QString& name, const QVariantMap&) {
    throw Error(QStringLiteral("Cannot find tools plugin '%1'").arg(name));
}
ExpressionEvaluator* expressionEvaluator() { return g_overridden ? g_override : g_evaluator.load(); }

namespace {
thread_local const std::atomic<bool>* g_cancel = nullptr;
}

CancelScope::CancelScope(const std::atomic<bool>* flag) : m_previous(g_cancel) {
    if (flag)
        g_cancel = flag;
}
CancelScope::~CancelScope() { g_cancel = m_previous; }
bool cancellable() { return g_cancel != nullptr; }
bool cancelRequested() { return g_cancel && g_cancel->load(std::memory_order_relaxed); }

bool isIdentifier(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    return re.match(s).hasMatch();
}

std::vector<std::pair<QString, double>> scalarDatasetConstants(const Document& doc,
                                                               const QString& expr) {
    std::vector<std::pair<QString, double>> out;
    static const QRegularExpression word(QStringLiteral("[A-Za-z_][A-Za-z0-9_]*"));
    QSet<QString> seen;
    for (auto it = word.globalMatch(expr); it.hasNext();) {
        const QString name = it.next().captured(0);
        if (seen.contains(name) || doc.scopedKey(name).isEmpty())
            continue;
        seen.insert(name);
        const auto ds = doc.scopedEvaluated(name);
        const auto* d1 = dynamic_cast<const Dataset1D*>(ds.get());
        if (d1 && d1->data().size() == 1)
            out.emplace_back(name, d1->data()[0]);
    }
    return out;
}

std::optional<Column> evaluateExpression1D(const Document& doc, const QString& expr,
                                           QStringList& log) {
    if (expr.isEmpty())
        return std::nullopt;
    if (const auto d = doc.scopedEvaluated(expr)) {
        if (const auto* d1 = dynamic_cast<const Dataset1D*>(d.get()))
            return d1->data();
        // numeric in Veusz, displayed as dates
        if (const auto* dt = dynamic_cast<const DatasetDateTime*>(d.get()))
            return dt->data();
        if (const auto* nd = dynamic_cast<const DatasetND*>(d.get()); nd && nd->shape().size() == 1)
            return nd->data();
    }
    if (isIdentifier(expr) && doc.partKey(expr).isEmpty())
        return std::nullopt;
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        log << QStringLiteral("Expression '%1' not evaluated: this build of Feusz has no Python")
                   .arg(expr);
        return std::nullopt;
    }
    try {
        return evaluator->evaluate1D(doc, expr, QStringLiteral("data"), {}, log).values;
    } catch (const Error& e) {
        log << QStringLiteral("Error evaluating '%1': '%2'").arg(expr, e.message());
        return std::nullopt;
    }
}

std::shared_ptr<const Dataset1D> evaluateDataset1D(const Document& doc, const QString& expr,
                                                   QStringList& log) {
    if (expr.isEmpty())
        return nullptr;
    if (const auto d = doc.scopedEvaluated(expr)) {
        if (auto d1 = std::dynamic_pointer_cast<const Dataset1D>(d))
            return d1;
        if (const auto* nd = dynamic_cast<const DatasetND*>(d.get()); nd && nd->shape().size() == 1)
            return std::make_shared<Dataset1D>(nd->data());
        // (dates are numeric data in Veusz, only shown as dates)
        if (const auto* dt = dynamic_cast<const DatasetDateTime*>(d.get()))
            return std::make_shared<Dataset1D>(dt->data());
    }
    if (isIdentifier(expr) && doc.partKey(expr).isEmpty())
        return nullptr;
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        log << QStringLiteral("Expression '%1' not evaluated: this build of Feusz has no Python")
                   .arg(expr);
        return nullptr;
    }
    try {
        auto r = evaluator->evaluate1D(doc, expr, QStringLiteral("dataset"), {}, log);
        return std::make_shared<Dataset1D>(std::move(r.values), std::move(r.serr),
                                           std::move(r.nerr), std::move(r.perr));
    } catch (const Error& e) {
        log << QStringLiteral("Error evaluating '%1': '%2'").arg(expr, e.message());
        return nullptr;
    }
}

DatasetExpression::DatasetExpression(Parts parts, QVariant parametric)
    : m_parts(std::move(parts)), m_parametric(std::move(parametric)) {}

// Veusz DatasetExpression.saveDataRelationToText()
QString DatasetExpression::saveText(const QString& name) const {
    QStringList args{pyReprString(name), pyReprString(m_parts.data)};
    if (!m_parts.serr.isEmpty())
        args << QStringLiteral("symerr=") + pyReprString(m_parts.serr);
    if (!m_parts.nerr.isEmpty())
        args << QStringLiteral("negerr=") + pyReprString(m_parts.nerr);
    if (!m_parts.perr.isEmpty())
        args << QStringLiteral("poserr=") + pyReprString(m_parts.perr);
    if (m_parametric.isValid())
        args << QStringLiteral("parametric=") + pyRepr(m_parametric);
    args << QStringLiteral("linked=True");
    return QStringLiteral("SetDataExpression(%1)\n").arg(args.join(QStringLiteral(", ")));
}

// Veusz DatasetExpression.updateEvaluation() and _evaluatePart()
std::shared_ptr<const Dataset> DatasetExpression::compute(const Document& doc,
                                                          QStringList& log) const {
    // Veusz Dataset1DBase.columns order
    const QString* exprs[4] = {&m_parts.data, &m_parts.serr, &m_parts.nerr, &m_parts.perr};
    static const char* const names[4] = {"data", "serr", "nerr", "perr"};
    std::optional<Column> parts[4];
    ExpressionEvaluator* evaluator = expressionEvaluator();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();

    for (int i = 0; i < 4; ++i) {
        if (i > 0 && !parts[0]) {
            log << QStringLiteral("There is no expression for the data");
            break;
        }
        if (exprs[i]->trimmed().isEmpty())
            continue;
        if (!evaluator) {
            log << QStringLiteral("Expression '%1' not evaluated: this build of Feusz has no "
                                  "Python")
                       .arg(*exprs[i]);
            break;
        }
        try {
            ExpressionEvaluator::Result1D r = evaluator->evaluate1D(
                doc, *exprs[i], QString::fromLatin1(names[i]), m_parametric, log);
            if (i == 0) {
                parts[0] = std::move(r.values);
            } else {
                // errors get the shape of the data: a single value is
                // repeated, missing values are NaN, extra ones dropped
                const size_t n = parts[0]->size();
                Column v(n, nan);
                if (r.scalar && !r.values.empty())
                    v.assign(n, r.values.front());
                else
                    for (size_t k = 0; k < n && k < r.values.size(); ++k)
                        v[k] = r.values[k];
                parts[i] = std::move(v);
            }
        } catch (const Error& e) {
            log << QStringLiteral("Error evaluating expression: %1\nError: %2")
                       .arg(*exprs[i], e.message());
            break; // Veusz stops at the first failing part
        }
    }
    return Dataset1D::raw(parts[0].value_or(Column{}), parts[1], parts[2], parts[3]);
}

// --------------------------------------------------------------------------
// 2D

namespace {

// Veusz returns N.array([[]]) for a 2D dataset that cannot be evaluated
std::shared_ptr<const Dataset> emptyGrid() {
    return std::make_shared<Dataset2D>(std::vector<Column>{}, Dataset2D::Range{0.0, 1.0},
                                       Dataset2D::Range{0.0, 1.0}, std::nullopt, std::nullopt,
                                       std::nullopt, std::nullopt);
}

} // namespace

std::shared_ptr<const Dataset> Derived2D::compute(const Document& doc, QStringList& log) const {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        log << QStringLiteral("2D expression not evaluated: this build of Feusz has no Python");
        return emptyGrid();
    }
    try {
        return makeDataset(doc, evaluator->evaluate2D(doc, kind(), args(), log));
    } catch (const Error& e) {
        log << e.message();
        return emptyGrid();
    }
}

std::shared_ptr<const Dataset> Derived2D::makeDataset(const Document&,
                                                      ExpressionEvaluator::Grid grid) const {
    return std::make_shared<Dataset2D>(std::move(grid.rows), grid.xrange, grid.yrange,
                                       std::nullopt, std::nullopt, std::nullopt, std::nullopt);
}

Dataset2DXYFunc::Dataset2DXYFunc(QVariant xstep, QVariant ystep, QString expr)
    : m_xstep(std::move(xstep)), m_ystep(std::move(ystep)), m_expr(std::move(expr)) {
    for (const QVariant* s : {&m_xstep, &m_ystep}) {
        QVariantList l;
        if (!pySequence(*s, &l) || l.size() != 3)
            throw Error(QStringLiteral("Steps are not set"));
    }
}

// Veusz Dataset2DXYFunc.saveDataRelationToText()
QString Dataset2DXYFunc::saveText(const QString& name) const {
    return QStringLiteral("SetData2DXYFunc(%1, %2, %3, %4, linked=True)\n")
        .arg(pyReprString(name), pyRepr(m_xstep), pyRepr(m_ystep), pyReprString(m_expr));
}

QString Dataset2DExpression::saveText(const QString& name) const {
    return QStringLiteral("SetData2DExpression(%1, %2, linked=True)\n")
        .arg(pyReprString(name), pyReprString(m_expr));
}

// Veusz evalDatasetExpression(dimensions=2)
std::shared_ptr<const Dataset> Dataset2DExpression::compute(const Document& doc,
                                                            QStringList& log) const {
    if (m_expr.isEmpty())
        return emptyGrid();
    // the name of a dataset gives that dataset
    if (const auto d = doc.scopedEvaluated(m_expr)) {
        if (d->dimensions() == 2)
            return d;
        if (const auto* nd = dynamic_cast<const DatasetND*>(d.get()); nd && nd->shape().size() == 2) {
            std::vector<Column> rows;
            const auto cols = size_t(nd->shape()[1]);
            for (qsizetype r = 0; r < nd->shape()[0]; ++r)
                rows.emplace_back(nd->data().begin() + qsizetype(size_t(r) * cols),
                                  nd->data().begin() + qsizetype(size_t(r + 1) * cols));
            return std::make_shared<Dataset2D>(std::move(rows), std::nullopt, std::nullopt,
                                               std::nullopt, std::nullopt, std::nullopt,
                                               std::nullopt);
        }
    }
    // any other name is not a dataset (yet): nothing, without an error
    if (isIdentifier(m_expr) && doc.partKey(m_expr).isEmpty())
        return emptyGrid();
    return Derived2D::compute(doc, log);
}

// Veusz _returnNumericDataset(): the grid gets the coordinates of the first
// 2D dataset in the expression
std::shared_ptr<const Dataset> Dataset2DExpression::makeDataset(const Document& doc,
                                                                ExpressionEvaluator::Grid grid) const {
    for (const QString& name : grid.substituted) {
        const auto* d = dynamic_cast<const Dataset2D*>(doc.scopedEvaluated(name).get());
        if (!d)
            continue;
        const auto& x = d->xAxis();
        const auto& y = d->yAxis();
        return std::make_shared<Dataset2D>(std::move(grid.rows), x.range, y.range, x.edge, y.edge,
                                           x.cent, y.cent);
    }
    return Derived2D::makeDataset(doc, std::move(grid));
}

QString Dataset2DXYZExpression::saveText(const QString& name) const {
    return QStringLiteral("SetData2DExpressionXYZ(%1, %2, %3, %4, linked=True)\n")
        .arg(pyReprString(name), pyReprString(m_x), pyReprString(m_y), pyReprString(m_z));
}

namespace {
// the widget path and data scope in force
struct ExpressionContext {
    QString widgetPath, dataScope;
};
thread_local std::vector<ExpressionContext> t_expressionWidgets;
} // namespace

ExpressionWidgetScope::ExpressionWidgetScope(const QString& widgetPath) {
    t_expressionWidgets.push_back({widgetPath, expressionDataScope()});
}

ExpressionWidgetScope::ExpressionWidgetScope(const Widget& widget) {
    t_expressionWidgets.push_back({widget.path(), effectiveDataScope(widget)});
}

ExpressionWidgetScope::~ExpressionWidgetScope() {
    t_expressionWidgets.pop_back();
}

QString expressionWidgetPath() {
    return t_expressionWidgets.empty() ? QString() : t_expressionWidgets.back().widgetPath;
}

SettingWidgetScope::SettingWidgetScope(const Setting* setting) {
    if (setting && setting->widget())
        m_scope.emplace(*setting->widget());
}

QString scopedReference(const Widget& widget, const QString& name) {
    const QString scope = effectiveDataScope(widget);
    if (scope.isEmpty())
        return name;
    return scope == kNoDataScope ? QString(datapath::kSeparator) + name
                                 : datapath::reference(name, scope);
}

QString expressionDataScope() {
    return t_expressionWidgets.empty() ? QString() : t_expressionWidgets.back().dataScope;
}

DataScopeGuard::DataScopeGuard(const QString& scope) {
    t_expressionWidgets.push_back({expressionWidgetPath(), scope});
}

DataScopeGuard::~DataScopeGuard() {
    t_expressionWidgets.pop_back();
}

QString effectiveDataScope(const Widget& widget) {
    std::vector<const Widget*> chain;
    for (const Widget* w = &widget; w; w = w->parent())
        chain.push_back(w);
    QString scope;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const Setting* s = (*it)->settings().setting(QStringLiteral("dataScope"));
        if (!s)
            continue;
        const QString v = s->value().toString().trimmed();
        if (v.isEmpty())
            continue; // (inherited)
        const std::optional<QString> r = datapath::resolveFolder(v, scope);
        if (!r || r->contains(QLatin1Char('`')))
            return QString(kNoDataScope);
        scope = *r;
    }
    return scope;
}

} // namespace feusz
