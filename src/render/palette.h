// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, design "colour fields" §1) Palettes: the colours the automatic
// colour "auto" of plotters is taken from. A palette is a colour theme
// (discrete: the k-th colour, starting again after the last) or a colour
// map (continuous: a fraction along the map; stepped maps are discrete).
#pragma once

#include "render/colormap.h"
#include "render/style.h"

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QVariant>
#include <QStringList>

#include <map>
#include <optional>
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

// (Feusz, colour design §1.3.4) How a palette is made: colours at
// places 0..1 along it ("stops"), the colour space they are blended in,
// whether it is steps (its colours in turn, places unused) and the part
// automatic colours spread over. Kept in a document as a custom "palette"
// (toVariant()) beside the Veusz colormap of the same name (colorMap()),
// and in the user's library as JSON files.
struct PaletteDef {
    // Blending: Veusz' sRGB; OKLab; OKLCH the short or long way round the
    // hues; HSV the short way
    enum class Space { SRGB, OKLab, OKLCH, OKLCHLong, HSV };
    struct Stop {
        double place = 0;
        QColor color;
        bool operator==(const Stop& o) const { return place == o.place && color == o.color; }
    };

    std::vector<Stop> stops;
    Space space = Space::SRGB;
    bool discrete = false;
    double start = kSeriesStart, end = kSeriesEnd;

    bool operator==(const PaletteDef& o) const = default;

    // The colour at a place 0..1 (continuous palettes)
    QColor colorAt(double place) const;
    // The stops in reverse (their places mirrored)
    PaletteDef inverted() const;
    // The Veusz colormap: discrete ones and evenly spaced sRGB stops
    // exactly, others sampled at 64 places
    ColorMap colorMap() const;
    // As a Veusz colormap definition: ((R, G, B, A), ...)
    QVariant colorMapValue() const;
    // From a Veusz colormap (evenly spaced sRGB stops, or steps)
    static PaletteDef fromColorMap(const ColorMap& map);

    // {'stops': ((place, '#rrggbbaa'), ...), 'space': 'oklab',
    // 'discrete': False, 'range': (0.1, 0.9)}; nullopt if not that
    QVariant toVariant() const;
    static std::optional<PaletteDef> fromVariant(const QVariant& v);
    // The JSON of the library files ({"name": ..., and toVariant()'s})
    QByteArray toJson(const QString& name) const;
    static std::optional<std::pair<QString, PaletteDef>> fromJson(const QByteArray& json);

    static QString spaceName(Space s);
    static std::optional<Space> spaceOf(const QString& name);
};

// The definition of a document's palette: its custom "palette" if it
// still makes the colormap of that name, else made from the colormap;
// nullopt if the document has no colormap of that name
std::optional<PaletteDef> documentPaletteDef(const Document& doc, const QString& name);

// Palettes in other programs' files: GIMP palettes (.gpl, discrete) and
// ParaView colour maps (JSON, "RGBPoints"); (name, palette) pairs, or an
// error message
struct ImportedPalettes {
    std::vector<std::pair<QString, PaletteDef>> palettes;
    QString error;
};
ImportedPalettes importPalettes(const QString& filename);

// Colour vision deficiency simulation (Machado et al. 2009, full
// severity) for previews: "protanopia", "deuteranopia", "tritanopia",
// "greyscale"; other names leave the colour as it is
QColor simulateVision(const QColor& c, const QString& kind);

class Palette {
public:
    // The palette of that name: "theme", "theme:<colour theme>" or a colour
    // map (grey for an unknown name, as Veusz' maps); reversed if `invert`
    // (and again if the name starts with "-")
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
    // The part of a continuous palette automatic colours spread over
    std::pair<double, double> seriesRange() const { return {m_start, m_end}; }

private:
    const DocColors& m_colors;
    bool m_theme = false;      // the document's theme (DocColors::indexName)
    QStringList m_themeColors; // a named theme's colours
    ColorMap m_map;            // a colour map
    bool m_discrete = false;
    double m_start = kSeriesStart, m_end = kSeriesEnd;
};

// The names users can choose: "theme", the colour themes, then the
// colour maps
QStringList paletteNames(const Document& doc);

// "#rrggbbaa" for a colour (Veusz' notation, which DocColors reads)
QString colorName(const QColor& c);

// Veusz setupAutoColor(), with palettes: the colours "auto" stands for in
// the plotters of one graph. Each plotter takes its count of colours (a bar
// one per dataset). Plotters on the document's theme are numbered in
// order, as Veusz; the others by palette (that of their parts' colours,
// "auto:<palette>"), or at their own place (Color/value scaled by
// Color/min, max and scaling).
class AutoColors {
public:
    AutoColors(const Context& ctx, const std::vector<std::pair<const Widget*, int>>& plotters);
    bool contains(const Widget& w) const { return m_names.count(&w) != 0; }
    // The colour name of a slot of a plotter ("foreground" if it has none)
    QString name(const Widget& w, int slot = 0) const;
    // All of a plotter's colour names
    QStringList names(const Widget& w) const;
    // Where a slot of a plotter stands (for "auto:<palette>")
    std::optional<AutoPlace> place(const Widget& w, int slot = 0) const;

private:
    std::map<const Widget*, QStringList> m_names;
    std::map<const Widget*, std::vector<AutoPlace>> m_places;
};

// The colour names a plotter's "auto" colours stand for now, numbered
// among its graph's plotters as when drawn (empty if it is no plotter)
QStringList autoColorNames(const Document& doc, const Widget& plotter);

// The palette of a plotter's series (the first "auto:<palette>" of its
// parts' colours; "theme" if none, "-<palette>" reversed)
QString seriesPalette(const Widget& plotter);
// The palette an element's colour "auto:<palette>" names ("-<palette>"
// reversed, as "auto:-<palette>"), or empty if the colour is no such thing
QString elementPalette(const QString& color);
// The colour name of a plotter's place (of a slot: a bar's dataset) on
// another palette
QString autoPaletteColorName(const Document& doc, const Widget& plotter, const QString& palette,
                             int slot = 0);

} // namespace feusz::render
