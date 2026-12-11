// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' own clipping of lines and polygons (src/qtloops/polylineclip.cpp,
// polygonclip.cpp): plots clip their data before drawing it, so the
// shapes Feusz draws are those Veusz draws.
#pragma once

#include <QList>
#include <QPainterPath>
#include <QPolygonF>
#include <QRectF>

#include <optional>
#include <vector>

namespace feusz::render {

// Cohen-Sutherland: clips the line to `clip`; false if nothing is left.
bool clipLine(const QRectF& clip, QPointF& pt1, QPointF& pt2);

// The parts of a polyline inside `clip`.
QList<QPolygonF> clipPolyline(const QRectF& clip, const QPolygonF& poly);

// Sutherland-Hodgman: the polygon clipped to `clip`.
QPolygonF clipPolygon(const QPolygonF& poly, const QRectF& clip);

// Veusz smallDelta(): points closer than 0.01 device pixels in both
// coordinates (Veusz' painters work in pixels; 0.008pt is 0.01 pixels at
// the 90 dpi of its exports)
inline bool smallDelta(const QPointF& a, const QPointF& b) {
    constexpr double kSmall = 0.008;
    return std::abs(a.x() - b.x()) < kSmall && std::abs(a.y() - b.y()) < kSmall;
}

// Veusz addNumpyToPolygonF(): points from pairs of columns, row by row,
// leaving out repeats
QPolygonF polygonFrom(const std::vector<const std::vector<double>*>& cols);

// Veusz addNumpyPolygonToPath(): one polygon per row (clipped to `clip`
// if given)
void addPolygonsToPath(QPainterPath& path, const std::vector<const std::vector<double>*>& cols,
                       const std::optional<QRectF>& clip);

} // namespace feusz::render
