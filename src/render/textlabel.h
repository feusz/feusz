// SPDX-License-Identifier: GPL-3.0-or-later
// The text label (Veusz widgets/textlabel.py TextLabel), placed relative to
// its graph or page, or at axis coordinates (Veusz FreePlotter).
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

// Draws `label` in the bounds `posn` of its parent. With "axes"
// positioning `xaxis` and `yaxis` are its axes (nothing is drawn without
// them). Returns why Feusz cannot draw it (nothing is drawn then), or an
// empty string.
// `boxes` (if given) gets the label's positions users may drag (Veusz
// TextLabel's ControlMovableBox items: if they are numbers, not datasets).
QString drawLabel(const Context& ctx, DisplayList& out, const Widget& label, const QRectF& posn,
                  Axis* xaxis, Axis* yaxis, std::vector<LabelBox>* boxes = nullptr);

} // namespace feusz::render
