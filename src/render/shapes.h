// SPDX-License-Identifier: GPL-3.0-or-later
// Shapes placed relative to their graph or page, or at axis coordinates
// (Veusz FreePlotter): rectangles and ellipses (widgets/shape.py), lines
// and arrows (widgets/line.py) and polygons (widgets/polygon.py).
#pragma once

#include "render/controls.h"
#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <vector>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Axis;
class Context;

// Whether Feusz draws widgets of this type with drawShape()
bool isShapeType(const QString& type);

// Draws the rect, ellipse, line or polygon `shape` in the bounds `posn` of
// its parent. With "axes" positioning `xaxis` and `yaxis` are its axes
// (nothing is drawn without them). Returns why Feusz cannot draw it
// (nothing is drawn then), or an empty string.
// `boxes` (if given) gets the boxes of rects and ellipses users may move,
// resize and rotate (Veusz ControlResizableBox: if they are placed by
// numbers, not datasets); `lines` those of lines' ends (Veusz
// ControlLine).
QString drawShape(const Context& ctx, DisplayList& out, const Widget& shape, const QRectF& posn,
                  Axis* xaxis, Axis* yaxis, std::vector<ShapeBox>* boxes = nullptr,
                  std::vector<LineBox>* lines = nullptr);

} // namespace feusz::render
