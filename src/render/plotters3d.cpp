// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz veusz/widgets/plotters3d.py, point3d.py, function3d.py,
// surface3d.py and volume3d.py (Copyright (C) 2014-2017
// Jeremy S. Sanders; GPL-2.0-or-later).
#include "render/plotters3d.h"

#include "core/error.h"
#include "core/expression.h"
#include "core/parts.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/colormap.h"
#include "render/data2d.h"
#include "render/image.h"
#include "render/markers.h"
#include "render/plotters.h"
#include "render/style.h"
#include "render/threed/clipcontainer.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace feusz::render::d3 {

namespace {

const QString kAxisSettings[3] = {QStringLiteral("xAxis"), QStringLiteral("yAxis"),
                                  QStringLiteral("zAxis")};

QString axisName(const Widget& p, int i) {
    static const QString defaults[3] = {QStringLiteral("x"), QStringLiteral("y"),
                                        QStringLiteral("z")};
    return settingString(p.settings(), kAxisSettings[i], defaults[i]);
}

// Veusz GenericPlotter3D.fetchAxes(): the x, y and z axes, or false if
// one is missing or points the wrong way
bool fetchAxes(const Widget& p, const AxisLookup& lookup, Axis3D* axes[3]) {
    static const QString dirs[3] = {QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")};
    for (int i = 0; i < 3; ++i) {
        axes[i] = lookup(axisName(p, i));
        if (!axes[i] || axes[i]->direction() != dirs[i])
            return false;
    }
    return true;
}

// Veusz GenericPlotter3D.makeClipContainer()
ObjectContainer* makeClipContainer(Axis3D* const axes[3]) {
    return new ClipContainer(
        Vec3(axes[0]->lowerPosition(), axes[1]->lowerPosition(), axes[2]->lowerPosition()),
        Vec3(axes[0]->upperPosition(), axes[1]->upperPosition(), axes[2]->upperPosition()));
}

// Veusz applyColorMap(cmap, 'linear', vals, 0, 1, transparency) as the
// colours of a 3D property (setRGBs())
RGBVec colorMapRGBs(const Context& ctx, const Vec& vals, const QString& cmapname, bool invert,
                    double transparency) {
    const ColorMap cmap =
        transparentColorMap(colorMap(ctx.document(), cmapname, invert), transparency);
    RGBVec out;
    out.reserve(vals.size());
    for (double v : vals)
        out.push_back(
            colorOfFraction(applyScaling(v, QStringLiteral("linear"), 0, 1), cmap).rgba());
    return out;
}

// Veusz utils.applyScaling() of a DataColor group's values
Vec scaledColors(const Context& ctx, const Widget& w, const SettingsGroup& colorGroup,
                 const Vec& cvals) {
    const QString scaling =
        settingString(colorGroup, QStringLiteral("scaling"), QStringLiteral("linear"));
    const double cmin = settingNumber(colorGroup, QStringLiteral("min"), 0);
    const double cmax = settingNumber(colorGroup, QStringLiteral("max"), 1);
    warnLogLimits(ctx, w.path(), scaling, cmin, cmax);
    Vec out;
    out.reserve(cvals.size());
    for (double v : cvals)
        out.push_back(applyScaling(v, scaling, cmin, cmax));
    return out;
}

// ---------------------------------------------------------------------------
// Veusz Point3D

const QString kPointData[3] = {QStringLiteral("xData"), QStringLiteral("yData"),
                               QStringLiteral("zData")};

// Veusz Point3D.dataDrawPointsLine()
void pointsAndLine(DrawTarget& t, const Widget& p, ObjectContainer* cont,
                   const ValVector coord[3]) {
    const Context& ctx = t.ctx;
    const SettingsGroup& s = p.settings();
    bool unknown = false;
    const auto scalepts =
        plotData(ctx.document(), s.setting(QStringLiteral("scalePoints")), unknown);

    const SettingsGroup& markerLine = group(s, QStringLiteral("MarkerLine"));
    const SettingsGroup& markerFill = group(s, QStringLiteral("MarkerFill"));
    const auto shape =
        markerShape(settingString(s, QStringLiteral("marker"), QStringLiteral("circle")),
                    settingNumber(s, QStringLiteral("markerSize"), 10),
                    settingNumber(markerLine, QStringLiteral("width"), 1));
    const QPainterPath pointpath = shape ? shape->path : QPainterPath();
    const bool filled = shape && shape->fill;

    // convert color values to 0..1 quantity
    const SettingsGroup& colorGroup = group(s, QStringLiteral("Color"));
    const auto cvals =
        plotData(ctx.document(), colorGroup.setting(QStringLiteral("points")), unknown);

    LineProp* markerlineprop = nullptr;
    SurfaceProp* markerfillprop = nullptr;
    if (!settingBool(markerLine, QStringLiteral("hide")))
        markerlineprop = makeLineProp(ctx, markerLine);

    if (filled && !settingBool(markerFill, QStringLiteral("hide"))) {
        markerfillprop = makeSurfaceProp(ctx, markerFill);
        const QString cmapname = settingString(markerFill, QStringLiteral("colorMap"));
        if (cvals && cmapname != QLatin1String("none"))
            markerfillprop->rgbs =
                colorMapRGBs(ctx, scaledColors(ctx, p, colorGroup, cvals->data), cmapname,
                             settingBool(markerFill, QStringLiteral("colorMapInvert")),
                             settingNumber(markerFill, QStringLiteral("transparency")));
    }

    if (markerlineprop || markerfillprop) {
        auto* ptobj =
            new Points(coord[0], coord[1], coord[2], pointpath, markerlineprop, markerfillprop);
        if (scalepts && !scalepts->data.empty())
            ptobj->setSizes(scalepts->data);
        ptobj->scalepersp = settingBool(s, QStringLiteral("scalePersp"), true);
        ptobj->scaleline = settingBool(markerLine, QStringLiteral("scale"), true);
        cont->addObject(ptobj);
    }

    const SettingsGroup& plotLine = group(s, QStringLiteral("PlotLine"));
    if (!settingBool(plotLine, QStringLiteral("hide"))) {
        LineProp* lineprop = makeLineProp(ctx, plotLine);
        const QString cmapname = settingString(plotLine, QStringLiteral("colorMap"));
        if (cvals && cmapname != QLatin1String("none"))
            lineprop->rgbs = colorMapRGBs(ctx, scaledColors(ctx, p, colorGroup, cvals->data), cmapname,
                                          settingBool(plotLine, QStringLiteral("colorMapInvert")),
                                          settingNumber(plotLine, QStringLiteral("transparency")));
        auto* lineobj = new PolyLine(lineprop);
        lineobj->addPoints(coord[0], coord[1], coord[2]);
        cont->addObject(lineobj);
    }
}

// Veusz Point3D.dataDrawErrorBars()
void errorBars(DrawTarget& t, const Widget& p, ObjectContainer* cont, Axis3D* const axes[3],
               const ValVector coord[3], const PlotData* const datasets[3]) {
    const SettingsGroup& err = group(p, QStringLiteral("Error"));
    if (settingBool(err, QStringLiteral("hide")))
        return;
    // (held here too: the property is deleted with the last object using
    // it, or here if none does)
    const PropSmartPtr<const LineProp> prop(makeLineProp(t.ctx, err));

    for (int i = 0; i < 3; ++i) {
        const PlotData& ds = *datasets[i];
        if (!ds.hasErrors())
            continue;
        auto plus = [&](const Vec& e, double sign) {
            Vec out(ds.data.size());
            for (size_t k = 0; k < out.size(); ++k)
                out[k] = ds.data[k] + sign * (k < e.size() ? e[k] : NAN);
            return out;
        };
        std::optional<Vec> neg, pos;
        if (ds.nerr)
            neg = plus(*ds.nerr, 1);
        else if (ds.serr)
            neg = plus(*ds.serr, -1);
        if (ds.perr)
            pos = plus(*ds.perr, 1);
        else if (ds.serr)
            pos = plus(*ds.serr, 1);

        for (const auto& end : {neg, pos}) {
            if (!end)
                continue;
            ValVector coordend[3] = {coord[0], coord[1], coord[2]};
            coordend[i] = axes[i]->dataToLogicalCoords(*end);
            cont->addObject(new LineSegments(coord[0], coord[1], coord[2], coordend[0], coordend[1],
                                             coordend[2], prop.ptr()));
        }
    }
}

// Veusz Point3D.dataDrawToObject()
Object* point3D(DrawTarget& t, const Widget& p, Axis3D* const axes[3], QString& why) {
    const SettingsGroup& s = p.settings();
    bool unknown = false;
    std::optional<PlotData> data[3];
    for (int i = 0; i < 3; ++i)
        data[i] = plotData(t.ctx.document(), s.setting(kPointData[i]), unknown);
    if (unknown) {
        why = QStringLiteral("point3d (data computed by Python)");
        return nullptr;
    }
    for (const auto& d : data)
        if (!d || d->data.empty())
            return nullptr;

    ValVector coord[3];
    for (int i = 0; i < 3; ++i)
        coord[i] = axes[i]->dataToLogicalCoords(data[i]->data);

    ObjectContainer* clipcont = makeClipContainer(axes);
    pointsAndLine(t, p, clipcont, coord);
    const PlotData* datasets[3] = {&*data[0], &*data[1], &*data[2]};
    errorBars(t, p, clipcont, axes, coord, datasets);
    return clipcont;
}

// ---------------------------------------------------------------------------
// Veusz Function3D

bool isLineMode(const QString& mode) {
    return mode == QLatin1String("x,y,z=fns(t)") || mode == QLatin1String("x,y=fns(z)") ||
           mode == QLatin1String("y,z=fns(x)") || mode == QLatin1String("x,z=fns(y)");
}

bool isGridMode(const QString& mode) {
    return mode == QLatin1String("z=fn(x,y)") || mode == QLatin1String("x=fn(y,z)") ||
           mode == QLatin1String("y=fn(x,z)");
}

QString functionMode(const Widget& p) {
    return settingString(p.settings(), QStringLiteral("mode"), QStringLiteral("x,y,z=fns(t)"));
}

// (Feusz, plan §7.6) A surface (x, y, z)(u, v)
bool isPointGridMode(const QString& mode) { return mode == QLatin1String("x,y,z=fns(u,v)"); }

int axisIndex(QChar v) {
    return v == QLatin1Char('x') ? 0 : v == QLatin1Char('y') ? 1 : 2;
}

// Veusz Function3D._varmap: the two functions' variables, then the free
// variable
QString lineVars(const QString& mode) {
    if (mode == QLatin1String("x,y=fns(z)"))
        return QStringLiteral("xyz");
    if (mode == QLatin1String("y,z=fns(x)"))
        return QStringLiteral("yzx");
    return QStringLiteral("xzy"); // x,z=fns(y)
}

// numpy linspace()
Vec linspace(double start, double stop, int num) {
    Vec out(size_t(std::max(num, 0)));
    const double step = num > 1 ? (stop - start) / (num - 1) : 0;
    for (int i = 0; i < num; ++i)
        out[size_t(i)] = i * step + start;
    if (num > 1)
        out.back() = stop;
    return out;
}

// the values of an expression of one variable, or nullopt if it fails
// (Veusz draws nothing then)
std::optional<Vec> evalLine(const Context& ctx, const QString& expr, const QString& var,
                            const Vec& vals) {
    QStringList log;
    try {
        return expressionEvaluator()->evaluateFunction(ctx.document(), expr, var, vals, log);
    } catch (const Error&) {
        return std::nullopt;
    }
}

// (Feusz, plan §7.6) The expressions of the coordinates `coords` ("xz"): each
// one's; or one alone, if it is the only one, that gives them all
struct CoordExprs {
    QStringList each; // (empty if there is `all`)
    QString all;
};
std::optional<CoordExprs> coordExprs(const Widget& p, const QString& coords) {
    CoordExprs out;
    for (const QChar v : coords)
        out.each << settingString(p.settings(), QStringLiteral("fn") + v);
    const auto empty = out.each.count(QString());
    if (empty == 0)
        return out;
    if (empty != coords.size() - 1)
        return std::nullopt;
    out.all = out.each.join(QString());
    out.each.clear();
    return out;
}

std::optional<std::vector<Vec>> evalCoords(const Context& ctx, const CoordExprs& exprs, int n,
                                           const std::vector<std::pair<QString, Vec>>& vars) {
    QStringList log;
    try {
        if (!exprs.all.isEmpty())
            return expressionEvaluator()->evaluatePoints(ctx.document(), exprs.all, vars, n, log);
        std::vector<Vec> out;
        for (const QString& e : exprs.each)
            out.push_back(expressionEvaluator()
                              ->evaluatePoints(ctx.document(), e, vars, 1, log)
                              .front());
        return out;
    } catch (const Error&) {
        return std::nullopt;
    }
}

// (Feusz, plan §7.6) The range of the `i`th variable (in the order of the
// alphabet, `name` in the expressions) that the function of the document in
// an expression has for itself
DomainRange ownRange(const Context& ctx, const QStringList& exprs, const QString& name, int i,
                     int count) {
    for (const QString& e : exprs)
        if (const Function* f = functionNamed(ctx.document(), e); f && f->over.size() == count) {
            QStringList over = f->over;
            if (!over.contains(name))
                over.sort();
            try {
                return functionDomain(ctx.document(), *f, over.contains(name) ? name : over[i]);
            } catch (const Error& err) {
                ctx.warn(err.message());
            }
        }
    return {};
}

// ... as a part of an axis' plotted range `range`
void limitRange(std::array<double, 2>& range, const Axis3D& axis, const DomainRange& own) {
    const double scale = axis.graphToData({1}).front();
    if (scale == 0 || range[0] > range[1])
        return;
    const auto within = [&](double v) { return std::clamp(v / scale, range[0], range[1]); };
    std::array<double, 2> out = range;
    if (own.min)
        out[scale > 0 ? 0 : 1] = within(*own.min);
    if (own.max)
        out[scale > 0 ? 1 : 0] = within(*own.max);
    range = out;
}

struct LineVals {
    Vec coord[3];
    std::optional<Vec> color;
};

// Veusz Function3D.getLineVals()
std::optional<LineVals> lineVals(const Context& ctx, const Widget& p, const AxisLookup& lookup) {
    const SettingsGroup& s = p.settings();
    const QString mode = functionMode(p);
    const int steps = int(settingNumber(s, QStringLiteral("linesteps"), 50));
    auto fn = [&](QChar v) { return settingString(s, QStringLiteral("fn") + v); };
    LineVals out;
    QString var; // the free variable
    Vec evalpts;
    if (mode == QLatin1String("x,y,z=fns(t)")) {
        const auto exprs = coordExprs(p, QStringLiteral("xyz"));
        if (!exprs)
            return std::nullopt;
        var = QStringLiteral("t");
        const DomainRange own =
            ownRange(ctx, exprs->all.isEmpty() ? exprs->each : QStringList{exprs->all}, var, 0, 1);
        evalpts = linspace(own.min.value_or(0), own.max.value_or(1), steps);
        if (!exprs->all.isEmpty()) {
            auto v = evalCoords(ctx, *exprs, 3, {{var, evalpts}});
            if (!v)
                return std::nullopt;
            for (size_t i = 0; i < 3; ++i)
                out.coord[i] = std::move((*v)[i]);
        }
        for (int i = 0; i < 3 && exprs->all.isEmpty(); ++i) {
            const auto v = evalLine(ctx, fn(QStringLiteral("xyz")[i]), var, evalpts);
            if (!v)
                return std::nullopt;
            out.coord[i] = *v;
        }
    } else {
        // lookup variables to go with function
        const QString vars = lineVars(mode);
        const auto exprs = coordExprs(p, vars.left(2));
        if (!exprs)
            return std::nullopt;
        // get points to evaluate functions over
        Axis3D* axis = lookup(axisName(p, axisIndex(vars[2])));
        if (!axis)
            return std::nullopt;
        auto arange = axis->plottedRange();
        limitRange(arange, *axis,
                   ownRange(ctx, exprs->all.isEmpty() ? exprs->each : QStringList{exprs->all},
                            vars[2], 0, 1));
        if (axis->log()) {
            evalpts = linspace(std::log10(arange[0]), std::log10(arange[1]), steps);
            for (double& v : evalpts)
                v = std::pow(10.0, v);
        } else {
            evalpts = linspace(arange[0], arange[1], steps);
        }
        evalpts = axis->graphToData(std::move(evalpts)); // (D23: not in Veusz)
        var = vars[2];
        if (!exprs->all.isEmpty()) {
            auto v = evalCoords(ctx, *exprs, 2, {{var, evalpts}});
            if (!v)
                return std::nullopt;
            for (int k = 0; k < 2; ++k)
                out.coord[axisIndex(vars[k])] = std::move((*v)[size_t(k)]);
        }
        for (int k = 0; k < 2 && exprs->all.isEmpty(); ++k) {
            const auto v = evalLine(ctx, fn(vars[k]), var, evalpts);
            if (!v)
                return std::nullopt;
            out.coord[axisIndex(vars[k])] = *v;
        }
        out.coord[axisIndex(vars[2])] = evalpts;
    }
    const QString fncolor = settingString(s, QStringLiteral("fncolor")).trimmed();
    if (!fncolor.isEmpty()) {
        out.color = evalLine(ctx, fncolor, var, evalpts);
        if (!out.color)
            return std::nullopt;
    }
    return out;
}

struct GridVals {
    Vec height; // steps * steps, in row order
    Vec steps1, steps2;
    int axidx[3];
    QChar var;
    std::optional<Vec> colors; // (steps - 1)^2, 0..1
};

// Veusz Function3D.getGridVals(). D23: Veusz leaves the steps of logarithmic
// axes as logarithms, and does not remove the scale of the axes.
std::optional<GridVals> gridVals(const Context& ctx, const Widget& p, const AxisLookup& lookup) {
    const SettingsGroup& s = p.settings();
    const QString mode = functionMode(p);
    GridVals out;
    QChar ovar1, ovar2;
    if (mode == QLatin1String("x=fn(y,z)")) {
        out.var = u'x', ovar1 = u'y', ovar2 = u'z';
        out.axidx[0] = 0, out.axidx[1] = 1, out.axidx[2] = 2;
    } else if (mode == QLatin1String("y=fn(x,z)")) {
        out.var = u'y', ovar1 = u'z', ovar2 = u'x';
        out.axidx[0] = 1, out.axidx[1] = 2, out.axidx[2] = 0;
    } else {
        out.var = u'z', ovar1 = u'x', ovar2 = u'y';
        out.axidx[0] = 2, out.axidx[1] = 0, out.axidx[2] = 1;
    }
    Axis3D* axes[3];
    if (!fetchAxes(p, lookup, axes))
        return std::nullopt;

    // range of other axes
    Axis3D* ax1 = axes[out.axidx[1]];
    Axis3D* ax2 = axes[out.axidx[2]];
    auto pr1 = ax1->plottedRange();
    auto pr2 = ax2->plottedRange();
    {
        // (the variables in the order of the alphabet)
        const QStringList exprs{settingString(s, QStringLiteral("fn") + out.var)};
        const int first = ovar1 < ovar2 ? 0 : 1;
        limitRange(pr1, *ax1, ownRange(ctx, exprs, ovar1, first, 2));
        limitRange(pr2, *ax2, ownRange(ctx, exprs, ovar2, 1 - first, 2));
    }
    const int steps = int(settingNumber(s, QStringLiteral("surfacesteps"), 20));
    const bool logax1 = ax1->log(), logax2 = ax2->log();

    // convert log ranges to linear temporarily
    if (logax1)
        pr1 = {std::log(pr1[0]), std::log(pr1[1])};
    if (logax2)
        pr2 = {std::log(pr2[0]), std::log(pr2[1])};

    // from there to the values of the data
    const auto toData = [](const Axis3D& axis, Vec v) {
        if (axis.log())
            for (double& x : v)
                x = std::exp(x);
        return axis.graphToData(std::move(v));
    };

    // grid1 varies along rows (N.indices), grid2 along columns
    const size_t n = size_t(steps);
    constexpr size_t maxSteps = 2048; // (the grid of an untrusted document's limit)
    if (n > maxSteps) {
        ctx.warn(QStringLiteral("%1: a surface has at most %2 steps").arg(p.path()).arg(maxSteps));
        return std::nullopt;
    }
    const double del1 = (pr1[1] - pr1[0]) / (steps - 1.);
    const double del2 = (pr2[1] - pr2[0]) / (steps - 1.);
    Vec grid1(n * n), grid2(n * n);
    for (size_t i = 0; i < n; ++i) {
        out.steps1.push_back(double(i) * del1 + pr1[0]);
        out.steps2.push_back(double(i) * del2 + pr2[0]);
        for (size_t j = 0; j < n; ++j) {
            grid1[i * n + j] = double(i) * del1 + pr1[0];
            grid2[i * n + j] = double(j) * del2 + pr2[0];
        }
    }

    const QString fncolor = settingString(s, QStringLiteral("fncolor")).trimmed();
    Vec colgrid1, colgrid2;
    if (!fncolor.isEmpty() && n > 1) {
        for (size_t i = 0; i + 1 < n; ++i)
            for (size_t j = 0; j + 1 < n; ++j) {
                colgrid1.push_back(0.5 * (grid1[(i + 1) * n + j + 1] + grid1[i * n + j]));
                colgrid2.push_back(0.5 * (grid2[(i + 1) * n + j + 1] + grid2[i * n + j]));
            }
    }

    for (Vec* v : {&grid1, &colgrid1, &out.steps1})
        *v = toData(*ax1, std::move(*v));
    for (Vec* v : {&grid2, &colgrid2, &out.steps2})
        *v = toData(*ax2, std::move(*v));

    const QString fn = settingString(s, QStringLiteral("fn") + out.var);
    if (fn.isEmpty())
        return std::nullopt;
    QStringList log;
    try {
        out.height = expressionEvaluator()->evaluateGrid(
            ctx.document(), fn, {{QString(ovar1), grid1}, {QString(ovar2), grid2}}, steps, steps,
            log);
        if (!fncolor.isEmpty()) {
            Vec colors = expressionEvaluator()->evaluateGrid(
                ctx.document(), fncolor, {{QString(ovar1), colgrid1}, {QString(ovar2), colgrid2}},
                steps - 1, steps - 1, log);
            for (double& c : colors)
                c = std::clamp(c, 0.0, 1.0); // (NaN stays NaN, as N.clip)
            out.colors = std::move(colors);
        }
    } catch (const Error&) {
        // something wrong in the evaluation
        return std::nullopt;
    }
    return out;
}

// (Feusz, plan §7.6) The points of a surface (x, y, z)(u, v), in rows of u
struct PointGrid {
    Vec coord[3];
    unsigned steps = 0;
    std::optional<Vec> colors; // (steps - 1)^2, 0..1
};
std::optional<PointGrid> pointGrid(const Context& ctx, const Widget& p) {
    const SettingsGroup& s = p.settings();
    const auto exprs = coordExprs(p, QStringLiteral("xyz"));
    if (!exprs)
        return std::nullopt;
    const int steps = std::max(2, int(settingNumber(s, QStringLiteral("surfacesteps"), 20)));
    constexpr int maxSteps = 2048; // (as gridVals())
    if (steps > maxSteps) {
        ctx.warn(QStringLiteral("%1: a surface has at most %2 steps").arg(p.path()).arg(maxSteps));
        return std::nullopt;
    }
    const QStringList list = exprs->all.isEmpty() ? exprs->each : QStringList{exprs->all};
    const QString names[2] = {QStringLiteral("u"), QStringLiteral("v")};
    Vec at[2];
    for (int i = 0; i < 2; ++i) {
        const DomainRange own = ownRange(ctx, list, names[i], i, 2);
        at[i] = linspace(own.min.value_or(0), own.max.value_or(1), steps);
    }
    const auto grid = [&](const Vec& u, const Vec& v) {
        std::vector<std::pair<QString, Vec>> vars{{names[0], {}}, {names[1], {}}};
        for (const double a : u)
            for (const double b : v) {
                vars[0].second.push_back(a);
                vars[1].second.push_back(b);
            }
        return vars;
    };
    auto coords = evalCoords(ctx, *exprs, 3, grid(at[0], at[1]));
    if (!coords)
        return std::nullopt;
    PointGrid out;
    out.steps = unsigned(steps);
    for (size_t i = 0; i < 3; ++i)
        out.coord[i] = std::move((*coords)[i]);
    if (const QString c = settingString(s, QStringLiteral("fncolor")).trimmed(); !c.isEmpty()) {
        const auto middles = [](const Vec& v) {
            Vec m;
            for (size_t i = 0; i + 1 < v.size(); ++i)
                m.push_back((v[i] + v[i + 1]) / 2);
            return m;
        };
        auto colors =
            evalCoords(ctx, CoordExprs{{c}, {}}, 1, grid(middles(at[0]), middles(at[1])));
        if (!colors)
            return std::nullopt;
        for (double& v : colors->front())
            v = std::clamp(v, 0.0, 1.0);
        out.colors = std::move(colors->front());
    }
    return out;
}

// the finite values widen the range (Veusz Function3D.getRange())
void finiteRange(const Vec& coord, std::array<double, 2>& range) {
    for (double v : coord)
        if (std::isfinite(v)) {
            range[0] = std::min(range[0], v);
            range[1] = std::max(range[1], v);
        }
}

// Veusz Function3D.getRange()
bool functionRange(const Context& ctx, const Widget& p, Axis3D& axis, const QString& dep,
                   std::array<double, 2>& range, const AxisLookup& lookup) {
    if (!expressionEvaluator())
        return false;
    const QString mode = functionMode(p);
    if (isPointGridMode(mode)) {
        if (const auto retn = pointGrid(ctx, p))
            finiteRange(retn->coord[dep == QLatin1String("sx")   ? 0
                                    : dep == QLatin1String("sy") ? 1
                                                                 : 2],
                        range);
    } else if (mode == QLatin1String("x,y,z=fns(t)")) {
        const auto retn = lineVals(ctx, p, lookup);
        if (retn)
            finiteRange(retn->coord[dep == QLatin1String("sx")   ? 0
                                    : dep == QLatin1String("sy") ? 1
                                                                 : 2],
                        range);
    } else if (isLineMode(mode)) {
        // is this axis one of the ones we affect?
        const QString vars = lineVars(mode);
        int v = -1;
        if (lookup(axisName(p, axisIndex(vars[0]))) == &axis)
            v = axisIndex(vars[0]);
        else if (lookup(axisName(p, axisIndex(vars[1]))) == &axis)
            v = axisIndex(vars[1]);
        if (v < 0)
            return true;
        const auto retn = lineVals(ctx, p, lookup);
        if (retn)
            finiteRange(retn->coord[v], range);
    } else if (isGridMode(mode)) {
        const auto retn = gridVals(ctx, p, lookup);
        if (retn && lookup(axisName(p, axisIndex(retn->var))) == &axis)
            finiteRange(retn->height, range);
    }
    return true;
}

// How a function's surface and the lines on it are drawn (nullptr: not)
std::pair<SurfaceProp*, LineProp*> surfaceProps(const Context& ctx, const Widget& p,
                                                const std::optional<Vec>& colors) {
    const SettingsGroup& surface = group(p, QStringLiteral("Surface"));
    const SettingsGroup& gridline = group(p, QStringLiteral("GridLine"));
    SurfaceProp* surfprop = nullptr;
    if (!settingBool(surface, QStringLiteral("hide"))) {
        surfprop = makeSurfaceProp(ctx, surface);
        if (colors)
            surfprop->rgbs = colorMapRGBs(ctx, *colors,
                                          settingString(surface, QStringLiteral("colorMap")),
                                          settingBool(surface, QStringLiteral("colorMapInvert")),
                                          settingNumber(surface, QStringLiteral("transparency")));
    }
    return {surfprop, settingBool(gridline, QStringLiteral("hide")) ? nullptr
                                                                   : makeLineProp(ctx, gridline)};
}

void functionPointSurface(DrawTarget& t, const Widget& p, Axis3D* const axes[3],
                          ObjectContainer* cont) {
    const auto retn = pointGrid(t.ctx, p);
    if (!retn)
        return;
    const auto [surfprop, lineprop] = surfaceProps(t.ctx, p, retn->colors);
    const SettingsGroup& gridline = group(p, QStringLiteral("GridLine"));
    cont->addObject(new GridMesh(axes[0]->dataToLogicalCoords(retn->coord[0]),
                                 axes[1]->dataToLogicalCoords(retn->coord[1]),
                                 axes[2]->dataToLogicalCoords(retn->coord[2]), retn->steps,
                                 retn->steps, lineprop, surfprop,
                                 settingBool(gridline, QStringLiteral("hidehorz")),
                                 settingBool(gridline, QStringLiteral("hidevert"))));
}

// Veusz Function3D.dataDrawSurface()
void functionSurface(DrawTarget& t, const Widget& p, Axis3D* const axes[3], ObjectContainer* cont,
                     const AxisLookup& lookup) {
    const auto retn = gridVals(t.ctx, p, lookup);
    if (!retn)
        return;
    const Vec lheight = axes[retn->axidx[0]]->dataToLogicalCoords(retn->height);
    const Vec lsteps1 = axes[retn->axidx[1]]->dataToLogicalCoords(retn->steps1);
    const Vec lsteps2 = axes[retn->axidx[2]]->dataToLogicalCoords(retn->steps2);

    // draw grid over each axis
    const auto [surfprop, lineprop] = surfaceProps(t.ctx, p, retn->colors);
    const SettingsGroup& gridline = group(p, QStringLiteral("GridLine"));

    const Mesh::Direction dirn = retn->var == u'x'   ? Mesh::X_DIRN
                                 : retn->var == u'y' ? Mesh::Y_DIRN
                                                     : Mesh::Z_DIRN;
    cont->addObject(new Mesh(lsteps1, lsteps2, lheight, dirn, lineprop, surfprop,
                             settingBool(gridline, QStringLiteral("hidehorz")),
                             settingBool(gridline, QStringLiteral("hidevert"))));
}

// Veusz Function3D.dataDrawLine()
void functionLine(DrawTarget& t, const Widget& p, Axis3D* const axes[3], ObjectContainer* cont,
                  const AxisLookup& lookup) {
    const SettingsGroup& line = group(p, QStringLiteral("Line"));
    if (settingBool(line, QStringLiteral("hide")))
        return;
    const auto retn = lineVals(t.ctx, p, lookup);
    if (!retn)
        return;
    LineProp* lineprop = makeLineProp(t.ctx, line);
    if (retn->color)
        lineprop->rgbs =
            colorMapRGBs(t.ctx, *retn->color, settingString(line, QStringLiteral("colorMap")),
                         settingBool(line, QStringLiteral("colorMapInvert")),
                         settingNumber(line, QStringLiteral("transparency")));
    auto* obj = new PolyLine(lineprop);
    obj->addPoints(axes[0]->dataToLogicalCoords(retn->coord[0]),
                   axes[1]->dataToLogicalCoords(retn->coord[1]),
                   axes[2]->dataToLogicalCoords(retn->coord[2]));
    cont->addObject(obj);
}

// Veusz Function3D.dataDrawToObject()
Object* function3D(DrawTarget& t, const Widget& p, Axis3D* const axes[3], const AxisLookup& lookup,
                   QString& why) {
    if (!expressionEvaluator()) {
        why = QStringLiteral("function3d (cannot be evaluated)");
        return nullptr;
    }
    const QString mode = functionMode(p);
    ObjectContainer* clipcontainer = makeClipContainer(axes);
    if (isLineMode(mode))
        functionLine(t, p, axes, clipcontainer, lookup);
    else if (isPointGridMode(mode))
        functionPointSurface(t, p, axes, clipcontainer);
    else if (isGridMode(mode))
        functionSurface(t, p, axes, clipcontainer, lookup);
    return clipcontainer;
}

// ---------------------------------------------------------------------------
// Veusz Surface3D

// Veusz Surface3D.mode_idxs: the axes of the values, then of the 2D
// dataset's x and y
std::array<int, 3> surfaceIdxs(const Widget& p) {
    const QString mode =
        settingString(p.settings(), QStringLiteral("mode"), QStringLiteral("z(x,y)"));
    if (mode.size() != 6)
        return {2, 0, 1};
    return {axisIndex(mode[0]), axisIndex(mode[2]), axisIndex(mode[4])};
}

// N.ravel(N.transpose(rows)): column by column
Vec transposedValues(const Dataset2D& d) {
    Vec out;
    out.reserve(size_t(d.rowCount() * d.columnCount()));
    for (qsizetype x = 0; x < d.columnCount(); ++x)
        for (qsizetype y = 0; y < d.rowCount(); ++y)
            out.push_back(d.rows()[size_t(y)][size_t(x)]);
    return out;
}

// Veusz Surface3D.getRange()
bool surfaceRange(const Context& ctx, const Widget& p, const QString& dep,
                  std::array<double, 2>& range) {
    bool unknown = false;
    const auto data = data2D(ctx.document(), p.settings().setting(QStringLiteral("data")), unknown);
    if (unknown)
        return false;
    if (!data)
        return true;
    // convert axis dependency into an index (0,1,2) which specifies
    // whether to get value range, or 2d range
    const int axidx = dep == QLatin1String("sx") ? 0 : dep == QLatin1String("sy") ? 1 : 2;
    const auto idxs = surfaceIdxs(p);
    const int idx = int(std::find(idxs.begin(), idxs.end(), axidx) - idxs.begin());
    std::optional<std::pair<double, double>> rng;
    if (idx == 0) {
        // get range of values in 2D data
        double lo = INFINITY, hi = -INFINITY;
        for (const Column& row : data->rows())
            for (double v : row)
                if (std::isfinite(v)) {
                    lo = std::min(lo, v);
                    hi = std::max(hi, v);
                }
        if (lo <= hi)
            rng = std::pair{lo, hi};
    } else if (idx == 1) {
        // range of data from 1st coordinate
        rng = edgeRange(data->xAxis(), data->columnCount());
    } else if (idx == 2) {
        // range of data from 2nd coordinate
        rng = edgeRange(data->yAxis(), data->rowCount());
    }
    if (rng) {
        range[0] = std::min(range[0], rng->first);
        range[1] = std::max(range[1], rng->second);
    }
    return true;
}

// Veusz Surface3D.dataDrawToObject() and drawSurface()
Object* surface3D(DrawTarget& t, const Widget& p, Axis3D* const axes[3], QString& why) {
    const SettingsGroup& s = p.settings();
    bool unknown = false;
    const auto dataset = data2D(t.ctx.document(), s.setting(QStringLiteral("data")), unknown);
    if (unknown) {
        why = QStringLiteral("surface3d (data computed by Python)");
        return nullptr;
    }
    if (!dataset)
        return nullptr;
    ObjectContainer* container = makeClipContainer(axes);

    const SettingsGroup& surface = group(s, QStringLiteral("Surface"));
    const SettingsGroup& line = group(s, QStringLiteral("Line"));
    if (settingBool(surface, QStringLiteral("hide")) && settingBool(line, QStringLiteral("hide")))
        return container;
    SurfaceProp* surfprop = makeSurfaceProp(t.ctx, surface);
    LineProp* lineprop = makeLineProp(t.ctx, line);

    // axes to plot coordinates on
    const auto idxs = surfaceIdxs(p);

    // convert to logical coordinates
    const Vec data = axes[idxs[0]]->dataToLogicalCoords(transposedValues(*dataset));
    const Vec edges1 =
        axes[idxs[1]]->dataToLogicalCoords(pixelEdges(dataset->xAxis(), dataset->columnCount()));
    const Vec edges2 =
        axes[idxs[2]]->dataToLogicalCoords(pixelEdges(dataset->yAxis(), dataset->rowCount()));

    // compute colors, if set
    const SettingsGroup& dataColor = group(s, QStringLiteral("DataColor"));
    const auto colordata =
        data2D(t.ctx.document(), dataColor.setting(QStringLiteral("points")), unknown);
    if (surfprop && colordata) {
        warnLogLimits(t.ctx, p.path(),
                      settingString(dataColor, QStringLiteral("scaling"), QStringLiteral("linear")),
                      settingNumber(dataColor, QStringLiteral("min"), 0),
                      settingNumber(dataColor, QStringLiteral("max"), 1));
        const QImage colorimg = applyColorMap(
            t.ctx, settingString(surface, QStringLiteral("colorMap")),
            settingBool(surface, QStringLiteral("colorMapInvert")),
            settingString(dataColor, QStringLiteral("scaling"), QStringLiteral("linear")),
            {transposedValues(*colordata)}, settingNumber(dataColor, QStringLiteral("min"), 0),
            settingNumber(dataColor, QStringLiteral("max"), 1),
            settingNumber(surface, QStringLiteral("transparency")));
        const auto* row = reinterpret_cast<const QRgb*>(colorimg.constScanLine(0));
        surfprop->rgbs.assign(row, row + colorimg.width());
    }

    container->addObject(new DataMesh(edges1, edges2, data, unsigned(idxs[0]), unsigned(idxs[1]),
                                      unsigned(idxs[2]), settingBool(s, QStringLiteral("highres")),
                                      lineprop, surfprop,
                                      settingBool(line, QStringLiteral("hidehorz")),
                                      settingBool(line, QStringLiteral("hidevert"))));
    return container;
}

// ---------------------------------------------------------------------------
// Veusz Volume3D

// Veusz volume3d.autoedges(): the edges of boxes around each distinct
// value (filling `fillfactor` of the space to the next), and the index
// of each value's box; nullopt for fewer than two distinct values
struct Edges {
    Vec lo, hi;               // per distinct value
    std::vector<size_t> idxs; // per value
};
std::optional<Edges> autoedges(const Vec& data, double fillfactor) {
    // make sure boxes do not overlap
    fillfactor = std::min(0.999, fillfactor);
    Vec unique = data; // (N.unique: sorted; NaN last)
    std::sort(unique.begin(), unique.end(),
              [](double a, double b) { return std::isnan(b) ? !std::isnan(a) : a < b; });
    unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
    if (unique.size() < 2)
        return std::nullopt;
    Edges out;
    const size_t n = unique.size();
    for (size_t i = 0; i < n; ++i) {
        const double below = i == 0 ? unique[1] - unique[0] : unique[i] - unique[i - 1];
        const double above = i + 1 == n ? unique[n - 1] - unique[n - 2] : unique[i + 1] - unique[i];
        out.lo.push_back(unique[i] - 0.5 * fillfactor * below);
        out.hi.push_back(unique[i] + 0.5 * fillfactor * above);
    }
    for (double v : data)
        out.idxs.push_back(size_t(std::lower_bound(unique.begin(), unique.end(), v,
                                                   [](double a, double b) {
                                                       return std::isnan(b) ? !std::isnan(a)
                                                                            : a < b;
                                                   }) -
                                  unique.begin()));
    return out;
}

// Veusz Volume3D.getRange() (as Point3D's)
bool volumeRange(const Context& ctx, const Widget& p, Axis3D& axis, const QString& dep,
                 std::array<double, 2>& range) {
    const int i = dep == QLatin1String("sx") ? 0 : dep == QLatin1String("sy") ? 1 : 2;
    bool unknown = false;
    const auto data = plotData(ctx.document(), p.settings().setting(kPointData[i]), unknown);
    if (data)
        data->extendRange(range, axis.log(), PlotData::ErrorRange::Separate);
    return !unknown;
}

// Veusz Volume3D.dataDrawToObject() with _getdata()
Object* volume3D(DrawTarget& t, const Widget& p, Axis3D* const axes[3], QString& why) {
    const SettingsGroup& s = p.settings();
    const Document& doc = t.ctx.document();
    const SettingsGroup& dataColor = group(s, QStringLiteral("DataColor"));
    bool unknown = false;
    std::optional<PlotData> coords[3];
    for (int i = 0; i < 3; ++i)
        coords[i] = plotData(doc, s.setting(kPointData[i]), unknown);
    const auto vvd = plotData(doc, dataColor.setting(QStringLiteral("points")), unknown);
    const auto transd = plotData(doc, s.setting(QStringLiteral("transData")), unknown);
    if (unknown) {
        why = QStringLiteral("volume3d (data computed by Python)");
        return nullptr;
    }
    for (const auto& c : coords)
        if (!c || c->data.empty())
            return nullptr;
    if (!vvd || vvd->data.empty())
        return nullptr;

    // trim to length
    size_t minlen = std::min(
        {coords[0]->data.size(), coords[1]->data.size(), coords[2]->data.size(), vvd->data.size()});
    std::optional<Vec> trans;
    if (transd) {
        trans = transd->data;
        for (double& v : *trans)
            v = std::clamp(v, 0.0, 1.0);
        minlen = std::min(minlen, trans->size());
    }
    Vec xyz[3];
    for (int i = 0; i < 3; ++i)
        xyz[i] = axes[i]->transformToAxis(
            Vec(coords[i]->data.begin(), coords[i]->data.begin() + qsizetype(minlen)));
    Vec vv(vvd->data.begin(), vvd->data.begin() + qsizetype(minlen));
    if (trans)
        trans->resize(minlen);

    // get bits with valid coordinates
    auto keep = [](Vec& v, const std::vector<bool>& valid) {
        Vec out;
        for (size_t i = 0; i < v.size(); ++i)
            if (valid[i])
                out.push_back(v[i]);
        v = std::move(out);
    };
    std::vector<bool> valid(minlen);
    for (size_t i = 0; i < minlen; ++i)
        valid[i] = std::isfinite(xyz[0][i]) && std::isfinite(xyz[1][i]) && std::isfinite(xyz[2][i]);
    for (Vec& v : xyz)
        keep(v, valid);
    keep(vv, valid);
    if (trans)
        keep(*trans, valid);

    // get edges of boxes in graph coordinates
    const double ff = settingNumber(s, QStringLiteral("fillfactor"), 1);
    std::optional<Edges> edges[3];
    for (int i = 0; i < 3; ++i) {
        edges[i] = autoedges(xyz[i], ff);
        if (!edges[i])
            return nullptr;
    }

    // select finite values
    std::vector<bool> finite(vv.size());
    for (size_t i = 0; i < vv.size(); ++i)
        finite[i] = std::isfinite(vv[i]) && (!trans || std::isfinite((*trans)[i]));
    for (auto& e : edges) {
        std::vector<size_t> idxs;
        for (size_t i = 0; i < e->idxs.size(); ++i)
            if (finite[i])
                idxs.push_back(e->idxs[i]);
        e->idxs = std::move(idxs);
    }
    keep(vv, finite);
    if (trans)
        keep(*trans, finite);

    // transform back edges from axis coordinates, then to logical
    // coordinates
    for (int i = 0; i < 3; ++i) {
        edges[i]->lo = axes[i]->dataToLogicalCoords(axes[i]->transformFromAxis(edges[i]->lo));
        edges[i]->hi = axes[i]->dataToLogicalCoords(axes[i]->transformFromAxis(edges[i]->hi));
    }

    const std::vector<std::vector<double>> transimg{trans ? *trans : Vec()};
    warnLogLimits(t.ctx, p.path(),
                  settingString(dataColor, QStringLiteral("scaling"), QStringLiteral("linear")),
                  settingNumber(dataColor, QStringLiteral("min"), 0),
                  settingNumber(dataColor, QStringLiteral("max"), 1));
    const QImage colorimg = applyColorMap(
        t.ctx, settingString(s, QStringLiteral("colorMap"), QStringLiteral("grey")),
        settingBool(s, QStringLiteral("colorInvert")),
        settingString(dataColor, QStringLiteral("scaling"), QStringLiteral("linear")), {vv},
        settingNumber(dataColor, QStringLiteral("min"), 0),
        settingNumber(dataColor, QStringLiteral("max"), 1),
        settingNumber(s, QStringLiteral("transparency"), 50), trans ? &transimg : nullptr);

    auto* surfprop =
        new SurfaceProp(0.5, 0.5, 0.5, settingNumber(s, QStringLiteral("reflectivity")) * 0.01);
    const auto* row = reinterpret_cast<const QRgb*>(colorimg.constScanLine(0));
    surfprop->rgbs.assign(row, row + colorimg.width());

    LineProp* lineprop = makeLineProp(t.ctx, group(s, QStringLiteral("Line")));

    // get minimum and maximum of cubes
    ValVector mins[3], maxs[3];
    for (int i = 0; i < 3; ++i)
        for (size_t k : edges[i]->idxs) {
            mins[i].push_back(edges[i]->lo[k]);
            maxs[i].push_back(edges[i]->hi[k]);
        }

    ObjectContainer* clipcont = makeClipContainer(axes);
    clipcont->addObject(
        new MultiCuboid(mins[0], maxs[0], mins[1], maxs[1], mins[2], maxs[2], lineprop, surfprop));
    return clipcont;
}

} // namespace

bool isPlotter3D(const Widget& w) {
    const QString t = w.typeName();
    return t == QLatin1String("point3d") || t == QLatin1String("function3d") ||
           t == QLatin1String("surface3d") || t == QLatin1String("volume3d");
}

std::vector<std::pair<QString, QString>> affectedAxes3D(const Widget& p) {
    const QString t = p.typeName();
    if (t == QLatin1String("point3d") || t == QLatin1String("surface3d") ||
        t == QLatin1String("volume3d"))
        return {{axisName(p, 0), QStringLiteral("sx")},
                {axisName(p, 1), QStringLiteral("sy")},
                {axisName(p, 2), QStringLiteral("sz")}};
    if (t != QLatin1String("function3d"))
        return {};
    // Veusz Function3D._affects
    const QString mode = functionMode(p);
    const QString both = QStringLiteral("both");
    if (mode == QLatin1String("x,y,z=fns(t)") || isPointGridMode(mode))
        return {{axisName(p, 0), QStringLiteral("sx")},
                {axisName(p, 1), QStringLiteral("sy")},
                {axisName(p, 2), QStringLiteral("sz")}};
    if (isGridMode(mode))
        return {{axisName(p, axisIndex(mode[0])), both}};
    const QString vars = lineVars(mode);
    return {{axisName(p, axisIndex(vars[0])), both}, {axisName(p, axisIndex(vars[1])), both}};
}

std::vector<std::pair<QString, QString>> requiredAxes3D(const Widget& p) {
    if (p.typeName() != QLatin1String("function3d"))
        return {};
    // Veusz Function3D._requires
    const QString mode = functionMode(p);
    const QString both = QStringLiteral("both");
    if (mode == QLatin1String("x,y,z=fns(t)") || isPointGridMode(mode))
        return {};
    if (isGridMode(mode)) {
        std::vector<std::pair<QString, QString>> out;
        for (QChar v : QStringLiteral("xyz"))
            if (v != mode[0])
                out.emplace_back(both, axisName(p, axisIndex(v)));
        return out;
    }
    return {{both, axisName(p, axisIndex(lineVars(mode)[2]))}};
}

bool plotterRange3D(const Context& ctx, const Widget& p, Axis3D& axis, const QString& dep,
                    std::array<double, 2>& range, const AxisLookup& lookup) {
    // ((Feusz, dataset hierarchy H3) its data in its scope)
    const ExpressionWidgetScope scope(p);
    if (p.typeName() == QLatin1String("point3d")) {
        // Veusz Point3D.getRange()
        const int i = dep == QLatin1String("sx") ? 0 : dep == QLatin1String("sy") ? 1 : 2;
        bool unknown = false;
        const auto data = plotData(ctx.document(), p.settings().setting(kPointData[i]), unknown);
        if (data)
            data->extendRange(range, axis.log(), PlotData::ErrorRange::Separate);
        return !unknown;
    }
    if (p.typeName() == QLatin1String("function3d"))
        return functionRange(ctx, p, axis, dep, range, lookup);
    if (p.typeName() == QLatin1String("surface3d"))
        return surfaceRange(ctx, p, dep, range);
    if (p.typeName() == QLatin1String("volume3d"))
        return volumeRange(ctx, p, axis, dep, range);
    return false;
}

Object* plotterObject3D(DrawTarget& target, const Widget& p, const AxisLookup& lookup,
                        QString& why) {
    // Veusz GenericPlotter3D.drawToObject()
    if (settingBool(p.settings(), QStringLiteral("hide")))
        return nullptr;
    // ((Feusz) its expressions and data scope)
    const ExpressionWidgetScope scope(p);
    Axis3D* axes[3];
    if (!fetchAxes(p, lookup, axes))
        return nullptr;
    if (p.typeName() == QLatin1String("point3d"))
        return point3D(target, p, axes, why);
    if (p.typeName() == QLatin1String("function3d"))
        return function3D(target, p, axes, lookup, why);
    if (p.typeName() == QLatin1String("surface3d"))
        return surface3D(target, p, axes, why);
    if (p.typeName() == QLatin1String("volume3d"))
        return volume3D(target, p, axes, why);
    why = p.typeName();
    return nullptr;
}

} // namespace feusz::render::d3
