// SPDX-License-Identifier: GPL-3.0-or-later
// Replaying a display list with QPainter: the screen, bitmaps and PDF
// (plan §5.6). QPainter is the reference renderer, not the source of truth.
#pragma once

#include "render/displaylist.h"

#include <QPen>
#include <QStringList>

#include <functional>

class QPainter;

namespace feusz::render {

// Draws `list` on `painter`, whose transform must map points (page
// coordinates) to the device. The painter's state is restored afterwards.
// Antialiased unless `antialias` is false (Veusz export_antialias).
void replay(const DisplayList& list, QPainter& painter, bool antialias = true);
// the brush that paints `fill`
QBrush toQBrush(const Fill& fill);

// The QPen a Stroke stands for (never cosmetic).
QPen toQPen(const Stroke& stroke);

// Veusz PaintHelper.identifyWidgetAtPoint(): the path of the widget that
// drew last at `point` (in points), seen at `scale` device pixels per
// point: the last whose drawing changes the pixels around it (7 by 7).
// Empty if nothing was drawn there.
QString widgetAt(const DisplayList& list, QPointF point, double scale);

// Every widget that drew at `point` as widgetAt() finds them, the one on
// top (drawn last) last. With `insideShapes`, a widget it accepts also
// counts where `point` is inside a closed outline it drew (a frame, an
// ellipse), not only on the outline (plan §8.2).
QStringList widgetsAt(const DisplayList& list, QPointF point, double scale,
                      const std::function<bool(const QString&)>& insideShapes = {});

// The widgets below `parent` whose drawing (with their children's, as far
// as it shows) lies within `rect` (in points), outermost only: not those
// inside another one listed (plan §8.2: selecting by a rectangle)
QStringList widgetsWithin(const DisplayList& list, const QRectF& rect, const QString& parent);

// The box (in points) of what the widget at `path` and its children drew
// (with what they drew of others: a graph the axes of its grid), as far
// as it shows (in its clips and on the page); empty if nothing.
QRectF drawnBounds(const DisplayList& list, const QString& path);

} // namespace feusz::render
