// SPDX-License-Identifier: GPL-3.0-or-later
// The xy plotter (Veusz widgets/point.py PointPlotter): points with
// markers, a line through them, fills to an edge and error bars.
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <utility>
#include <vector>

namespace feusz {
class Widget;
}

namespace feusz::render {

class Axis;
class Context;

struct PickSet;

// Draws `xy` against its axes in the bounds `posn`. Returns why Feusz
// cannot draw it yet (nothing is drawn then), or an empty string. Its
// points for the data picker go to `pick` (Veusz PointPlotter._pickable():
// with both xData and yData; its bounds are left)
QString drawXY(const Context& ctx, DisplayList& out, const Widget& xy, Axis& xaxis, Axis& yaxis,
               const QRectF& posn, PickSet* pick = nullptr);

// Veusz PointPlotter.getAxisLabels(): adds to `out` the labels of the
// points (positions in data coordinates) for an axis of that direction.
// False if Feusz cannot know them.
bool xyAxisLabels(const Context& ctx, const Widget& xy, bool horizontalAxis,
                  std::vector<std::pair<double, QString>>& out);

// Veusz PointPlotter.drawKeySymbol(): the symbol of `xy` in a key, in the
// box (x, y, width, height). Returns why Feusz cannot draw it, or "".
// Veusz PointPlotter.drawLabels(): `texts` beside the points, with the
// Label settings of the point plotter `w`
void drawPointLabels(const Context& ctx, DisplayList& out, const Widget& w,
                     const std::vector<double>& x, const std::vector<double>& y,
                     const QStringList& texts);
// Veusz applyColorMap(): a colour for each of `vals`, scaled by the Color
// settings (min, max, scaling) of `w`, from colour map `cmapname`
std::vector<QColor> dataColors(const Context& ctx, const Widget& w,
                               const std::vector<double>& vals, const QString& cmapname,
                               bool invert, double transparency);
// The markers of the point plotter `w` (its marker, MarkerLine and
// MarkerFill settings) inside `clip`, coloured by `cvals` (Color
// settings) and scaled by `sizes` if given; every `thin`th point
// (Feusz) `names`: a marker for each point, where it is a marker's name
void drawPointMarkers(const Context& ctx, DisplayList& out, const Widget& w,
                      const std::vector<double>& x, const std::vector<double>& y,
                      const std::vector<double>* cvals, const std::vector<double>* sizes,
                      const std::optional<QRectF>& clip, int thin = 1,
                      const QStringList* names = nullptr);

QString drawXYKeySymbol(const Context& ctx, DisplayList& out, const Widget& xy, double x,
                        double y, double width, double height);

} // namespace feusz::render
