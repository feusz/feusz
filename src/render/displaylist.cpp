// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/displaylist.h"

#include <algorithm>

namespace feusz::render {

void DisplayList::add(Item item) {
    if (const auto* c = std::get_if<ClipBegin>(&item))
        m_clips.push_back(c->path);
    else if (std::holds_alternative<ClipEnd>(item) && !m_clips.empty())
        m_clips.pop_back();
    m_items.push_back(std::move(item));
    m_itemOwners.push_back(m_ownerStack.empty() ? -1 : m_ownerStack.back());
    // (the stacks repeat: kept once each)
    if (m_currentStack < 0) {
        const auto it = std::find(m_stacks.begin(), m_stacks.end(), m_ownerStack);
        m_currentStack = int(it - m_stacks.begin());
        if (it == m_stacks.end())
            m_stacks.push_back(m_ownerStack);
    }
    m_itemStacks.push_back(m_currentStack);
}

void DisplayList::pushOwner(const QString& path) {
    // (a widget drawn in parts, as an axis, keeps one entry)
    auto it = std::find(m_owners.begin(), m_owners.end(), path);
    if (it == m_owners.end())
        it = m_owners.insert(m_owners.end(), path);
    m_ownerStack.push_back(int(it - m_owners.begin()));
    m_currentStack = -1;
}

void DisplayList::popOwner() {
    if (!m_ownerStack.empty())
        m_ownerStack.pop_back();
    m_currentStack = -1;
}

QString DisplayList::ownerOf(size_t i) const {
    return i < m_itemOwners.size() && m_itemOwners[i] >= 0 ? m_owners[size_t(m_itemOwners[i])]
                                                           : QString();
}

QStringList DisplayList::ownersOf(size_t i) const {
    QStringList out;
    if (i < m_itemStacks.size())
        for (const int o : m_stacks[size_t(m_itemStacks[i])])
            out << m_owners[size_t(o)];
    return out;
}

void DisplayList::fillPath(const QPainterPath& path, const QColor& color) {
    drawPath(path, Fill{color}, std::nullopt);
}

std::pair<QPointF, QPointF> Gradient::line() const {
    switch (kind) {
    case Kind::Horizontal: return {box.topLeft(), box.topRight()};
    case Kind::Vertical: return {box.topLeft(), box.bottomLeft()};
    case Kind::DiagonalDown: return {box.topLeft(), box.bottomRight()};
    case Kind::DiagonalUp: return {box.bottomLeft(), box.topRight()};
    case Kind::Radial: break;
    }
    return {box.center(), box.center() + QPointF(std::max(box.width(), box.height()) / 2, 0)};
}

void DisplayList::strokePath(const QPainterPath& path, const Stroke& stroke) {
    drawPath(path, std::nullopt, stroke);
}

void DisplayList::drawPath(const QPainterPath& path, std::optional<Fill> fill,
                           std::optional<Stroke> stroke) {
    // nothing visible: leave it out, so outputs do not differ in empty
    // elements
    if (fill && fill->color.alpha() == 0 &&
        !(fill->gradient && fill->gradient->color2.alpha() > 0))
        fill.reset();
    if (stroke && (stroke->color.alpha() == 0 || stroke->width <= 0))
        stroke.reset();
    if ((!fill && !stroke) || path.isEmpty())
        return;
    add(PathItem{path, std::move(fill), std::move(stroke)});
}

std::optional<PathItem> MarkerItem::path(size_t i) const {
    std::optional<Fill> f = colors.empty() ? fill : std::optional<Fill>(Fill{colors[i]});
    // (as drawPath(): what is invisible is left out)
    if (f && f->color.alpha() == 0)
        f.reset();
    if (!f && !stroke)
        return std::nullopt;
    return PathItem{shape.translated(points[i]), std::move(f), stroke};
}

QRectF MarkerItem::bounds() const {
    if (points.empty())
        return {};
    double x0 = points[0].x(), x1 = x0, y0 = points[0].y(), y1 = y0;
    for (const QPointF& p : points) {
        x0 = std::min(x0, p.x());
        x1 = std::max(x1, p.x());
        y0 = std::min(y0, p.y());
        y1 = std::max(y1, p.y());
    }
    const double m = stroke ? stroke->width * std::max(1.0, stroke->miterLimit) : 0;
    return QRectF(QPointF(x0, y0), QPointF(x1, y1))
        .adjusted(shapeBounds.left() - m, shapeBounds.top() - m, shapeBounds.right() + m,
                  shapeBounds.bottom() + m);
}

void DisplayList::drawMarkers(const QPainterPath& shape, std::vector<QPointF> points,
                              std::optional<Fill> fill, std::optional<Stroke> stroke,
                              std::vector<QColor> colors) {
    // (as drawPath(): what is invisible is left out)
    if (fill && fill->color.alpha() == 0)
        fill.reset();
    if (stroke && (stroke->color.alpha() == 0 || stroke->width <= 0))
        stroke.reset();
    if (!colors.empty() && colors.size() != points.size())
        colors.clear();
    if ((colors.empty() && !fill && !stroke) || shape.isEmpty() || points.empty())
        return;
    MarkerItem item{shape, std::move(points), std::move(fill), std::move(stroke),
                    std::move(colors), shape.controlPointRect()};
    add(std::move(item));
}

DisplayList DisplayList::expanded() const {
    DisplayList out(m_size);
    for (size_t i = 0; i < m_items.size(); ++i) {
        const QStringList owners = ownersOf(i);
        for (const QString& o : owners)
            out.pushOwner(o);
        if (const auto* m = std::get_if<MarkerItem>(&m_items[i])) {
            for (size_t k = 0; k < m->size(); ++k)
                if (auto p = m->path(k))
                    out.add(std::move(*p));
        } else {
            out.add(m_items[i]);
        }
        for (qsizetype n = 0; n < owners.size(); ++n)
            out.popOwner();
    }
    return out;
}

void DisplayList::drawImage(const QImage& image, const QRectF& target, bool smooth) {
    if (image.isNull() || target.isEmpty())
        return;
    add(ImageItem{image, target, smooth});
}

void DisplayList::beginClip(const QPainterPath& path) {
    add(ClipBegin{path});
}

void DisplayList::endClip() {
    if (!m_clips.empty())
        add(ClipEnd{});
}

void DisplayList::append(const DisplayList& other) {
    // (items keep their own owners, inside this list's current ones)
    for (size_t i = 0; i < other.m_items.size(); ++i) {
        const QStringList owners = other.ownersOf(i);
        for (const QString& o : owners)
            pushOwner(o);
        add(other.m_items[i]);
        for (qsizetype n = 0; n < owners.size(); ++n)
            popOwner();
    }
}

} // namespace feusz::render
