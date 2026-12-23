// SPDX-License-Identifier: GPL-3.0-or-later
// The bar plotter (Veusz widgets/bar.py BarPlotter): bars of one or more
// datasets, grouped side by side, stacked, or as stacked areas.
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>
#include <QStringList>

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

// Veusz BarPlotter.getRange(); false if Feusz cannot know the data (no
// Python in this build)
bool barRange(const Document& doc, const Widget& bar, const QString& dep, bool logAxis,
              std::array<double, 2>& range);

// Veusz setupAutoColor(): the number of automatic colours the bar takes
// (one for each of its datasets)
int barAutoColors(const Document& doc, const Widget& bar);

// Draws `bar` against its axes in the bounds `posn`; its datasets take the
// automatic colours `autoNames` (one each; "foreground" for the rest). Returns why Feusz cannot draw it
// (nothing is drawn then), or an empty string.
QString drawBar(const Context& ctx, DisplayList& out, const Widget& bar, Axis& xaxis, Axis& yaxis,
                const QRectF& posn, const QStringList& autoNames);

// Veusz BarPlotter.getAxisLabels(): adds to `out` the labels of the bars
// (positions in data coordinates) for an axis across them. False if Feusz
// cannot know them.
bool barAxisLabels(const Context& ctx, const Widget& bar, bool horizontalAxis,
                   std::vector<std::pair<double, QString>>& out);

// Veusz BarPlotter.getNumberKeys(), getKeyText(): the non-empty keys, as
// many as there are datasets
int barKeyCount(const Document& doc, const Widget& bar);
QStringList barKeyTexts(const Widget& bar);
// Veusz BarPlotter.drawKeySymbol(): the fill of dataset `number`
void drawBarKeySymbol(const Context& ctx, DisplayList& out, const Widget& bar, int number,
                      double x, double y, double width, double height,
                      const QStringList& autoNames);

} // namespace feusz::render
