// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/shapes.h"

#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/clip.h"
#include "render/markers.h"
#include "render/picture.h"
#include "render/plotters.h"
#include "render/recorder.h"
#include "render/style.h"

#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QSvgRenderer>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace feusz::render {

namespace {

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

enum class Got { Values, Nothing, Unknown };

// Veusz DatasetExtended.getFloatArray()
Got values(const Context& ctx, const Widget& w, const QString& name, std::vector<double>& out) {
    bool unknown = false;
    const auto d = plotData(ctx.document(), w.settings().setting(name), unknown);
    if (unknown)
        return Got::Unknown;
    if (!d)
        return Got::Nothing;
    out = d->data;
    return Got::Values;
}

// Veusz FreePlotter._getPlotterCoords()
Got coords(const Context& ctx, const Widget& w, const QRectF& posn, Axis* xa, Axis* ya,
           const QString& xname, const QString& yname, std::vector<double>& xp,
           std::vector<double>& yp) {
    std::vector<double> xd, yd;
    const Got gx = values(ctx, w, xname, xd);
    const Got gy = values(ctx, w, yname, yd);
    if (gx == Got::Unknown || gy == Got::Unknown)
        return Got::Unknown;
    if (gx == Got::Nothing || gy == Got::Nothing)
        return Got::Nothing;
    if (settingString(w.settings(), QStringLiteral("positioning"), QStringLiteral("relative")) ==
        QLatin1String("axes")) {
        if (!xa || !ya)
            return Got::Nothing;
        xa->updateLocation(posn);
        ya->updateLocation(posn);
        xp = xa->dataToPlotter(xd);
        yp = ya->dataToPlotter(yd);
    } else {
        xp.clear();
        yp.clear();
        for (double x : xd)
            xp.push_back(posn.left() + posn.width() * x);
        for (double y : yd)
            yp.push_back(posn.bottom() - posn.height() * y);
    }
    return Got::Values;
}

QString unknownWhy(const Widget& w) {
    return w.typeName() + QStringLiteral(" (position needs Python)");
}

// The number of rows zip() gives when arrays of one value are cycled
// (Veusz Line._computeLines*: only if another array is longer)
size_t cycledLength(const std::vector<const std::vector<double>*>& arrays) {
    size_t maxlen = 0;
    for (const auto* a : arrays)
        maxlen = std::max(maxlen, a->size());
    size_t n = maxlen;
    for (const auto* a : arrays)
        if (a->size() != 1 || maxlen <= 1)
            n = std::min(n, a->size());
    return n;
}

double at(const std::vector<double>& v, size_t i) {
    return v.size() == 1 ? v[0] : v[i];
}

// Veusz ImageFile/SVGFile.drawShape(): the picture in `rect` (before the
// transform `t`), its aspect kept if asked, less what is cropped (Feusz
// cropLeft and so on: fractions of the picture, plan §8.2); Veusz draws
// its toolbar icon where there is no picture, Feusz a grey cross
void drawPicture(const Context& ctx, DisplayList& out, const Widget& w, const Picture& pic,
                 QRectF rect, const QTransform& t) {
    if (pic.isNull()) {
        QPainterPath cross;
        cross.moveTo(rect.topLeft());
        cross.lineTo(rect.bottomRight());
        cross.moveTo(rect.topRight());
        cross.lineTo(rect.bottomLeft());
        Stroke grey;
        grey.color = QColor(Qt::gray);
        grey.width = 0.5;
        out.strokePath(t.map(cross), grey);
        return;
    }
    const SettingsGroup& s = w.settings();
    const QRectF full = pic.bounds();
    const auto crop = [&](const char* name) {
        return std::clamp(settingNumber(s, QLatin1String(name), 0), 0.0, 0.99);
    };
    const double cl = crop("cropLeft"), cr = crop("cropRight");
    const double ct = crop("cropTop"), cb = crop("cropBottom");
    if (cl + cr >= 1 || ct + cb >= 1)
        return;
    const QRectF irect = full.adjusted(cl * full.width(), ct * full.height(), -cr * full.width(),
                                       -cb * full.height());
    if (settingBool(s, QStringLiteral("aspect"), true)) {
        const double xr = rect.width() / irect.width();
        const double yr = rect.height() / irect.height();
        if (xr > yr)
            rect = QRectF(rect.left() + (rect.width() - irect.width() * yr) * 0.5, rect.top(),
                          irect.width() * yr, rect.height());
        else
            rect = QRectF(rect.left(), rect.top() + (rect.height() - irect.height() * xr) * 0.5,
                          rect.width(), irect.height() * xr);
    }
    if (pic.svg) {
        // (as paths and text, the part outside the view box clipped)
        QPainterPath clip;
        clip.addRect(rect);
        out.beginClip(t.map(clip));
        {
            DisplayListDevice device(out, ctx.pageSize());
            QPainter painter(&device);
            painter.setTransform(t);
            // (the renderer is shared by the picture cache, and pages may
            // be drawn on several threads: its view box is set while held)
            static QMutex svgMutex;
            const QMutexLocker lock(&svgMutex);
            const QRectF box = pic.svg->viewBoxF();
            pic.svg->setViewBox(irect);
            pic.svg->render(&painter, rect);
            pic.svg->setViewBox(box);
        }
        out.endClip();
        return;
    }
    // (the part shown; turned as the box is, into the box's bounds)
    QImage part = pic.image.copy(irect.toAlignedRect());
    if (t.isRotating())
        part = part.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                   .transformed(QTransform(t.m11(), t.m12(), t.m21(), t.m22(), 0, 0),
                                Qt::SmoothTransformation);
    out.drawImage(part, t.mapRect(rect), true);
}

// Veusz BoxShape.draw(): a rect or ellipse of fractions of the bounds'
// size at each position, rotated about its centre
QString drawBoxes(const Context& ctx, DisplayList& out, const Widget& w, const QRectF& posn,
                  Axis* xa, Axis* ya, std::vector<ShapeBox>* boxes) {
    std::vector<double> width, height, rotate;
    for (auto [name, v] :
         {std::pair{QStringLiteral("width"), &width}, std::pair{QStringLiteral("height"), &height},
          std::pair{QStringLiteral("rotate"), &rotate}}) {
        const Got g = values(ctx, w, name, *v);
        if (g == Got::Unknown)
            return unknownWhy(w);
        if (g == Got::Nothing)
            return {};
    }
    std::vector<double> xp, yp;
    const Got g =
        coords(ctx, w, posn, xa, ya, QStringLiteral("xPos"), QStringLiteral("yPos"), xp, yp);
    if (g == Got::Unknown)
        return unknownWhy(w);
    if (g == Got::Nothing)
        return {};
    // Veusz isnotdataset: all given as numbers (and axes Feusz inverts)
    ShapeBox box;
    box.path = w.path();
    box.posn = posn;
    bool movable = boxes != nullptr;
    for (const char* name : {"xPos", "yPos", "width", "height", "rotate"}) {
        const Setting* st = w.settings().setting(QLatin1String(name));
        movable = movable && st && st->value().typeId() != QMetaType::QString;
    }
    if (movable && settingString(w.settings(), QStringLiteral("positioning"),
                                 QStringLiteral("relative")) == QLatin1String("axes"))
        movable = xa && ya && box.setAxes(*xa, *ya);

    const std::optional<Stroke> border = ctx.stroke(group(w, QStringLiteral("Border")));
    const SettingsGroup& fill = group(w, QStringLiteral("Fill"));
    const bool ellipse = w.typeName() == QLatin1String("ellipse");
    const bool picture =
        w.typeName() == QLatin1String("imagefile") || w.typeName() == QLatin1String("svgfile");
    const Picture pic = picture ? loadPicture(ctx.document(), w) : Picture();
    // Feusz sizeMode axes (plan §8.2, Veusz #824): widths and heights are
    // spans of the axes about each position's value
    bool sizeAxes = settingString(w.settings(), QStringLiteral("sizeMode"),
                                  QStringLiteral("relative")) == QLatin1String("axes");
    if (sizeAxes) {
        sizeAxes = xa && ya && axisInverse(*xa, posn.left(), posn.right(), box.sx) &&
                   axisInverse(*ya, posn.bottom(), posn.top(), box.sy);
        if (!sizeAxes)
            return w.typeName() + QStringLiteral(" (sized by axes it cannot use)");
        box.sizeAxes = true;
    }
    // Veusz passes the rounding percentage as an absolute radius in
    // pixels (0.8pt at its 90 dpi)
    const double rounding =
        ellipse ? 0 : settingNumber(w.settings(), QStringLiteral("rounding"), 0);
    const bool clip = settingBool(w.settings(), QStringLiteral("clip"));
    if (clip) {
        QPainterPath c;
        c.addRect(posn);
        out.beginClip(c);
    }
    const size_t n =
        width.empty() || height.empty() || rotate.empty() ? 0 : std::min(xp.size(), yp.size());
    for (size_t i = 0; i < n; ++i) {
        double wp = posn.width() * width[i % width.size()];
        double hp = posn.height() * height[i % height.size()];
        const double r = rotate[i % rotate.size()];
        if (sizeAxes && std::isfinite(xp[i]) && std::isfinite(yp[i])) {
            // (the edges' page coordinates; centred between them)
            const double xc = box.sx(xp[i]), yc = box.sy(yp[i]);
            const double w2 = width[i % width.size()] / 2, h2 = height[i % height.size()] / 2;
            const double x0 = box.sx.forward(xc - w2), x1 = box.sx.forward(xc + w2);
            const double y0 = box.sy.forward(yc - h2), y1 = box.sy.forward(yc + h2);
            wp = std::abs(x1 - x0);
            hp = std::abs(y1 - y0);
            xp[i] = (x0 + x1) / 2;
            yp[i] = (y0 + y1) / 2;
        }
        if (!std::isfinite(xp[i]) || !std::isfinite(yp[i]) || !std::isfinite(wp) ||
            !std::isfinite(hp) || !std::isfinite(r))
            continue;
        QTransform t;
        t.translate(xp[i], yp[i]);
        if (r != 0)
            t.rotate(r);
        const QRectF rect(-wp * 0.5, -hp * 0.5, wp, hp);
        QPainterPath path;
        if (ellipse)
            path.addEllipse(rect);
        else if (rounding == 0 || picture)
            path.addRect(rect);
        else
            path.addRoundedRect(rect, rounding * 0.8, rounding * 0.8);
        if (picture) {
            // (Veusz painter.drawRect(): the border, not filled)
            if (border)
                out.strokePath(t.map(path), *border);
            drawPicture(ctx, out, w, pic, rect, t);
        } else {
            ctx.fillPath(out, fill, t.map(path), border);
        }
        if (movable) {
            // (Veusz gives only the last position a box, changing the
            // first; Feusz gives each its own)
            box.index = int(i);
            box.center = QPointF(xp[i], yp[i]);
            box.size = QSizeF(wp, hp);
            box.angle = r;
            boxes->push_back(box);
        }
    }
    if (clip)
        out.endClip();
    return {};
}

// Veusz Line.draw(): lines with arrows from each position, given as a
// length and angle or a second point
QString drawLines(const Context& ctx, DisplayList& out, const Widget& w, const QRectF& posn,
                  Axis* xa, Axis* ya, std::vector<LineBox>* boxes) {
    const SettingsGroup& s = w.settings();
    // Veusz Line.draw(): makeQBrush() unless hidden
    MarkerStyle fillStyle;
    setMarkerFill(ctx, fillStyle, group(w, QStringLiteral("Fill")));
    const std::optional<Stroke> pen = ctx.stroke(group(w, QStringLiteral("Line")));

    struct Row {
        double x, y, length, angle;
        size_t index;
    };
    std::vector<Row> rows;
    std::vector<double> xp, yp;
    Got g = coords(ctx, w, posn, xa, ya, QStringLiteral("xPos"), QStringLiteral("yPos"), xp, yp);
    if (settingString(s, QStringLiteral("mode"), QStringLiteral("length-angle")) ==
        QLatin1String("length-angle")) {
        std::vector<double> length, angle;
        const Got gl = values(ctx, w, QStringLiteral("length"), length);
        const Got ga = values(ctx, w, QStringLiteral("angle"), angle);
        if (g == Got::Unknown || gl == Got::Unknown || ga == Got::Unknown)
            return unknownWhy(w);
        if (g == Got::Nothing || gl == Got::Nothing || ga == Got::Nothing)
            return {};
        for (double& l : length)
            l *= posn.width();
        const size_t n = cycledLength({&xp, &yp, &length, &angle});
        for (size_t i = 0; i < n; ++i) {
            const Row r{at(xp, i), at(yp, i), at(length, i), at(angle, i), i};
            if (std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.length) &&
                std::isfinite(r.angle))
                rows.push_back(r);
        }
    } else {
        std::vector<double> xp2, yp2;
        const Got g2 = coords(ctx, w, posn, xa, ya, QStringLiteral("xPos2"),
                              QStringLiteral("yPos2"), xp2, yp2);
        if (g == Got::Unknown || g2 == Got::Unknown)
            return unknownWhy(w);
        if (g == Got::Nothing || g2 == Got::Nothing)
            return {};
        const size_t n = cycledLength({&xp, &yp, &xp2, &yp2});
        for (size_t i = 0; i < n; ++i) {
            const double x1 = at(xp, i), y1 = at(yp, i), x2 = at(xp2, i), y2 = at(yp2, i);
            if (std::isfinite(x1) && std::isfinite(y1) && std::isfinite(x2) && std::isfinite(y2))
                rows.push_back({x1, y1, std::hypot(x1 - x2, y1 - y2),
                                std::atan2(y2 - y1, x2 - x1) / std::numbers::pi * 180., i});
        }
    }

    const bool clip = settingBool(s, QStringLiteral("clip"));
    if (clip) {
        QPainterPath c;
        c.addRect(posn);
        out.beginClip(c);
    }
    const double arrowsize = ctx.distance(s, QStringLiteral("arrowSize"));
    const QString left = settingString(s, QStringLiteral("arrowleft"), QStringLiteral("none"));
    const QString right = settingString(s, QStringLiteral("arrowright"), QStringLiteral("none"));
    // Veusz isnotdataset: the ends given as numbers (and axes Feusz
    // inverts)
    LineBox box;
    box.path = w.path();
    box.posn = posn;
    box.lengthAngle = settingString(s, QStringLiteral("mode"), QStringLiteral("length-angle")) ==
                      QLatin1String("length-angle");
    bool movable = boxes != nullptr;
    static constexpr std::array<const char*, 4> lengthAngleNames{"xPos", "yPos", "length", "angle"};
    static constexpr std::array<const char*, 4> pointNames{"xPos", "yPos", "xPos2", "yPos2"};
    for (const char* name : box.lengthAngle ? lengthAngleNames : pointNames) {
        const Setting* st = s.setting(QLatin1String(name));
        movable = movable && st && st->value().typeId() != QMetaType::QString;
    }
    if (movable && settingString(s, QStringLiteral("positioning"), QStringLiteral("relative")) ==
                       QLatin1String("axes"))
        movable = xa && ya && box.setAxes(*xa, *ya);
    for (const Row& r : rows) {
        plotLineArrow(out, r.x, r.y, r.length, r.angle, arrowsize, left, right, pen, fillStyle.fill,
                      fillStyle.patternFill);
        if (movable) {
            const double a = r.angle / 180 * std::numbers::pi;
            box.index = int(r.index);
            box.p1 = QPointF(r.x, r.y);
            box.p2 = QPointF(r.x + r.length * std::cos(a), r.y + r.length * std::sin(a));
            boxes->push_back(box);
        }
    }
    if (clip)
        out.endClip();
    return {};
}

// Veusz Polygon.draw(): the valid parts of the positions as closed
// polygons, clipped to the bounds
QString drawPolygon(const Context& ctx, DisplayList& out, const Widget& w, const QRectF& posn,
                    Axis* xa, Axis* ya) {
    std::vector<double> xp, yp;
    const Got g =
        coords(ctx, w, posn, xa, ya, QStringLiteral("xPos"), QStringLiteral("yPos"), xp, yp);
    if (g == Got::Unknown)
        return unknownWhy(w);
    if (g == Got::Nothing)
        return {};

    const std::optional<Stroke> pen = ctx.stroke(group(w, QStringLiteral("Line")));
    // a QPen(NoPen) is 1 pixel wide (0.8pt at Veusz' 90 dpi)
    const double pw = (pen ? pen->width : 0.8) * 2;
    const QRectF lineclip(QPointF(posn.left() - pw, posn.top() - pw),
                          QPointF(posn.right() + pw, posn.bottom() + pw));
    const SettingsGroup& fill = group(w, QStringLiteral("Fill"));

    QPainterPath c;
    c.addRect(posn);
    out.beginClip(c);
    // Veusz generateValidDatasetParts(): runs of finite points
    const size_t n = std::min(xp.size(), yp.size());
    size_t start = 0;
    for (size_t i = 0; i <= n; ++i) {
        if (i < n && std::isfinite(xp[i]) && std::isfinite(yp[i]))
            continue;
        if (i != start) {
            QPolygonF poly;
            for (size_t k = start; k < i; ++k)
                poly << QPointF(xp[k], yp[k]);
            QPainterPath path;
            path.addPolygon(clipPolygon(poly, lineclip));
            path.closeSubpath();
            ctx.fillPath(out, fill, path, pen);
        }
        start = i + 1;
    }
    out.endClip();
    return {};
}

} // namespace

bool isShapeType(const QString& type) {
    return type == QLatin1String("rect") || type == QLatin1String("ellipse") ||
           type == QLatin1String("line") || type == QLatin1String("polygon") ||
           type == QLatin1String("imagefile") || type == QLatin1String("svgfile");
}

QString drawShape(const Context& ctx, DisplayList& out, const Widget& w, const QRectF& posn,
                  Axis* xa, Axis* ya, std::vector<ShapeBox>* boxes, std::vector<LineBox>* lines) {
    const QString type = w.typeName();
    if (type == QLatin1String("line"))
        return drawLines(ctx, out, w, posn, xa, ya, lines);
    if (type == QLatin1String("polygon"))
        return drawPolygon(ctx, out, w, posn, xa, ya);
    return drawBoxes(ctx, out, w, posn, xa, ya, boxes);
}

} // namespace feusz::render
