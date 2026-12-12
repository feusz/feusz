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

void DisplayList::strokePath(const QPainterPath& path, const Stroke& stroke) {
    drawPath(path, std::nullopt, stroke);
}

void DisplayList::drawPath(const QPainterPath& path, std::optional<Fill> fill,
                           std::optional<Stroke> stroke) {
    // nothing visible: leave it out, so outputs do not differ in empty
    // elements
    if (fill && fill->color.alpha() == 0)
        fill.reset();
    if (stroke && (stroke->color.alpha() == 0 || stroke->width <= 0))
        stroke.reset();
    if ((!fill && !stroke) || path.isEmpty())
        return;
    add(PathItem{path, std::move(fill), std::move(stroke)});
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
