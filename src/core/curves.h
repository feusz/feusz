// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The operations on a curve y(x): "Smooth",
// "Derivative", "Integral" and "Peaks". The points can be spaced unevenly.
#pragma once

#include "core/analysis.h"

#include <optional>
#include <vector>

namespace feusz {

std::vector<AnalysisKind> curveKinds();

// The tops of a curve, by the rules of scipy.signal.find_peaks() with x in its
// own units: those that stand out by `least`, are as high as `limit` and as far
// `apart`, in the order of the points, which is that of x (rising or falling).
struct CurvePeak {
    size_t i = 0; // its point
    double x = 0, y = 0;
    double prominence = 0, width = 0; // (at half of the prominence)
};
std::vector<CurvePeak> curvePeaks(const std::vector<double>& x, const std::vector<double>& y,
                                  double least, std::optional<double> limit = {},
                                  double apart = 0);

} // namespace feusz
