// SPDX-License-Identifier: GPL-3.0-or-later
// 3D scenes (Veusz widgets/scene3d.py Scene3D, graph3d.py Graph3D,
// axis3d.py Axis3D): the widgets build objects of the 3D engine (ported
// from Veusz src/threed), which sorts them and draws them on a painter
// recording into the display list.
#pragma once

#include "render/controls.h"
#include "render/displaylist.h"

#include <QRectF>
#include <QStringList>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Context;

// Veusz Scene3D.draw(): the scene `scene` in `bounds` (its parent's bounds
// less its margins). Returns what Feusz could not draw.
// `control` (if given) gets what rotating it by dragging needs (Veusz
// ControlSceneRotation).
QStringList drawScene3D(Context& ctx, DisplayList& out, const Widget& scene, const QRectF& bounds,
                        SceneBox* control = nullptr);

} // namespace feusz::render
