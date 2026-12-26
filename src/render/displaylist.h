// SPDX-License-Identifier: GPL-3.0-or-later
// The display list: the source of truth for what a page looks like
// (plan §5.6). Widgets draw only into a display list; the screen,
// bitmaps and PDF replay it with QPainter (painter.h), SVG is written from
// it directly (svgwriter.h).
//
// Every item carries all its state (no current pen, brush or transform),
// coordinates are points (1/72 inch) from the top left of the page, and
// only drawing that every output format represents exactly is allowed:
// no hairlines or cosmetic pens, no composition modes.
#pragma once

#include "core/expression.h"
#include "core/widget.h"

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <optional>
#include <variant>
#include <vector>

namespace feusz::render {

enum class Cap { Flat, Square, Round };
enum class Join { Miter, Bevel, Round }; // Miter is SVG's miter (bevel past the limit)

struct Stroke {
    QColor color = Qt::black;
    double width = 1.0; // pt, always > 0
    Cap cap = Cap::Square;
    Join join = Join::Bevel;
    double miterLimit = 4.0;
    std::vector<double> dashes = {}; // on/off lengths in pt; empty for a solid line
    double dashOffset = 0.0;
    friend bool operator==(const Stroke&, const Stroke&) = default;
};

// (Feusz, plan §8.4) a fill going from the fill's colour to `color2`
// across `box`: left to right, top to bottom, from the top left or the bottom
// left corner to the opposite one, or from the centre out
struct Gradient {
    enum class Kind { Horizontal, Vertical, DiagonalDown, DiagonalUp, Radial };
    Kind kind = Kind::Horizontal;
    QColor color2 = Qt::white;
    QRectF box;
    // where it starts and ends (radial: the centre, and a point at its edge)
    std::pair<QPointF, QPointF> line() const;
    friend bool operator==(const Gradient&, const Gradient&) = default;
};

struct Fill {
    QColor color = Qt::black;
    std::optional<Gradient> gradient = std::nullopt;
    friend bool operator==(const Fill&, const Fill&) = default;
};

// A path, filled (with the path's fill rule) and/or stroked.
struct PathItem {
    QPainterPath path;
    std::optional<Fill> fill;
    std::optional<Stroke> stroke;
};

// (Feusz) Markers of one shape at many points: marker i is `shape`
// translated to points[i], filled with colors[i] (if `colors` is given)
// or `fill`, and stroked with `stroke`, as if each were a PathItem. One
// shape for all keeps a scatter plot's memory to its points.
struct MarkerItem {
    QPainterPath shape;
    std::vector<QPointF> points;
    std::optional<Fill> fill;
    std::optional<Stroke> stroke;
    std::vector<QColor> colors; // per point, or empty
    // the bounds of the shape (untranslated), cached
    QRectF shapeBounds;

    size_t size() const { return points.size(); }
    // marker i as a PathItem, or nullopt if it is invisible (as drawPath()
    // would leave it out)
    std::optional<PathItem> path(size_t i) const;
    // a box (points) holding everything the markers draw
    QRectF bounds() const;
};

// A run of text in one font, with its baseline starting at `origin` and
// rotated by `angle` degrees clockwise about it.
struct TextItem {
    QString text;
    QString family;
    double size = 10.0; // pt
    bool bold = false;
    bool italic = false;
    bool underline = false;
    QString style; // font style name, e.g. "Light" (empty: by weight/slant)
    QColor color = Qt::black;
    QPointF origin;
    double angle = 0.0;
};

// An image stretched to `target`; `smooth` interpolates its pixels.
struct ImageItem {
    QImage image;
    QRectF target;
    bool smooth = false;
};

// The items until the matching ClipEnd are clipped to `path` (intersected
// with any enclosing clip).
struct ClipBegin {
    QPainterPath path;
};
struct ClipEnd {};

using Item = std::variant<PathItem, MarkerItem, TextItem, ImageItem, ClipBegin, ClipEnd>;

class DisplayList {
public:
    explicit DisplayList(QSizeF pageSize = {}) : m_size(pageSize) {}

    QSizeF pageSize() const { return m_size; }
    const std::vector<Item>& items() const { return m_items; }
    bool isEmpty() const { return m_items.empty(); }

    void add(Item item);
    void fillPath(const QPainterPath& path, const QColor& color);
    void strokePath(const QPainterPath& path, const Stroke& stroke);
    void drawPath(const QPainterPath& path, std::optional<Fill> fill, std::optional<Stroke> stroke);
    // (Feusz) `shape` at each of `points` (see MarkerItem); `colors`, if
    // not empty, fill each instead of `fill`
    void drawMarkers(const QPainterPath& shape, std::vector<QPointF> points,
                     std::optional<Fill> fill, std::optional<Stroke> stroke,
                     std::vector<QColor> colors = {});
    void drawText(TextItem text) { add(std::move(text)); }
    void drawImage(const QImage& image, const QRectF& target, bool smooth);
    void beginClip(const QPainterPath& path);
    void endClip();
    // Appends another list (e.g. a widget's own) at this point.
    void append(const DisplayList& other);
    // (Feusz) The list with each MarkerItem as the PathItems of its
    // markers, owners kept: for code that handles paths one by one
    DisplayList expanded() const;

    // Clips still open (beginClip without endClip).
    int openClips() const { return int(m_clips.size()); }
    // The innermost clip still open, or nullptr
    const QPainterPath* currentClip() const { return m_clips.empty() ? nullptr : &m_clips.back(); }

    // The widget (by its path) drawing the items added from now on, until
    // the matching popOwner(); owners nest. Views find the widget drawn
    // at a point with it (painter.h widgetAt()).
    void pushOwner(const QString& path);
    void popOwner();
    // The path of the widget that drew item `i` (empty if none was set)
    QString ownerOf(size_t i) const;
    // The owners item `i` was drawn in, outermost first, ownerOf(i) last:
    // also a widget drawing another for itself (a graph drawing the axis
    // of its grid)
    QStringList ownersOf(size_t i) const;

private:
    QSizeF m_size;
    std::vector<Item> m_items;
    std::vector<QPainterPath> m_clips;      // open clips, outermost first
    std::vector<QString> m_owners;          // distinct owners
    std::vector<int> m_ownerStack;          // indices into m_owners
    std::vector<int> m_itemOwners;          // per item: index into m_owners, or -1
    std::vector<std::vector<int>> m_stacks; // distinct owner stacks
    std::vector<int> m_itemStacks;          // per item: index into m_stacks
    int m_currentStack = -1;                // m_ownerStack's, if known
};

// Sets the owner of a display list's items for a scope
class OwnerScope {
public:
    // (also the widget of expressions evaluated meanwhile, Veusz #498,
    // and its data scope, dataset hierarchy H3)
    OwnerScope(DisplayList& list, const QString& path) : m_list(list), m_expressions(path) {
        list.pushOwner(path);
    }
    OwnerScope(DisplayList& list, const Widget& widget)
        : m_list(list), m_expressions(widget) {
        list.pushOwner(widget.path());
    }
    ~OwnerScope() { m_list.popOwner(); }
    OwnerScope(const OwnerScope&) = delete;
    OwnerScope& operator=(const OwnerScope&) = delete;

private:
    DisplayList& m_list;
    ExpressionWidgetScope m_expressions;
};

} // namespace feusz::render
