// SPDX-License-Identifier: GPL-3.0-or-later
// Colour maps (Veusz utils/colormap.py): named lists of colours that
// values scaled to 0..1 are mapped to, interpolated or in steps.
#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <array>
#include <vector>

namespace feusz {
class Document;
}

namespace feusz::render {

// (B, G, R, alpha) entries; a first entry of (-1, 0, 0, 0) makes a
// stepped map (that entry is not a colour)
using ColorMap = std::vector<std::array<int, 4>>;

// Veusz Evaluate.getColormap(): the map of that name among the
// document's custom maps and the built-in ones (including "name-stepN"
// and "cubehelix(...)"), grey if there is none; reversed if `invert`
ColorMap colorMap(const Document& doc, const QString& name, bool invert);

// Veusz applyScaling() for one value: `mode` is "linear", "sqrt", "log"
// or "squared"; 0..1 within (min, max)
double applyScaling(double value, const QString& mode, double minval, double maxval);

// Veusz numpyToQImage() for one value: the colour of a fraction (clipped
// to 0..1; transparent if not finite)
QColor colorOfFraction(double fraction, const ColorMap& cmap);

// Veusz applyColorMap(): the colour map applied to the values (min and
// max swapped reverse the map; `transparency` 0..100 scales alpha)
ColorMap transparentColorMap(ColorMap cmap, double transparency);
ColorMap orderedColorMap(ColorMap cmap, double& minval, double& maxval);

// Veusz ColorMaps.__iter__(), sorted as the Colormap control lists them:
// the built-in maps, the document's own and some made from them
QStringList colorMapNames(const Document& doc);

// Veusz utils.getColormapArray(): `nvals` (red, green, blue, alpha) rows
// along the map from 0 to 1, as lists of 0..255
QVariantList colormapArray(const Document& doc, const QString& name, bool invert, int nvals);

// Gives the command interface's GetColormap() these maps (call once at
// start-up)
void installColormapProvider();

} // namespace feusz::render
