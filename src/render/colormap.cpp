// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/colormap.h"

#include "render/style.h"

#include "core/commandinterface.h"
#include "core/document.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>

namespace feusz::render {

namespace {

#include "render/colormaps.inc"

using Entry = std::array<int, 4>;

// numpy linspace(0, 1, n)
std::vector<double> linspace(size_t n) {
    std::vector<double> out(n);
    if (n == 0)
        return out;
    const double step = n > 1 ? 1.0 / double(n - 1) : 0.0;
    for (size_t i = 0; i < n; ++i)
        out[i] = double(i) * step;
    if (n > 1)
        out[n - 1] = 1.0;
    return out;
}

// numpy interp() of an increasing `xp`
double interp(double x, const std::vector<double>& xp, const std::vector<double>& fp) {
    if (x <= xp.front())
        return fp.front();
    if (x >= xp.back())
        return fp.back();
    const size_t j = size_t(std::upper_bound(xp.begin(), xp.end(), x) - xp.begin()) - 1;
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    return slope * (x - xp[j]) + fp[j];
}

// Veusz stepCMap()
ColorMap stepCMap(const ColorMap& cmap, int n) {
    ColorMap out{{-1, 0, 0, 0}};
    if (n == 0) {
        out.insert(out.end(), cmap.begin(), cmap.end());
        return out;
    }
    const std::vector<double> x = linspace(size_t(n));
    const std::vector<double> xp = linspace(cmap.size());
    std::array<std::vector<double>, 4> fp;
    for (const Entry& e : cmap)
        for (size_t c = 0; c < 4; ++c)
            fp[c].push_back(e[c]);
    for (double v : x) {
        Entry e;
        for (size_t c = 0; c < 4; ++c)
            e[c] = int(interp(v, xp, fp[c])); // astype(intc)
        out.push_back(e);
    }
    return out;
}

// Veusz cubehelix()
ColorMap cubehelix(double start, double rots, double hue, double gamma, size_t nlev = 64) {
    ColorMap out;
    const double pi = std::numbers::pi;
    for (double f : linspace(nlev)) {
        const double angle = 2 * pi * (start / 3. + 1. + rots * f);
        const double fract = std::pow(f, gamma);
        const double amp = 0.5 * hue * fract * (1 - fract);
        const double c = std::cos(angle), s = std::sin(angle);
        const double red = fract + amp * (-0.14861 * c + 1.78277 * s);
        const double green = fract + amp * (-0.29227 * c - 0.90649 * s);
        const double blue = fract + amp * (1.97294 * c);
        auto clip = [](double v) { return int(std::clamp(v * 255, 0.0, 255.0)); };
        out.push_back({clip(blue), clip(green), clip(red), 255});
    }
    return out;
}

// Veusz validateProcessColormap(): (R, G, B[, alpha]) entries to BGRA
std::optional<ColorMap> customColorMap(const QVariant& value) {
    const QVariantList entries = sequenceItems(value);
    if (entries.size() < 2)
        return std::nullopt;
    ColorMap out;
    for (const QVariant& entry : entries) {
        const QVariantList v = sequenceItems(entry);
        std::vector<double> n;
        for (const QVariant& x : v) {
            bool ok = false;
            n.push_back(x.toDouble(&ok));
            if (!ok)
                return std::nullopt;
        }
        if (n.size() == 4 && n[0] == -1 && n[1] == 0 && n[2] == 0 && n[3] == 0) {
            out.push_back({-1, 0, 0, 0});
            continue;
        }
        for (double x : n)
            if (x < 0 || x > 255)
                return std::nullopt;
        if (n.size() == 3)
            out.push_back({int(n[2]), int(n[1]), int(n[0]), 255});
        else if (n.size() == 4)
            out.push_back({int(n[2]), int(n[1]), int(n[0]), int(n[3])});
        else
            return std::nullopt;
    }
    return out;
}

// Veusz ColorMaps.maps: the custom maps (the last of a name) over the
// built-in ones
std::optional<ColorMap> namedMap(const Document& doc, const QString& name) {
    const auto& customs = doc.customs(CustomKind::Colormap);
    for (auto it = customs.rbegin(); it != customs.rend(); ++it)
        if (it->first == name)
            if (auto m = customColorMap(it->second))
                return m;
    const auto it = kColorMaps.find(name);
    if (it != kColorMaps.end())
        return it->second;
    return std::nullopt;
}

// Veusz ColorMaps.__getitem__()
std::optional<ColorMap> lookup(const Document& doc, QString key) {
    key = key.trimmed();
    if (auto m = namedMap(doc, key))
        return m;
    std::optional<int> step;
    static const QRegularExpression stepRe(QStringLiteral(R"(^(.+)-step([0-9]*)$)"));
    if (const auto m = stepRe.match(key); m.hasMatch()) {
        step = m.captured(2).isEmpty() ? 0 : m.captured(2).toInt();
        key = m.captured(1);
    }
    std::optional<ColorMap> cmap = namedMap(doc, key);
    if (!cmap) {
        static const QRegularExpression helixRe(QStringLiteral(
            R"(^cubehelix\s*\((?:\s*(-?[0-9.]+))?(?:\s*,\s*(-?[0-9.]+))?)"
            R"((?:\s*,\s*(-?[0-9.]+))?(?:\s*,\s*(-?[0-9.]+))?\s*\)$)"));
        if (const auto m = helixRe.match(key); m.hasMatch()) {
            const double defaults[4] = {0, 1, 1, 1};
            double v[4];
            for (int i = 0; i < 4; ++i) {
                bool ok = false;
                v[i] = m.captured(i + 1).toDouble(&ok);
                if (!ok)
                    v[i] = defaults[i];
            }
            cmap = cubehelix(v[0], v[1], v[2], v[3]);
        }
    }
    if (!cmap)
        return std::nullopt;
    if (step)
        cmap = stepCMap(*cmap, *step);
    return cmap;
}

} // namespace

ColorMap colorMap(const Document& doc, const QString& name, bool invert) {
    ColorMap cmap = lookup(doc, name).value_or(kColorMaps.at(QStringLiteral("grey")));
    if (invert) {
        if (cmap[0][0] >= 0)
            std::reverse(cmap.begin(), cmap.end());
        else
            std::reverse(cmap.begin() + 1, cmap.end());
    }
    return cmap;
}

double applyScaling(double v, const QString& mode, double minval, double maxval) {
    if (minval == maxval) {
        // (D23: on a log scale from 0, as in Veusz, nothing has a colour)
        minval = mode == QLatin1String("log") ? minval : 0.;
        maxval = mode == QLatin1String("log") ? minval * 10 : 1.;
    }
    if (mode == QLatin1String("sqrt")) {
        const double d = (v - minval) * (1. / (maxval - minval));
        return std::sqrt(d < 0. ? 0. : d);
    }
    if (mode == QLatin1String("log")) {
        const double invrange = 1. / (std::log(maxval) - std::log(minval));
        const double d = (std::log(v) - std::log(minval)) * invrange;
        return std::isfinite(d) ? d : std::nan("");
    }
    if (mode == QLatin1String("squared")) {
        // (below the start of the scale, which may go from high to low; D23:
        // in Veusz such a scale is all of its first colour)
        if (maxval > minval ? v < minval : v > minval)
            return 0.;
        return (v - minval) * (v - minval) / ((maxval - minval) * (maxval - minval));
    }
    return (v - minval) * (1. / (maxval - minval));
}

QColor colorOfFraction(double val, const ColorMap& colors) {
    if (!std::isfinite(val) || colors.empty())
        return QColor(0, 0, 0, 0);
    const int numcolors = int(colors.size());
    const int numbands = numcolors - 1;
    val = std::clamp(val, 0., 1.);
    int b, g, r, a;
    if (colors[0][0] == -1) {
        const auto band = size_t(std::clamp(int(val * (numcolors - 1)) + 1, 1, numcolors - 1));
        b = colors[band][0];
        g = colors[band][1];
        r = colors[band][2];
        a = colors[band][3];
    } else {
        const int band = std::clamp(int(val * numbands), 0, std::max(numbands - 1, 0));
        const double delta = val * numbands - band;
        const int band2 = std::min(band + 1, numbands);
        const double delta1 = 1. - delta;
        const auto c1 = colors[size_t(band)], c2 = colors[size_t(band2)];
        b = int(delta1 * c1[0] + delta * c2[0] + 0.5);
        g = int(delta1 * c1[1] + delta * c2[1] + 0.5);
        r = int(delta1 * c1[2] + delta * c2[2] + 0.5);
        a = int(delta1 * c1[3] + delta * c2[3] + 0.5);
    }
    return QColor(r, g, b, a);
}

ColorMap transparentColorMap(ColorMap cmap, double trans) {
    if (trans != 0)
        for (Entry& e : cmap)
            e[3] = int(float(e[3]) * float(100 - trans) / 100.f);
    return cmap;
}

ColorMap orderedColorMap(ColorMap cmap, double& minval, double& maxval) {
    if (minval > maxval) {
        std::swap(minval, maxval);
        if (cmap[0][0] >= 0)
            std::reverse(cmap.begin(), cmap.end());
        else
            std::reverse(cmap.begin() + 1, cmap.end());
    }
    return cmap;
}

QStringList colorMapNames(const Document& doc) {
    QStringList names;
    for (const auto& kv : kColorMaps)
        names << kv.first;
    // (Veusz _updateColormap(): those that are valid)
    for (const auto& c : doc.customs(CustomKind::Colormap))
        if (customColorMap(c.second))
            names << c.first;
    for (const char* n :
         {"cubehelix(0.5,-1.5,1,1)", "bluegreen-step", "complement-step", "grey-step5",
          "grey-step6", "royal-step", "spectrum-step", "transblack-step5", "green-magenta-step16",
          "blue-darkred-step12", "blue-darkorange-step12", "brown-blue-step12",
          "blue-orange-step12", "seq-step25"})
        names << QString::fromLatin1(n);
    names.sort();
    names.removeDuplicates();
    return names;
}

QVariantList colormapArray(const Document& doc, const QString& name, bool invert, int nvals) {
    const ColorMap cmap = colorMap(doc, name, invert);
    QVariantList out;
    for (int i = 0; i < nvals; ++i) {
        // (Veusz makeColorbarImage(); a single value is the start of the
        // map, where Veusz divides by zero)
        const double f = nvals > 1 ? double(i) / double(nvals - 1) : 0.0;
        const QColor c = colorOfFraction(f, cmap);
        out << QVariant(QVariantList{c.red(), c.green(), c.blue(), c.alpha()});
    }
    return out;
}

void installColormapProvider() {
    CommandInterface::setColormapProvider(&colormapArray);
}

} // namespace feusz::render
