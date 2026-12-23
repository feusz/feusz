// SPDX-License-Identifier: GPL-3.0-or-later
// The image plotter (Veusz widgets/image.py Image): a 2D dataset drawn
// through a colour map, as a bitmap or as a box per pixel.
#pragma once

#include "render/displaylist.h"

#include <QImage>
#include <QRectF>
#include <QString>

#include <array>
#include <optional>
#include <vector>

namespace feusz {
class Dataset2D;
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

class Axis;
class Context;

// Veusz Image.getRange(): widens `range` with the extents of the data on
// the axis of `dep` ("sx" or "sy"). False if Feusz cannot know them (no
// Python in this build).
bool imageRange(const Document& doc, const Widget& image, const QString& dep, bool logAxis,
                std::array<double, 2>& range);

// Veusz getColorbarParameters() of an image or xy plotter: what a colour
// bar shows for it
struct ColorbarParameters {
    double min = 0, max = 1;
    QString scaling = QStringLiteral("linear");
    QString colorMap = QStringLiteral("grey");
    double transparency = 0;
    bool invert = false;
};
// nullopt if Feusz cannot know them (`why` says why)
std::optional<ColorbarParameters> colorbarParameters(const Context& ctx, const Widget& plotter,
                                                     QString& why);

// (Feusz) Warns through `ctx` that `who` uses a log colour scale with
// limits that are not positive: every colour is then undefined
// (transparent), as in Veusz, but no longer silently.
void warnLogLimits(const Context& ctx, const QString& who, const QString& scaling, double minval,
                   double maxval);

// Veusz applyColorMap(): the image of the values of `rows` (row 0 at the
// bottom) through the colour map; `transparency` 0..100, and `alpha`
// (rows of 0..1 values, if given) scales each pixel's alpha
QImage applyColorMap(const Context& ctx, const QString& cmapName, bool invert,
                     const QString& scaling, const std::vector<std::vector<double>>& rows,
                     double minval, double maxval, double transparency,
                     const std::vector<std::vector<double>>* alpha = nullptr);

// Draws `image` against its axes in the bounds `posn`. Returns why Feusz
// cannot draw it (nothing is drawn then), or an empty string.
QString drawImage(const Context& ctx, DisplayList& out, const Widget& image, Axis& xaxis,
                  Axis& yaxis, const QRectF& posn);

} // namespace feusz::render
