// SPDX-License-Identifier: GPL-3.0-or-later
// Turning Veusz settings into drawing: distances, document colours, line
// and fill styles.
#pragma once

#include "render/displaylist.h"

#include <QColor>
#include <QHash>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <memory>
#include <map>
#include <optional>
#include <vector>

namespace feusz {
class Document;
class Setting;
class SettingsGroup;
} // namespace feusz

namespace feusz::render {

struct Font;
class TextMetrics;

// Veusz setting.Distance.convertDistance() in points: "1cm", "2pt",
// "3mm", "1in", "1inch", "1\"", fractions of `maxdim` ("0.1", "10%",
// "1/10"); a plain number above 1 is points. Displacements may be
// negative. Returns nullopt for text that is not a distance.
std::optional<double> distanceToPt(const QString& text, double maxdim);

// Veusz Distance.convertInverse(): `pt` points as a distance in the units
// of `current` (fractions and plain numbers as percentages; cm if
// `current` is not a distance), e.g. "1.25cm"
QString distanceFromPt(double pt, const QString& current, double maxdim);

// Veusz document colours (document/colors.py): named colours, "#rrggbb",
// "#rrggbbaa", themeN of the document's colour theme, foreground,
// background, transparent, and the document's AddCustom colours.
class DocColors {
public:
    explicit DocColors(const Document& doc);
    QColor get(const QString& name) const;
    // A colour written as Veusz does ("#rrggbbaa" with alpha last, or a
    // name), without the document's names
    static QColor parse(const QString& name);
    // Veusz Colors.getIndex(): the automatic colour number `index` (from 1)
    QString indexName(int index) const;
    // the number of automatic colours before they start again
    int themeCount() const { return m_maxTheme; }
    // Veusz ColorModel.updateColorList(): the names offered to users, the
    // default ones, then the document's, then the theme's
    QStringList names() const { return m_names; }

private:
    QHash<QString, QString> m_colors;
    QStringList m_names;
    int m_maxTheme = 1;
};

// (Feusz) `c` made more transparent by a setting's percentage. A colour
// transparent by itself ("transparent", "#rrggbbaa") stays so; Veusz puts the
// percentage in place of the colour's own, and draws it opaque at 0.
QColor withTransparency(QColor c, double percent);

// Veusz LineStyle._linecnvt: dash pattern in units of the line width
// (empty for solid); unknown styles are solid.
std::vector<double> dashPattern(const QString& style);

// What widgets need while drawing one page.
// A Veusz BrushExtended: how an area is filled (solid or hatched), with
// Veusz' defaults. Colours are names ("auto" is the widget's colour).
struct BrushStyle {
    QString style = QStringLiteral("solid");
    QString color = QStringLiteral("foreground");
    bool hide = false;
    int transparency = 0;
    double linewidth = 0.5; // pt
    QString linestyle = QStringLiteral("solid");
    double patternspacing = 5; // pt
    QString backcolor = QStringLiteral("background");
    int backtransparency = 0;
    bool backhide = true;
    // (Feusz, plan §8.4) solid fills: none, or the way the colour goes to the
    // second one
    QString gradient = QStringLiteral("none");
    QString gradientColor = QStringLiteral("white");
};

// (Feusz, colour design §1) where a series stands for its colours
// "auto:<palette>": on each palette it names, its number of the series
// naming it (index, count); or its own place (Color/value, 0..1); and
// which of its colours (a bar's datasets)
struct AutoPlace {
    std::map<QString, std::pair<int, int>> palettes;
    std::optional<double> fraction;
    int slot = 0;
};

class Context {
public:
    Context(const Document& doc, QSizeF pageSize);

    const Document& document() const { return m_doc; }
    QSizeF pageSize() const { return m_page; }
    // Veusz PaintHelper.maxdim: the larger page dimension
    double maxdim() const { return std::max(m_page.width(), m_page.height()); }
    const DocColors& colors() const { return m_colors; }

    double distance(const QString& text, double fallback = 0) const;
    // The value of a distance setting of a group, in points.
    double distance(const SettingsGroup& group, const QString& name) const;
    // "auto" is the automatic colour of the widget being drawn. (Feusz,
    // Veusz #597) "%{{ expr }}%" is the colour named by the expression's
    // text, as in labels, e.g. SETTING('/page1/graph1/xy1/color').
    // (Feusz) "auto:<palette>" is the colour of the same place on that
    // palette (an element's own palette).
    QColor color(const QString& name) const {
        if (name.contains(QLatin1String("%{{")))
            return expressionColor(name);
        if (name.startsWith(QLatin1String("auto:"), Qt::CaseInsensitive))
            return m_colors.get(autoPaletteName(name.mid(5).trimmed()));
        return m_colors.get(name.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0 ? m_auto
                                                                                          : name);
    }
    QColor expressionColor(const QString& name) const;
    // Veusz Widget.autoColor(): the colour "auto" stands for
    void setAutoColor(const QString& name, std::optional<AutoPlace> place = std::nullopt) {
        m_auto = name;
        m_place = place;
    }
    // The colour name of the widget's place on another palette (its own
    // automatic colour if it has none); in palette.cpp
    QString autoPaletteName(const QString& palette) const;

    // Font metrics for laying out text (real fonts unless changed)
    const TextMetrics& metrics() const { return *m_metrics; }
    void setMetrics(const TextMetrics& m) { m_metrics = &m; }
    // Veusz Text.makeQFont(): the font of a Text settings group
    Font font(const SettingsGroup& text) const;
    QColor textColor(const SettingsGroup& text) const;

    // Veusz Line.makeQPenWHide(): no stroke if hidden or transparent.
    // With `ignoreHide`, Veusz Line.makeQPen() (the caller checks hide).
    std::optional<Stroke> stroke(const SettingsGroup& line, bool ignoreHide = false) const;
    // The decimal point of numbers (Veusz document locale)
    QChar decimalPoint() const;
    // Veusz brushExtFillPath(): fills `path` with a BrushExtended group
    // (solid or hatched), optionally stroking its outline.
    void fillPath(DisplayList& out, const SettingsGroup& brush, const QPainterPath& path,
                  const std::optional<Stroke>& outline = std::nullopt,
                  bool ignoreHide = false) const;
    void fillPath(DisplayList& out, const BrushStyle& brush, const QPainterPath& path,
                  const std::optional<Stroke>& outline = std::nullopt,
                  bool ignoreHide = false) const;
    // A BrushExtended settings group as a BrushStyle
    BrushStyle brushStyle(const SettingsGroup& brush) const;
    // A QPen as Veusz makes it: colour, width (pt) and Veusz line style
    Stroke pen(const QColor& color, double width, const QString& style) const;

    // (Feusz) Problems with the data of what is drawn that the user should
    // hear of, such as values a log colour scale cannot show. Copies of the
    // context share them; each message is kept once.
    void warn(const QString& message) const {
        if (!m_warnings->contains(message))
            m_warnings->append(message);
    }
    const QStringList& warnings() const { return *m_warnings; }

private:
    std::shared_ptr<QStringList> m_warnings = std::make_shared<QStringList>();
    const Document& m_doc;
    QSizeF m_page;
    DocColors m_colors;
    const TextMetrics* m_metrics;
    QString m_auto = QStringLiteral("foreground");
    std::optional<AutoPlace> m_place;
};

// A setting of a group, as a typed value (the defaults of Veusz apply if
// the setting is missing).
QString settingString(const SettingsGroup& group, const QString& name, const QString& def = {});
bool settingBool(const SettingsGroup& group, const QString& name, bool def = false);
double settingNumber(const SettingsGroup& group, const QString& name, double def = 0);
// The items of a list or tuple value (empty for anything else)
QVariantList sequenceItems(const QVariant& v);
// A FloatList setting of a group (empty if missing)
std::vector<double> floatList(const SettingsGroup& group, const QString& name);
// A Veusz FloatOrAuto setting: nullopt for "Auto"
std::optional<double> floatOrAuto(const SettingsGroup& group, const QString& name);

// Veusz DatasetOrStr.getData(): the values of a 1D dataset of that name
// as text (dates as ISO text), or the text itself. nullopt for data
// computed by Python in a build without it.
std::optional<QStringList> datasetOrStrTexts(const Context& ctx, const Setting* setting);

} // namespace feusz::render
