// SPDX-License-Identifier: GPL-3.0-or-later
// The key (Veusz widgets/key.py Key): a box listing the plotters of a
// graph with their symbols, in one or more columns.
#pragma once

#include "render/controls.h"
#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <functional>
#include <vector>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Context;

// Draws into `out` the symbol of entry `number` of `plotter` in the box (x, y,
// width, height); returns why it cannot, or an empty string.
using KeySymbolDrawer = std::function<QString(DisplayList& out, const Widget& plotter, int number,
                                              double x, double y, double width, double height)>;

// Draws `key` within the bounds `posn` of its graph. Returns why Feusz
// cannot draw it (nothing is drawn then), or an empty string.
// `box` (if given) gets its box, to be dragged (Veusz ControlKey).
QString drawKey(const Context& ctx, DisplayList& out, const Widget& key, const QRectF& posn,
                const KeySymbolDrawer& symbol, std::vector<KeyBox>* boxes = nullptr);

} // namespace feusz::render
