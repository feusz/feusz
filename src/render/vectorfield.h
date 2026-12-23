// SPDX-License-Identifier: GPL-3.0-or-later
// The vector field (Veusz widgets/vectorfield.py VectorField): a line or
// arrow at the centre of each cell of two 2D datasets, giving (dx, dy) or
// (r, theta).
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <array>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

class Axis;
class Context;

// Veusz VectorField.getRange(): widens `range` with the extents of the
// datasets on the axis of `dep` ("sx" or "sy"). False if Feusz cannot
// know them (no Python in this build).
bool vectorFieldRange(const Document& doc, const Widget& field, const QString& dep, bool logAxis,
                      std::array<double, 2>& range);

// Draws `field` against its axes in the bounds `posn`. Returns why Feusz
// cannot draw it (nothing is drawn then), or an empty string.
QString drawVectorField(const Context& ctx, DisplayList& out, const Widget& field, Axis& xaxis,
                        Axis& yaxis, const QRectF& posn);

// Veusz VectorField.drawKeySymbol(): an arrow across the box
void drawVectorFieldKeySymbol(const Context& ctx, DisplayList& out, const Widget& field, double x,
                              double y, double width, double height);

} // namespace feusz::render
