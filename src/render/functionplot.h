// SPDX-License-Identifier: GPL-3.0-or-later
// The function plotter (Veusz widgets/function.py FunctionPlotter): y as
// a function of x, or x of y, evaluated by the embedded Python.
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

// Veusz FunctionPlotter.getRange(): widens `range` (of the axis of the
// function's values, log if `logAxis`) with the function over the plotted
// range of `variableAxis`. False if Feusz cannot know it (no Python).
bool functionRange(const Document& doc, const Widget& function, Axis& variableAxis, bool logAxis,
                   std::array<double, 2>& range);

// (Feusz, plan §7.6) The same for a curve (x, y)(t), whose range on axis
// "sx" or "sy" depends on no other
bool curveRange(const Document& doc, const Widget& function, const QString& dep, bool logAxis,
                std::array<double, 2>& range);

struct PickSet;

// Draws `function` against its axes in the bounds `posn`. Returns why
// Feusz cannot draw it (nothing is drawn then), or an empty string. Its
// points for the data picker go to `pick` (Veusz
// FunctionPlotter._pickable(); its bounds are left)
QString drawFunction(const Context& ctx, DisplayList& out, const Widget& function, Axis& xaxis,
                     Axis& yaxis, const QRectF& posn, PickSet* pick = nullptr);

// Veusz FunctionPlotter.drawKeySymbol(): a line across the middle of the
// box (x, y, width, height)
void drawFunctionKeySymbol(const Context& ctx, DisplayList& out, const Widget& function, double x,
                           double y, double width, double height);

} // namespace feusz::render
