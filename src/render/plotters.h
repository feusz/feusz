// SPDX-License-Identifier: GPL-3.0-or-later
// What plotters tell axes: which axes they use and the range of their
// data (Veusz plotter getAxesNames, affectsAxisRange, getRange).
#pragma once

#include <QString>
#include <QStringList>

#include <array>
#include <optional>
#include <vector>

namespace feusz {
class Document;
class Setting;
class Widget;
} // namespace feusz

namespace feusz::render {

// Veusz isplotter (from the spec)
bool isPlotter(const Widget& w);
bool isAxisWidget(const Widget& w);

// Veusz Plotter.lookupAxis(): the axis named `name` among the children
// of the plotter's ancestors, nearest first
const Widget* lookupAxis(const Widget& plotter, const QString& name);

// names of the axes a plotter uses (xAxis, yAxis)
QStringList plotterAxes(const Widget& plotter);

// (Feusz, plan §7.6) Whether `p` is a function plotted as a curve (x, y)(t)
bool isParametric(const Widget& p);

// (axis name, dependency name) pairs whose range the plotter affects
std::vector<std::pair<QString, QString>> affectedAxes(const Widget& plotter);

// (dependency name, axis name) pairs whose range the plotter needs to
// know first (Veusz requiresAxisRange: functions need their variable's)
std::vector<std::pair<QString, QString>> requiredAxes(const Widget& plotter);

// Veusz getRange(): widens `range` with the plotter's data for `dep`.
// Returns false if Feusz cannot compute it for this plotter type yet.
bool plotterRange(const Document& doc, const Widget& plotter, const QString& dep, bool logAxis,
                  std::array<double, 2>& range);

// The values of a Veusz DatasetExtended setting (a dataset name, an
// expression or a list of numbers), with errors if any.
struct PlotData {
    std::vector<double> data;
    std::optional<std::vector<double>> serr, nerr, perr;
    enum class ErrorRange { Combined, Separate };
    void extendRange(std::array<double, 2>& range, bool logAxis, ErrorRange mode) const;
    bool hasErrors() const { return serr || nerr || perr; }
    // Veusz Dataset1D.getPointRanges(): (minima, maxima)
    std::pair<std::vector<double>, std::vector<double>> pointRanges() const;
    // Veusz invalidDataPoints(): data or an error not finite
    bool invalid(size_t i) const;
    PlotData slice(size_t from, size_t to) const;
    PlotData select(const std::vector<size_t>& rows) const;
};
// nullopt if there is nothing; `unknown` is set if Feusz cannot know the
// values (no Python in this build).
std::optional<PlotData> plotData(const Document& doc, const Setting* setting, bool& unknown);
bool settingEmpty(const Setting* setting);
// Veusz displaytype "date": the setting names a dataset of dates
bool settingNamesDates(const Document& doc, const Setting* setting);

// Veusz Datasets.getData(): the numeric 1D datasets named by the setting
// `name` of `plotter`. nullopt if Feusz cannot know them (computed by
// Python, which this build lacks).
std::optional<std::vector<PlotData>> namedDatasets(const Document& doc, const Widget& plotter,
                                                   const QString& name);

// Veusz page.defaultrange: no data yet
constexpr std::array<double, 2> kDefaultRange{1e99, -1e99};

} // namespace feusz::render
