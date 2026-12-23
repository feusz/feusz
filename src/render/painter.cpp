// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/painter.h"

#include "render/text.h"

#include <QFontMetricsF>
#include <QImage>
#include <QPaintDevice>
#include <QPainter>

#include <algorithm>
#include <map>

namespace feusz::render {

QPen toQPen(const Stroke& s) {
    QPen pen(s.color, s.width);
    pen.setCosmetic(false);
    pen.setCapStyle(s.cap == Cap::Flat     ? Qt::FlatCap
                    : s.cap == Cap::Square ? Qt::SquareCap
                                           : Qt::RoundCap);
    // Qt::MiterJoin keeps a clipped miter past the limit; SVG bevels
    pen.setJoinStyle(s.join == Join::Miter   ? Qt::SvgMiterJoin
                     : s.join == Join::Bevel ? Qt::BevelJoin
                                             : Qt::RoundJoin);
    pen.setMiterLimit(s.miterLimit);
    if (!s.dashes.empty()) {
        // Qt dash lengths are in units of the pen width
        QList<qreal> pattern;
        for (double d : s.dashes)
            pattern << d / s.width;
        if (pattern.size() % 2)
            pattern += QList<qreal>(pattern); // as SVG repeats an odd list
        pen.setDashPattern(pattern);
        pen.setDashOffset(s.dashOffset / s.width);
    }
    return pen;
}

namespace {

QFont itemFont(const TextItem& t, const QPaintDevice* device) {
    // QPainter turns point sizes into pixels with the device's resolution
    // before applying the transform, whose user units are already points
    const int dpi = device ? device->logicalDpiY() : 72;
    Font f{t.family, t.size * 72.0 / (dpi > 0 ? dpi : 72), t.bold, t.italic, t.underline, t.style};
    return toQFont(f);
}

} // namespace

QBrush toQBrush(const Fill& fill) {
    if (!fill.gradient)
        return QBrush(fill.color);
    const Gradient& g = *fill.gradient;
    const QRectF& b = g.box;
    QGradient grad;
    if (g.kind == Gradient::Kind::Radial)
        grad = QRadialGradient(b.center(), std::max(b.width(), b.height()) / 2);
    else if (g.kind == Gradient::Kind::Vertical)
        grad = QLinearGradient(b.topLeft(), b.bottomLeft());
    else
        grad = QLinearGradient(b.topLeft(), b.topRight());
    grad.setColorAt(0, fill.color);
    grad.setColorAt(1, g.color2);
    return QBrush(grad);
}

namespace {

struct Replayer {
    QPainter& p;

    void operator()(const PathItem& item) const {
        p.setPen(item.stroke ? toQPen(*item.stroke) : QPen(Qt::NoPen));
        p.setBrush(item.fill ? toQBrush(*item.fill) : QBrush(Qt::NoBrush));
        p.drawPath(item.path);
    }
    void operator()(const MarkerItem& item) const {
        // only the markers that can show: the device (and clip) in the
        // item's coordinates
        QRectF visible(-1e300, -1e300, 2e300, 2e300);
        if (const QPaintDevice* d = p.device(); d && p.transform().isInvertible()) {
            visible = p.transform().inverted().mapRect(QRectF(0, 0, d->width(), d->height()));
            if (p.hasClipping())
                visible = visible.intersected(p.clipBoundingRect());
        }
        const double m =
            item.stroke ? item.stroke->width * std::max(1.0, item.stroke->miterLimit) : 0;
        const QRectF box = item.shapeBounds.adjusted(-m, -m, m, m);
        p.setPen(item.stroke ? toQPen(*item.stroke) : QPen(Qt::NoPen));
        if (item.colors.empty())
            p.setBrush(item.fill ? toQBrush(*item.fill) : QBrush(Qt::NoBrush));
        for (size_t i = 0; i < item.size(); ++i) {
            const QPointF& pt = item.points[i];
            if (!box.translated(pt).intersects(visible))
                continue;
            if (!item.colors.empty()) {
                const QColor& c = item.colors[i];
                if (c.alpha() == 0 && !item.stroke)
                    continue;
                p.setBrush(c.alpha() == 0 ? QBrush(Qt::NoBrush) : QBrush(c));
            }
            // (the path placed, as a PathItem of the marker would be:
            // the same output)
            p.drawPath(item.shape.translated(pt));
        }
    }
    void operator()(const TextItem& item) const {
        p.save();
        p.translate(item.origin);
        p.rotate(item.angle);
        p.setFont(itemFont(item, p.device()));
        p.setPen(item.color);
        p.drawText(QPointF(0, 0), item.text);
        p.restore();
    }
    void operator()(const ImageItem& item) const {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, item.smooth);
        p.drawImage(item.target, item.image);
        p.restore();
    }
    void operator()(const ClipBegin& item) const {
        p.save();
        p.setClipPath(item.path, Qt::IntersectClip);
    }
    void operator()(const ClipEnd&) const { p.restore(); }
};

// A box (points) holding all the item draws (roughly, for text)
QRectF itemBounds(const Item& item) {
    if (const auto* m = std::get_if<MarkerItem>(&item))
        return m->bounds();
    if (const auto* p = std::get_if<PathItem>(&item)) {
        const double m = p->stroke ? p->stroke->width * std::max(1.0, p->stroke->miterLimit) : 0;
        return p->path.controlPointRect().adjusted(-m, -m, m, m);
    }
    if (const auto* t = std::get_if<TextItem>(&item)) {
        // measured on a device of 72 dpi, where pixels are points
        static const QImage device = [] {
            QImage i(1, 1, QImage::Format_ARGB32_Premultiplied);
            i.setDotsPerMeterX(qRound(72 / 0.0254));
            i.setDotsPerMeterY(qRound(72 / 0.0254));
            return i;
        }();
        const QFontMetricsF fm(
            toQFont(Font{t->family, t->size, t->bold, t->italic, t->underline, t->style}), &device);
        QTransform tr;
        tr.translate(t->origin.x(), t->origin.y());
        tr.rotate(t->angle);
        return tr.mapRect(fm.boundingRect(t->text));
    }
    if (const auto* im = std::get_if<ImageItem>(&item))
        return im->target;
    return {};
}

} // namespace

QString widgetAt(const DisplayList& list, QPointF point, double scale) {
    const QStringList all = widgetsAt(list, point, scale);
    return all.isEmpty() ? QString() : all.back();
}

namespace {

// whether a path ends where it starts (an outline with an inside)
bool isClosed(const QPainterPath& path) {
    const int n = path.elementCount();
    if (n < 3)
        return false;
    const QPainterPath::Element first = path.elementAt(0), last = path.elementAt(n - 1);
    return QPointF(first.x, first.y) == QPointF(last.x, last.y);
}

} // namespace

QStringList widgetsAt(const DisplayList& list, QPointF point, double scale,
                      const std::function<bool(const QString&)>& insideShapes) {
    constexpr int box = 3;
    // a colour Veusz' drawing is unlikely to use
    QImage blank(2 * box + 1, 2 * box + 1, QImage::Format_ARGB32_Premultiplied);
    blank.fill(QColor(254, 255, 254));
    const double r = (box + 1) / std::max(scale, 1e-6);
    const QRectF area(point - QPointF(r, r), point + QPointF(r, r));

    std::vector<const QPainterPath*> clips;
    QStringList found;
    const auto& items = list.items();
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& item = items[i];
        if (const auto* c = std::get_if<ClipBegin>(&item)) {
            clips.push_back(&c->path);
            continue;
        }
        if (std::holds_alternative<ClipEnd>(item)) {
            if (!clips.empty())
                clips.pop_back();
            continue;
        }
        const QString owner = list.ownerOf(i);
        if (owner.isEmpty() || (!found.isEmpty() && owner == found.back()) ||
            !itemBounds(item).intersects(area))
            continue;
        const auto hit = [&] {
            found.removeAll(owner);
            found << owner;
        };
        if (insideShapes) {
            if (const auto* p = std::get_if<PathItem>(&item);
                p && isClosed(p->path) && p->path.contains(point) &&
                std::all_of(clips.begin(), clips.end(),
                            [&](const QPainterPath* c) { return c->contains(point); }) &&
                insideShapes(owner)) {
                hit();
                continue;
            }
        }
        QImage image = blank;
        {
            QPainter p(&image);
            p.setRenderHint(QPainter::Antialiasing);
            p.setRenderHint(QPainter::TextAntialiasing);
            // the point at the centre of the middle pixel
            p.translate(box + 0.5, box + 0.5);
            p.scale(scale, scale);
            p.translate(-point);
            for (const QPainterPath* clip : clips)
                p.setClipPath(*clip, Qt::IntersectClip);
            std::visit(Replayer{p}, item);
        }
        if (image != blank)
            hit();
    }
    return found;
}

namespace {

// Each item of `list` with an owner, as far as it shows (in its clips and
// on the page): fn(item, bounds)
template <typename F> void forEachShown(const DisplayList& list, F&& fn) {
    std::vector<QRectF> clips{QRectF(QPointF(0, 0), list.pageSize())};
    const auto& items = list.items();
    for (size_t i = 0; i < items.size(); ++i) {
        if (const auto* c = std::get_if<ClipBegin>(&items[i])) {
            clips.push_back(clips.back().intersected(c->path.controlPointRect()));
            continue;
        }
        if (std::holds_alternative<ClipEnd>(items[i])) {
            if (clips.size() > 1)
                clips.pop_back();
            continue;
        }
        const QRectF b = itemBounds(items[i]).intersected(clips.back());
        if (!b.isEmpty())
            fn(i, b);
    }
}

} // namespace

QStringList widgetsWithin(const DisplayList& list, const QRectF& rect, const QString& parent) {
    // each widget's drawing, with its children's, as far as it shows
    std::map<QString, QRectF> bounds;
    forEachShown(list, [&](size_t i, const QRectF& b) {
        QString owner = list.ownerOf(i);
        while (!owner.isEmpty() && owner != QLatin1String("/")) {
            QRectF& r = bounds[owner];
            r = r.isNull() ? b : r.united(b);
            owner = owner.section(QLatin1Char('/'), 0, -2);
        }
    });
    QStringList out;
    const QString below = parent == QLatin1String("/") ? parent : parent + QLatin1Char('/');
    for (const auto& [path, b] : bounds) {
        if (!path.startsWith(below) || !rect.contains(b))
            continue;
        // (outermost: not inside one already listed; paths sort parents first)
        bool inner = false;
        for (const QString& o : out)
            if (path.startsWith(o + QLatin1Char('/')))
                inner = true;
        if (!inner)
            out << path;
    }
    return out;
}

QRectF drawnBounds(const DisplayList& list, const QString& path) {
    QRectF out;
    const QString prefix = path + QLatin1Char('/');
    forEachShown(list, [&](size_t i, const QRectF& b) {
        const QStringList owners = list.ownersOf(i);
        if (std::any_of(owners.begin(), owners.end(), [&](const QString& owner) {
                return owner == path || owner.startsWith(prefix);
            }))
            out = out.united(b);
    });
    return out;
}

void replay(const DisplayList& list, QPainter& painter, bool antialias) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, antialias);
    painter.setRenderHint(QPainter::TextAntialiasing, antialias);
    int depth = 0;
    for (const Item& item : list.items()) {
        if (std::holds_alternative<ClipBegin>(item))
            ++depth;
        else if (std::holds_alternative<ClipEnd>(item))
            --depth;
        std::visit(Replayer{painter}, item);
    }
    for (; depth > 0; --depth) // unbalanced list: close its clips
        painter.restore();
    painter.restore();
}

} // namespace feusz::render
