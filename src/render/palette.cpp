// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/palette.h"

#include "core/document.h"
#include "core/pyrepr.h"
#include "core/widget.h"
#include "render/barplot.h"
#include "render/nonorth.h"
#include "render/plotters.h"
#include "render/plotters3d.h"
#include "render/style.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace feusz::render {

// --------------------------------------------------------------------------
// Palette definitions

namespace {

using Vec3 = std::array<double, 3>;

double toLinear(double c) {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double fromLinear(double c) {
    c = std::clamp(c, 0., 1.);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
}

Vec3 linearRgb(const QColor& c) {
    return {toLinear(c.redF()), toLinear(c.greenF()), toLinear(c.blueF())};
}
QColor fromLinearRgb(const Vec3& v, double alpha) {
    return QColor::fromRgbF(float(fromLinear(v[0])), float(fromLinear(v[1])),
                            float(fromLinear(v[2])), float(std::clamp(alpha, 0., 1.)));
}

// Björn Ottosson's OKLab
Vec3 okLab(const QColor& c) {
    const Vec3 r = linearRgb(c);
    const double l = std::cbrt(0.4122214708 * r[0] + 0.5363325363 * r[1] + 0.0514459929 * r[2]);
    const double m = std::cbrt(0.2119034982 * r[0] + 0.6806995451 * r[1] + 0.1073969566 * r[2]);
    const double s = std::cbrt(0.0883024619 * r[0] + 0.2817188376 * r[1] + 0.6299787005 * r[2]);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}
QColor fromOkLab(const Vec3& lab, double alpha) {
    const double l = std::pow(lab[0] + 0.3963377774 * lab[1] + 0.2158037573 * lab[2], 3);
    const double m = std::pow(lab[0] - 0.1055613458 * lab[1] - 0.0638541728 * lab[2], 3);
    const double s = std::pow(lab[0] - 0.0894841775 * lab[1] - 1.2914855480 * lab[2], 3);
    return fromLinearRgb({4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
                          -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
                          -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s},
                         alpha);
}

// a hue (radians or 0..1 turns) from a to b, the short or long way
double hueBetween(double a, double b, double t, double turn, bool longWay) {
    double d = std::fmod(b - a, turn);
    if (d > turn / 2)
        d -= turn;
    else if (d < -turn / 2)
        d += turn;
    if (longWay && d != 0)
        d += d > 0 ? -turn : turn;
    double h = std::fmod(a + d * t, turn);
    return h < 0 ? h + turn : h;
}

QColor blend(const QColor& a, const QColor& b, double t, PaletteDef::Space space) {
    const double alpha = a.alphaF() + (b.alphaF() - a.alphaF()) * t;
    auto mix = [t](double x, double y) { return x + (y - x) * t; };
    switch (space) {
    case PaletteDef::Space::SRGB:
        return QColor::fromRgbF(float(mix(a.redF(), b.redF())), float(mix(a.greenF(), b.greenF())),
                                float(mix(a.blueF(), b.blueF())), float(alpha));
    case PaletteDef::Space::OKLab: {
        const Vec3 x = okLab(a), y = okLab(b);
        return fromOkLab({mix(x[0], y[0]), mix(x[1], y[1]), mix(x[2], y[2])}, alpha);
    }
    case PaletteDef::Space::OKLCH:
    case PaletteDef::Space::OKLCHLong: {
        const Vec3 x = okLab(a), y = okLab(b);
        const double cx = std::hypot(x[1], x[2]), cy = std::hypot(y[1], y[2]);
        double hx = std::atan2(x[2], x[1]), hy = std::atan2(y[2], y[1]);
        // (a grey takes the other's hue)
        constexpr double grey = 1e-4;
        if (cx < grey)
            hx = hy;
        if (cy < grey)
            hy = hx;
        const double h = hueBetween(hx, hy, t, 2 * std::numbers::pi,
                                    space == PaletteDef::Space::OKLCHLong);
        const double c = mix(cx, cy);
        return fromOkLab({mix(x[0], y[0]), c * std::cos(h), c * std::sin(h)}, alpha);
    }
    case PaletteDef::Space::HSV: {
        double hx = a.hsvHueF(), hy = b.hsvHueF();
        if (hx < 0)
            hx = hy < 0 ? 0 : hy;
        if (hy < 0)
            hy = hx;
        return QColor::fromHsvF(float(hueBetween(hx, hy, t, 1, false)),
                                float(mix(a.hsvSaturationF(), b.hsvSaturationF())),
                                float(mix(a.valueF(), b.valueF())), float(alpha));
    }
    }
    return a;
}

std::vector<PaletteDef::Stop> sortedStops(std::vector<PaletteDef::Stop> stops) {
    std::stable_sort(stops.begin(), stops.end(),
                     [](const auto& a, const auto& b) { return a.place < b.place; });
    return stops;
}

std::array<int, 4> bgra(const QColor& c) {
    return {c.blue(), c.green(), c.red(), c.alpha()};
}

} // namespace

QString PaletteDef::spaceName(Space s) {
    switch (s) {
    case Space::SRGB:
        return QStringLiteral("srgb");
    case Space::OKLab:
        return QStringLiteral("oklab");
    case Space::OKLCH:
        return QStringLiteral("oklch");
    case Space::OKLCHLong:
        return QStringLiteral("oklch-long");
    case Space::HSV:
        return QStringLiteral("hsv");
    }
    return {};
}

std::optional<PaletteDef::Space> PaletteDef::spaceOf(const QString& name) {
    for (Space s : {Space::SRGB, Space::OKLab, Space::OKLCH, Space::OKLCHLong, Space::HSV})
        if (spaceName(s) == name)
            return s;
    return std::nullopt;
}

QColor PaletteDef::colorAt(double place) const {
    const auto st = sortedStops(stops);
    if (st.empty())
        return QColor(0, 0, 0, 0);
    if (!std::isfinite(place) || place <= st.front().place)
        return st.front().color;
    if (place >= st.back().place)
        return st.back().color;
    for (size_t i = 1; i < st.size(); ++i)
        if (place <= st[i].place) {
            const double w = st[i].place - st[i - 1].place;
            const double t = w > 0 ? (place - st[i - 1].place) / w : 1;
            return blend(st[i - 1].color, st[i].color, t, space);
        }
    return st.back().color;
}

PaletteDef PaletteDef::inverted() const {
    PaletteDef out = *this;
    std::reverse(out.stops.begin(), out.stops.end());
    for (Stop& s : out.stops)
        s.place = 1 - s.place;
    out.start = 1 - end;
    out.end = 1 - start;
    return out;
}

ColorMap PaletteDef::colorMap() const {
    ColorMap out;
    if (discrete) {
        out.push_back({-1, 0, 0, 0});
        for (const Stop& s : sortedStops(stops))
            out.push_back(bgra(s.color));
        return out;
    }
    const auto st = sortedStops(stops);
    bool even = space == Space::SRGB && st.size() >= 2;
    for (size_t i = 0; even && i < st.size(); ++i)
        even = std::abs(st[i].place - double(i) / double(st.size() - 1)) < 1e-9;
    if (even) {
        for (const Stop& s : st)
            out.push_back(bgra(s.color));
        return out;
    }
    constexpr int samples = 64;
    for (int i = 0; i < samples; ++i)
        out.push_back(bgra(colorAt(double(i) / (samples - 1))));
    return out;
}

QVariant PaletteDef::colorMapValue() const {
    QVariantList entries;
    for (const auto& e : colorMap())
        entries << QVariant::fromValue(PyTuple{
            e[0] == -1 ? QVariantList{qlonglong(-1), qlonglong(0), qlonglong(0), qlonglong(0)}
                       : QVariantList{qlonglong(e[2]), qlonglong(e[1]), qlonglong(e[0]),
                                      qlonglong(e[3])}});
    return QVariant::fromValue(PyTuple{entries});
}

PaletteDef PaletteDef::fromColorMap(const ColorMap& map) {
    PaletteDef out;
    const bool stepped = !map.empty() && map[0][0] == -1;
    out.discrete = stepped;
    const size_t first = stepped ? 1 : 0;
    const size_t n = map.size() - first;
    for (size_t i = first; i < map.size(); ++i) {
        const auto& e = map[i];
        out.stops.push_back({n > 1 ? double(i - first) / double(n - 1) : 0.,
                             QColor(e[2], e[1], e[0], e[3])});
    }
    return out;
}

QVariant PaletteDef::toVariant() const {
    QVariantList st;
    for (const Stop& s : stops)
        st << QVariant::fromValue(PyTuple{{s.place, colorName(s.color)}});
    QVariantMap m;
    m[QStringLiteral("stops")] = QVariant::fromValue(PyTuple{st});
    m[QStringLiteral("space")] = spaceName(space);
    m[QStringLiteral("discrete")] = discrete;
    m[QStringLiteral("range")] = QVariant::fromValue(PyTuple{{start, end}});
    return m;
}

std::optional<PaletteDef> PaletteDef::fromVariant(const QVariant& v) {
    if (v.metaType().id() != QMetaType::QVariantMap)
        return std::nullopt;
    const QVariantMap m = v.toMap();
    PaletteDef out;
    for (const QVariant& item : sequenceItems(m.value(QStringLiteral("stops")))) {
        const QVariantList pair = sequenceItems(item);
        if (pair.size() != 2)
            return std::nullopt;
        bool ok = false;
        const double place = pair[0].toDouble(&ok);
        const QColor c = DocColors::parse(pair[1].toString());
        if (!ok || !c.isValid())
            return std::nullopt;
        out.stops.push_back({place, c});
    }
    if (out.stops.empty())
        return std::nullopt;
    if (m.contains(QStringLiteral("space"))) {
        const auto s = spaceOf(m.value(QStringLiteral("space")).toString());
        if (!s)
            return std::nullopt;
        out.space = *s;
    }
    out.discrete = m.value(QStringLiteral("discrete")).toBool();
    const QVariantList range = sequenceItems(m.value(QStringLiteral("range")));
    if (range.size() == 2) {
        out.start = std::clamp(range[0].toDouble(), 0., 1.);
        out.end = std::clamp(range[1].toDouble(), 0., 1.);
    }
    return out;
}

QByteArray PaletteDef::toJson(const QString& name) const {
    QJsonArray st;
    for (const Stop& s : stops)
        st.append(QJsonArray{s.place, colorName(s.color)});
    QJsonObject o{{QStringLiteral("name"), name},
                  {QStringLiteral("stops"), st},
                  {QStringLiteral("space"), spaceName(space)},
                  {QStringLiteral("discrete"), discrete},
                  {QStringLiteral("range"), QJsonArray{start, end}}};
    return QJsonDocument(o).toJson();
}

std::optional<std::pair<QString, PaletteDef>> PaletteDef::fromJson(const QByteArray& json) {
    const QJsonDocument d = QJsonDocument::fromJson(json);
    if (!d.isObject())
        return std::nullopt;
    const QVariantMap m = d.object().toVariantMap();
    const auto def = fromVariant(m);
    if (!def)
        return std::nullopt;
    return std::make_pair(m.value(QStringLiteral("name")).toString(), *def);
}

std::optional<PaletteDef> documentPaletteDef(const Document& doc, const QString& name) {
    const auto& maps = doc.customs(CustomKind::Colormap);
    if (std::none_of(maps.begin(), maps.end(), [&](const auto& c) { return c.first == name; }))
        return std::nullopt;
    const ColorMap map = render::colorMap(doc, name, false);
    const auto& defs = doc.customs(CustomKind::Palette);
    for (auto it = defs.rbegin(); it != defs.rend(); ++it)
        if (it->first == name) {
            if (const auto def = PaletteDef::fromVariant(it->second); def && def->colorMap() == map)
                return def;
            break;
        }
    return PaletteDef::fromColorMap(map);
}

ImportedPalettes importPalettes(const QString& filename) {
    ImportedPalettes out;
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly)) {
        out.error = f.errorString();
        return out;
    }
    const QByteArray bytes = f.readAll();
    const QString base = QFileInfo(filename).completeBaseName();
    if (bytes.startsWith("GIMP Palette")) {
        // GIMP: "R G B name" lines; "Name:" and "Columns:" headers
        QString name = base;
        PaletteDef def;
        def.discrete = true;
        static const QRegularExpression rgb(QStringLiteral(R"(^\s*(\d+)\s+(\d+)\s+(\d+))"));
        for (const QString& line : QString::fromUtf8(bytes).split(QLatin1Char('\n')).mid(1)) {
            if (line.startsWith(QLatin1String("Name:")))
                name = line.mid(5).trimmed();
            else if (const auto m = rgb.match(line); m.hasMatch())
                def.stops.push_back({0, QColor(std::min(m.captured(1).toInt(), 255),
                                               std::min(m.captured(2).toInt(), 255),
                                               std::min(m.captured(3).toInt(), 255))});
        }
        for (size_t i = 0; i < def.stops.size(); ++i)
            def.stops[i].place =
                def.stops.size() > 1 ? double(i) / double(def.stops.size() - 1) : 0.;
        if (def.stops.empty())
            out.error = QStringLiteral("No colors in the GIMP palette");
        else
            out.palettes.emplace_back(name, def);
        return out;
    }
    QJsonParseError err;
    const QJsonDocument d = QJsonDocument::fromJson(bytes, &err);
    if (d.isNull()) {
        out.error = QStringLiteral("Not a GIMP palette or JSON: %1").arg(err.errorString());
        return out;
    }
    // A sampled matplotlib colormap, e.g. cmap(linspace(0, 1, 256)).tolist().
    // Keep alpha and reject the entire table if any sample is malformed.
    if (d.isArray() && !d.array().isEmpty() && d.array().first().isArray()) {
        const QJsonArray samples = d.array();
        const qsizetype channels = samples.first().toArray().size();
        PaletteDef def;
        for (qsizetype i = 0; i < samples.size(); ++i) {
            const QJsonArray row = samples.at(i).toArray();
            if ((channels != 3 && channels != 4) || row.size() != channels ||
                !std::all_of(row.begin(), row.end(), [](const QJsonValue& v) {
                    return v.isDouble() && v.toDouble() >= 0 && v.toDouble() <= 1;
                })) {
                out.error = QStringLiteral("Invalid RGB or RGBA sample at row %1. "
                                           "Use values between 0 and 1.").arg(i + 1);
                return out;
            }
            const double place = samples.size() == 1 ? 0. : double(i) / double(samples.size() - 1);
            def.stops.push_back({place, QColor::fromRgbF(float(row[0].toDouble()),
                                                         float(row[1].toDouble()),
                                                         float(row[2].toDouble()),
                                                         float(row.at(3).toDouble(1.)))});
        }
        out.palettes.emplace_back(base, std::move(def));
        return out;
    }
    // Feusz' own (library files)
    if (d.isObject() && d.object().contains(QStringLiteral("stops"))) {
        if (auto p = PaletteDef::fromJson(bytes)) {
            out.palettes.emplace_back(p->first.isEmpty() ? base : p->first, p->second);
            return out;
        }
        out.error = QStringLiteral("Not a valid palette");
        return out;
    }
    // ParaView: [{"Name": ..., "ColorSpace": ..., "RGBPoints": [x, r, g, b, ...]}]
    const QJsonArray items = d.isArray() ? d.array() : QJsonArray{d.object()};
    for (const QJsonValue& v : items) {
        const QJsonObject o = v.toObject();
        const QJsonArray pts = o.value(QStringLiteral("RGBPoints")).toArray();
        if (pts.size() < 8 || pts.size() % 4 != 0)
            continue;
        PaletteDef def;
        const QString space = o.value(QStringLiteral("ColorSpace")).toString().toLower();
        def.space = space == QLatin1String("lab") || space == QLatin1String("diverging") ||
                            space == QLatin1String("cielab")
                        ? PaletteDef::Space::OKLab
                    : space == QLatin1String("hsv") ? PaletteDef::Space::HSV
                                                    : PaletteDef::Space::SRGB;
        // (the points may go from high to low)
        double lo = pts[0].toDouble(), hi = lo;
        for (qsizetype i = 0; i + 3 < pts.size(); i += 4) {
            lo = std::min(lo, pts[i].toDouble());
            hi = std::max(hi, pts[i].toDouble());
        }
        for (qsizetype i = 0; i + 3 < pts.size(); i += 4)
            def.stops.push_back(
                {hi > lo ? (pts[i].toDouble() - lo) / (hi - lo) : double(i) / double(pts.size() - 4),
                 QColor::fromRgbF(float(std::clamp(pts[i + 1].toDouble(), 0., 1.)),
                                  float(std::clamp(pts[i + 2].toDouble(), 0., 1.)),
                                  float(std::clamp(pts[i + 3].toDouble(), 0., 1.)))});
        QString name = o.value(QStringLiteral("Name")).toString();
        out.palettes.emplace_back(name.isEmpty() ? base : name, def);
    }
    if (out.palettes.empty())
        out.error = QStringLiteral("No ParaView color maps (RGBPoints) in the file");
    return out;
}

QColor simulateVision(const QColor& c, const QString& kind) {
    using M = std::array<double, 9>;
    static const M protan{0.152286, 1.052583, -0.204868, 0.114503, 0.786281,
                          0.099216, -0.003882, -0.048116, 1.051998};
    static const M deutan{0.367322, 0.860646, -0.227968, 0.280085, 0.672501,
                          0.047413, -0.011820, 0.042940, 0.968881};
    static const M tritan{1.255528, -0.076749, -0.178779, -0.078411, 0.930809,
                          0.147602, 0.004733, 0.691367, 0.303900};
    const Vec3 r = linearRgb(c);
    if (kind == QLatin1String("greyscale")) {
        const double y = 0.2126 * r[0] + 0.7152 * r[1] + 0.0722 * r[2];
        return fromLinearRgb({y, y, y}, c.alphaF());
    }
    const M* m = kind == QLatin1String("protanopia")     ? &protan
                 : kind == QLatin1String("deuteranopia") ? &deutan
                 : kind == QLatin1String("tritanopia")   ? &tritan
                                                         : nullptr;
    if (!m)
        return c;
    const M& a = *m;
    return fromLinearRgb({a[0] * r[0] + a[1] * r[1] + a[2] * r[2],
                          a[3] * r[0] + a[4] * r[1] + a[5] * r[2],
                          a[6] * r[0] + a[7] * r[1] + a[8] * r[2]},
                         c.alphaF());
}

// --------------------------------------------------------------------------
// Palettes in use

Palette::Palette(const Document& doc, const DocColors& colors, const QString& paletteName,
                 bool reversed)
    : m_colors(colors) {
    // ("-<palette>", as in "auto:-<palette>": reversed)
    QString name = paletteName;
    bool invert = reversed;
    if (name.startsWith(QLatin1Char('-'))) {
        name = name.mid(1).trimmed();
        invert = !invert;
    }
    if (name.isEmpty() || name == kThemePalette || name.startsWith(kThemePalettePrefix)) {
        m_theme = true;
        m_discrete = true;
    } else {
        m_map = colorMap(doc, name, invert);
        m_discrete = !m_map.empty() && m_map[0][0] == -1;
        // (Feusz) the document's own palettes: their range
        if (const auto def = documentPaletteDef(doc, name)) {
            m_start = invert ? 1 - def->end : def->start;
            m_end = invert ? 1 - def->start : def->end;
        }
    }
    // (a reversed document theme is not offered: its colours can be
    // replaced one by one)
}

int Palette::steps() const {
    if (m_theme)
        return std::max(m_colors.themeCount(), 1);
    if (m_discrete)
        return int(m_map.size()) - 1;
    return 0;
}

namespace {

// The plotter's graph's automatic colours, and its context
std::optional<AutoColors> graphAutoColors(const Context& ctx, const Widget& plotter) {
    const Document& doc = ctx.document();
    const Widget* graph = plotter.parent();
    if (!graph)
        return std::nullopt;
    // (as renderer.cpp, nonorth.cpp and scene3d.cpp number them)
    const QString gt = graph->typeName();
    auto counts = [&](const Widget& c) -> int {
        const QString t = c.typeName();
        if (isNonOrthGraph(*graph))
            return t == QLatin1String("nonorthpoint") || t == QLatin1String("nonorthfunc") ? 1 : 0;
        if (gt == QLatin1String("graph3d"))
            return d3::isPlotter3D(c) ? 1 : 0;
        if (!isPlotter(c))
            return 0;
        return t == QLatin1String("bar") ? barAutoColors(doc, c) : 1;
    };
    std::vector<std::pair<const Widget*, int>> plotters;
    for (const auto& c : graph->children())
        if (const int n = counts(*c))
            plotters.emplace_back(c.get(), n);
    return AutoColors(ctx, plotters);
}

} // namespace

QStringList autoColorNames(const Document& doc, const Widget& plotter) {
    const Context ctx(doc, QSizeF(1, 1));
    const auto colors = graphAutoColors(ctx, plotter);
    return colors && colors->contains(plotter) ? colors->names(plotter) : QStringList();
}

QString autoPaletteColorName(const Document& doc, const Widget& plotter, const QString& palette,
                             int slot) {
    Context ctx(doc, QSizeF(1, 1));
    const auto colors = graphAutoColors(ctx, plotter);
    if (!colors || !colors->contains(plotter))
        return QStringLiteral("foreground");
    ctx.setAutoColor(colors->name(plotter, slot), colors->place(plotter, slot));
    return ctx.autoPaletteName(palette);
}

QString colorName(const QColor& c) {
    return c.name(QColor::HexRgb) + QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0'));
}

QString Palette::autoName(int index, int count) const {
    if (m_theme)
        return m_colors.indexName(index + 1);
    if (m_discrete) {
        const int n = steps();
        if (n <= 0)
            return QStringLiteral("foreground");
        // the middle of step k
        return fractionName((double(index % n) + 0.5) / double(n));
    }
    const double f = count > 1 ? double(index) / double(count - 1) : 0.5;
    return fractionName(m_start + f * (m_end - m_start));
}

QString Palette::fractionName(double fraction) const {
    if (!std::isfinite(fraction))
        return QStringLiteral("transparent");
    fraction = std::clamp(fraction, 0., 1.);
    if (m_theme) {
        const int n = steps();
        return autoName(std::min(int(fraction * n), n - 1), n);
    }
    return colorName(colorOfFraction(fraction, m_map));
}

QStringList paletteNames(const Document& doc) {
    return colorMapNames(doc);
}

namespace {

// The palettes a value's colours "auto:<palette>" name (in a bar's fills
// or lines too), as written ("-<palette>" reversed)
void elementPalettes(const QVariant& v, std::vector<QString>& out) {
    if (v.typeId() == QMetaType::QString) {
        if (const QString p = elementPalette(v.toString());
            !p.isEmpty() && std::find(out.begin(), out.end(), p) == out.end())
            out.push_back(p);
        return;
    }
    QVariantList items;
    if (pySequence(v, &items))
        for (const QVariant& i : items)
            elementPalettes(i, out);
}

void elementPalettes(const SettingsGroup& g, std::vector<QString>& out) {
    for (const auto& node : g.children()) {
        if (node->isGroup()) {
            elementPalettes(*static_cast<const SettingsGroup*>(node.get()), out);
            continue;
        }
        const auto& s = *static_cast<const Setting*>(node.get());
        const QString& cls = s.spec().cls;
        if (cls == QLatin1String("Color") || cls == QLatin1String("FillSet") ||
            cls == QLatin1String("LineSet"))
            elementPalettes(s.value(), out);
    }
}

// A plotter's own place on its palettes, Color → Series value scaled by
// Min, Max and Scaling (none: Auto)
std::optional<double> seriesValue(const Widget& w) {
    const SettingsGroup* g = w.settings().group(QStringLiteral("Color"));
    const auto v = g && g->findSetting(QStringLiteral("value"))
                       ? floatOrAuto(*g, QStringLiteral("value"))
                       : std::nullopt;
    if (!v)
        return std::nullopt;
    return applyScaling(*v, settingString(*g, QStringLiteral("scaling"), QStringLiteral("linear")),
                        settingNumber(*g, QStringLiteral("min"), 0),
                        settingNumber(*g, QStringLiteral("max"), 1));
}

} // namespace

AutoColors::AutoColors(const Context& ctx,
                       const std::vector<std::pair<const Widget*, int>>& plotters) {
    const Document& doc = ctx.document();
    // "auto", as Veusz: the theme's colours (Custom definitions → Colors,
    // theme1, theme2, …) numbered over all the graph's plotters
    const Palette theme(doc, ctx.colors(), kThemePalette, false);
    struct Use {
        const Widget* w;
        int nslots;
        std::vector<QString> palettes;
        std::optional<double> value;
    };
    std::vector<Use> uses;
    // (colour design §1) "auto:<palette>": the series using a palette share
    // it out among them, in order, or stand at their own place
    std::map<QString, int> counts;
    int index = 0;
    for (const auto& [w, nslots] : plotters) {
        if (nslots <= 0 || m_names.count(w))
            continue;
        Use u{w, nslots, {}, seriesValue(*w)};
        elementPalettes(w->settings(), u.palettes);
        QStringList& names = m_names[w];
        for (int i = 0; i < nslots; ++i)
            names << theme.autoName(index++, 0);
        if (!u.value)
            for (const QString& p : u.palettes)
                counts[p] += nslots;
        uses.push_back(std::move(u));
    }
    std::map<QString, int> next;
    for (const Use& u : uses) {
        std::vector<AutoPlace>& places = m_places[u.w];
        for (int i = 0; i < u.nslots; ++i) {
            AutoPlace place;
            place.slot = i;
            place.fraction = u.value;
            if (!u.value)
                for (const QString& p : u.palettes)
                    place.palettes[p] = {next[p]++, counts[p]};
            places.push_back(std::move(place));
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

std::optional<AutoPlace> AutoColors::place(const Widget& w, int slot) const {
    const auto it = m_places.find(&w);
    if (it == m_places.end() || slot < 0 || size_t(slot) >= it->second.size())
        return std::nullopt;
    return it->second[size_t(slot)];
}

QString elementPalette(const QString& color) {
    return color.startsWith(QLatin1String("auto:"), Qt::CaseInsensitive) ? color.mid(5).trimmed()
                                                                          : QString();
}

QString Context::autoPaletteName(const QString& palette) const {
    // (not a series: as "auto")
    if (!m_place || palette.isEmpty())
        return m_auto;
    const Palette p(m_doc, m_colors, palette, false);
    const AutoPlace& a = *m_place;
    if (a.fraction) {
        // (a bar's datasets step on from the value)
        const double f = *a.fraction;
        if (a.slot == 0 || !p.discrete())
            return p.fractionName(f);
        return p.autoName(std::min(int(f * p.steps()), p.steps() - 1) + a.slot, p.steps());
    }
    const auto it = a.palettes.find(palette);
    if (it == a.palettes.end())
        return p.autoName(a.slot, 1);
    return p.autoName(it->second.first, it->second.second);
}

} // namespace feusz::render
