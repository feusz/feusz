// SPDX-License-Identifier: GPL-3.0-or-later
// Recording QPainter drawing into a display list. Code ported from Veusz
// that draws with a QPainter (the 3D scene, src/threed) draws on this
// device; what it draws is kept as display list items, as Veusz' own
// SVG and self-test export engines (veusz/document/svg_export.py) keep
// QPainter drawing.
#pragma once

#include "render/displaylist.h"

#include <QPaintDevice>
#include <QTransform>

#include <memory>

namespace feusz::render {

class RecordingEngine;

// A paint device whose units are points (72 dpi). Paths, polygons, lines
// and images drawn on it are appended to `out` as they are drawn, with
// the painter's pen and brush (solid colours) and transform. Clipping is
// not recorded.
class DisplayListDevice : public QPaintDevice {
public:
    // `devicePixel`: the width in points of a pen of width 0 (Qt's
    // one-device-pixel pen)
    DisplayListDevice(DisplayList& out, QSizeF size, double devicePixel = 1.0);
    ~DisplayListDevice() override;

    QPaintEngine* paintEngine() const override;
    DisplayList& list() const { return m_out; }

protected:
    int metric(PaintDeviceMetric metric) const override;

private:
    DisplayList& m_out;
    QSizeF m_size;
    std::unique_ptr<RecordingEngine> m_engine;
};

// The Stroke a QPen draws under `transform` (its width and dashes scaled
// as Veusz' SVG export scales them), or nullopt for no pen.
// `devicePixel` is the width of a pen of width 0.
std::optional<Stroke> strokeOfPen(const QPen& pen, const QTransform& transform,
                                  double devicePixel = 1.0);

// Appends the items of `src` to `out`, transformed by `transform` (a
// translation and rotation; text keeps its size).
void appendTransformed(DisplayList& out, const DisplayList& src, const QTransform& transform);

} // namespace feusz::render
