// SPDX-License-Identifier: GPL-3.0-or-later
// The colour bar (Veusz widgets/colorbar.py ColorBar): an axis beside a
// strip of the colour map of an image or xy plotter.
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Axis;
class Context;

// Veusz WidgetChoice.findWidget(): the image, xy or nonorthpoint widget
// the colour bar names, nearest to it first
const Widget* colorbarTarget(const Widget& colorbar);

// Draws `colorbar` (with `axis`, the axis it is) in its parent's bounds.
// Returns why Feusz cannot draw it (nothing is drawn then), or an empty
// string.
QString drawColorBar(const Context& ctx, DisplayList& out, const Widget& colorbar, Axis& axis,
                     const QRectF& parent);

} // namespace feusz::render
