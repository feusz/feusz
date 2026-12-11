// SPDX-License-Identifier: GPL-3.0-or-later
// 3D plotters (Veusz widgets/plotters3d.py GenericPlotter3D and its
// subclasses: point3d.py Point3D, ...): the ranges they give their axes
// and the 3D objects they draw.
#pragma once

#include "render/axis3d.h"

#include <QString>

#include <array>
#include <functional>
#include <utility>
#include <vector>

namespace feusz::render::d3 {

bool isPlotter3D(const Widget& w);

// Veusz affectsAxisRange(): (axis name, dependency) pairs
std::vector<std::pair<QString, QString>> affectedAxes3D(const Widget& plotter);
// Veusz requiresAxisRange(): (dependency, axis name) pairs; the range of
// the axis must be known before the plotter gives the dependency's
std::vector<std::pair<QString, QString>> requiredAxes3D(const Widget& plotter);

// The axis of the graph with that name, or nullptr
using AxisLookup = std::function<Axis3D*(const QString& name)>;

// Veusz getRange(): widens `range` of `axis` with the plotter's values
// for `dep`. Returns false if Feusz cannot know them.
bool plotterRange3D(const Context& ctx, const Widget& plotter, Axis3D& axis, const QString& dep,
                    std::array<double, 2>& range, const AxisLookup& axes);

// Veusz GenericPlotter3D.drawToObject(): the plotter's objects, or nullptr
// if there is nothing to draw. `why` is set if Feusz cannot draw it.
Object* plotterObject3D(DrawTarget& target, const Widget& plotter, const AxisLookup& axes,
                        QString& why);

} // namespace feusz::render::d3
