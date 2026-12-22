// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/plotters.h"

#include "render/style.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/expression.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"

#include <cmath>

namespace feusz::render {

bool isPlotter(const Widget& w) {
    static const QStringList plotters = {
        QStringLiteral("bar"),       QStringLiteral("boxplot"),    QStringLiteral("contour"),
        QStringLiteral("covariance"), QStringLiteral("fit"),       QStringLiteral("function"),
        QStringLiteral("function3d"), QStringLiteral("histo"),     QStringLiteral("image"),
        QStringLiteral("implicit"),
        QStringLiteral("point3d"),   QStringLiteral("surface3d"),  QStringLiteral("vectorfield"),
        QStringLiteral("volume3d"),  QStringLiteral("xy")};
    return plotters.contains(w.typeName());
}

bool isAxisWidget(const Widget& w) {
    const QString t = w.typeName();
    return t == QLatin1String("axis") || t == QLatin1String("axis-broken") ||
           t == QLatin1String("axis-function");
}

const Widget* lookupAxis(const Widget& plotter, const QString& name) {
    for (const Widget* w = plotter.parent(); w; w = w->parent())
        for (const auto& c : w->children())
            if (c->name() == name && isAxisWidget(*c))
                return c.get();
    return nullptr;
}

QStringList plotterAxes(const Widget& plotter) {
    QStringList out;
    for (const char* n : {"xAxis", "yAxis"}) {
        const QString name = QLatin1String(n);
        if (plotter.settings().setting(name))
            out << settingString(plotter.settings(), name);
    }
    return out;
}

std::vector<std::pair<QString, QString>> affectedAxes(const Widget& p) {
    const SettingsGroup& s = p.settings();
    const QString x = settingString(s, QStringLiteral("xAxis"), QStringLiteral("x"));
    const QString y = settingString(s, QStringLiteral("yAxis"), QStringLiteral("y"));
    const QString t = p.typeName();
    if (t == QLatin1String("function")) { // (a fit's are its data's, as others')
        if (settingString(s, QStringLiteral("variable"), QStringLiteral("x")) == QLatin1String("x"))
            return {{y, QStringLiteral("both")}};
        return {{x, QStringLiteral("both")}};
    }
    if (t == QLatin1String("histo")) {
        if (settingString(s, QStringLiteral("direction"), QStringLiteral("vertical")) ==
            QLatin1String("vertical"))
            return {{x, QStringLiteral("bins")}, {y, QStringLiteral("cts")}};
        return {{x, QStringLiteral("cts")}, {y, QStringLiteral("bins")}};
    }
    if (t == QLatin1String("covariance") || t.endsWith(QLatin1String("3d")))
        return {}; // drawn in their own coordinates
    if (t == QLatin1String("implicit"))
        return {}; // (Feusz) drawn over the axes' ranges, as a function
    return {{x, QStringLiteral("sx")}, {y, QStringLiteral("sy")}};
}

std::vector<std::pair<QString, QString>> requiredAxes(const Widget& p) {
    // Veusz FunctionPlotter.requiresAxisRange(), also a fit's
    if (p.typeName() != QLatin1String("function") && p.typeName() != QLatin1String("fit"))
        return {};
    const SettingsGroup& s = p.settings();
    if (settingString(s, QStringLiteral("variable"), QStringLiteral("x")) == QLatin1String("x"))
        return {{QStringLiteral("both"), settingString(s, QStringLiteral("xAxis"), QStringLiteral("x"))}};
    return {{QStringLiteral("both"), settingString(s, QStringLiteral("yAxis"), QStringLiteral("y"))}};
}

namespace {

using Values = PlotData;

} // namespace

std::pair<std::vector<double>, std::vector<double>> PlotData::pointRanges() const {
    std::vector<double> lo = data, hi = data;
    for (size_t i = 0; i < data.size(); ++i) {
        if (serr && i < serr->size()) {
            lo[i] -= (*serr)[i];
            hi[i] += (*serr)[i];
        }
        if (nerr && i < nerr->size())
            lo[i] += (*nerr)[i];
        if (perr && i < perr->size())
            hi[i] += (*perr)[i];
    }
    return {lo, hi};
}

bool PlotData::invalid(size_t i) const {
    if (!std::isfinite(data[i]))
        return true;
    for (const auto* e : {&serr, &nerr, &perr})
        if (*e && i < (*e)->size() && !std::isfinite((**e)[i]))
            return true;
    return false;
}

PlotData PlotData::slice(size_t from, size_t to) const {
    auto cut = [&](const std::vector<double>& v) {
        const size_t a = std::min(from, v.size()), b = std::min(to, v.size());
        return std::vector<double>(v.begin() + a, v.begin() + b);
    };
    PlotData out;
    out.data = cut(data);
    if (serr)
        out.serr = cut(*serr);
    if (nerr)
        out.nerr = cut(*nerr);
    if (perr)
        out.perr = cut(*perr);
    return out;
}

PlotData PlotData::select(const std::vector<size_t>& rows) const {
    auto pick = [&](const std::vector<double>& v) {
        std::vector<double> o;
        for (size_t r : rows)
            if (r < v.size())
                o.push_back(v[r]);
        return o;
    };
    PlotData out;
    out.data = pick(data);
    if (serr)
        out.serr = pick(*serr);
    if (nerr)
        out.nerr = pick(*nerr);
    if (perr)
        out.perr = pick(*perr);
    return out;
}

// Veusz DatasetExtended.getData() for 1D numbers. `unknown` is set if
// an expression could not be evaluated (no Python in this build).
std::optional<PlotData> plotData(const Document& doc, const Setting* st, bool& unknown) {
    if (!st)
        return std::nullopt;
    const SettingWidgetScope scope(st);
    const QVariant v = st->value();
    if (v.typeId() == QMetaType::QString) {
        const QString expr = v.toString();
        if (expr.isEmpty())
            return std::nullopt;
        if (!expressionEvaluator() &&
            std::dynamic_pointer_cast<const DerivedDataset>(doc.scopedDataset(expr))) {
            unknown = true; // computed by Python
            return std::nullopt;
        }
        QStringList log;
        if (const auto d1 = evaluateDataset1D(doc, expr, log))
            return Values{d1->data(), d1->serr(), d1->nerr(), d1->perr()};
        // without Python, expressions, the datasets computed from them
        // and those of statements not run (plugins) are unknown
        if (!expressionEvaluator() && (!isIdentifier(expr) || doc.scopedDataset(expr) ||
                                       !doc.preservedStatements().isEmpty()))
            unknown = true;
        return std::nullopt;
    }
    Values out;
    for (const QVariant& x : sequenceItems(v))
        out.data.push_back(x.toDouble());
    return out;
}

namespace {

bool settingEmptyImpl(const Setting* st) {
    if (!st)
        return true;
    const QVariant v = st->value();
    return v.typeId() == QMetaType::QString ? v.toString().isEmpty() : sequenceItems(v).isEmpty();
}

// Veusz Dataset1D.updateRangeAuto()
void updateRangeAuto(const Values& d, std::array<double, 2>& range, bool noneg) {
    const size_t n = d.data.size();
    Column pos = d.data, neg = d.data;
    for (size_t i = 0; i < n; ++i) {
        if (d.serr && i < d.serr->size()) {
            pos[i] += (*d.serr)[i];
            neg[i] -= (*d.serr)[i];
        }
        if (d.perr && i < d.perr->size())
            pos[i] += (*d.perr)[i];
        if (d.nerr && i < d.nerr->size())
            neg[i] += (*d.nerr)[i];
    }
    for (const Column* col : std::initializer_list<const Column*>{&d.data, &pos, &neg}) {
        double lo = INFINITY, hi = -INFINITY;
        bool any = false;
        for (double x : *col) {
            if (noneg && !(x > 0))
                continue;
            any = true; // numpy nanmin ignores NaN
            // (Feusz: and infinities, which would stretch the axis to
            // its limit of 1e100 and flatten the finite data)
            if (std::isfinite(x)) {
                lo = std::min(lo, x);
                hi = std::max(hi, x);
            }
        }
        if (any && lo <= hi) {
            range[0] = std::min(range[0], lo);
            range[1] = std::max(range[1], hi);
        }
    }
}

} // namespace

bool settingEmpty(const Setting* st) { return settingEmptyImpl(st); }

bool settingNamesDates(const Document& doc, const Setting* st) {
    if (!st || st->value().typeId() != QMetaType::QString)
        return false;
    const SettingWidgetScope scope(st);
    const auto d = doc.scopedDataset(st->value().toString());
    return d && d->dataType() == QLatin1String("date");
}

bool plotterRange(const Document& doc, const Widget& p, const QString& dep, bool logAxis,
                  std::array<double, 2>& range) {
    const QString t = p.typeName();
    if (t == QLatin1String("xy")) {
        // Veusz PointPlotter.getRange()
        const QString own = dep == QLatin1String("sx") ? QStringLiteral("xData") : QStringLiteral("yData");
        const QString other = dep == QLatin1String("sx") ? QStringLiteral("yData") : QStringLiteral("xData");
        const Setting* st = p.settings().setting(own);
        bool unknown = false;
        const auto data = plotData(doc, st, unknown);
        if (data && !data->data.empty()) {
            updateRangeAuto(*data, range, logAxis);
        } else if (settingEmpty(st)) {
            // no data: the other coordinate is plotted against its index
            const auto o = plotData(doc, p.settings().setting(other), unknown);
            if (o && !o->data.empty()) {
                range[0] = std::min(range[0], 1.0);
                range[1] = std::max(range[1], double(o->data.size()));
            }
        }
        return !unknown;
    }
    if (t == QLatin1String("fit")) {
        // Veusz Fit.getRange(): the range of the data and its errors
        bool unknown = false;
        const auto data = plotData(
            doc, p.settings().setting(dep == QLatin1String("sx") ? QStringLiteral("xData")
                                                                 : QStringLiteral("yData")),
            unknown);
        if (data && !data->data.empty()) {
            // (numpy min() and max() are nan if a value is; Python min()
            // and max() then keep the range)
            const auto [lo, hi] = data->pointRanges();
            // (Feusz: infinities are left out, as for other plotters)
            double mn = INFINITY, mx = -INFINITY;
            for (size_t i = 0; i < lo.size(); ++i) {
                if (std::isinf(lo[i]) || std::isinf(hi[i]))
                    continue;
                mn = std::isnan(mn) || std::isnan(lo[i]) ? NAN : std::min(mn, lo[i]);
                mx = std::isnan(mx) || std::isnan(hi[i]) ? NAN : std::max(mx, hi[i]);
            }
            if (std::isfinite(mn))
                range[0] = std::min(range[0], mn);
            if (std::isfinite(mx))
                range[1] = std::max(range[1], mx);
        }
        return !unknown;
    }
    return false;
}

std::optional<std::vector<PlotData>> namedDatasets(const Document& doc, const Widget& w,
                                                   const QString& setting) {
    const Setting* st = w.settings().setting(setting);
    QStringList names;
    if (st) {
        const QVariant v = st->value();
        QVariantList items;
        if (v.typeId() == QMetaType::QString)
            names << v.toString();
        else if (pySequence(v, &items))
            for (const QVariant& n : items)
                names << n.toString();
    }
    std::vector<PlotData> out;
    const ExpressionWidgetScope scope(w);
    for (const QString& name : names) {
        const auto d = doc.scopedDataset(name);
        if (!d)
            continue;
        if (!expressionEvaluator() && std::dynamic_pointer_cast<const DerivedDataset>(d))
            return std::nullopt;
        const auto e = doc.scopedEvaluated(name);
        const auto* d1 = dynamic_cast<const Dataset1D*>(e.get());
        if (!d1 || e->dataType() != QLatin1String("numeric") || e->dimensions() != 1)
            continue;
        out.push_back(PlotData{d1->data(), d1->serr(), d1->nerr(), d1->perr()});
    }
    return out;
}

} // namespace feusz::render
