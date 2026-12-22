// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/palette.h"

#include "core/document.h"
#include "core/widget.h"
#include "render/style.h"

#include <algorithm>
#include <cmath>

namespace feusz::render {

Palette::Palette(const Document& doc, const DocColors& colors, const QString& name, bool invert)
    : m_colors(colors) {
    if (name.isEmpty() || name == kThemePalette) {
        m_theme = true;
        m_discrete = true;
    } else if (name.startsWith(kThemePalettePrefix)) {
        m_themeColors = colorThemeColors(name.mid(kThemePalettePrefix.size()));
        if (m_themeColors.isEmpty())
            m_theme = true;
        else if (invert)
            std::reverse(m_themeColors.begin(), m_themeColors.end());
        m_discrete = true;
    } else {
        m_map = colorMap(doc, name, invert);
        m_discrete = !m_map.empty() && m_map[0][0] == -1;
    }
    // (a reversed document theme is not offered: its colours can be
    // replaced one by one)
}

int Palette::steps() const {
    if (m_theme)
        return std::max(m_colors.themeCount(), 1);
    if (!m_themeColors.isEmpty())
        return int(m_themeColors.size());
    if (m_discrete)
        return int(m_map.size()) - 1;
    return 0;
}

QString colorName(const QColor& c) {
    return c.name(QColor::HexRgb) + QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0'));
}

QString Palette::autoName(int index, int count) const {
    if (m_theme)
        return m_colors.indexName(index + 1);
    if (!m_themeColors.isEmpty())
        return m_themeColors[index % m_themeColors.size()];
    if (m_discrete) {
        const int n = steps();
        if (n <= 0)
            return QStringLiteral("foreground");
        // the middle of step k
        return fractionName((double(index % n) + 0.5) / double(n));
    }
    const double f = count > 1 ? double(index) / double(count - 1) : 0.5;
    return fractionName(kSeriesStart + f * (kSeriesEnd - kSeriesStart));
}

QString Palette::fractionName(double fraction) const {
    if (!std::isfinite(fraction))
        return QStringLiteral("transparent");
    fraction = std::clamp(fraction, 0., 1.);
    if (m_theme || !m_themeColors.isEmpty()) {
        const int n = steps();
        return autoName(std::min(int(fraction * n), n - 1), n);
    }
    return colorName(colorOfFraction(fraction, m_map));
}

QStringList paletteNames(const Document& doc) {
    QStringList names{kThemePalette};
    for (const QString& t : colorThemeNames())
        names << kThemePalettePrefix + t;
    names << colorMapNames(doc);
    return names;
}

namespace {

// The palette settings of a plotter (none: the document's theme)
struct PaletteChoice {
    QString name = kThemePalette;
    bool invert = false;
    std::optional<double> value; // Color/value scaled to 0..1
};

PaletteChoice paletteChoice(const Widget& w) {
    PaletteChoice c;
    const SettingsGroup* g = w.settings().group(QStringLiteral("Color"));
    if (!g)
        return c;
    const QString name = settingString(*g, QStringLiteral("palette"), kThemePalette).trimmed();
    if (!name.isEmpty())
        c.name = name;
    c.invert = settingBool(*g, QStringLiteral("paletteInvert"));
    if (const auto v = g->findSetting(QStringLiteral("value")) ? floatOrAuto(*g, QStringLiteral("value"))
                                                                : std::nullopt)
        c.value = applyScaling(*v, settingString(*g, QStringLiteral("scaling"), QStringLiteral("linear")),
                               settingNumber(*g, QStringLiteral("min"), 0),
                               settingNumber(*g, QStringLiteral("max"), 1));
    return c;
}

} // namespace

AutoColors::AutoColors(const Context& ctx,
                       const std::vector<std::pair<const Widget*, int>>& plotters) {
    const Document& doc = ctx.document();
    // the plotters of each palette, in order, with their colour counts
    struct Use {
        const Widget* w;
        int nslots;
        PaletteChoice choice;
    };
    std::vector<Use> uses;
    std::map<std::pair<QString, bool>, int> counts; // auto colours of each palette
    for (const auto& [w, nslots] : plotters) {
        if (nslots <= 0 || m_names.count(w))
            continue;
        Use u{w, nslots, paletteChoice(*w)};
        if (!u.choice.value)
            counts[{u.choice.name, u.choice.invert}] += nslots;
        m_names[w];
        uses.push_back(std::move(u));
    }
    std::map<std::pair<QString, bool>, int> next;
    std::map<std::pair<QString, bool>, Palette> palettes;
    for (const Use& u : uses) {
        const auto key = std::make_pair(u.choice.name, u.choice.invert);
        auto it = palettes.find(key);
        if (it == palettes.end())
            it = palettes.emplace(key, Palette(doc, ctx.colors(), key.first, key.second)).first;
        const Palette& p = it->second;
        QStringList& names = m_names[u.w];
        for (int i = 0; i < u.nslots; ++i) {
            if (u.choice.value) {
                // (a bar's datasets step on from the value)
                const double f = *u.choice.value;
                names << (i == 0 || !p.discrete() ? p.fractionName(f)
                                                  : p.autoName(std::min(int(f * p.steps()),
                                                                        p.steps() - 1) + i,
                                                               p.steps()));
            } else {
                names << p.autoName(next[key]++, counts[key]);
            }
        }
    }
}

QString AutoColors::name(const Widget& w, int slot) const {
    const auto it = m_names.find(&w);
    if (it == m_names.end() || slot < 0 || slot >= it->second.size())
        return QStringLiteral("foreground");
    return it->second[slot];
}

QStringList AutoColors::names(const Widget& w) const {
    const auto it = m_names.find(&w);
    return it == m_names.end() ? QStringList() : it->second;
}

} // namespace feusz::render
