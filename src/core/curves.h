// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The operations on a curve y(x): "Smooth",
// "Derivative", "Integral" and "Peaks". The points can be spaced unevenly.
#pragma once

#include "core/analysis.h"

#include <vector>

namespace feusz {

std::vector<AnalysisKind> curveKinds();

} // namespace feusz
