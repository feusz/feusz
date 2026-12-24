// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz veusz/widgets/axis3d.py (Copyright (C) 2014
// Jeremy S. Sanders; GPL-2.0-or-later).
#include "render/axis3d.h"

#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/axisticks.h"
#include "render/numberformat.h"
#include "render/recorder.h"
#include "render/style.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace feusz::render::d3 {

using std::numbers::pi;

const SettingsGroup& group(const SettingsGroup& s, const QString& name) {
    const SettingsGroup* g = s.group(name);
    return g ? *g : s; // (never: the spec defines the groups)
}

const SettingsGroup& group(const Widget& w, const QString& name) {
    return group(w.settings(), name);
}

// Veusz Line3D.makeLineProp()
LineProp* makeLineProp(const Context& ctx, const SettingsGroup& line) {
    if (settingBool(line, QStringLiteral("hide")))
        return nullptr;
    const double width = settingNumber(line, QStringLiteral("width"), 1);
    const QString style = settingString(line, QStringLiteral("style"), QStringLiteral("solid"));
    Qt::PenStyle penStyle = Qt::SolidLine;
    std::vector<double> dash;
    if (width == 0) {
        penStyle = Qt::NoPen;
    } else if (style != QLatin1String("solid")) {
        // (a custom dash with Qt's pattern draws as the Qt style does)
        dash = dashPattern(style);
        penStyle = dash.empty() ? Qt::SolidLine : Qt::CustomDashLine;
    }
    const QColor col = ctx.color(settingString(line, QStringLiteral("color")));
    auto* prop = new LineProp(col.redF(), col.greenF(), col.blueF(),
                              settingNumber(line, QStringLiteral("transparency")) * 0.01,
                              settingNumber(line, QStringLiteral("reflectivity")) * 0.01, width,
                              false, penStyle);
    if (!dash.empty())
        prop->setDashPattern(dash);
    return prop;
}

// Veusz Surface3D.makeSurfaceProp()
SurfaceProp* makeSurfaceProp(const Context& ctx, const SettingsGroup& surface) {
    if (settingBool(surface, QStringLiteral("hide")))
        return nullptr;
    const QColor col = ctx.color(settingString(surface, QStringLiteral("color")));
    return new SurfaceProp(col.redF(), col.greenF(), col.blueF(),
                           settingNumber(surface, QStringLiteral("reflectivity"), 50) * 0.01,
                           settingNumber(surface, QStringLiteral("transparency")) * 0.01);
}

namespace {

// Veusz helpers.qtloops.RotatedRectangle.rotateAboutOrigin()
void rotateAboutOrigin(RotatedRect& r, double dtheta) {
    const double c = std::cos(dtheta);
    const double s = std::sin(dtheta);
    const double tcx = r.cx;
    const double tcy = r.cy;
    r.cx = c * tcx - s * tcy;
    r.cy = c * tcy + s * tcx;
    r.angle += dtheta;
}

// Veusz axis3d._AxisLabels: tick labels and the axis label, drawn when
// the scene draws them
class AxisLabels3D : public AxisLabels {
public:
    AxisLabels3D(DrawTarget& target, const Vec3& box1, const Vec3& box2, const ValVector& tickfracs,
                 QStringList ticklabels, const SettingsGroup& ticklabelsprop, QString axislabel,
                 double axislabelposn, const SettingsGroup& axislabelprop)
        : AxisLabels(box1, box2, tickfracs, axislabelposn), m_target(target),
          m_ticklabels(std::move(ticklabels)), m_tickprop(ticklabelsprop),
          m_axislabel(std::move(axislabel)), m_axislabelposn(axislabelposn),
          m_labelprop(axislabelprop) {}

    // Veusz _AxisLabels.drawLabel()
    void drawLabel(QPainter* painter, int index, QPointF pt, QPointF ax1, QPointF ax2,
                   double axangle) override {
        painter->translate(pt.x(), pt.y());

        // angle of axis inclination
        double angle = std::atan2(ax2.y() - ax1.y(), ax2.x() - ax1.x()) * (180 / pi);

        // vector to axis from graph centre
        const double cvecy = std::sin(axangle * pi / 180);
        const double cvecx = std::cos(axangle * pi / 180);

        // character upright vector
        const double avecy = std::sin((angle - 90) * pi / 180);
        const double avecx = std::cos((angle - 90) * pi / 180);
        const double dot = cvecx * avecx + cvecy * avecy;

        // flip depending on relative direction of label and graph centre
        if (dot < 0) {
            angle = angle + 180;
            if (angle > 180)
                angle = angle - 360;
        }

        // flip if upside down
        int valign;
        if (angle < -90 || angle > 90) {
            angle = angle + 180;
            valign = 1;
        } else {
            valign = -1;
        }

        painter->rotate(angle);

        if (index >= 0)
            drawTickLabel(painter, pt.x(), pt.y(), angle, index, valign);
        else
            drawAxisLabel(painter, valign);
    }

private:
    // the text, drawn at the painter's origin as Veusz draws it
    void render(QPainter* painter, TextRenderer& r) {
        DisplayList local(m_target.out.pageSize());
        r.render(local);
        appendTransformed(m_target.out, local, painter->worldTransform());
    }

    // Veusz _AxisLabels.drawTickLabel()
    void drawTickLabel(QPainter* painter, double x, double y, double angle, int index, int valign) {
        const Context& ctx = m_target.ctx;
        TextRenderer renderer(ctx, ctx.font(m_tickprop), ctx.textColor(m_tickprop), 0, 0,
                              m_ticklabels.value(index), 0, valign, 0, true);

        // get text bounds
        RotatedRect rect = renderer.tightBounds();
        rotateAboutOrigin(rect, angle * pi / 180);
        rect.cx += x;
        rect.cy += y;

        // draw text if it doesn't overlap with existing text
        if (!m_target.textrects.willOverlap(rect)) {
            render(painter, renderer);
            m_target.textrects.add(rect);
        }
    }

    // Veusz _AxisLabels.drawAxisLabel()
    void drawAxisLabel(QPainter* painter, int valign) {
        const Context& ctx = m_target.ctx;

        // y increment from labels closer to axis
        double deltay = 0;
        if (!m_ticklabels.isEmpty())
            deltay = valign * ctx.metrics().lineSpacing(ctx.font(m_tickprop));

        // change alignment depending on label position
        int halign = 0;
        if (m_axislabelposn == 0.)
            halign = -1;
        else if (m_axislabelposn == 1.)
            halign = 1;

        TextRenderer renderer(ctx, ctx.font(m_labelprop), ctx.textColor(m_labelprop), 0, deltay,
                              m_axislabel, halign, valign, 0, true);
        render(painter, renderer);
    }

    DrawTarget& m_target;
    QStringList m_ticklabels;
    const SettingsGroup& m_tickprop;
    QString m_axislabel;
    double m_axislabelposn;
    const SettingsGroup& m_labelprop;
};

} // namespace

Axis3D::Axis3D(const Context& ctx, const Widget& w) : m_ctx(ctx), m_w(w) {
    const SettingsGroup& s = w.settings();
    m_log = settingBool(s, QStringLiteral("log"));
    m_minAuto = !floatOrAuto(s, QStringLiteral("min"));
    m_maxAuto = !floatOrAuto(s, QStringLiteral("max"));
    setAutoRange(std::nullopt);
}

QString Axis3D::direction() const {
    return settingString(m_w.settings(), QStringLiteral("direction"), QStringLiteral("x"));
}

double Axis3D::lowerPosition() const {
    return settingNumber(m_w.settings(), QStringLiteral("lowerPosition"), 0);
}

double Axis3D::upperPosition() const {
    return settingNumber(m_w.settings(), QStringLiteral("upperPosition"), 1);
}

void Axis3D::setAutoRange(std::optional<std::array<double, 2>> autorange) {
    if (autorange) {
        const double scale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
        m_autorange = {(*autorange)[0] * scale, (*autorange)[1] * scale};
        if (m_log)
            m_autorange[0] = std::max(1e-99, m_autorange[0]);
    } else {
        m_autorange = m_log ? std::array<double, 2>{1e-2, 1.} : std::array<double, 2>{0., 1.};
    }
}

void Axis3D::computePlottedRange() {
    if (m_computed)
        return;
    m_computed = true;
    const SettingsGroup& s = m_w.settings();
    m_range = {m_minAuto ? m_autorange[0] : *floatOrAuto(s, QStringLiteral("min")),
               m_maxAuto ? m_autorange[1] : *floatOrAuto(s, QStringLiteral("max"))};

    // tweak range to make sure things don't blow up further down the line
    if (std::abs(m_range[0] - m_range[1]) < (std::abs(m_range[0]) + std::abs(m_range[1])) * 1e-8)
        m_range[1] = m_range[0] + std::max(1., m_range[0] * 0.1);

    // handle axis values round the wrong way
    const bool invertaxis = m_range[0] > m_range[1];
    if (invertaxis)
        std::swap(m_range[0], m_range[1]);

    // make sure log axes don't blow up
    if (m_log) {
        m_range[0] = std::max(m_range[0], 1e-99);
        m_range[1] = std::max(m_range[1], 1e-99);
        if (m_range[0] == m_range[1])
            m_range[1] = m_range[0] * 2;
    }

    // Veusz AutoRange.adjustPlottedRange()
    const QString rng = settingString(s, QStringLiteral("autoRange"), QStringLiteral("next-tick"));
    if (const auto fracs = autoRangeFracs(rng)) {
        const auto orig = m_range;
        if (m_log) {
            const double logrng = std::abs(std::log(m_range[1]) - std::log(m_range[0]));
            if (m_minAuto)
                m_range[0] /= std::exp(logrng * fracs->first);
            if (m_maxAuto)
                m_range[1] *= std::exp(logrng * fracs->second);
        } else {
            const double r = m_range[1] - m_range[0];
            if (m_minAuto)
                m_range[0] -= r * fracs->first;
            if (m_maxAuto)
                m_range[1] += r * fracs->second;
        }
        if (m_range[1] <= m_range[0])
            m_range = orig;
    }

    computeTicks();

    // invert bounds if axis was inverted
    if (invertaxis)
        std::swap(m_range[0], m_range[1]);
}

QString Axis3D::unsupported() {
    computePlottedRange();
    return m_ticksOk ? QString() : QStringLiteral("axis3d (dates out of range)");
}

Vec Axis3D::dataToLogicalCoords(const Vec& vals, bool scaling) {
    computePlottedRange();
    const double datascale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    const double lower = lowerPosition();
    const double upper = upperPosition();
    Vec out(vals.size());
    for (size_t i = 0; i < vals.size(); ++i) {
        const double v = scaling ? vals[i] * datascale : vals[i];
        double frac;
        if (m_log) {
            const double log1 = std::log(m_range[0]);
            const double log2 = std::log(m_range[1]);
            frac = (std::log(std::clamp(v, 1e-99, 1e99)) - log1) / (log2 - log1);
        } else {
            frac = (v - m_range[0]) / (m_range[1] - m_range[0]);
        }
        out[i] = lower + frac * (upper - lower);
    }
    return out;
}

Object* Axis3D::drawToObject(DrawTarget& target) {
    computePlottedRange();
    const SettingsGroup& s = m_w.settings();
    const QString dirn = direction();

    auto* cont = new ObjectContainer();
    const auto linecoords = addAxisLine(cont, dirn);
    addAxisTicks(target, cont, dirn, linecoords, group(s, QStringLiteral("MajorTicks")),
                 &group(s, QStringLiteral("TickLabels")), m_major);
    addAxisTicks(target, cont, dirn, linecoords, group(s, QStringLiteral("MinorTicks")), nullptr,
                 m_minor);
    addGridLines(cont, dirn, group(s, QStringLiteral("GridLines")), m_major);
    addGridLines(cont, dirn, group(s, QStringLiteral("MinorGridLines")), m_minor);
    return cont;
}

void Axis3D::computeTicks() {
    const SettingsGroup& s = m_w.settings();
    const SettingsGroup& major = group(s, QStringLiteral("MajorTicks"));
    const SettingsGroup& minor = group(s, QStringLiteral("MinorTicks"));
    const bool nexttick = settingString(s, QStringLiteral("autoRange"),
                                        QStringLiteral("next-tick")) == QLatin1String("next-tick");
    const QString mode = settingString(s, QStringLiteral("mode"), QStringLiteral("numeric"));
    if (mode == QLatin1String("datetime")) {
        DateTicks t;
        t.minval = m_range[0];
        t.maxval = m_range[1];
        t.numticks = int(settingNumber(major, QStringLiteral("number"), 6));
        t.numminorticks = int(settingNumber(minor, QStringLiteral("number"), 20));
        t.extendmin = nexttick && m_minAuto;
        t.extendmax = nexttick && m_maxAuto;
        m_ticksOk = t.compute();
        m_range = {t.minval, t.maxval};
        m_major = t.tickvals;
        m_minor = t.minorticks;
        m_autoformat = t.autoformat;
    } else {
        AxisTicks t;
        t.minval = m_range[0];
        t.maxval = m_range[1];
        t.numticks = int(settingNumber(major, QStringLiteral("number"), 6));
        t.numminorticks = int(settingNumber(minor, QStringLiteral("number"), 20));
        t.extendmin = nexttick && m_minAuto;
        t.extendmax = nexttick && m_maxAuto;
        t.logaxis = m_log;
        t.compute();
        m_range = {t.minval, t.maxval};
        m_major = t.tickvals;
        m_minor = t.minorticks;
        m_autoformat = t.autoformat;
    }

    // override values if requested
    const Vec manual = floatList(major, QStringLiteral("manualTicks"));
    if (!manual.empty()) {
        m_major.clear();
        for (double v : manual)
            if (v >= m_range[0] && v <= m_range[1])
                m_major.push_back(v);
    }
}

std::vector<std::pair<double, double>> Axis3D::autoMirrorCombs() const {
    const SettingsGroup& s = m_w.settings();
    const double op1 = settingNumber(s, QStringLiteral("otherPosition1"), 0);
    const double op2 = settingNumber(s, QStringLiteral("otherPosition2"), 0);
    if (!settingBool(s, QStringLiteral("autoMirror"), true))
        return {{op1, op2}};
    const Vec op1list = (op1 == 0 || op1 == 1) ? Vec{1, 0} : Vec{op1};
    const Vec op2list = (op2 == 0 || op2 == 1) ? Vec{1, 0} : Vec{op2};
    std::vector<std::pair<double, double>> out;
    for (double a : op1list) // (itertools.product)
        for (double b : op2list)
            out.emplace_back(a, b);
    return out;
}

Axis3D::Point Axis3D::place(const QString& dirn, double along, double o1, double o2) {
    if (dirn == QLatin1String("x"))
        return {along, o1, o2};
    if (dirn == QLatin1String("y"))
        return {o1, along, o2};
    return {o1, o2, along};
}

std::vector<std::pair<Axis3D::Point, Axis3D::Point>> Axis3D::addAxisLine(ObjectContainer* cont,
                                                                         const QString& dirn) {
    const double lower = lowerPosition();
    const double upper = upperPosition();
    std::vector<std::pair<Point, Point>> out;
    ValVector startpts, endpts;
    for (const auto& [op1, op2] : autoMirrorCombs()) {
        out.emplace_back(place(dirn, lower, op1, op2), place(dirn, upper, op1, op2));
        append(startpts, out.back().first);
        append(endpts, out.back().second);
    }
    const SettingsGroup& line = group(m_w, QStringLiteral("Line"));
    if (!settingBool(line, QStringLiteral("hide")))
        cont->addObject(new LineSegments(startpts, endpts, makeLineProp(m_ctx, line)));
    return out;
}

void Axis3D::addLabels(DrawTarget& target, ObjectContainer* cont,
                       const std::vector<std::pair<Point, Point>>& linecoords,
                       const SettingsGroup& ticklabelsprop, const Vec& tickfracs,
                       const Vec& tickvals) {
    // (Veusz returns here, losing the axis label with the tick labels:
    // Veusz #288; Feusz keeps the axis label)
    const bool hideTicks = settingBool(ticklabelsprop, QStringLiteral("hide"));
    // make strings for labels
    QString fmt = settingString(ticklabelsprop, QStringLiteral("format"), QStringLiteral("Auto"));
    if (fmt.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        fmt = m_autoformat;
    const double scale = settingNumber(ticklabelsprop, QStringLiteral("scale"), 1);
    QStringList ticklabels;
    for (double v : tickvals)
        ticklabels << formatNumber(v * scale, fmt, m_ctx.decimalPoint());

    // disable drawing of label
    const SettingsGroup& axislabelprop = group(m_w, QStringLiteral("Label"));
    QString axislabel = settingString(m_w.settings(), QStringLiteral("label"));
    double axislabelposn = -1;
    if (settingBool(axislabelprop, QStringLiteral("hide"))) {
        axislabel.clear();
    } else {
        const QString pos =
            settingString(axislabelprop, QStringLiteral("position"), QStringLiteral("centre"));
        axislabelposn = pos == QLatin1String("at-minimum")   ? 0
                        : pos == QLatin1String("at-maximum") ? 1
                                                             : 0.5;
    }

    // this is to get the z ordering of the ends of axes correct
    // where two axes join together
    ValVector tf = hideTicks ? ValVector() : ValVector(tickfracs);
    if (hideTicks)
        ticklabels.clear();
    if (hideTicks && axislabel.isEmpty())
        return;
    for (double& f : tf) {
        if (f == 0.)
            f = 0.00001;
        else if (f == 1.)
            f = 0.99999;
    }
    auto* atl = new AxisLabels3D(target, Vec3(0, 0, 0), Vec3(1, 1, 1), tf, ticklabels,
                                 ticklabelsprop, axislabel, axislabelposn, axislabelprop);
    for (const auto& [start, end] : linecoords)
        atl->addAxisChoice(Vec3(start[0], start[1], start[2]), Vec3(end[0], end[1], end[2]));
    cont->addObject(atl);
}

void Axis3D::addAxisTicks(DrawTarget& target, ObjectContainer* cont, const QString& dirn,
                          const std::vector<std::pair<Point, Point>>& linecoords,
                          const SettingsGroup& tickprops, const SettingsGroup* ticklabelsprop,
                          const Vec& tickvals) {
    const double ticklen = settingNumber(tickprops, QStringLiteral("length"), 20) * 1e-3;
    const Vec tfracs = dataToLogicalCoords(tickvals, false);

    // (N.ravel(N.column_stack(...)) of each set, concatenated)
    ValVector startpts, endpts;
    for (const auto& [op1, op2] : autoMirrorCombs()) {
        const double op1b = op1 + ticklen * (op1 < 0.5 ? 1 : -1);
        const double op2b = op2 + ticklen * (op2 < 0.5 ? 1 : -1);
        for (double f : tfracs) {
            append(startpts, place(dirn, f, op1, op2));
            append(endpts, place(dirn, f, op1b, op2));
        }
        for (double f : tfracs) {
            append(startpts, place(dirn, f, op1, op2));
            append(endpts, place(dirn, f, op1, op2b));
        }
    }

    // add labels for ticks and axis label
    if (ticklabelsprop)
        addLabels(target, cont, linecoords, *ticklabelsprop, tfracs, tickvals);

    // add ticks themselves
    if (!settingBool(tickprops, QStringLiteral("hide")))
        cont->addObject(new LineSegments(startpts, endpts, makeLineProp(m_ctx, tickprops)));
}

void Axis3D::addGridLines(ObjectContainer* cont, const QString& dirn,
                          const SettingsGroup& gridprops, const Vec& tickvals) {
    if (settingBool(gridprops, QStringLiteral("hide")))
        return;
    const Vec tfracs = dataToLogicalCoords(tickvals, false);

    // positions of grid lines for an x axis (other coordinates), and
    // the norm of each face, so only the back of the cube is drawn
    static const double pts1[4][2] = {{0, 0}, {0, 0}, {1, 1}, {1, 1}};
    static const double pts2[4][2] = {{0, 1}, {1, 0}, {0, 1}, {1, 0}};
    static const double norms[4][3] = {{0, 1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}};

    // swap coordinates for other axes: (a, b, c) -> (c, a, b) for y,
    // (b, c, a) for z
    auto swap = [&](const Point& p) -> Point {
        if (dirn == QLatin1String("y"))
            return {p[2], p[0], p[1]};
        if (dirn == QLatin1String("z"))
            return {p[1], p[2], p[0]};
        return p;
    };

    // add lines on each face
    for (int face = 0; face < 4; ++face) {
        const Point n = swap({norms[face][0], norms[face][1], norms[face][2]});
        auto* fc = new FacingContainer(Vec3(n[0], n[1], n[2]));
        ValVector c1, c2;
        for (double f : tfracs) {
            append(c1, swap({f, pts1[face][0], pts1[face][1]}));
            append(c2, swap({f, pts2[face][0], pts2[face][1]}));
        }
        fc->addObject(new LineSegments(c1, c2, makeLineProp(m_ctx, gridprops)));
        cont->addObject(fc);
    }
}

Vec Axis3D::transformToAxis(const Vec& v) const {
    const double datascale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    Vec out(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        const double x = v[i] * datascale;
        out[i] = m_log ? std::log(x) : x;
    }
    return out;
}

Vec Axis3D::transformFromAxis(const Vec& v) const {
    // (D23: Veusz divides by the scale before the exponential, which is not
    // the inverse of transformToAxis())
    Vec out = v;
    if (m_log)
        for (double& x : out)
            x = std::exp(x);
    return graphToData(std::move(out));
}

Vec Axis3D::graphToData(Vec v) const {
    const double datascale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    const double scale = datascale == 0 ? 0 : 1 / datascale;
    for (double& x : v)
        x *= scale;
    return v;
}

} // namespace feusz::render::d3
