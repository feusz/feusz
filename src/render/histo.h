// SPDX-License-Identifier: GPL-3.0-or-later
// Histograms of a dataset (Veusz widgets/histo.py Histo): numpy's
// binning, drawn as steps or a line with fills, posts, error bars and
// markers.
#pragma once

#include "render/displaylist.h"

#include <QRectF>
#include <QString>

#include <array>
#include <optional>
#include <vector>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

class Axis;
class Context;

// numpy.histogram(a, bins, range, weights) for float data: `bins` is a
// number of bins, a numpy estimator name ("auto", "fd", "doane", "scott",
// "rice", "sturges", "sqrt", "stone") or the edges. Returns the
// counts (weighted) and the edges; nullopt where numpy raises or Feusz
// does not compute it.
struct Histogram {
    std::vector<double> counts, edges;
};
std::optional<Histogram> numpyHistogram(const std::vector<double>& a,
                                        const std::optional<std::vector<double>>& weights,
                                        int numbins, const QString& estimator,
                                        const std::optional<std::vector<double>>& binEdges,
                                        double first, double last);

// Veusz Histo.getRange(): false if Feusz cannot know it
bool histoRange(const Document& doc, const Widget& histo, const QString& dep, bool logAxis,
                std::array<double, 2>& range);

// Draws `histo` against its axes in the bounds `posn`. Returns why Feusz
// cannot draw it (nothing is drawn then), or an empty string.
QString drawHisto(const Context& ctx, DisplayList& out, const Widget& histo, Axis& xaxis,
                  Axis& yaxis, const QRectF& posn);

// Veusz Histo.drawKeySymbol(): the fills and the line in the box
void drawHistoKeySymbol(const Context& ctx, DisplayList& out, const Widget& histo, double x,
                        double y, double width, double height);

} // namespace feusz::render
