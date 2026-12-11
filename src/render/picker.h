// SPDX-License-Identifier: GPL-3.0-or-later
// The data picker (Veusz widgets/pickable.py, "Read data points"): the
// points of xy plotters and functions, recorded while rendering, and the
// one nearest the mouse, or the next one along or up and down the page.
#pragma once

#include <QPointF>
#include <QRectF>
#include <QString>

#include <limits>
#include <vector>

namespace feusz::render {

// Veusz GenericPickable: a plotter's points, as values and on the page
struct PickSet {
    QString path;                      // the widget
    QString xlabel, ylabel;            // (Veusz PickInfo.labels)
    bool xdate = false, ydate = false; // dates (Veusz PickInfo.displaytype)
    // Veusz DiscretePickable (xy plotters): the index of a point has a
    // meaning and is shown (Veusz Index.useindex)
    bool indexed = false;
    QRectF bounds;              // where it was drawn (Veusz widgetBounds())
    std::vector<double> x, y;   // values
    std::vector<double> px, py; // on the page (points), as many
};

// Veusz PickInfo: a point picked
struct PickInfo {
    int set = -1; // into the pick sets, or -1 for none
    QPointF pos;  // on the page (Veusz graphpos)
    double x = 0, y = 0;
    double distance = std::numeric_limits<double>::infinity();
    // Veusz Index: the point, and which way of the index is to the right
    // on the page
    qsizetype index = 0;
    int sign = 1;
    explicit operator bool() const { return set >= 0; }
};

// Veusz GenericPickable.pickPoint(): the point of `sets[set]` nearest
// `pt` (points) within its bounds, measured straight or only across
// (`horizontal`); none if it has no finite point within its bounds
PickInfo pickPoint(const std::vector<PickSet>& sets, int set, QPointF pt, bool horizontal = false);
// Veusz PlotWindow.doPick(): the nearest point of any set (the first set
// of those as near)
PickInfo pickNearest(const std::vector<PickSet>& sets, QPointF pt);
// Veusz GenericPickable.pickIndex(): the next point of the same set to
// the right or left on the page, skipping points not finite or outside
// its bounds; none at the end
PickInfo pickNext(const std::vector<PickSet>& sets, const PickInfo& from, bool right);
// Veusz PlotWindow.keyPressEvent() for up and down: the nearest point
// above or below `from` of the other sets, of those horizontally nearest
// x = `atX` (points); none if there is none
PickInfo pickVertical(const std::vector<PickSet>& sets, const PickInfo& from, double atX, bool up);

// Veusz MainWindow.slotUpdatePickerLabel(): "name: x[3] = 1.5, y[3] = 2"
// for the widget named `name`; numbers to `sigFigs` significant figures
QString pickText(const PickSet& set, const PickInfo& info, const QString& name, int sigFigs);

} // namespace feusz::render
