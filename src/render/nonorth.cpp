// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/nonorth.h"
#include "render/palette.h"

#include "render/axisticks.h"
#include "render/clip.h"
#include "render/numberformat.h"
#include "render/picker.h"
#include "render/plotters.h"
#include "render/style.h"
#include "render/text.h"
#include "render/xyplot.h"

#include "core/error.h"
#include "core/expression.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <variant>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;
using std::numbers::pi;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

bool hidden(const SettingsGroup& g) { return settingBool(g, QStringLiteral("hide")); }

// Python min() and max() of two floats (the first if either is nan)
double pymin(double a, double b) { return b < a ? b : a; }
double pymax(double a, double b) { return b > a ? b : a; }

// numpy nanmin() and nanmax(): nan if all values are
double nanmin(const Vec& v) {
    double r = std::numeric_limits<double>::quiet_NaN();
    for (double x : v)
        if (!std::isnan(x) && !(x >= r))
            r = x;
    return r;
}
double nanmax(const Vec& v) {
    double r = std::numeric_limits<double>::quiet_NaN();
    for (double x : v)
        if (!std::isnan(x) && !(x <= r))
            r = x;
    return r;
}

// Veusz plotLinesToPainter() without clipping: the lines as one path
void lines(DisplayList& out, const Vec& x1, const Vec& y1, const Vec& x2, const Vec& y2,
           const Stroke& pen) {
    QPainterPath p;
    for (size_t i = 0; i < std::min({x1.size(), y1.size(), x2.size(), y2.size()}); ++i) {
        p.moveTo(x1[i], y1[i]);
        p.lineTo(x2[i], y2[i]);
    }
    if (!p.isEmpty())
        out.strokePath(p, pen);
}

// Veusz plotClippedPolyline(): clipped to `clip` grown by the pen width
void clippedPolyline(DisplayList& out, const QRectF& clip, const QPolygonF& pts,
                     const Stroke& pen) {
    const double lw = pen.width;
    for (const QPolygonF& part : clipPolyline(clip.adjusted(-lw, -lw, lw, lw), pts)) {
        QPainterPath p;
        p.addPolygon(part);
        out.strokePath(p, pen);
    }
}

// The items of `part` drawn in the frame `t` (rotated by `angle` degrees),
// as Veusz draws with a transformed painter
void appendTransformed(DisplayList& out, const DisplayList& part, const QTransform& t,
                       double angle) {
    // (markers as a path each, transformed one by one)
    const DisplayList flat = part.expanded();
    for (Item item : flat.items()) {
        if (auto* p = std::get_if<PathItem>(&item)) {
            p->path = t.map(p->path);
            if (p->fill && p->fill->gradient) // (Feusz: its box, with the path)
                p->fill->gradient->box = t.mapRect(p->fill->gradient->box);
        } else if (auto* text = std::get_if<TextItem>(&item)) {
            text->origin = t.map(text->origin);
            text->angle += angle;
        } else if (auto* c = std::get_if<ClipBegin>(&item)) {
            c->path = t.map(c->path);
        }
        out.add(std::move(item));
    }
}

// Veusz NonOrthGraph
class NonOrthGraph {
public:
    NonOrthGraph(const Context& ctx, const Widget& w) : m_ctx(ctx), m_w(w), m_s(w.settings()) {}
    virtual ~NonOrthGraph() = default;
    // whether it shows a range of no size, in which nothing has a place
    virtual bool empty() const { return false; }

    // Veusz drawGraph(): the coordinates of the graph, and its background.
    // `range` is the data range [mina, maxa, minb, maxb] if any.
    virtual void drawGraph(DisplayList& out, const QRectF& bounds,
                           const std::optional<std::array<double, 4>>& range) = 0;
    virtual void drawAxes(DisplayList& out) = 0;
    // Veusz setClip()
    virtual QPainterPath clipPath() const = 0;
    // Veusz graphToPlotCoords()
    virtual void toPlot(const Vec& a, const Vec& b, Vec& x, Vec& y) const = 0;
    // Veusz coordRanges(): [[mina, maxa], [minb, maxb]]
    virtual std::array<std::array<double, 2>, 2> coordRanges() const = 0;
    // Veusz drawFillPts(): the fill of a line through the points
    virtual void drawFillPts(DisplayList& out, const SettingsGroup& fill, const QRectF& clip,
                             const Vec& x, const Vec& y) const = 0;

protected:
    // Veusz brushExtFillPolygon()
    void fillPolygon(DisplayList& out, const SettingsGroup& fill, const QRectF& clip,
                     const QPolygonF& poly) const {
        if (hidden(fill))
            return;
        QPainterPath path;
        path.addPolygon(clipPolygon(poly, clip));
        m_ctx.fillPath(out, fill, path);
    }
    // Veusz brushExtFillPath() of the background, stroked with the border
    void background(DisplayList& out, const QPainterPath& path) const {
        m_ctx.fillPath(out, group(m_w, QStringLiteral("Background")), path,
                       m_ctx.stroke(group(m_w, QStringLiteral("Border"))));
    }

    const Context& m_ctx;
    const Widget& m_w;
    const SettingsGroup& m_s;
};

// Veusz polar.radianToAlign(): the alignment of a label at angle `a`
std::pair<int, int> radianToAlign(double a) {
    double f = a / (2 * pi);
    while (f < 0)
        f += 1;
    while (f >= 1)
        f -= 1;
    if (f == 0)
        return {-1, 1};
    if (f < 0.25)
        return {-1, 1};
    if (f == 0.25)
        return {0, 1};
    if (f < 0.5)
        return {1, 1};
    if (f == 0.5)
        return {1, 0};
    if (f < 0.75)
        return {1, -1};
    if (f == 0.75)
        return {0, -1};
    return {-1, -1};
}

// Veusz Polar
class Polar final : public NonOrthGraph {
public:
    using NonOrthGraph::NonOrthGraph;

    void drawGraph(DisplayList& out, const QRectF& b,
                   const std::optional<std::array<double, 4>>& range) override {
        const std::array<double, 4> dr = range.value_or(std::array<double, 4>{0, 1, 0, 1});
        const auto maxr = floatOrAuto(m_s, QStringLiteral("maxradius"));
        const auto minr = floatOrAuto(m_s, QStringLiteral("minradius"));
        m_maxr = maxr ? *maxr : dr[1];
        if (minr)
            m_minr = *minr;
        else if (log())
            m_minr = dr[0] > 0 ? dr[0] : m_maxr / 100.;
        else
            m_minr = dr[0] >= 0 ? 0. : dr[0];
        // stop negative values
        if (log()) {
            m_minr = std::clamp(m_minr, 1e-99, 1e99);
            m_maxr = std::clamp(m_maxr, 1e-99, 1e99);
        }
        if (m_minr == m_maxr)
            m_maxr = m_minr + 1;

        m_xscale = (b.right() - b.left()) * 0.5;
        m_yscale = (b.bottom() - b.top()) * 0.5;
        m_xc = 0.5 * (b.left() + b.right());
        m_yc = 0.5 * (b.bottom() + b.top());
        m_bounds = b;

        QPainterPath path;
        path.addEllipse(b);
        background(out, path);
    }

    QPainterPath clipPath() const override {
        QPainterPath p;
        p.addEllipse(m_bounds);
        return p;
    }

    std::array<std::array<double, 2>, 2> coordRanges() const override {
        const QString u = units();
        const double full = u == QLatin1String("radians")       ? 2 * pi
                            : u == QLatin1String("fractions")   ? 1.
                            : u == QLatin1String("percentages") ? 100.
                                                                : 360.;
        return {{{m_minr, m_maxr}, {0., full}}};
    }

    void toPlot(const Vec& a, const Vec& b, Vec& x, Vec& y) const override {
        const size_t n = std::min(a.size(), b.size());
        x.resize(n);
        y.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const double r = plotRadius(a[i]), t = plotAngle(b[i]);
            x[i] = m_xc + r * std::cos(t) * m_xscale;
            y[i] = m_yc + r * std::sin(t) * m_yscale;
        }
    }

    void drawFillPts(DisplayList& out, const SettingsGroup& fill, const QRectF& clip,
                     const Vec& x, const Vec& y) const override {
        QPolygonF pts = polygonFrom({&x, &y});
        const QString type =
            settingString(fill, QStringLiteral("filltype"), QStringLiteral("center"));
        if (type == QLatin1String("center")) {
            pts << QPointF(m_xc, m_yc);
            fillPolygon(out, fill, clip, pts);
        } else if (type == QLatin1String("outside")) {
            QPainterPath pp;
            pp.moveTo(m_xc, m_yc);
            pp.arcTo(clip, 0, 360);
            pp.addPolygon(pts);
            m_ctx.fillPath(out, fill, pp);
        } else if (type == QLatin1String("polygon")) {
            fillPolygon(out, fill, clip, pts);
        }
    }

    void drawAxes(DisplayList& out) override {
        const SettingsGroup& spokes = group(m_w, QStringLiteral("SpokeLine"));
        const SettingsGroup& radii = group(m_w, QStringLiteral("RadiiLine"));

        AxisTicks atick;
        atick.minval = std::min(m_minr, m_maxr);
        atick.maxval = std::max(m_minr, m_maxr);
        atick.numticks = int(settingNumber(radii, QStringLiteral("number"), 6));
        atick.numminorticks = atick.numticks * 4;
        atick.logaxis = log();
        atick.compute();
        Vec majtick = atick.tickvals;
        // drop 0 at origin
        if (m_minr == 0. && !log() && !majtick.empty())
            majtick.erase(majtick.begin());

        // ticks as circles
        if (!hidden(radii))
            if (const auto pen = m_ctx.stroke(radii)) {
                for (double tick : majtick) {
                    const double radius = plotRadius(tick);
                    if (radius > 0) {
                        QPainterPath p;
                        p.addEllipse(QRectF(
                            QPointF(m_xc - radius * m_xscale, m_yc - radius * m_yscale),
                            QPointF(m_xc + radius * m_xscale, m_yc + radius * m_yscale)));
                        out.strokePath(p, *pen);
                    }
                }
            }

        const SettingsGroup& tl = group(m_w, QStringLiteral("TickLabels"));
        const double scale = settingNumber(tl, QStringLiteral("scale"), 1);
        QString fmt = settingString(tl, QStringLiteral("format"), QStringLiteral("Auto"));
        if (fmt == QLatin1String("Auto"))
            fmt = atick.autoformat;
        const Font font = m_ctx.font(tl);
        const QColor color = m_ctx.textColor(tl);

        if (!settingBool(tl, QStringLiteral("hideradial")))
            for (double tick : majtick) {
                const QString num = formatNumber(tick * scale, fmt, m_ctx.decimalPoint());
                const double x = plotRadius(tick) * m_xscale + m_xc;
                TextRenderer(m_ctx, font, color, x, m_yc, num, -1, -1, 0, true).render(out);
            }

        const int numspokes = std::max(1, int(settingNumber(spokes, QStringLiteral("number"), 12)));
        QStringList labels;
        const QString u = units();
        for (int i = 0; i < numspokes; ++i) {
            if (u == QLatin1String("radians")) {
                // as Python's fractions module, then '%iπ/%i'
                const int g = std::gcd(2 * i, numspokes);
                const int num = 2 * i / g, den = numspokes / g;
                if (num == 0) {
                    labels << QStringLiteral("0");
                } else {
                    // (Veusz strips every leading '1' with lstrip('1'),
                    // which makes 11π/6 "π/6": Veusz #848; Feusz drops
                    // only a coefficient of 1)
                    QString txt = num == 1 ? QStringLiteral("π")
                                           : QStringLiteral("%1π").arg(num);
                    if (den != 1)
                        txt += QStringLiteral("/%1").arg(den);
                    labels << txt;
                }
            } else if (u == QLatin1String("fractions")) {
                QString txt = QString::number(double(i) / numspokes, 'f', 2);
                while (txt.endsWith(QLatin1Char('0')))
                    txt.chop(1);
                while (txt.endsWith(QLatin1Char('.')))
                    txt.chop(1);
                labels << txt;
            } else if (u == QLatin1String("percentages")) {
                QString txt = QString::number(100. * i / numspokes, 'f', 1);
                if (txt.endsWith(QLatin1String(".0")))
                    txt.chop(2);
                labels << txt;
            } else {
                // numpy.linspace(0, 360, numspokes + 1), as '%g°'
                const double v = double(i) * (360. / numspokes);
                labels << QString::number(v, 'g', 6) + QChar(0xb0);
            }
        }
        if (settingString(m_s, QStringLiteral("direction"), QStringLiteral("anticlockwise")) ==
            QLatin1String("anticlockwise"))
            std::reverse(labels.begin() + 1, labels.end());

        // the angles the spokes lie at (0 to the right), rotated with 0
        const QString pos0 =
            settingString(m_s, QStringLiteral("position0"), QStringLiteral("right"));
        Vec angles;
        for (int i = 0; i < numspokes; ++i) {
            double a = 2 * pi * i / numspokes;
            if (pos0 == QLatin1String("top"))
                a -= pi / 2;
            else if (pos0 == QLatin1String("left"))
                a += pi;
            else if (pos0 == QLatin1String("bottom"))
                a += pi / 2;
            angles.push_back(a);
        }

        if (!settingBool(tl, QStringLiteral("hidetangential")))
            for (int i = 0; i < numspokes; ++i) {
                const auto [ah, av] = radianToAlign(angles[size_t(i)]);
                const double x = m_xc + std::cos(angles[size_t(i)]) * m_xscale;
                const double y = m_yc + std::sin(angles[size_t(i)]) * m_yscale;
                TextRenderer(m_ctx, font, color, x, y, labels[i], ah, av, 0, true).render(out);
            }

        // spokes
        if (!hidden(spokes))
            if (const auto pen = m_ctx.stroke(spokes)) {
                const double angle = 2 * pi / numspokes;
                Vec x1, y1, x2, y2;
                for (int i = 0; i < numspokes; ++i) {
                    x1.push_back(m_xc);
                    y1.push_back(m_yc);
                    x2.push_back(m_xc + std::cos(angle * i) * m_xscale);
                    y2.push_back(m_yc + std::sin(angle * i) * m_yscale);
                }
                lines(out, x1, y1, x2, y2, *pen);
            }
    }

private:
    bool log() const { return settingBool(m_s, QStringLiteral("log")); }
    QString units() const {
        return settingString(m_s, QStringLiteral("units"), QStringLiteral("degrees"));
    }

    // Veusz toPlotRadius(): a fraction of the radius, at least 0
    double plotRadius(double radius) const {
        double r;
        if (log()) {
            const double logmin = std::log(m_minr), logmax = std::log(m_maxr);
            r = (std::log(std::clamp(radius, 1e-99, 1e99)) - logmin) / (logmax - logmin);
        } else {
            r = (radius - m_minr) / (m_maxr - m_minr);
        }
        return r > 0. ? r : 0.;
    }

    // Veusz toPlotAngle(): radians on the page
    double plotAngle(double angle) const {
        const QString u = units();
        const double mult = u == QLatin1String("radians")       ? 1.
                            : u == QLatin1String("fractions")   ? 2 * pi
                            : u == QLatin1String("percentages") ? 0.02 * pi
                                                                : pi / 180;
        angle = angle * mult;
        if (settingString(m_s, QStringLiteral("direction"), QStringLiteral("anticlockwise")) ==
            QLatin1String("anticlockwise"))
            angle = -angle;
        const QString pos0 =
            settingString(m_s, QStringLiteral("position0"), QStringLiteral("right"));
        angle -= pos0 == QLatin1String("top")      ? 0.5 * pi
                 : pos0 == QLatin1String("left")   ? pi
                 : pos0 == QLatin1String("bottom") ? 1.5 * pi
                                                   : 0.;
        return angle;
    }

    double m_minr = 0, m_maxr = 1;
    double m_xscale = 1, m_yscale = 1, m_xc = 0, m_yc = 0;
    QRectF m_bounds;
};

// Veusz ternary trigonometric constants
constexpr double sin30 = 0.5;
constexpr double sin60 = 0.86602540378, cos30 = 0.86602540378;
constexpr double tan30 = 0.5773502691;

// Veusz ternary.coord_lookup: the plot axes (bottom, left, right) of
// the coordinates a, b and c
std::array<int, 3> coordLookup(const QString& coords) {
    if (coords == QLatin1String("bottom-right"))
        return {0, 2, 1};
    if (coords == QLatin1String("left-bottom"))
        return {1, 0, 2};
    if (coords == QLatin1String("left-right"))
        return {2, 0, 1};
    if (coords == QLatin1String("right-bottom"))
        return {1, 2, 0};
    if (coords == QLatin1String("right-left"))
        return {2, 1, 0};
    return {0, 1, 2}; // bottom-left
}

// Veusz Ternary
class Ternary final : public NonOrthGraph {
public:
    using NonOrthGraph::NonOrthGraph;

    void drawGraph(DisplayList& out, const QRectF& b,
                   const std::optional<std::array<double, 4>>&) override {
        const double xw = b.right() - b.left(), yw = b.bottom() - b.top();
        const double d60 = 60. / 180. * pi;
        const double ang = std::atan2(yw, xw / 2.);
        double widthh, height;
        if (ang > d60) {
            // taller than wider
            widthh = xw / 2;
            height = std::tan(d60) * widthh;
        } else {
            // wider than taller
            height = yw;
            widthh = height / std::tan(d60);
        }
        // box for the equilateral triangle
        m_box = {(b.right() + b.left()) / 2 - widthh, (b.top() + b.bottom()) / 2 - height / 2,
                 (b.right() + b.left()) / 2 + widthh, (b.top() + b.bottom()) / 2 + height / 2};
        m_width = widthh * 2;

        m_tripoly.clear();
        m_tripoly << QPointF(m_box[0], m_box[3]) << QPointF(m_box[0] + widthh, m_box[1])
                  << QPointF(m_box[2], m_box[3]);
        QPainterPath path;
        path.addPolygon(m_tripoly);
        path.closeSubpath();
        background(out, path);

        // origins and size
        m_size = std::max(std::min(settingNumber(m_s, QStringLiteral("fracsize"), 1), 1.), 0.);
        m_orgleft = std::min(settingNumber(m_s, QStringLiteral("originleft"), 0), 1. - m_size);
        m_orgbot = std::min(settingNumber(m_s, QStringLiteral("originbottom"), 0), 1. - m_size);
        m_orgright = 1. - m_orgleft - (m_orgbot + m_size);
    }

    bool empty() const override { return m_size <= 0; }

    QPainterPath clipPath() const override {
        QPainterPath p;
        p.addPolygon(m_tripoly);
        return p;
    }

    std::array<std::array<double, 2>, 2> coordRanges() const override {
        const double mv = maxVal();
        const std::array<std::array<double, 2>, 3> ranges{{
            {m_orgbot * mv, (m_orgbot + m_size) * mv},
            {m_orgleft * mv, (m_orgleft + m_size) * mv},
            {m_orgright * mv, (m_orgright + m_size) * mv},
        }};
        const auto lookup = coordLookup(coords());
        auto index = [&](int v) {
            return size_t(std::find(lookup.begin(), lookup.end(), v) - lookup.begin());
        };
        return {ranges[index(0)], ranges[index(1)]};
    }

    void toPlot(const Vec& a, const Vec& b, Vec& x, Vec& y) const override {
        const double maxval = maxVal();
        const auto lookup = coordLookup(coords());
        const bool reverse = settingBool(m_s, QStringLiteral("reverse"));
        const size_t n = std::min(a.size(), b.size());
        x.resize(n);
        y.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const double an = a[i] / maxval, bn = b[i] / maxval;
            const std::array<double, 3> clist{an, bn, 1. - an - bn};
            const double cbot = (clist[size_t(lookup[0])] - m_orgbot) / m_size;
            double cleft = (clist[size_t(lookup[1])] - m_orgleft) / m_size;
            double cright = (clist[size_t(lookup[2])] - m_orgright) / m_size;
            // from Ingram, 1984, Area, 16, 175
            if (reverse) {
                std::swap(cleft, cright);
                x[i] = (1 - (0.5 * cright + cbot)) * m_width + m_box[0];
            } else {
                x[i] = (0.5 * cright + cbot) * m_width + m_box[0];
            }
            y[i] = m_box[3] - cright * sin60 * m_width;
        }
    }

    void drawFillPts(DisplayList& out, const SettingsGroup& fill, const QRectF& clip,
                     const Vec& x, const Vec& y) const override {
        if (x.empty() || y.empty())
            return;
        QPolygonF pts = polygonFrom({&x, &y});
        const QString type =
            settingString(fill, QStringLiteral("filltype"), QStringLiteral("center"));
        const double x0 = x.front(), y0 = y.front(), xn = x.back(), yn = y.back();
        // (as Veusz, which says this is broken)
        if (type == QLatin1String("left")) {
            pts << QPointF(xn - (yn - m_box[1]) * tan30, m_box[1])
                << QPointF(x0 - (y0 - m_box[1]) * tan30, m_box[1]);
        } else if (type == QLatin1String("right")) {
            pts << QPointF(m_box[2], yn) << QPointF(m_box[2], y0);
        } else if (type == QLatin1String("bottom")) {
            pts << QPointF(xn - (m_box[3] - yn) * tan30, m_box[3])
                << QPointF(x0 - (m_box[3] - y0) * tan30, m_box[3]);
        } else if (type != QLatin1String("polygon")) {
            return;
        }
        fillPolygon(out, fill, clip, pts);
    }

    void drawAxes(DisplayList& out) override {
        // Veusz _computeTickVals() (with a hack so the ends are kept)
        const double d = 1e-6;
        auto ticks = [&](double org, std::optional<std::pair<double, int>> force) {
            AxisTicks t;
            t.minval = org - d;
            t.maxval = org + m_size + d;
            t.numticks = int(settingNumber(group(m_w, QStringLiteral("MajorTicks")),
                                           QStringLiteral("number"), 10));
            t.numminorticks = int(settingNumber(group(m_w, QStringLiteral("MinorTicks")),
                                                QStringLiteral("number"), 50));
            t.forceInterval = force;
            t.compute();
            return t;
        };
        const AxisTicks left = ticks(m_orgleft, std::nullopt);
        const AxisTicks right = ticks(m_orgright, left.interval);
        const AxisTicks bot = ticks(m_orgbot, left.interval);

        drawTickSet(out, group(m_w, QStringLiteral("MajorTicks")),
                    group(m_w, QStringLiteral("GridLines")), bot.tickvals, left.tickvals,
                    right.tickvals, &group(m_w, QStringLiteral("TickLabels")),
                    &group(m_w, QStringLiteral("Label")));
        drawTickSet(out, group(m_w, QStringLiteral("MinorTicks")),
                    group(m_w, QStringLiteral("MinorGridLines")), bot.minorticks,
                    left.minorticks, right.minorticks, nullptr, nullptr);
    }

private:
    double maxVal() const {
        return settingString(m_s, QStringLiteral("mode"), QStringLiteral("percentage")) ==
                       QLatin1String("percentage")
                   ? 100.
                   : 1.;
    }
    QString coords() const {
        return settingString(m_s, QStringLiteral("coords"), QStringLiteral("bottom-left"));
    }

    // Veusz _getLabels()
    QStringList tickLabels(const Vec& ticks, const SettingsGroup& tl) const {
        QString format = settingString(tl, QStringLiteral("format"), QStringLiteral("Auto"));
        const double scale = settingNumber(tl, QStringLiteral("scale"), 1);
        if (format.toLower() == QLatin1String("auto"))
            format = QStringLiteral("%Vg");
        QStringList labels;
        for (double v : ticks)
            labels << formatNumber(v * maxVal() * scale, format, m_ctx.decimalPoint());
        if (settingBool(m_s, QStringLiteral("reverse")))
            std::reverse(labels.begin(), labels.end());
        return labels;
    }

    // Veusz _drawTickSet(): ticks, grid lines and (for major ticks)
    // labels of the three axes
    void drawTickSet(DisplayList& out, const SettingsGroup& tickSet, const SettingsGroup& gridSet,
                     const Vec& tickbot, const Vec& tickleft, const Vec& tickright,
                     const SettingsGroup* tickLabelSet, const SettingsGroup* labelSet) {
        const double tl = m_ctx.distance(tickSet, QStringLiteral("length"));
        const bool reverse = settingBool(m_s, QStringLiteral("reverse"));
        const double revsign = reverse ? -1 : 1;
        constexpr double edge = 1e-6;

        // bottom ticks
        Vec bx1, by1, bx2, by2, gbx1, gby1, gbx2, gby2;
        for (double t : tickbot) {
            const double x1 = (t - m_orgbot) / m_size * m_width + m_box[0], y1 = m_box[3];
            bx1.push_back(x1);
            by1.push_back(y1);
            bx2.push_back(x1 - revsign * tl * sin30);
            by2.push_back(y1 + tl * cos30);
            // grid (not at the edges of the plot)
            const double scaletick = 1 - (t - m_orgbot) / m_size;
            if (scaletick > edge && scaletick < 1 - edge) {
                gbx1.push_back(x1);
                gby1.push_back(y1);
                gbx2.push_back(x1 + scaletick * m_width * sin30);
                gby2.push_back(y1 - scaletick * m_width * cos30);
            }
        }
        // left ticks
        Vec lx1, ly1, lx2, ly2, glx1, gly1, glx2, gly2;
        std::vector<bool> leftEdge; // (Veusz uses these for the right grid)
        for (double t : tickleft) {
            const double x1 =
                -(t - m_orgleft) / m_size * m_width * sin30 + (m_box[0] + m_box[2]) * 0.5;
            const double y1 = (t - m_orgleft) / m_size * m_width * cos30 + m_box[1];
            lx1.push_back(x1);
            ly1.push_back(y1);
            lx2.push_back(reverse ? x1 - tl : x1 - tl * sin30);
            ly2.push_back(reverse ? y1 : y1 - tl * cos30);
            const double scaletick = 1 - (t - m_orgleft) / m_size;
            const bool ne = scaletick > edge && scaletick < 1 - edge;
            leftEdge.push_back(ne);
            if (ne) {
                glx1.push_back(x1);
                gly1.push_back(y1);
                glx2.push_back(x1 + scaletick * m_width * sin30);
                gly2.push_back(m_box[3]);
            }
        }
        // right ticks
        Vec rx1, ry1, rx2, ry2, grx1, gry1, grx2, gry2;
        for (size_t i = 0; i < tickright.size(); ++i) {
            const double t = tickright[i];
            const double x1 = -(t - m_orgright) / m_size * m_width * sin30 + m_box[2];
            const double y1 = -(t - m_orgright) / m_size * m_width * cos30 + m_box[3];
            rx1.push_back(x1);
            ry1.push_back(y1);
            rx2.push_back(reverse ? x1 + tl * sin30 : x1 + tl);
            ry2.push_back(reverse ? y1 - tl * cos30 : y1);
            const double scaletick = 1 - (t - m_orgright) / m_size;
            if (i < leftEdge.size() && leftEdge[i]) {
                grx1.push_back(x1);
                gry1.push_back(y1);
                grx2.push_back(x1 - scaletick * m_width);
                gry2.push_back(y1);
            }
        }

        if (!hidden(gridSet))
            if (const auto pen = m_ctx.stroke(gridSet, true)) {
                lines(out, gbx1, gby1, gbx2, gby2, *pen);
                lines(out, glx1, gly1, glx2, gly2, *pen);
                lines(out, grx1, gry1, grx2, gry2, *pen);
            }

        double bdelta = 0, ldelta = 0, rdelta = 0;
        if (!hidden(tickSet)) {
            if (auto pen = m_ctx.stroke(tickSet, true)) {
                pen->cap = Cap::Flat;
                lines(out, bx1, by1, bx2, by2, *pen);
                lines(out, lx1, ly1, lx2, ly2, *pen);
                lines(out, rx1, ry1, rx2, ry2, *pen);
            }
            ldelta += tl * sin30;
            bdelta += tl * cos30;
            rdelta += tl;
        }

        const TextMetrics& m = m_ctx.metrics();
        if (tickLabelSet && !hidden(*tickLabelSet)) {
            const QStringList tleft = tickLabels(tickleft, *tickLabelSet);
            const QStringList tright = tickLabels(tickright, *tickLabelSet);
            const QStringList tbot = tickLabels(tickbot, *tickLabelSet);
            const Font font = m_ctx.font(*tickLabelSet);
            const QColor color = m_ctx.textColor(*tickLabelSet);
            const double sp = m.leading(font) + m.descent(font);
            const double off = m_ctx.distance(*tickLabelSet, QStringLiteral("offset"));
            double hlabbot = 0, wlableft = 0, wlabright = 0;
            for (qsizetype i = 0; i < tbot.size() && size_t(i) < bx2.size(); ++i) {
                const auto r = TextRenderer(m_ctx, font, color, bx2[size_t(i)],
                                            by2[size_t(i)] + off, tbot[i], 0, 1, 0)
                                   .render(out);
                hlabbot = std::max(hlabbot, r[3] - r[1]);
            }
            for (qsizetype i = 0; i < tleft.size() && size_t(i) < lx2.size(); ++i) {
                const auto r = TextRenderer(m_ctx, font, color, lx2[size_t(i)] - off - sp,
                                            ly2[size_t(i)], tleft[i], 1, 0, 0)
                                   .render(out);
                wlableft = std::max(wlableft, r[2] - r[0]);
            }
            for (qsizetype i = 0; i < tright.size() && size_t(i) < rx2.size(); ++i) {
                const auto r = TextRenderer(m_ctx, font, color, rx2[size_t(i)] + off + sp,
                                            ry2[size_t(i)], tright[i], -1, 0, 0)
                                   .render(out);
                wlabright = std::max(wlabright, r[2] - r[0]);
            }
            bdelta += hlabbot + off + sp;
            ldelta += wlableft + off + sp;
            rdelta += wlabright + off + sp;
        }

        if (labelSet && !hidden(*labelSet)) {
            const Font font = m_ctx.font(*labelSet);
            const QColor color = m_ctx.textColor(*labelSet);
            const double sp = m.leading(font) + m.descent(font);
            const double off = m_ctx.distance(*labelSet, QStringLiteral("offset"));
            const QString position =
                settingString(*labelSet, QStringLiteral("position"), QStringLiteral("centre"));
            const int align = position == QLatin1String("at-minimum")   ? -1
                              : position == QLatin1String("at-maximum") ? 1
                                                                        : 0;
            const double aoffset = align * m_width / 2;

            // bottom label
            TextRenderer(m_ctx, font, color, m_box[0] + m_width / 2 + aoffset,
                         m_box[3] + bdelta + off,
                         settingString(m_s, QStringLiteral("labelbottom")), align, 1)
                .render(out);
            // left and right labels, in rotated frames (both offset by
            // the left delta, as Veusz)
            auto rotated = [&](const QString& text, double xfrac, double angle) {
                DisplayList part(out.pageSize());
                TextRenderer(m_ctx, font, color, 0, -sp, text, -align, -1).render(part);
                QTransform t;
                t.translate(m_box[0] + m_width * xfrac, 0.5 * (m_box[1] + m_box[3]));
                t.rotate(angle);
                t.translate(-aoffset, -ldelta - off);
                appendTransformed(out, part, t, angle);
            };
            rotated(settingString(m_s, QStringLiteral("labelleft")), 0.25, -60);
            rotated(settingString(m_s, QStringLiteral("labelright")), 0.75, 60);
        }
        Q_UNUSED(rdelta);
    }

    std::array<double, 4> m_box{0, 0, 1, 1};
    double m_width = 1;
    QPolygonF m_tripoly;
    double m_size = 1, m_orgleft = 0, m_orgbot = 0, m_orgright = 0;
};

// Veusz NonOrthPoint.draw()
QString drawPoint(const Context& ctx, DisplayList& out, const NonOrthGraph& g, const Widget& w,
                  const QRectF& posn, PickSet* pick) {
    const SettingsGroup& s = w.settings();
    bool unknown = false;
    const auto d1 = plotData(ctx.document(), s.setting(QStringLiteral("data1")), unknown);
    const auto d2 = plotData(ctx.document(), s.setting(QStringLiteral("data2")), unknown);
    std::optional<PlotData> cv;
    if (const SettingsGroup* c = s.group(QStringLiteral("Color")))
        cv = plotData(ctx.document(), c->setting(QStringLiteral("points")), unknown);
    std::optional<PlotData> sv =
        plotData(ctx.document(), s.setting(QStringLiteral("scalePoints")), unknown);
    if (unknown)
        return QStringLiteral("nonorthpoint (data needs Python)");
    if (!d1 || !d2 || d1->data.empty() || d2->data.empty())
        return {};
    if (pick) {
        // Veusz DiscretePickable: every point, labelled by data1 and data2
        const Setting* s1 = s.setting(QStringLiteral("data1"));
        const Setting* s2 = s.setting(QStringLiteral("data2"));
        const size_t n = std::min(d1->data.size(), d2->data.size());
        pick->path = w.path();
        pick->xlabel = s1->toUIText();
        pick->ylabel = s2->toUIText();
        pick->xdate = settingNamesDates(ctx.document(), s1);
        pick->ydate = settingNamesDates(ctx.document(), s2);
        pick->indexed = true;
        pick->x.assign(d1->data.begin(), d1->data.begin() + qsizetype(n));
        pick->y.assign(d2->data.begin(), d2->data.begin() + qsizetype(n));
        g.toPlot(pick->x, pick->y, pick->px, pick->py);
    }
    if (cv && cv->data.empty())
        cv.reset();
    if (sv && sv->data.empty())
        sv.reset();

    // the labels, repeated for every point
    QStringList texts;
    if (const Setting* lst = s.setting(QStringLiteral("labels"));
        lst && !lst->value().toString().isEmpty()) {
        const auto t = datasetOrStrTexts(ctx, lst);
        if (!t)
            return QStringLiteral("nonorthpoint (labels need Python)");
        const qsizetype length = qsizetype(std::min(d1->data.size(), d2->data.size()));
        if (!t->isEmpty())
            for (qsizetype i = 0; i < length; ++i)
                texts << (*t)[i % t->size()];
        for (const QString& text : texts)
            if (text.contains(QLatin1String("%{{")) && !canExpandTextExpressions())
                return QStringLiteral("nonorthpoint (labels with an expression)");
    }

    out.beginClip(g.clipPath());
    auto drawPart = [&](size_t from, size_t to) {
        const Vec v1(d1->data.begin() + qsizetype(from), d1->data.begin() + qsizetype(to));
        const Vec v2(d2->data.begin() + qsizetype(from), d2->data.begin() + qsizetype(to));
        Vec px, py;
        g.toPlot(v1, v2, px, py);
        for (const char* name : {"Fill1", "Fill2"}) {
            const SettingsGroup& fill = group(w, QLatin1String(name));
            if (!hidden(fill))
                g.drawFillPts(out, fill, posn, px, py);
        }
        const SettingsGroup& line = group(w, QStringLiteral("PlotLine"));
        if (!hidden(line))
            if (const auto pen = ctx.stroke(line, true))
                clippedPolyline(out, posn, polygonFrom({&px, &py}), *pen);
        const Vec cpart = cv ? Vec(cv->data.begin() + qsizetype(from),
                                   cv->data.begin() + qsizetype(to))
                             : Vec();
        const Vec spart = sv ? Vec(sv->data.begin() + qsizetype(from),
                                   sv->data.begin() + qsizetype(to))
                             : Vec();
        drawPointMarkers(ctx, out, w, px, py, cv ? &cpart : nullptr, sv ? &spart : nullptr,
                         posn);
        const QStringList part = texts.mid(qsizetype(from), qsizetype(to - from));
        if (!part.isEmpty() && !hidden(group(w, QStringLiteral("Label"))))
            drawPointLabels(ctx, out, w, px, py, part);
    };
    // Veusz generateValidDatasetParts(): broken at invalid points
    size_t n = std::min(d1->data.size(), d2->data.size());
    if (cv)
        n = std::min(n, cv->data.size());
    if (sv)
        n = std::min(n, sv->data.size());
    size_t last = 0;
    for (size_t i = 0; i <= n; ++i) {
        if (i < n && !(d1->invalid(i) || d2->invalid(i) || (cv && cv->invalid(i)) ||
                       (sv && sv->invalid(i))))
            continue;
        if (i != last)
            drawPart(last, i);
        last = i + 1;
    }
    out.endClip();
    return {};
}

// Veusz NonOrthFunction.draw()
QString drawFunction(const Context& ctx, DisplayList& out, const NonOrthGraph& g,
                     const Widget& w, const QRectF& posn, PickSet* pick) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        return QStringLiteral("nonorthfunc (needs Python)");
    const SettingsGroup& s = w.settings();

    // Veusz getFunctionPoints()
    const QString variable = settingString(s, QStringLiteral("variable"), QStringLiteral("a"));
    std::array<double, 2> crange = g.coordRanges()[variable == QLatin1String("a") ? 0 : 1];
    if (const auto mn = floatOrAuto(s, QStringLiteral("min")))
        crange[0] = *mn;
    if (const auto mx = floatOrAuto(s, QStringLiteral("max")))
        crange[1] = *mx;
    const int steps = std::max(2, int(settingNumber(s, QStringLiteral("steps"), 50)));
    Vec invals(static_cast<size_t>(steps));
    for (size_t i = 0; i < invals.size(); ++i)
        invals[i] = double(i) * (1. / (steps - 1)) * (crange[1] - crange[0]) + crange[0];
    Vec vals;
    try {
        QStringList log;
        const QString expr = settingString(s, QStringLiteral("function"), QStringLiteral("a"));
        // (Veusz #362) datasets of one value
        auto constants = scalarDatasetConstants(ctx.document(), expr);
        std::erase_if(constants, [&](const auto& c) { return c.first == variable; });
        vals = evaluator->evaluateFunction(ctx.document(), expr, variable, invals, log, constants);
    } catch (const Error&) {
        vals.clear();
    }
    if (vals.size() != invals.size())
        return {};
    Vec px, py;
    if (variable == QLatin1String("a"))
        g.toPlot(invals, vals, px, py);
    else
        g.toPlot(vals, invals, px, py);
    if (pick) {
        // Veusz NonOrthFunction._pickable()
        const bool a = variable == QLatin1String("a");
        pick->path = w.path();
        pick->xlabel = a ? QStringLiteral("a") : QStringLiteral("a(b)");
        pick->ylabel = a ? QStringLiteral("b(a)") : QStringLiteral("b");
        pick->x = a ? invals : vals;
        pick->y = a ? vals : invals;
        pick->px = px;
        pick->py = py;
    }

    out.beginClip(g.clipPath());
    const SettingsGroup& line = group(w, QStringLiteral("PlotLine"));
    auto drawRun = [&](size_t from, size_t to) {
        const Vec x(px.begin() + qsizetype(from), px.begin() + qsizetype(to));
        const Vec y(py.begin() + qsizetype(from), py.begin() + qsizetype(to));
        for (const char* name : {"Fill1", "Fill2"}) {
            const SettingsGroup& fill = group(w, QLatin1String(name));
            if (!hidden(fill))
                g.drawFillPts(out, fill, posn, x, y);
        }
        if (!hidden(line))
            if (const auto pen = ctx.stroke(line, true))
                clippedPolyline(out, posn, polygonFrom({&x, &y}), *pen);
    };
    // Veusz validLinePoints(): runs of finite points (and a last run only
    // if it has two)
    size_t last = 0;
    for (size_t i = 0; i < px.size(); ++i) {
        if (std::isfinite(px[i]) && std::isfinite(py[i]))
            continue;
        if (i > last)
            drawRun(last, i);
        last = i + 1;
    }
    if (px.size() > 0 && last < px.size() - 1)
        drawRun(last, px.size());
    out.endClip();
    return {};
}

} // namespace

bool isNonOrthGraph(const Widget& w) {
    return w.typeName() == QLatin1String("polar") || w.typeName() == QLatin1String("ternary");
}

QStringList drawNonOrthGraph(Context& ctx, DisplayList& out, const Widget& graph,
                             const QRectF& bounds, std::vector<PickSet>* picks) {
    std::unique_ptr<NonOrthGraph> g;
    if (graph.typeName() == QLatin1String("polar"))
        g = std::make_unique<Polar>(ctx, graph);
    else
        g = std::make_unique<Ternary>(ctx, graph);

    // Veusz getDataRange()
    std::array<double, 4> dr{1e199, -1e199, 1e199, -1e199};
    for (const auto& c : graph.children()) {
        if (c->typeName() != QLatin1String("nonorthpoint"))
            continue;
        bool unknown = false;
        for (int k = 0; k < 2; ++k) {
            const auto d = plotData(ctx.document(),
                                    c->settings().setting(k == 0 ? QStringLiteral("data1")
                                                                 : QStringLiteral("data2")),
                                    unknown);
            if (unknown)
                return {graph.typeName() + QStringLiteral(" (data needs Python)")};
            if (d && !d->data.empty()) {
                dr[size_t(2 * k)] = pymin(nanmin(d->data), dr[size_t(2 * k)]);
                dr[size_t(2 * k + 1)] = pymax(nanmax(d->data), dr[size_t(2 * k + 1)]);
            }
        }
    }
    std::optional<std::array<double, 4>> range;
    if (!(dr[0] > dr[1] || dr[2] > dr[3]))
        range = dr;

    g->drawGraph(out, bounds, range);
    if (g->empty())
        return {};
    g->drawAxes(out);

    // automatic colours, in order of the children
    std::vector<std::pair<const Widget*, int>> plotters;
    for (const auto& c : graph.children())
        if (c->typeName() == QLatin1String("nonorthpoint") ||
            c->typeName() == QLatin1String("nonorthfunc"))
            plotters.emplace_back(c.get(), 1);
    const AutoColors autoColors(ctx, plotters);

    QStringList skipped;
    const auto& children = graph.children();
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        const Widget& c = **it;
        if (hidden(c.settings()))
            continue;
        QString why;
        if (autoColors.contains(c)) {
            ctx.setAutoColor(autoColors.name(c), autoColors.place(c));
            PickSet pick;
            why = c.typeName() == QLatin1String("nonorthpoint")
                      ? drawPoint(ctx, out, *g, c, bounds, &pick)
                      : drawFunction(ctx, out, *g, c, bounds, &pick);
            ctx.setAutoColor(QStringLiteral("foreground"));
            if (why.isEmpty() && picks && !pick.path.isEmpty()) {
                pick.bounds = bounds;
                picks->push_back(std::move(pick));
            }
        } else {
            why = c.typeName();
        }
        if (!why.isEmpty())
            skipped << why;
    }
    return skipped;
}

} // namespace feusz::render
