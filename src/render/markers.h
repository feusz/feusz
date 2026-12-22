// SPDX-License-Identifier: GPL-3.0-or-later
// Plot markers (Veusz utils/points.py): the shape of each marker code
// and the drawing of markers at points.
#pragma once

#include "render/displaylist.h"

#include <QPainterPath>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <vector>

namespace feusz {
class SettingsGroup;
}

namespace feusz::render {

class Context;

// Veusz MarkerCodes
const QStringList& markerCodes();

struct MarkerShape {
    QPainterPath path;
    bool fill = true; // false for markers made of lines
};

// Veusz getPointPainterPath(): the marker centred on (0, 0); `lineWidth`
// sizes the "dot". nullopt for unknown names.
std::optional<MarkerShape> markerShape(const QString& name, double size, double lineWidth);

// Veusz area_scales: the factor making `name` the area of a circle (1 if
// none)
double markerAreaScale(const QString& name);

// Veusz scalePath()
QPainterPath scalePath(const QPainterPath& path, double scale);

// fills a path with a pattern
using PatternFill = std::function<void(DisplayList&, const QPainterPath&)>;

struct MarkerStyle {
    QString name;
    double size = 3;
    std::optional<Fill> fill;
    // (instead of `fill`) fills each marker's path with a pattern
    PatternFill patternFill;
    std::optional<Stroke> stroke;
    bool equalArea = false;
};

// Veusz Brush.makeQBrush() for markers (MarkerFill, MarkersFill): `fill`
// (or `patternFill`) of `style` from the brush settings. Qt's fill
// patterns are drawn as hatching, as BrushExtended's of the same names:
// lines 1 device pixel wide, 8 apart (Qt's 8x8 patterns), at the 90 dpi
// of Veusz' exports; its "N% dense" ones solid, as BrushExtended's.
void setMarkerFill(const Context& ctx, MarkerStyle& style, const SettingsGroup& brush);

// Veusz plotMarkers(): markers at the points inside `clip` (if given),
// each scaled by `scaling` if given, and filled with `colors` if given
// (as many markers as colours at most). (Feusz) Their borders drawn
// in `lineColors` if given.
void plotMarkers(DisplayList& out, const std::vector<double>& x, const std::vector<double>& y,
                 const MarkerStyle& style, const std::optional<QRectF>& clip = std::nullopt,
                 const std::vector<double>* scaling = nullptr, bool scaleLine = true,
                 const std::vector<QColor>* colors = nullptr,
                 const std::vector<QColor>* lineColors = nullptr);

// Veusz qtloops plotLinesToPainter(): the lines (x1, y1)-(x2, y2) within
// `clip` grown by the line width
void plotLines(DisplayList& out, const std::vector<double>& x1, const std::vector<double>& y1,
               const std::vector<double>& x2, const std::vector<double>& y2, const Stroke& stroke,
               const QRectF& clip);

// Veusz plotLineArrow(): a line from (x, y) of `length` at `angle`
// degrees (clockwise) with the arrow (Veusz ArrowCodes) `right` at its far
// end and `left` reversed at its start, `arrowSize` large; the arrows
// filled with `fill`, or `patternFill` if given (Veusz ArrowFill, see
// setMarkerFill())
void plotLineArrow(DisplayList& out, double x, double y, double length, double angle,
                   double arrowSize, const QString& left, const QString& right,
                   const std::optional<Stroke>& line, const std::optional<Fill>& fill,
                   const PatternFill& patternFill = {});

} // namespace feusz::render
