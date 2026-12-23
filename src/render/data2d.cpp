// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/data2d.h"

#include "core/document.h"
#include "core/expression.h"
#include "core/setting.h"

#include <cmath>

namespace feusz::render {

using Vec = std::vector<double>;

std::shared_ptr<const Dataset2D> data2D(const Document& doc, const Setting* st, bool& unknown) {
    const QString name = st ? st->value().toString() : QString();
    if (name.isEmpty())
        return nullptr;
    const SettingWidgetScope scope(st);
    const auto d = doc.scopedDataset(name);
    if (!expressionEvaluator() &&
        (d ? bool(std::dynamic_pointer_cast<const DerivedDataset>(d)) : !isIdentifier(name))) {
        unknown = true; // computed by Python, or an expression
        return nullptr;
    }
    // Veusz evalDatasetExpression(dimensions=2): a 2D dataset (or an
    // n-dimensional one of 2 dimensions), or the values of an expression
    QStringList log;
    auto out = std::dynamic_pointer_cast<const Dataset2D>(Dataset2DExpression(name).compute(doc, log));
    return out && out->rowCount() > 0 ? out : nullptr;
}

bool isLinearImage(const Dataset2D& d) {
    return !d.xAxis().edge && !d.xAxis().cent && !d.yAxis().edge && !d.yAxis().cent;
}

Vec pixelEdges(const Dataset2D::Axis& a, qsizetype n, const std::function<Vec(const Vec&)>& scale) {
    auto scaled = [&](const Vec& v) { return scale ? scale(v) : v; };
    if (a.edge)
        return scaled(*a.edge);
    if (a.cent) {
        // fromcentres()
        const Vec c = scaled(*a.cent);
        if (c.empty())
            return {};
        if (c.size() == 1)
            return c[0] != 0 ? Vec{0.0, c[0] * 2} : Vec{0.0, 1.0};
        Vec e{c[0] - 0.5 * (c[1] - c[0])};
        for (size_t i = 0; i + 1 < c.size(); ++i)
            e.push_back(0.5 * (c[i] + c[i + 1]));
        e.push_back(c.back() + 0.5 * (c.back() - c[c.size() - 2]));
        return e;
    }
    // numpy linspace(r0, r1, n + 1)
    const auto [r0, r1] = a.range ? *a.range : std::pair{0.0, 1.0};
    Vec e(size_t(n) + 1);
    const double step = n > 0 ? (r1 - r0) / double(n) : 0.0;
    for (qsizetype i = 0; i <= n; ++i)
        e[size_t(i)] = r0 + double(i) * step;
    if (n > 0)
        e.back() = r1;
    return scaled(e);
}

std::pair<double, double> edgeRange(const Dataset2D::Axis& a, qsizetype n) {
    const Vec e = pixelEdges(a, n);
    if (e.empty())
        return {std::nan(""), std::nan("")};
    return {e.front(), e.back()};
}

std::pair<double, double> positiveRange(const Dataset2D::Axis& a, qsizetype n) {
    double lo = std::nan(""), hi = lo;
    for (const Vec& vals : {pixelEdges(a, n), pixelCentres(a, n)})
        for (double v : vals)
            if (std::isfinite(v) && v > 0) {
                lo = std::isnan(lo) ? v : std::min(lo, v);
                hi = std::isnan(hi) ? v : std::max(hi, v);
            }
    return {lo, hi};
}

Vec pixelCentres(const Dataset2D::Axis& a, qsizetype n) {
    if (a.cent)
        return *a.cent;
    Vec out;
    if (a.edge) {
        for (size_t i = 0; i + 1 < a.edge->size(); ++i)
            out.push_back(0.5 * ((*a.edge)[i] + (*a.edge)[i + 1]));
        return out;
    }
    const auto [r0, r1] = a.range ? *a.range : std::pair{0.0, 1.0};
    for (qsizetype i = 0; i < n; ++i)
        out.push_back((double(i) + 0.5) * ((r1 - r0) / double(n)) + r0);
    return out;
}

} // namespace feusz::render
