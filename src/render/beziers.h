// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' Bezier fitting for xy lines (src/qtloops/beziers.cpp,
// beziers_qtwrap.cpp, qtloops.cpp addCubicsToPainterPath()): the curves
// of PlotLine/interpType 'tight-Bezier' and 'loose-Bezier'.
#pragma once

#include <QPainterPath>
#include <QPolygonF>

namespace feusz::render {

// Veusz bezier_fit_cubic_tight(): one cubic per segment, by the MS
// Excel-like rule of Brian Murphy; `looseness` is the curves' tension
// (Veusz uses 0.5). Four control points per segment.
QPolygonF bezierFitCubicTight(const QPolygonF& data, double looseness);

// Veusz bezier_fit_cubic_multi() (Schneider, "An Algorithm for
// Automatically Fitting Digitized Curves", Graphics Gems 1990, as in
// Inkscape): at most `maxBeziers` cubics within `error` of the points
// (NaN and repeated points skipped). Empty if they cannot be fitted.
QPolygonF bezierFitCubicMulti(const QPolygonF& data, double error, int maxBeziers);

// Veusz addCubicsToPainterPath(): the cubics (four points each) added to
// `path`, starting a new subpath where one does not continue the last
void addCubicsToPainterPath(QPainterPath& path, const QPolygonF& cubics);

} // namespace feusz::render
