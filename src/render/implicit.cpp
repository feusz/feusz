// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/implicit.h"

#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/clip.h"
#include "render/contourtrace.h"
#include "render/style.h"

#include <QHash>
#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    if (!g)
        throw Error(QStringLiteral("No settings group '%1'").arg(name));
    return *g;
}

// F at the page points (px[k], py[k]); nullopt if it cannot be evaluated
std::optional<Vec> evaluateAt(const Document& doc, const QString& expr, Axis& xa, Axis& ya,
                              const Vec& px, const Vec& py) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator || px.empty())
        return std::nullopt;
    QStringList log;
    try {
        Vec out = evaluator->evaluateGrid(doc, expr,
                                          {{QStringLiteral("x"), xa.plotterToData(px)},
                                           {QStringLiteral("y"), ya.plotterToData(py)}},
                                          1, int(px.size()), log);
        if (out.size() != px.size())
            return std::nullopt;
        return out;
    } catch (const Error&) {
        return std::nullopt;
    }
}

// the zero lines of a grid of values (z[j][i] at (xs[i], ys[j]))
std::vector<ContourLine> zeroLines(const Vec& xs, const Vec& ys, const Vec& values) {
    std::vector<std::vector<double>> z(ys.size(), Vec(xs.size()));
    for (size_t j = 0; j < ys.size(); ++j)
        for (size_t i = 0; i < xs.size(); ++i)
            z[j][i] = values[j * xs.size() + i];
    return ContourTracer(xs, ys, z).lines(0);
}

// lines whose ends meet, joined into one (the pieces of neighbouring
// cells)
std::vector<ContourLine> joinLines(std::vector<ContourLine> lines, double tolerance) {
    const auto key = [tolerance](const QPointF& p) {
        return std::pair<qint64, qint64>{qint64(std::llround(p.x() / tolerance)),
                                         qint64(std::llround(p.y() / tolerance))};
    };
    std::vector<bool> used(lines.size(), false);
    std::vector<ContourLine> out;
    for (size_t a = 0; a < lines.size(); ++a) {
        if (used[a] || lines[a].empty())
            continue;
        used[a] = true;
        ContourLine line = std::move(lines[a]);
        bool grew = true;
        while (grew) {
            grew = false;
            for (size_t b = 0; b < lines.size(); ++b) {
                if (used[b] || lines[b].empty())
                    continue;
                ContourLine& o = lines[b];
                if (key(o.front()) == key(line.back())) {
                    line.insert(line.end(), o.begin() + 1, o.end());
                } else if (key(o.back()) == key(line.back())) {
                    line.insert(line.end(), o.rbegin() + 1, o.rend());
                } else if (key(o.back()) == key(line.front())) {
                    line.insert(line.begin(), o.begin(), o.end() - 1);
                } else if (key(o.front()) == key(line.front())) {
                    line.insert(line.begin(), o.rbegin(), o.rend() - 1);
                } else {
                    continue;
                }
                used[b] = true;
                grew = true;
            }
        }
        out.push_back(std::move(line));
    }
    return out;
}

} // namespace

QString drawImplicit(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                     const QRectF& posn) {
    const SettingsGroup& s = w.settings();
    const QString expr = settingString(s, QStringLiteral("function"));
    if (expr.trimmed().isEmpty())
        return {};
    if (!expressionEvaluator())
        return QStringLiteral("implicit (needs Python)");
    const Document& doc = ctx.document();

    // the grid, on the page (so evenly spaced on log axes too)
    const int steps = std::clamp(int(settingNumber(s, QStringLiteral("steps"), 100)), 3, 2000);
    Vec xs(size_t(steps) + 1), ys(size_t(steps) + 1);
    for (int i = 0; i <= steps; ++i) {
        xs[size_t(i)] = posn.left() + posn.width() * i / steps;
        ys[size_t(i)] = posn.top() + posn.height() * i / steps;
    }
    Vec px, py;
    for (double y : ys)
        for (double x : xs) {
            px.push_back(x);
            py.push_back(y);
        }
    const auto values = evaluateAt(doc, expr, xa, ya, px, py);
    if (!values)
        return QStringLiteral("implicit (cannot be evaluated)");

    std::vector<ContourLine> lines;
    if (settingString(s, QStringLiteral("precision"), QStringLiteral("grid")) ==
        QLatin1String("quadtree")) {
        // the cells the curve crosses (a sign change at their corners),
        // each traced again on a finer grid of its own; the pieces meet
        // on the cells' shared edges
        const int sub = 1 << std::clamp(int(settingNumber(s, QStringLiteral("depth"), 3)), 1, 6);
        const size_t nx = xs.size();
        std::vector<std::pair<size_t, size_t>> cells;
        for (size_t j = 0; j + 1 < ys.size(); ++j)
            for (size_t i = 0; i + 1 < nx; ++i) {
                const double c[4] = {(*values)[j * nx + i], (*values)[j * nx + i + 1],
                                     (*values)[(j + 1) * nx + i], (*values)[(j + 1) * nx + i + 1]};
                if (!std::all_of(std::begin(c), std::end(c),
                                 [](double v) { return std::isfinite(v); }))
                    continue;
                const auto [lo, hi] = std::minmax_element(std::begin(c), std::end(c));
                if (*lo <= 0 && *hi >= 0)
                    cells.emplace_back(i, j);
            }
        Vec qx, qy;
        const size_t per = size_t(sub + 1) * size_t(sub + 1);
        for (const auto& [i, j] : cells)
            for (int b = 0; b <= sub; ++b)
                for (int a = 0; a <= sub; ++a) {
                    qx.push_back(xs[i] + (xs[i + 1] - xs[i]) * a / sub);
                    qy.push_back(ys[j] + (ys[j + 1] - ys[j]) * b / sub);
                }
        const auto fine = evaluateAt(doc, expr, xa, ya, qx, qy);
        if (!cells.empty() && !fine)
            return QStringLiteral("implicit (cannot be evaluated)");
        std::vector<ContourLine> pieces;
        for (size_t c = 0; c < cells.size(); ++c) {
            const auto [i, j] = cells[c];
            Vec cx(size_t(sub) + 1), cy(size_t(sub) + 1);
            for (int a = 0; a <= sub; ++a) {
                cx[size_t(a)] = xs[i] + (xs[i + 1] - xs[i]) * a / sub;
                cy[size_t(a)] = ys[j] + (ys[j + 1] - ys[j]) * a / sub;
            }
            const Vec cell(fine->begin() + std::ptrdiff_t(c * per),
                           fine->begin() + std::ptrdiff_t((c + 1) * per));
            for (ContourLine& l : zeroLines(cx, cy, cell))
                pieces.push_back(std::move(l));
        }
        lines = joinLines(std::move(pieces),
                          1e-6 * std::max(1., std::max(posn.width(), posn.height())));
    } else {
        lines = zeroLines(xs, ys, *values);
    }

    const SettingsGroup& line = group(w, QStringLiteral("Line"));
    if (settingBool(line, QStringLiteral("hide")))
        return {};
    const auto pen = ctx.stroke(line, true);
    if (!pen)
        return {};
    const double lw = pen->width;
    const QRectF clip = posn.adjusted(-lw, -lw, lw, lw);
    for (const ContourLine& l : lines) {
        QPolygonF pts;
        for (const QPointF& p : l)
            pts << p;
        for (const QPolygonF& part : clipPolyline(clip, pts)) {
            QPainterPath path;
            path.addPolygon(part);
            out.strokePath(path, *pen);
        }
    }
    return {};
}

} // namespace feusz::render
