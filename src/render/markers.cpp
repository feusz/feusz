// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/markers.h"

#include "core/setting.h"
#include "render/clip.h"
#include "render/style.h"

#include <QHash>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <map>

namespace feusz::render {

namespace {

#include "render/markershapes.inc"

void addPoly(QPainterPath& path, const std::vector<QPointF>& pts, double scale) {
    QPolygonF poly;
    for (const QPointF& p : pts)
        poly << p * scale;
    path.addPolygon(poly);
    path.closeSubpath();
}

void circle(QPainterPath& p, double s) { p.addEllipse(QRectF(-s, -s, s * 2, s * 2)); }

void dot(QPainterPath& p, double lw) { p.addEllipse(QRectF(-lw * 0.5, -lw * 0.5, lw, lw)); }

// Veusz pathsymbols
bool symbolPath(const QString& name, QPainterPath& p, double s, double lw) {
    if (name == QLatin1String("square")) {
        p.addRect(QRectF(-s, -s, s * 2, s * 2));
    } else if (name == QLatin1String("circle")) {
        circle(p, s);
    } else if (name == QLatin1String("circleplus")) {
        circle(p, s);
        p.moveTo(0, -s);
        p.lineTo(0, s);
        p.moveTo(-s, 0);
        p.lineTo(s, 0);
    } else if (name == QLatin1String("circlecross")) {
        circle(p, s);
        const double m = std::sqrt(2.0) * s * 0.5;
        p.moveTo(-m, -m);
        p.lineTo(m, m);
        p.moveTo(-m, m);
        p.lineTo(m, -m);
    } else if (name == QLatin1String("circlepairhorz")) {
        p.addEllipse(QRectF(-s, -s * 0.5, s, s));
        p.addEllipse(QRectF(0, -s * 0.5, s, s));
    } else if (name == QLatin1String("circlepairvert")) {
        p.addEllipse(QRectF(-s * 0.5, -s, s, s));
        p.addEllipse(QRectF(-s * 0.5, 0, s, s));
    } else if (name == QLatin1String("ellipsehorz")) {
        p.addEllipse(QRectF(-s, -s * 0.5, s * 2, s));
    } else if (name == QLatin1String("ellipsevert")) {
        p.addEllipse(QRectF(-s * 0.5, -s, s, s * 2));
    } else if (name == QLatin1String("circlehole")) {
        circle(p, s);
        circle(p, s * 0.5);
    } else if (name == QLatin1String("squareplus")) {
        p.addRect(QRectF(-s, -s, s * 2, s * 2));
        p.moveTo(0, -s);
        p.lineTo(0, s);
        p.moveTo(-s, 0);
        p.lineTo(s, 0);
    } else if (name == QLatin1String("squarecross")) {
        p.addRect(QRectF(-s, -s, s * 2, s * 2));
        p.moveTo(-s, -s);
        p.lineTo(s, s);
        p.moveTo(-s, s);
        p.lineTo(s, -s);
    } else if (name == QLatin1String("squarehole")) {
        p.addRect(QRectF(-s, -s, s * 2, s * 2));
        p.addRect(QRectF(-s * 0.5, -s * 0.5, s, s));
    } else if (name == QLatin1String("diamondhole")) {
        addPoly(p, kPolygons.at(QStringLiteral("diamond")), s);
        addPoly(p, kPolygons.at(QStringLiteral("diamond")), s * 0.5);
    } else if (name == QLatin1String("pentagonhole")) {
        addPoly(p, kPolygons.at(QStringLiteral("pentagon")), s);
        addPoly(p, kPolygons.at(QStringLiteral("pentagon")), s * 0.5);
    } else if (name == QLatin1String("squarerounded")) {
        p.addRoundedRect(QRectF(-s, -s, s * 2, s * 2), 50, 50, Qt::RelativeSize);
    } else if (name == QLatin1String("dot")) {
        dot(p, lw);
    } else if (name == QLatin1String("bullseye")) {
        p.setFillRule(Qt::WindingFill);
        circle(p, s);
        circle(p, s * 0.5);
    } else if (name == QLatin1String("circledot")) {
        p.setFillRule(Qt::WindingFill);
        circle(p, s);
        dot(p, lw);
    } else {
        return false;
    }
    return true;
}

} // namespace

const QStringList& markerCodes() { return kMarkerCodes; }

std::optional<MarkerShape> markerShape(const QString& name, double size, double lineWidth) {
    MarkerShape m;
    if (const auto it = kLineSymbols.find(name); it != kLineSymbols.end()) {
        for (const auto& line : it->second) {
            m.path.moveTo(line[0] * size);
            for (size_t i = 1; i < line.size(); ++i)
                m.path.lineTo(line[i] * size);
        }
        m.fill = false;
        return m;
    }
    if (const auto it = kPolygons.find(name); it != kPolygons.end()) {
        addPoly(m.path, it->second, size);
        return m;
    }
    if (symbolPath(name, m.path, size, lineWidth))
        return m;
    if (name == QLatin1String("none"))
        return m;
    return std::nullopt;
}

double markerAreaScale(const QString& name) {
    const auto it = kAreaScales.find(name);
    return it == kAreaScales.end() ? 1.0 : it->second;
}

QPainterPath scalePath(const QPainterPath& path, double scale) {
    QPainterPath out;
    out.setFillRule(path.fillRule());
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element& el = path.elementAt(i);
        if (el.isMoveTo()) {
            out.moveTo(QPointF(el) * scale);
        } else if (el.isLineTo()) {
            out.lineTo(QPointF(el) * scale);
        } else if (el.isCurveTo()) {
            out.cubicTo(QPointF(el) * scale, QPointF(path.elementAt(i + 1)) * scale,
                        QPointF(path.elementAt(i + 2)) * scale);
            i += 2;
        }
    }
    return out;
}

void plotMarkers(DisplayList& out, const std::vector<double>& x, const std::vector<double>& y,
                 const MarkerStyle& style, const std::optional<QRectF>& clip,
                 const std::vector<double>* scaling, bool scaleLine,
                 const std::vector<QColor>* colors, const std::vector<QColor>* lineColors) {
    if (style.name == QLatin1String("none"))
        return;
    std::optional<Stroke> stroke = style.stroke;
    if (stroke)
        stroke->join = Join::Miter;
    // a QPen(NoPen) is 1 device pixel wide (90 dpi in Veusz' exports)
    const double lw = stroke ? stroke->width : 0.8;
    auto shape = markerShape(style.name, style.size, lw);
    if (!shape)
        return;
    std::optional<Fill> fill = shape->fill ? style.fill : std::nullopt;
    QPainterPath path = shape->path;
    if (style.equalArea && kAreaScales.count(style.name))
        path = scalePath(path, kAreaScales.at(style.name));

    // Veusz plotPathsToPainter(), including its swapped adjustment
    QRectF cliprect(QPointF(-32767, -32767), QPointF(32767, 32767));
    if (clip)
        cliprect = *clip;
    const QRectF box = path.boundingRect();
    cliprect.adjust(box.left(), box.top(), box.bottom(), box.right());

    size_t n = std::min(x.size(), y.size());
    if (scaling)
        n = std::min(n, scaling->size());
    if (colors)
        n = std::min(n, colors->size());
    if (!stroke)
        lineColors = nullptr;
    if (lineColors)
        n = std::min(n, lineColors->size());
    QPointF last(-1e6, -1e6);
    // (Feusz) markers alike but for their place (and fill colour): one
    // item holding the shape once, not a path each
    if (!scaling && !lineColors && !(!colors && shape->fill && style.patternFill)) {
        std::vector<QPointF> points;
        std::vector<QColor> pointColors;
        points.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            const QPointF pt(x[i], y[i]);
            if (!cliprect.contains(pt) || smallDelta(last, pt))
                continue;
            points.push_back(pt);
            if (colors)
                pointColors.push_back((*colors)[i]);
            last = pt;
        }
        out.drawMarkers(path, std::move(points), colors ? std::nullopt : fill, stroke,
                        std::move(pointColors));
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        const QPointF pt(x[i], y[i]);
        if (!cliprect.contains(pt) || smallDelta(last, pt))
            continue;
        QPainterPath p = path;
        std::optional<Stroke> s = stroke;
        if (lineColors)
            s->color = (*lineColors)[i];
        if (scaling) {
            const double k = (*scaling)[i];
            p = scaleLine ? QTransform::fromScale(k, k).map(path) : scalePath(path, k);
            if (scaleLine && s) {
                s->width *= k;
                for (double& d : s->dashes)
                    d *= k;
            }
        }
        // (a colour fills even markers made of lines, as in Veusz)
        if (!colors && shape->fill && style.patternFill) {
            const QPainterPath placed = p.translated(pt);
            style.patternFill(out, placed);
            if (s)
                out.strokePath(placed, *s);
        } else {
            out.drawPath(p.translated(pt), colors ? std::optional<Fill>(Fill{(*colors)[i]}) : fill,
                         s);
        }
        last = pt;
    }
}

void setMarkerFill(const Context& ctx, MarkerStyle& style, const SettingsGroup& brush) {
    style.fill.reset();
    style.patternFill = nullptr;
    if (settingBool(brush, QStringLiteral("hide")))
        return;
    const QString color = settingString(brush, QStringLiteral("color"), QStringLiteral("auto"));
    QColor c = ctx.color(color);
    const double t = settingNumber(brush, QStringLiteral("transparency"));
    if (t > 0)
        c.setAlphaF((100 - t) / 100.0);
    const QString pattern = settingString(brush, QStringLiteral("style"), QStringLiteral("solid"));
    static const QStringList hatched{QStringLiteral("horizontal"),
                                     QStringLiteral("vertical"),
                                     QStringLiteral("cross"),
                                     QStringLiteral("forward diagonals"),
                                     QStringLiteral("backward diagonals"),
                                     QStringLiteral("diagonal cross")};
    if (!hatched.contains(pattern)) {
        style.fill = Fill{c};
        return;
    }
    BrushStyle b;
    b.style = pattern;
    b.color = color;
    b.transparency = t > 0 ? int(t) : -1; // (-1: the colour's own alpha)
    constexpr double px = 72.0 / 90.0;
    b.linewidth = px;
    b.patternspacing = 8 * px;
    b.backhide = true;
    style.patternFill = [&ctx, b](DisplayList& out, const QPainterPath& path) {
        ctx.fillPath(out, b, path, std::nullopt, false);
    };
}

void plotLines(DisplayList& out, const std::vector<double>& x1, const std::vector<double>& y1,
               const std::vector<double>& x2, const std::vector<double>& y2, const Stroke& stroke,
               const QRectF& clip) {
    const double lw = stroke.width;
    const QRectF c = clip.adjusted(-lw, -lw, lw, lw);
    const size_t n = std::min({x1.size(), y1.size(), x2.size(), y2.size()});
    QPainterPath p;
    for (size_t i = 0; i < n; ++i) {
        QPointF a(x1[i], y1[i]), b(x2[i], y2[i]);
        if (clipLine(c, a, b)) {
            p.moveTo(a);
            p.lineTo(b);
        }
    }
    if (!p.isEmpty())
        out.strokePath(p, stroke);
}

namespace {

// Veusz arrow_translate: the marker drawn for each arrow code
QString arrowMarker(const QString& arrow) {
    static const QHash<QString, QString> t{
        {QStringLiteral("none"), QStringLiteral("none")},
        {QStringLiteral("arrow"), QStringLiteral("_arrow")},
        {QStringLiteral("arrownarrow"), QStringLiteral("_arrownarrow")},
        {QStringLiteral("arrowtriangle"), QStringLiteral("_arrowtriangle")},
        {QStringLiteral("arrowreverse"), QStringLiteral("_arrowreverse")},
        {QStringLiteral("linearrow"), QStringLiteral("_linearrow")},
        {QStringLiteral("linearrowreverse"), QStringLiteral("_linearrowreverse")},
        {QStringLiteral("bar"), QStringLiteral("linevert")},
        {QStringLiteral("linecross"), QStringLiteral("linecross")},
        {QStringLiteral("asterisk"), QStringLiteral("asterisk")},
        {QStringLiteral("circle"), QStringLiteral("circle")},
        {QStringLiteral("square"), QStringLiteral("square")},
        {QStringLiteral("diamond"), QStringLiteral("diamond")},
        {QStringLiteral("lineup"), QStringLiteral("lineup")},
        {QStringLiteral("linedown"), QStringLiteral("linedown")},
        {QStringLiteral("lineextend"), QStringLiteral("lineright")},
    };
    return t.value(arrow, QStringLiteral("none"));
}

// Veusz plotMarker() under the painter transform `t`
void arrowMarker(DisplayList& out, const QTransform& t, const QString& name, double size, double px,
                 const std::optional<Stroke>& pen, const std::optional<Fill>& fill,
                 const PatternFill& patternFill) {
    if (name == QLatin1String("none"))
        return;
    // a QPen(NoPen) is 1 pixel wide (0.8pt at Veusz' 90 dpi)
    const auto shape = markerShape(name, size, pen ? pen->width : 0.8);
    if (!shape)
        return;
    std::optional<Stroke> s = pen;
    if (s)
        s->join = Join::Miter;
    const QPainterPath path = t.map(shape->path.translated(px, 0));
    if (shape->fill && patternFill) {
        patternFill(out, path);
        if (s)
            out.strokePath(path, *s);
        return;
    }
    const std::optional<Fill> f = shape->fill ? fill : std::nullopt;
    if (s || f)
        out.drawPath(path, f, s);
}

} // namespace

void plotLineArrow(DisplayList& out, double x, double y, double length, double angle,
                   double arrowSize, const QString& left, const QString& right,
                   const std::optional<Stroke>& line, const std::optional<Fill>& fill,
                   const PatternFill& patternFill) {
    QTransform t;
    t.translate(x, y);
    t.rotate(angle);
    std::optional<Stroke> arrowPen = line; // solid
    if (arrowPen) {
        arrowPen->dashes.clear();
        arrowPen->dashOffset = 0;
    }
    arrowMarker(out, t, arrowMarker(right), arrowSize, length, arrowPen, fill, patternFill);
    QTransform mirrored = t;
    mirrored.scale(-1, 1);
    arrowMarker(out, mirrored, arrowMarker(left), arrowSize, 0, arrowPen, fill, patternFill);
    if (!line)
        return;
    Stroke linePen = *line;
    linePen.cap = Cap::Flat;
    QPainterPath p;
    p.moveTo(0, 0);
    p.lineTo(length, 0);
    out.strokePath(t.map(p), linePen);
}

} // namespace feusz::render
