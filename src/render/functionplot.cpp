// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/functionplot.h"

#include "render/axis.h"
#include "render/clip.h"
#include "render/fit.h"
#include "render/picker.h"
#include "render/plotters.h"
#include "render/style.h"

#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/parts.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

QString variableOf(const Widget& f) {
    return settingString(f.settings(), QStringLiteral("variable"), QStringLiteral("x"));
}

// numpy.arange(start, stop, step); nullopt where numpy raises
std::optional<Vec> arange(double start, double stop, double step) {
    const double len = std::ceil((stop - start) / step);
    if (!std::isfinite(len) || len > 1e7)
        return std::nullopt;
    Vec v(len > 0 ? size_t(len) : 0);
    // numpy fills from the first two values
    const double delta = (start + step) - start;
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = start + double(i) * delta;
    return v;
}

// The function's values at `points`; nullopt if it cannot be evaluated
std::optional<Vec> evaluate(const Document& doc, const Widget& f, const Vec& points) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        return std::nullopt;
    QStringList log;
    try {
        // Veusz Fit.initEnviron(): the fit's parameters
        std::vector<std::pair<QString, double>> constants;
        if (f.typeName() == QLatin1String("fit"))
            if (const Setting* v = f.settings().setting(QStringLiteral("values")))
                for (const auto& [name, value] : v->value().toMap().asKeyValueRange())
                    constants.emplace_back(name, value.toDouble());
        const QString expr =
            settingString(f.settings(), QStringLiteral("function"), QStringLiteral("x"));
        // (Veusz #362) datasets of one value, unless a parameter is so named
        for (auto& c : scalarDatasetConstants(doc, expr))
            if (std::none_of(constants.begin(), constants.end(),
                             [&](const auto& k) { return k.first == c.first; }) &&
                c.first != variableOf(f))
                constants.push_back(std::move(c));
        Vec out = evaluator->evaluateFunction(doc, expr, variableOf(f), points, log, constants);
        if (out.size() != points.size())
            return std::nullopt;
        return out;
    } catch (const Error&) {
        return std::nullopt;
    }
}

// The lowest and highest value of the variable that are drawn: as the
// settings say, else as the function of the document plotted. Throws
// feusz::Error if this is not known.
DomainRange limitsOf(const Document& doc, const Widget& f) {
    const SettingsGroup& s = f.settings();
    DomainRange out{floatOrAuto(s, QStringLiteral("min")), floatOrAuto(s, QStringLiteral("max"))};
    if ((out.min && out.max) || f.typeName() != QLatin1String("function"))
        return out;
    if (const Function* fn = functionNamed(
            doc, settingString(s, QStringLiteral("function"), QStringLiteral("x")));
        fn && fn->over.size() == 1) {
        const DomainRange d = functionDomain(doc, *fn, fn->over.first());
        if (!out.min)
            out.min = d.min;
        if (!out.max)
            out.max = d.max;
    }
    return out;
}

// The points (x, y) of a curve, at evenly spaced values of t (0 to 1 unless
// something else is said)
struct Curve {
    Vec t, x, y;
};
Curve curveOf(const Document& doc, const Widget& f) {
    const SettingsGroup& s = f.settings();
    const DomainRange limits = limitsOf(doc, f);
    const double from = limits.min.value_or(0), to = limits.max.value_or(1);
    const int steps = std::max(2, int(settingNumber(s, QStringLiteral("steps"), 50)));
    Curve out;
    for (int i = 0; i < steps; ++i)
        out.t.push_back(i + 1 == steps ? to : from + (to - from) * i / (steps - 1));
    QStringList log;
    auto points = expressionEvaluator()->evaluatePoints(
        doc, settingString(s, QStringLiteral("function")), {{QStringLiteral("t"), out.t}}, 2, log);
    out.x = std::move(points.at(0));
    out.y = std::move(points.at(1));
    return out;
}

// Veusz FunctionPlotter._plotLine(): broken where points are far off the
// page or jump by more than 3/4 of the bounds
void plotLine(DisplayList& out, const Vec& px, const Vec& py, const QRectF& clip,
              const QRectF& posn, const Stroke& pen) {
    const double lw = pen.width;
    const QRectF lineClip = clip.adjusted(-lw, -lw, lw, lw);
    auto flush = [&](const QPolygonF& pts) {
        for (const QPolygonF& part : clipPolyline(lineClip, pts)) {
            QPainterPath p;
            p.addPolygon(part);
            out.strokePath(p, pen);
        }
    };
    const double maxdx = posn.width() * 3 / 4, maxdy = posn.height() * 3 / 4;
    QPolygonF pts;
    double lastx = -65536, lasty = -65536;
    for (size_t i = 0; i < px.size(); ++i) {
        const double x = px[i], y = py[i];
        if (x < -32767 || y < -32767 || x > 32767 || y > 32767) {
            if (pts.size() >= 2) {
                flush(pts);
                pts.clear();
            }
        } else if (std::abs(x - lastx) < maxdx && std::abs(y - lasty) < maxdy) {
            pts << QPointF(x, y);
        } else {
            if (pts.size() >= 2)
                flush(pts);
            pts.clear();
            pts << QPointF(x, y);
        }
        lastx = x;
        lasty = y;
    }
    if (pts.size() >= 2)
        flush(pts);
}

QRectF axesBounds(const Axis& xa, const Axis& ya) {
    return QRectF(
        QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
        QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));
}

QString drawCurve(const Context& ctx, DisplayList& out, const Widget& f, Axis& xa, Axis& ya,
                  PickSet* pick) {
    Curve c;
    try {
        c = curveOf(ctx.document(), f);
    } catch (const Error& e) {
        return QStringLiteral("function (%1)").arg(e.message());
    }
    const Vec px = xa.dataToPlotter(c.x), py = ya.dataToPlotter(c.y);
    if (pick) {
        const SettingsGroup& s = f.settings();
        pick->path = f.path();
        pick->xlabel = settingString(s, QStringLiteral("xAxis"), QStringLiteral("x"));
        pick->ylabel = settingString(s, QStringLiteral("yAxis"), QStringLiteral("y"));
        pick->x = c.x;
        pick->y = c.y;
        pick->px = px;
        pick->py = py;
    }
    const SettingsGroup& line = group(f, QStringLiteral("Line"));
    if (settingBool(line, QStringLiteral("hide")))
        return {};
    if (const auto pen = ctx.stroke(line, true)) {
        const QRectF clip = axesBounds(xa, ya);
        QPainterPath clipPath;
        clipPath.addRect(clip);
        out.beginClip(clipPath);
        // (a curve may cross the page between two points: nothing is a
        // jump but what is not finite)
        Vec x, y;
        const auto run = [&] {
            QPolygonF pts;
            for (size_t i = 0; i < x.size(); ++i)
                pts << QPointF(x[i], y[i]);
            const double lw = pen->width;
            for (const QPolygonF& part : clipPolyline(clip.adjusted(-lw, -lw, lw, lw), pts)) {
                QPainterPath p;
                p.addPolygon(part);
                out.strokePath(p, *pen);
            }
            x.clear();
            y.clear();
        };
        for (size_t i = 0; i < px.size(); ++i) {
            if (std::isfinite(px[i]) && std::isfinite(py[i])) {
                x.push_back(px[i]);
                y.push_back(py[i]);
            } else {
                run();
            }
        }
        run();
        out.endClip();
    }
    return {};
}

} // namespace

bool curveRange(const Document& doc, const Widget& f, const QString& dep, bool logAxis,
                std::array<double, 2>& range) {
    if (settingString(f.settings(), QStringLiteral("function")).trimmed().isEmpty())
        return true;
    if (!expressionEvaluator())
        return false;
    try {
        const Curve c = curveOf(doc, f);
        for (double v : dep == QLatin1String("sx") ? c.x : c.y)
            if (std::isfinite(v) && (!logAxis || v > 0)) {
                range[0] = std::min(range[0], v);
                range[1] = std::max(range[1], v);
            }
    } catch (const Error&) {
        // (said when it is drawn)
    }
    return true;
}

bool functionRange(const Document& doc, const Widget& f, Axis& varAxis, bool logAxis,
                   std::array<double, 2>& range) {
    const SettingsGroup& s = f.settings();
    if (settingString(s, QStringLiteral("function"), QStringLiteral("x")).trimmed().isEmpty())
        return true;
    if (!expressionEvaluator())
        return false;
    std::array<double, 2> var = varAxis.plottedRange();
    DomainRange limits;
    try {
        limits = limitsOf(doc, f);
    } catch (const Error&) {
        return true;
    }
    // (a function's own domain; Veusz takes the settings as they are, also
    // on an axis that runs backwards)
    const bool own = !floatOrAuto(s, QStringLiteral("min")) &&
                     !floatOrAuto(s, QStringLiteral("max")) && (limits.min || limits.max);
    if (own && var[0] > var[1])
        std::swap(var[0], var[1]);
    if (limits.min)
        var[0] = std::max(*limits.min, var[0]);
    if (limits.max)
        var[1] = std::min(*limits.max, var[1]);
    if (own && var[0] > var[1])
        return true; // (a function drawn beside the page)
    if (var[0] == var[1])
        return true;
    std::optional<Vec> points;
    if (varAxis.log()) {
        const double l1 = std::log(var[1]), l2 = std::log(var[0]);
        const double delta = (l2 - l1) / 20.;
        points = arange(l1, l2 + delta, delta);
        if (points)
            for (double& p : *points)
                p = std::exp(p);
    } else {
        const double delta = (var[1] - var[0]) / 20.;
        points = arange(var[0], var[1] + delta, delta);
    }
    if (!points)
        return true;
    const auto vals = evaluate(doc, f, *points);
    if (!vals)
        return true;
    for (double v : *vals) {
        if (!std::isfinite(v) || (logAxis && v <= 0))
            continue;
        range[0] = std::min(range[0], v);
        range[1] = std::max(range[1], v);
    }
    return true;
}

void drawFunctionKeySymbol(const Context& ctx, DisplayList& out, const Widget& f, double x,
                           double y, double width, double height) {
    const SettingsGroup& line = group(f, QStringLiteral("Line"));
    if (settingBool(line, QStringLiteral("hide")))
        return;
    if (const auto pen = ctx.stroke(line, true)) {
        QPainterPath p;
        p.moveTo(x, y + height / 2);
        p.lineTo(x + width, y + height / 2);
        out.strokePath(p, *pen);
    }
}

QString drawFunction(const Context& ctx, DisplayList& out, const Widget& f, Axis& xa, Axis& ya,
                     const QRectF& posn, PickSet* pick) {
    const SettingsGroup& s = f.settings();
    const QString expr = settingString(s, QStringLiteral("function"), QStringLiteral("x"));
    if (expr.trimmed().isEmpty())
        return {};
    if (!expressionEvaluator())
        return f.typeName() + QStringLiteral(" (needs Python)");

    xa.updateLocation(posn);
    ya.updateLocation(posn);
    if (isParametric(f))
        return drawCurve(ctx, out, f, xa, ya, pick);
    const bool isX = variableOf(f) == QLatin1String("x");
    Axis& a1 = isX ? xa : ya; // the variable's axis
    Axis& a2 = isX ? ya : xa;

    // Veusz getIndependentPoints(): steps evenly spaced on the page
    const int steps = std::max(2, int(settingNumber(s, QStringLiteral("steps"), 50)));
    const double minval = isX ? posn.left() : posn.top();
    const double maxval = isX ? posn.right() : posn.bottom();
    Vec plotpts(static_cast<size_t>(steps));
    for (int i = 0; i < steps; ++i)
        plotpts[size_t(i)] = double(i) * ((maxval - minval) / (steps - 1)) + minval;
    Vec axispts = a1.plotterToData(plotpts);
    auto keep = [&](auto pred) {
        Vec kept;
        for (double v : axispts)
            if (pred(v))
                kept.push_back(v);
        axispts = std::move(kept);
        plotpts = a1.dataToPlotter(axispts);
    };
    DomainRange limits;
    try {
        limits = limitsOf(ctx.document(), f);
    } catch (const Error& e) {
        return QStringLiteral("function (%1)").arg(e.message());
    }
    if (limits.min)
        keep([&](double v) { return v >= *limits.min; });
    if (limits.max)
        keep([&](double v) { return v <= *limits.max; });

    // Veusz calcDependentPoints()
    const auto results = evaluate(ctx.document(), f, axispts);
    if (!results)
        return QStringLiteral("function (cannot be evaluated)");
    const Vec resultpts = a2.dataToPlotter(*results);
    const Vec& px = isX ? plotpts : resultpts;
    const Vec& py = isX ? resultpts : plotpts;
    if (pick) {
        // Veusz _pickable(): labelled by the axes, the function's as
        // "y(x)" (or "x(y)")
        const QString xn = settingString(s, QStringLiteral("xAxis"), QStringLiteral("x"));
        const QString yn = settingString(s, QStringLiteral("yAxis"), QStringLiteral("y"));
        pick->path = f.path();
        pick->xlabel = isX ? xn : xn + QLatin1Char('(') + yn + QLatin1Char(')');
        pick->ylabel = isX ? yn + QLatin1Char('(') + xn + QLatin1Char(')') : yn;
        pick->x = isX ? axispts : *results;
        pick->y = isX ? *results : axispts;
        pick->px = px;
        pick->py = py;
    }

    // Veusz clipAxesBounds()
    const QRectF clip = axesBounds(xa, ya);

    auto fillGroup = [&](bool below) -> const SettingsGroup& {
        return group(f, below ? QStringLiteral("FillBelow") : QStringLiteral("FillAbove"));
    };
    auto filled = [&](bool below) {
        return !settingBool(fillGroup(below), QStringLiteral("hide")) && px.size() >= 2;
    };
    // (Qt draws polygons with undefined points in its own way)
    for (const bool below : {true, false})
        if (filled(below))
            for (size_t i = 0; i < px.size(); ++i)
                if (!std::isfinite(px[i]) || !std::isfinite(py[i]))
                    return QStringLiteral("function (fill with undefined values)");

    QPainterPath clipPath;
    clipPath.addRect(clip);
    out.beginClip(clipPath);

    // Veusz _fillRegion(): to the bottom or top edge of the bounds (left or
    // right for functions of y)
    for (const bool below : {true, false}) {
        if (!filled(below))
            continue;
        QPolygonF pts;
        QPointF end;
        if (isX) {
            const double edge = below ? posn.bottom() : posn.top();
            pts << QPointF(px.front(), edge);
            end = QPointF(px.back(), edge);
        } else {
            const double edge = below ? posn.left() : posn.right();
            pts << QPointF(edge, py.front());
            end = QPointF(edge, py.back());
        }
        for (size_t i = 0; i < px.size(); ++i)
            pts << QPointF(px[i], py[i]);
        pts << end;
        QPainterPath path;
        path.addPolygon(clipPolygon(pts, clip));
        ctx.fillPath(out, fillGroup(below), path, std::nullopt);
    }

    // (Feusz, plan §8.4) a fit's confidence or prediction band (lmfit
    // eval_uncertainty()), from its statistics at its values
    // or, of a function a fit operation makes, from its results
    if (axispts.size() >= 2) {
        const SettingsGroup& band = group(f, QStringLiteral("Band"));
        if (!settingBool(band, QStringLiteral("hide"), true)) {
            try {
                const double sigma = settingNumber(band, QStringLiteral("sigma"), 1);
                const bool prediction =
                    settingString(band, QStringLiteral("kind")) == QLatin1String("prediction");
                Vec dely;
                if (f.typeName() == QLatin1String("fit"))
                    dely = fitBand(fitStatistics(ctx.document(), f.path(),
                                                 [&](const QString&) { return a1.dataRange(); }),
                                   axispts, sigma, prediction);
                else
                    dely = modelBand(ctx.document(), expr, axispts, sigma, prediction);
                if (dely.size() != axispts.size())
                    throw Error(QStringLiteral("no band"));
                Vec upper, lower;
                for (size_t i = 0; i < axispts.size(); ++i) {
                    upper.push_back((*results)[i] + dely[i]);
                    lower.push_back((*results)[i] - dely[i]);
                }
                const Vec pu = a2.dataToPlotter(upper), pl = a2.dataToPlotter(lower);
                QPolygonF pts;
                bool finite = true;
                const auto add = [&](double along, double across) {
                    finite = finite && std::isfinite(along) && std::isfinite(across);
                    pts << (isX ? QPointF(along, across) : QPointF(across, along));
                };
                for (size_t i = 0; i < plotpts.size(); ++i)
                    add(plotpts[i], pu[i]);
                for (size_t i = plotpts.size(); i-- > 0;)
                    add(plotpts[i], pl[i]);
                if (finite) {
                    QPainterPath path;
                    path.addPolygon(clipPolygon(pts, clip));
                    ctx.fillPath(out, band, path, std::nullopt);
                }
            } catch (const Error&) {
                // (no band where the statistics cannot be found)
            }
        }
    }

    const SettingsGroup& line = group(f, QStringLiteral("Line"));
    if (!settingBool(line, QStringLiteral("hide")))
        if (const auto pen = ctx.stroke(line, true))
            plotLine(out, px, py, clip, posn, *pen);
    out.endClip();
    return {};
}

} // namespace feusz::render
