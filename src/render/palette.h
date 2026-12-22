// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, design "colour fields" §1) Palettes: the colours the automatic
// colour "auto" of plotters is taken from. A palette is a colour theme
// (discrete: the k-th colour, starting again after the last) or a colour
// map (continuous: a fraction along the map; stepped maps are discrete).
#pragma once

#include "render/colormap.h"

#include <QString>
#include <QStringList>

#include <map>
#include <utility>
#include <vector>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

class Context;
class DocColors;

// The palette that is the document's colour theme (Veusz' "auto")
inline const QString kThemePalette = QStringLiteral("theme");
// Prefix of the palettes that are a named colour theme ("theme:default1")
inline const QString kThemePalettePrefix = QStringLiteral("theme:");

// The part of a continuous palette that automatic colours spread over,
// so that its ends (white, black) do not vanish into the background
constexpr double kSeriesStart = 0.1;
constexpr double kSeriesEnd = 0.9;

class Palette {
public:
    // The palette of that name: "theme", "theme:<colour theme>" or a colour
    // map (grey for an unknown name, as Veusz' maps); reversed if `invert`
    Palette(const Document& doc, const DocColors& colors, const QString& name, bool invert);

    // The colours are steps, not a gradient
    bool discrete() const { return m_discrete; }
    // The number of steps (0 for continuous palettes)
    int steps() const;
    // The colour name of series `index` of `count` using the palette: the
    // index-th step of a discrete one (starting again after the last), or
    // evenly spread over kSeriesStart..kSeriesEnd of a continuous one
    QString autoName(int index, int count) const;
    // The colour name at a fraction 0..1 along the palette (clipped)
    QString fractionName(double fraction) const;

private:
    const DocColors& m_colors;
    bool m_theme = false;      // the document's theme (DocColors::indexName)
    QStringList m_themeColors; // a named theme's colours
    ColorMap m_map;            // a colour map
    bool m_discrete = false;
};

// The names users can choose: "theme", the colour themes, then the
// colour maps
QStringList paletteNames(const Document& doc);

// "#rrggbbaa" for a colour (Veusz' notation, which DocColors reads)
QString colorName(const QColor& c);

// Veusz setupAutoColor(), with palettes: the colours "auto" stands for in
// the plotters of one graph. Each plotter takes its count of colours (a bar
// one per dataset). Plotters on the document's theme are numbered in
// order, as Veusz; the others by palette (Color/palette, Color/
// paletteInvert), or at their own place (Color/value scaled by Color/min,
// max and scaling).
class AutoColors {
public:
    AutoColors(const Context& ctx, const std::vector<std::pair<const Widget*, int>>& plotters);
    bool contains(const Widget& w) const { return m_names.count(&w) != 0; }
    // The colour name of a slot of a plotter ("foreground" if it has none)
    QString name(const Widget& w, int slot = 0) const;
    // All of a plotter's colour names
    QStringList names(const Widget& w) const;

private:
    std::map<const Widget*, QStringList> m_names;
};

} // namespace feusz::render
