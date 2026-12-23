// SPDX-License-Identifier: GPL-3.0-or-later
// 2D datasets as plotters use them (Veusz Dataset2D getPixelEdges,
// getPixelCentres, getDataRanges).
#pragma once

#include "core/dataset.h"

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace feusz {
class Document;
class Setting;
} // namespace feusz

namespace feusz::render {

// Veusz DatasetExtended.getData() with dimensions=2, for dataset names;
// `unknown` is set where Feusz cannot know the data (computed by Python
// without it, or an expression)
std::shared_ptr<const Dataset2D> data2D(const Document& doc, const Setting* setting,
                                        bool& unknown);

// Veusz isLinearImage(): pixels given by ranges only
bool isLinearImage(const Dataset2D& d);

// Veusz getPixelEdges() along one axis of `n` pixels, with the values
// converted by `scale` if given (edges from centres are computed after)
std::vector<double> pixelEdges(const Dataset2D::Axis& a, qsizetype n,
                               const std::function<std::vector<double>(const std::vector<double>&)>&
                                   scale = {});

// Veusz getPixelEdges() without scaling: the first and last edges
// (getDataRanges())
std::pair<double, double> edgeRange(const Dataset2D::Axis& a, qsizetype n);
// ... for a log axis: the least and greatest positive edges or centres
// (NaN if none)
std::pair<double, double> positiveRange(const Dataset2D::Axis& a, qsizetype n);

// Veusz getPixelCentres()
std::vector<double> pixelCentres(const Dataset2D::Axis& a, qsizetype n);

} // namespace feusz::render
