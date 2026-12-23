// SPDX-License-Identifier: GPL-3.0-or-later
// An axis while a page is drawn (Veusz widgets/axis.py Axis): its plotted
// range and ticks, the mapping from values to page coordinates, and the
// drawing of the axis line, ticks, grid lines and labels.
#pragma once

#include "render/controls.h"
#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {
class SettingsGroup;
class Widget;
}

namespace feusz::render {

class Context;

// Veusz AutoRange.autoRangeToFracs(): the fractions of the range an
// autoRange setting ("+5%", "2-98%", "<10%", ...) extends the range by, or
// nullopt for "exact", "next-tick" and anything else
std::optional<std::pair<double, double>> autoRangeFracs(const QString& rng);

class Axis {
public:
    Axis(const Context& ctx, const Widget& widget);

    const Widget& widget() const { return m_w; }
    bool hidden() const;
    bool horizontal() const { return m_horizontal; }
    // the log setting (Veusz settings.log: ranges, sampling)
    bool log() const { return m_log; }
    // Veusz plottedLog(): plotted on a log scale (not date axes)
    bool plottedLog() const { return m_log && !m_dateMode; }
    // (a colour bar's scale sets it: Veusz setSilent())
    void setLog(bool log) { m_log = log; }
    // Veusz isLinear(): not log, not a function axis
    bool isLinear() const { return !m_log && !m_function; }

    // Broken axes (Veusz AxisBroken): the range in parts, with gaps
    bool isBroken() const { return m_broken; }
    // (after computePlottedRange())
    size_t breakCount() const { return m_breakStarts.size(); }
    // Veusz switchBreak(): to part `num` (its range and place), or the
    // whole axis
    void switchBreak(std::optional<size_t> num, const QRectF& bounds,
                     std::optional<double> otherPosition = {});
    // Function axes (Veusz AxisFunction): values are a monotonic function
    // of t, a free variable or the value of a linked axis (set by the
    // page)
    bool isFunction() const { return m_function; }
    void setLink(Axis* link) { m_link = link; }
    // Veusz Axis "match": the axis whose plotted range this one takes
    // (set by the page; not one that matches another itself)
    void setMatch(Axis* match) { m_match = match; }
    // Veusz invertFunctionVals(): the values of t giving `vals` (nullopt if
    // there is no solution)
    std::optional<std::vector<double>> invertFunctionVals(const std::vector<double>& vals) const;
    // What Feusz cannot draw yet (empty if it can): some date axes, and
    // axes matching one of those
    QString unsupported() const;

    // Veusz Axis.usesAutoRange(), setAutoRange()
    bool usesAutoRange() const { return m_minAuto || m_maxAuto; }
    void setAutoRange(std::optional<std::array<double, 2>> range);

    // Veusz computePlottedRange() (with the ticks); done once
    void computePlottedRange();
    std::array<double, 2> plottedRange() {
        computePlottedRange();
        return m_range;
    }

    // (Feusz) The smallest and largest data value plotted: without the
    // axis' datascale, and of all parts of a broken axis
    std::array<double, 2> dataRange();

    // Veusz updateAxisLocation()
    void updateLocation(const QRectF& bounds, std::optional<double> otherPosition = {});
    // Veusz _graphToPlotter(): a value to a page coordinate
    double toPlotter(double v) const;
    // Veusz dataToPlotterCoords() (after updateLocation()): data values,
    // multiplied by the axis' datascale, to page coordinates
    std::vector<double> dataToPlotter(const std::vector<double>& values) const;
    // Veusz plotterToDataCoords(): page coordinates to data values
    std::vector<double> plotterToData(const std::vector<double>& coords) const;
    // Veusz _plotterToGraph(): a page coordinate to a value
    double toGraph(double coord) const;
    double parr1() const { return m_parr1; }
    double parr2() const { return m_parr2; }
    // Veusz ControlAxisLine (after draw()): its ends, line and range, in
    // the graph's `bounds`; nullopt if it is hidden
    std::optional<AxisBox> controlBox(const QRectF& bounds);

    void drawGrid(DisplayList& out, const QRectF& bounds, bool onTop);
    void draw(DisplayList& out, const QRectF& bounds, const std::optional<QRectF>& outer);
    // ticks on the opposite side, if this is the only axis in its
    // direction (Veusz drawAutoMirror)
    void drawAutoMirror(DisplayList& out, const QRectF& bounds, const std::vector<Axis*>& all);

    // Veusz generateLabelLabels(): in "labels" mode, the tick labels are
    // the plotters' labels (at positions in data coordinates)
    bool labelMode() const { return m_labelMode; }
    void setLabels(std::vector<std::pair<double, QString>> labels) { m_labels = std::move(labels); }

private:
    void computeTicks(bool allowAuto = true);
    // (Feusz) MajorTicks/step and offset, MinorTicks/divisions
    void fixedTicks(const SettingsGroup& major, const SettingsGroup& minor,
                    const std::array<double, 2>& dataRange, bool extendMin, bool extendMax);
    // Veusz _graphToPlotter() and _plotterToGraph() for a range placed
    // between page coordinates p1 and p2
    double toPlotterIn(double v, double r0, double r1, double p1, double p2) const;
    double toGraphIn(double c, double r0, double r1, double p1, double p2) const;
    // broken axes (Veusz AxisBroken)
    void computeBreakPositions();
    void computeBreaks();
    double breakParr(double frac) const;
    void drawLine(DisplayList& out);
    void drawTicks(DisplayList& out, const QString& group, const std::vector<double>& coords,
                   bool major);
    void lines(DisplayList& out, const std::vector<double>& a1, const std::vector<double>& b1,
               const std::vector<double>& a2, const std::vector<double>& b2, const Stroke& stroke);
    bool suppressText(const QRectF& parent, const std::optional<QRectF>& outer) const;
    // function axes
    std::vector<double> function(const std::vector<double>& t) const;
    bool functionValid() const;
    void updateFunctionTable(const QRectF& bounds);
    void updateLinkedTable(const QRectF& bounds, std::vector<double> frac);
    void updateFreeTable(std::vector<double> frac);
    void setTable(const std::vector<double>& graph, const std::vector<double>& pix);

    const Context& m_ctx;
    const Widget& m_w;
    bool m_horizontal = true;
    bool m_log = false;
    bool m_minAuto = true, m_maxAuto = true;
    double m_min = 0, m_max = 1;
    std::array<double, 2> m_autorange{0, 1};
    std::array<double, 2> m_range{0, 1};
    bool m_computed = false;
    std::vector<double> m_major, m_minor;
    QString m_autoformat = QStringLiteral("%Vg");
    bool m_labelMode = false;
    bool m_dateMode = false;
    bool m_dateTicksOk = true; // (false: Feusz cannot draw it)
    std::vector<std::pair<double, QString>> m_labels;

    // function axes
    bool m_function = false;
    bool m_linked = false;
    Axis* m_link = nullptr;
    Axis* m_match = nullptr;
    QString m_expr;
    std::optional<double> m_mint, m_maxt;
    mutable std::optional<bool> m_functionValid;
    // value -> page coordinate lookup (Veusz graphcoords, pixcoords) and
    // its inverse, if there is one; for the bounds it was made for
    bool m_haveTable = false;
    std::vector<double> m_graphc, m_pixc, m_graphInv, m_pixInv;
    std::optional<QRectF> m_tableBounds;

    // broken axes: where the parts are along the axis (fractions of the
    // bounds), their ranges and ticks, and the part switched to (if any)
    bool m_broken = false;
    std::vector<double> m_posStarts, m_posStops;
    std::vector<double> m_breakStarts, m_breakStops;
    std::vector<std::vector<double>> m_breakMajor, m_breakMinor;
    std::array<double, 2> m_origRange{0, 1};
    std::optional<size_t> m_switch;

    // location
    bool m_located = false;
    QRectF m_bounds;
    double m_parr1 = 0, m_parr2 = 0, m_perp = 0, m_perp1 = 0, m_perp2 = 0;
    bool m_reflected = false;
    double m_deltaAxis = 0;
};

} // namespace feusz::render
