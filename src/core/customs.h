// SPDX-License-Identifier: GPL-3.0-or-later
// Custom definitions of a document (Veusz AddCustom).
#pragma once

#include <QString>
#include <QVariant>

#include <utility>
#include <vector>

namespace feusz {

// Veusz Evaluate.def_imports, def_definitions, def_colors, def_colormaps
enum class CustomKind { Import, Definition, Color, Colormap };
// (name, value) in order
using CustomList = std::vector<std::pair<QString, QVariant>>;

} // namespace feusz
