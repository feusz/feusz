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

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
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
std::vector<ContourLine> joinLines(const std::vector<ContourLine>& lines, double tolerance) {
    // the lines' ends by their place, in squares of the tolerance
    using Key = std::pair<qint64, qint64>;
    const auto key = [tolerance](const QPointF& p) {
        return Key{qint64(std::floor(p.x() / tolerance)), qint64(std::floor(p.y() / tolerance))};
    };
    std::multimap<Key, size_t> ends;
    for (size_t i = 0; i < lines.size(); ++i)
        if (!lines[i].empty()) {
            ends.emplace(key(lines[i].front()), i);
            ends.emplace(key(lines[i].back()), i);
        }
    std::vector<bool> used(lines.size(), false);
    const auto near = [tolerance](const QPointF& a, const QPointF& b) {
        return std::abs(a.x() - b.x()) < tolerance && std::abs(a.y() - b.y()) < tolerance;
    };
    // a line not used yet that ends at `p`
    const auto lineAt = [&](const QPointF& p) -> std::optional<size_t> {
        const Key k = key(p);
        for (qint64 dx = -1; dx <= 1; ++dx)
            for (qint64 dy = -1; dy <= 1; ++dy) {
                const auto [from, to] = ends.equal_range({k.first + dx, k.second + dy});
                for (auto it = from; it != to; ++it)
                    if (const ContourLine& l = lines[it->second];
                        !used[it->second] && (near(l.front(), p) || near(l.back(), p)))
                        return it->second;
            }
        return std::nullopt;
    };
    std::vector<ContourLine> out;
    for (size_t a = 0; a < lines.size(); ++a) {
        if (used[a] || lines[a].empty())
            continue;
        used[a] = true;
        std::deque<QPointF> line(lines[a].begin(), lines[a].end());
        while (const auto b = lineAt(line.back())) {
            used[*b] = true;
            const ContourLine& o = lines[*b];
            if (near(o.front(), line.back()))
                line.insert(line.end(), o.begin() + 1, o.end());
            else
                line.insert(line.end(), o.rbegin() + 1, o.rend());
        }
        while (const auto b = lineAt(line.front())) {
            used[*b] = true;
            const ContourLine& o = lines[*b];
            if (near(o.back(), line.front()))
                line.insert(line.begin(), o.begin(), o.end() - 1);
            else
                line.insert(line.begin(), o.rbegin(), o.rend() - 1);
        }
        out.emplace_back(line.begin(), line.end());
    }
    return out;
}

} // namespace

QString drawImplicit(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                     const QRectF& bounds) {
    const SettingsGroup& s = w.settings();
    const QString expr = settingString(s, QStringLiteral("function"));
    if (expr.trimmed().isEmpty())
        return {};
    if (!expressionEvaluator())
        return QStringLiteral("implicit (needs Python)");
    const Document& doc = ctx.document();

    // where the axes are, which may be a part of the graph
    xa.updateLocation(bounds);
    ya.updateLocation(bounds);
    const QRectF posn(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));
    if (!(posn.width() > 0 && posn.height() > 0))
        return {};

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
        int sub = 1 << std::clamp(int(settingNumber(s, QStringLiteral("depth"), 3)), 1, 6);
        const size_t nx = xs.size() - 1, ny = ys.size() - 1; // cells
        std::vector<bool> known(nx * ny, false);
        std::vector<size_t> cells;
        for (size_t j = 0; j < ny; ++j)
            for (size_t i = 0; i < nx; ++i) {
                const size_t k = j * (nx + 1) + i;
                const double c[4] = {(*values)[k], (*values)[k + 1], (*values)[k + nx + 1],
                                     (*values)[k + nx + 2]};
                if (!std::all_of(std::begin(c), std::end(c),
                                 [](double v) { return std::isfinite(v); }))
                    continue;
                const auto [lo, hi] = std::minmax_element(std::begin(c), std::end(c));
                if (*lo <= 0 && *hi >= 0) {
                    known[j * nx + i] = true;
                    cells.push_back(j * nx + i);
                }
            }
        // (a limit for functions that cross most cells of a large grid)
        constexpr size_t maxPoints = 20000000, pointsAtOnce = 500000;
        const auto pointsOf = [](int n) { return size_t(n + 1) * size_t(n + 1); };
        while (sub > 1 && cells.size() * pointsOf(sub) > maxPoints)
            sub /= 2;
        const size_t n = size_t(sub) + 1, per = pointsOf(sub);
        std::vector<ContourLine> pieces;
        for (size_t done = 0; done < cells.size();) {
            if (cancelRequested())
                return {};
            const size_t end = std::min(cells.size(), done + std::max<size_t>(1, pointsAtOnce / per));
            Vec qx, qy;
            const auto place = [sub](const Vec& at, size_t cell, size_t a) {
                return at[cell] + (at[cell + 1] - at[cell]) * double(a) / sub;
            };
            for (size_t c = done; c < end; ++c)
                for (size_t b = 0; b < n; ++b)
                    for (size_t a = 0; a < n; ++a) {
                        qx.push_back(place(xs, cells[c] % nx, a));
                        qy.push_back(place(ys, cells[c] / nx, b));
                    }
            const auto fine = evaluateAt(doc, expr, xa, ya, qx, qy);
            if (!fine)
                return QStringLiteral("implicit (cannot be evaluated)");
            for (size_t c = done; c < end; ++c) {
                const size_t i = cells[c] % nx, j = cells[c] / nx;
                Vec cx(n), cy(n);
                for (size_t a = 0; a < n; ++a) {
                    cx[a] = place(xs, i, a);
                    cy[a] = place(ys, j, a);
                }
                const Vec cell(fine->begin() + std::ptrdiff_t((c - done) * per),
                               fine->begin() + std::ptrdiff_t((c - done + 1) * per));
                for (ContourLine& l : zeroLines(cx, cy, cell))
                    pieces.push_back(std::move(l));
                // where the curve leaves through a side, it goes on in the
                // cell there, whose corners may not tell
                const auto follow = [&](size_t first, size_t step, size_t neighbour) {
                    for (size_t a = 0; a + 1 < n; ++a) {
                        const double v0 = cell[first + a * step], v1 = cell[first + (a + 1) * step];
                        if (std::isfinite(v0) && std::isfinite(v1) && (v0 > 0) != (v1 > 0) &&
                            !known[neighbour]) {
                            known[neighbour] = true;
                            cells.push_back(neighbour);
                        }
                    }
                };
                if (j > 0)
                    follow(0, 1, (j - 1) * nx + i);
                if (j + 1 < ny)
                    follow((n - 1) * n, 1, (j + 1) * nx + i);
                if (i > 0)
                    follow(0, n, j * nx + i - 1);
                if (i + 1 < nx)
                    follow(n - 1, n, j * nx + i + 1);
            }
            done = end;
        }
        lines = joinLines(pieces, 1e-6 * std::max(1., std::max(posn.width(), posn.height())));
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
