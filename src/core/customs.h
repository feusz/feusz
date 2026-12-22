// SPDX-License-Identifier: GPL-3.0-or-later
// Custom definitions of a document (Veusz AddCustom).
#pragma once

#include <QString>
#include <QVariant>

#include <utility>
#include <vector>

namespace feusz {

// Veusz Evaluate.def_imports, def_definitions, def_colors, def_colormaps;
// (Feusz, colour design §1.3.4) Palette: how a colormap of the same name
// was made (stops, interpolation, range), a dict only Feusz reads
enum class CustomKind { Import, Definition, Color, Colormap, Palette };
inline constexpr int kCustomKinds = 5;
// (name, value) in order
using CustomList = std::vector<std::pair<QString, QVariant>>;

} // namespace feusz
