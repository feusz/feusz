// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §8.4) The implicit-function plotter: the curve where
// F(x, y) = 0, as the zero contour of F on a grid, refined where it
// crosses (quadtree) for precision.
#pragma once

#include <QRectF>
#include <QString>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Axis;
class Context;
class DisplayList;

// Draws the implicit widget `w` on axes `xa` and `ya` in `posn`; returns
// what it could not draw, or ""
QString drawImplicit(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                     const QRectF& posn);

} // namespace feusz::render
