// SPDX-License-Identifier: GPL-3.0-or-later
// Box plots (Veusz widgets/boxplot.py BoxPlot): statistics of datasets,
// or given values, as boxes with whiskers, outliers and the mean.
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <array>
#include <utility>
#include <vector>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

class Axis;
class Context;

// Veusz BoxPlot.getRange(): false if Feusz cannot know it
bool boxPlotRange(const Document& doc, const Widget& boxplot, const QString& dep, bool logAxis,
                  std::array<double, 2>& range);

// Veusz BoxPlot.getAxisLabels(): the labels at the boxes' positions (for
// axes in either direction). False if Feusz cannot know them.
bool boxPlotAxisLabels(const Context& ctx, const Widget& boxplot,
                       std::vector<std::pair<double, QString>>& out);

// Draws `boxplot` against its axes in the bounds `posn`. Returns why Feusz
// cannot draw it (nothing is drawn then), or an empty string.
QString drawBoxPlot(const Context& ctx, DisplayList& out, const Widget& boxplot, Axis& xaxis,
                    Axis& yaxis, const QRectF& posn);

} // namespace feusz::render
