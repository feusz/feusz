// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/style.h"

#include "core/customs.h"
#include "core/dataset.h"
#include "core/dates.h"
#include "core/expression.h"
#include "core/document.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/clip.h"
#include "render/numberformat.h"
#include "render/text.h"

#include <QLocale>
#include <QRegion>
#include <QRegularExpression>
#include <QSet>

#include <array>
#include <cmath>

namespace feusz::render {

// --------------------------------------------------------------------------
// Distances (Veusz setting/setting.py distre_expr, dispre_expr)

std::optional<double> distanceToPt(const QString& text, double maxdim) {
    static const QRegularExpression re(QStringLiteral(
        R"(^ *([+-]?(?:\.?[0-9]+|[0-9]+\.[0-9]*)) *(cm|pt|mm|inch|in|"|%|/ *(\.?[0-9]+|[0-9]+\.[0-9]*)|) *$)"));
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch())
        return std::nullopt;
    const double v = m.captured(1).toDouble();
    const QString unit =
        m.captured(2).startsWith(QLatin1Char('/')) ? QStringLiteral("/") : m.captured(2);
    if (unit == QLatin1String("cm"))
        return v * 720.0 / 25.4;
    if (unit == QLatin1String("mm"))
        return v * 72.0 / 25.4;
    if (unit == QLatin1String("pt"))
        return v;
    if (unit == QLatin1String("in") || unit == QLatin1String("inch") || unit == QLatin1String("\""))
        return v * 72.0;
    if (unit == QLatin1String("%"))
        return maxdim * 0.01 * v;
    if (unit == QLatin1String("/")) {
        const double d = m.captured(3).toDouble();
        return d == 0 ? 0.0 : maxdim * v / d;
    }
    // a plain number: a fraction, or points if above 1 (_distRatio)
    return v > 1.0 ? v : maxdim * v;
}

QString distanceFromPt(double pt, const QString& current, double maxdim) {
    static const QRegularExpression unitRe(
        QStringLiteral(R"(^ *(?:\.?[0-9]+|[0-9]+\.[0-9]*) *)"
                       R"((cm|pt|mm|inch|in|"|%|/ *(?:\.?[0-9]+|[0-9]+\.[0-9]*)|) *$)"));
    const QRegularExpressionMatch m = unitRe.match(current);
    QString unit = m.hasMatch() ? m.captured(1) : QStringLiteral("cm");
    if (unit.startsWith(QLatin1Char('/')))
        unit = QStringLiteral("/");
    // Veusz _idistval(): "%.3f" without trailing zeros or point
    auto text = [](double v, const QString& suffix) {
        QString s = QString::number(v, 'f', 3);
        while (s.endsWith(QLatin1Char('0')))
            s.chop(1);
        if (s.endsWith(QLatin1Char('.')))
            s.chop(1);
        return s + suffix;
    };
    if (unit == QLatin1String("cm"))
        return text(pt / (720.0 / 25.4), QStringLiteral("cm"));
    if (unit == QLatin1String("mm"))
        return text(pt / (72.0 / 25.4), QStringLiteral("mm"));
    if (unit == QLatin1String("pt"))
        return text(pt, QStringLiteral("pt"));
    if (unit == QLatin1String("in") || unit == QLatin1String("inch") || unit == QLatin1String("\""))
        return text(pt / 72.0, QStringLiteral("in"));
    return text(maxdim > 0 ? pt * 100.0 / maxdim : 0.0, QStringLiteral("%"));
}

// --------------------------------------------------------------------------
// Colours (Veusz document/colors.py)

namespace {

const QHash<QString, QStringList>& colorThemes() {
    static const QHash<QString, QStringList> themes = [] {
        QHash<QString, QStringList> t;
        t[QStringLiteral("black")] = {QStringLiteral("black")};
        const QStringList default1 = {
            QStringLiteral("#e41a1c"), QStringLiteral("#377eb8"), QStringLiteral("#4daf4a"),
            QStringLiteral("#984ea3"), QStringLiteral("#ff7f00"), QStringLiteral("#a65628"),
            QStringLiteral("#f781bf"), QStringLiteral("#999999"), QStringLiteral("#66c2a5"),
            QStringLiteral("#fc8d62"), QStringLiteral("#8da0cb"), QStringLiteral("#e78ac3"),
            QStringLiteral("#a6d854"), QStringLiteral("#ffd92f"), QStringLiteral("#e5c494"),
            QStringLiteral("#b3b3b3")};
        t[QStringLiteral("default1")] = default1;
        t[QStringLiteral("default-latest")] = default1;
        t[QStringLiteral("colorbrewer1")] = {
            QStringLiteral("#e41a1c"), QStringLiteral("#377eb8"), QStringLiteral("#4daf4a"),
            QStringLiteral("#984ea3"), QStringLiteral("#ff7f00"), QStringLiteral("#ffff33"),
            QStringLiteral("#a65628"), QStringLiteral("#f781bf"), QStringLiteral("#999999")};
        t[QStringLiteral("colorbrewer2")] = {QStringLiteral("#66c2a5"), QStringLiteral("#fc8d62"),
                                             QStringLiteral("#8da0cb"), QStringLiteral("#e78ac3"),
                                             QStringLiteral("#a6d854"), QStringLiteral("#ffd92f"),
                                             QStringLiteral("#e5c494"), QStringLiteral("#b3b3b3")};
        t[QStringLiteral("rgb6")] = {QStringLiteral("#ff0000"), QStringLiteral("#00ff00"),
                                     QStringLiteral("#0000ff"), QStringLiteral("#ffff00"),
                                     QStringLiteral("#00ffff"), QStringLiteral("#ff00ff")};
        const char* const max128[] = {
            "#000000", "#FFFF00", "#1CE6FF", "#FF34FF", "#FF4A46", "#008941", "#006FA6", "#A30059",
            "#FFDBE5", "#7A4900", "#0000A6", "#63FFAC", "#B79762", "#004D43", "#8FB0FF", "#997D87",
            "#5A0007", "#809693", "#FEFFE6", "#1B4400", "#4FC601", "#3B5DFF", "#4A3B53", "#FF2F80",
            "#61615A", "#BA0900", "#6B7900", "#00C2A0", "#FFAA92", "#FF90C9", "#B903AA", "#D16100",
            "#DDEFFF", "#000035", "#7B4F4B", "#A1C299", "#300018", "#0AA6D8", "#013349", "#00846F",
            "#372101", "#FFB500", "#C2FFED", "#A079BF", "#CC0744", "#C0B9B2", "#C2FF99", "#001E09",
            "#00489C", "#6F0062", "#0CBD66", "#EEC3FF", "#456D75", "#B77B68", "#7A87A1", "#788D66",
            "#885578", "#FAD09F", "#FF8A9A", "#D157A0", "#BEC459", "#456648", "#0086ED", "#886F4C",
            "#34362D", "#B4A8BD", "#00A6AA", "#452C2C", "#636375", "#A3C8C9", "#FF913F", "#938A81",
            "#575329", "#00FECF", "#B05B6F", "#8CD0FF", "#3B9700", "#04F757", "#C8A1A1", "#1E6E00",
            "#7900D7", "#A77500", "#6367A9", "#A05837", "#6B002C", "#772600", "#D790FF", "#9B9700",
            "#549E79", "#FFF69F", "#201625", "#72418F", "#BC23FF", "#99ADC0", "#3A2465", "#922329",
            "#5B4534", "#FDE8DC", "#404E55", "#0089A3", "#CB7E98", "#A4E804", "#324E72", "#6A3A4C",
            "#83AB58", "#001C1E", "#D1F7CE", "#004B28", "#C8D0F6", "#A3A489", "#806C66", "#222800",
            "#BF5650", "#E83000", "#66796D", "#DA007C", "#FF1A59", "#8ADBB4", "#1E0200", "#5B4E51",
            "#C895C5", "#320033", "#FF6832", "#66E1D3", "#CFCDAC", "#D0AC94", "#7ED379", "#012C58"};
        QStringList m;
        for (const char* c : max128)
            m << QString::fromLatin1(c);
        t[QStringLiteral("max128")] = m;
        return t;
    }();
    return themes;
}

const QRegularExpression& themeRe() {
    static const QRegularExpression re(QStringLiteral("^theme([1-9][0-9]*)$"));
    return re;
}

// Veusz makeColor(): "#rrggbbaa" has alpha last (QColor wants it first)
QColor makeColor(const QString& name) {
    static const QRegularExpression extended(QStringLiteral("^#[0-9A-Fa-f]{8}$"));
    if (extended.match(name).hasMatch()) {
        QColor c(name.left(7));
        c.setAlpha(name.mid(7).toInt(nullptr, 16));
        return c;
    }
    return QColor(name);
}

} // namespace

DocColors::DocColors(const Document& doc) {
    m_colors = {{QStringLiteral("foreground"), QStringLiteral("#000000")},
                {QStringLiteral("background"), QStringLiteral("#ffffff")},
                {QStringLiteral("transparent"), QStringLiteral("#ffffff00")},
                {QStringLiteral("auto"), QStringLiteral("#31323334")}};
    QString theme = QStringLiteral("default-latest");
    if (const Setting* s = doc.root()->settings().setting(QStringLiteral("colorTheme")))
        theme = s->value().toString();
    QSet<QString> defined;
    for (const auto& [name, value] : doc.customs(CustomKind::Color)) {
        m_colors[name] = value.toString();
        defined.insert(name);
    }
    const QStringList themeColors =
        colorThemes().value(theme, colorThemes()[QStringLiteral("black")]);
    for (qsizetype i = 0; i < themeColors.size(); ++i) {
        const QString key = QStringLiteral("theme%1").arg(i + 1);
        if (!defined.contains(key))
            m_colors[key] = themeColors[i];
    }
    m_maxTheme = int(themeColors.size());

    // Veusz Colors.defaultnames, definednames, themenames
    m_names = {
        QStringLiteral("auto"),        QStringLiteral("foreground"), QStringLiteral("background"),
        QStringLiteral("transparent"), QStringLiteral("white"),      QStringLiteral("black"),
        QStringLiteral("red"),         QStringLiteral("green"),      QStringLiteral("blue"),
        QStringLiteral("cyan"),        QStringLiteral("magenta"),    QStringLiteral("yellow"),
        QStringLiteral("grey"),        QStringLiteral("darkred"),    QStringLiteral("darkgreen"),
        QStringLiteral("darkblue"),    QStringLiteral("darkcyan"),   QStringLiteral("darkmagenta")};
    for (const auto& [name, value] : doc.customs(CustomKind::Color))
        if (!m_names.contains(name))
            m_names << name;
    for (qsizetype i = 0; i < themeColors.size(); ++i) {
        const QString key = QStringLiteral("theme%1").arg(i + 1);
        if (!defined.contains(key))
            m_names << key;
    }

    for (const QString& name : defined) {
        const QRegularExpressionMatch m = themeRe().match(name);
        if (m.hasMatch())
            m_maxTheme = std::max(m_maxTheme, m.captured(1).toInt());
    }
}

QColor DocColors::parse(const QString& name) {
    return makeColor(name.trimmed());
}

QString DocColors::indexName(int index) const {
    if (m_maxTheme <= 0)
        return QStringLiteral("foreground");
    const int wrapped = (index - 1) % m_maxTheme + 1;
    return m_colors.value(QStringLiteral("theme%1").arg(wrapped), QStringLiteral("foreground"));
}

QColor DocColors::get(const QString& name) const {
    QString n = m_colors.value(name, name);
    const QRegularExpressionMatch m = themeRe().match(n);
    if (m.hasMatch())
        n = indexName(m.captured(1).toInt());
    // a colour defined as another named colour
    n = m_colors.value(n, n);
    return makeColor(n);
}

// --------------------------------------------------------------------------
// Lines and fills

QColor withTransparency(QColor c, double percent) {
    if (percent > 0)
        c.setAlphaF(float(c.alphaF() * (100 - std::min(percent, 100.0)) / 100));
    return c;
}

std::vector<double> dashPattern(const QString& style) {
    // Qt's DashLine etc. in units of the pen width
    static const QHash<QString, std::vector<double>> patterns = {
        {QStringLiteral("dashed"), {4, 2}},
        {QStringLiteral("dotted"), {1, 2}},
        {QStringLiteral("dash-dot"), {4, 2, 1, 2}},
        {QStringLiteral("dash-dot-dot"), {4, 2, 1, 2, 1, 2}},
        {QStringLiteral("dotted-fine"), {2, 4}},
        {QStringLiteral("dashed-fine"), {8, 4}},
        {QStringLiteral("dash-dot-fine"), {8, 4, 2, 4}},
        {QStringLiteral("dot1"), {0.1, 2}},
        {QStringLiteral("dot2"), {0.1, 4}},
        {QStringLiteral("dot3"), {0.1, 6}},
        {QStringLiteral("dot4"), {0.1, 8}},
        {QStringLiteral("dash1"), {4, 4}},
        {QStringLiteral("dash2"), {4, 8}},
        {QStringLiteral("dash3"), {8, 8}},
        {QStringLiteral("dash4"), {16, 8}},
        {QStringLiteral("dash5"), {16, 16}},
        {QStringLiteral("dashdot1"), {0.1, 4, 4, 4}},
        {QStringLiteral("dashdot2"), {0.1, 4, 8, 4}},
        {QStringLiteral("dashdot3"), {0.1, 2, 4, 2}},
    };
    return patterns.value(style);
}

QString settingString(const SettingsGroup& group, const QString& name, const QString& def) {
    const Setting* s = group.findSetting(name);
    return s ? s->value().toString() : def;
}

bool settingBool(const SettingsGroup& group, const QString& name, bool def) {
    const Setting* s = group.findSetting(name);
    return s ? s->value().toBool() : def;
}

std::vector<double> floatList(const SettingsGroup& s, const QString& name) {
    std::vector<double> out;
    if (const Setting* st = s.setting(name))
        for (const QVariant& v : sequenceItems(st->value()))
            out.push_back(v.toDouble());
    return out;
}

QVariantList sequenceItems(const QVariant& v) {
    QVariantList out;
    pySequence(v, &out);
    return out;
}

std::optional<double> floatOrAuto(const SettingsGroup& s, const QString& name) {
    const Setting* st = s.setting(name);
    if (!st)
        return std::nullopt;
    const QVariant v = st->value();
    if (v.typeId() == QMetaType::QString)
        return std::nullopt;
    bool ok = false;
    const double d = v.toDouble(&ok);
    return ok ? std::optional<double>(d) : std::nullopt;
}

double settingNumber(const SettingsGroup& group, const QString& name, double def) {
    const Setting* s = group.findSetting(name);
    bool ok = false;
    const double v = s ? s->value().toDouble(&ok) : def;
    return ok ? v : def;
}

Context::Context(const Document& doc, QSizeF pageSize)
    : m_doc(doc), m_page(pageSize), m_colors(doc), m_metrics(&fontMetrics()) {}

QChar Context::decimalPoint() const {
    // Veusz uses the system locale unless the document asks for English
    if (const Setting* s = m_doc.root()->settings().setting(QStringLiteral("englishlocale")))
        if (s->value().toBool())
            return QLatin1Char('.');
    const QString dp = QLocale::system().decimalPoint();
    return dp.size() == 1 ? dp.at(0) : QLatin1Char('.');
}

Font Context::font(const SettingsGroup& text) const {
    Font f;
    f.family = settingString(text, QStringLiteral("font"), f.family);
    // Veusz makes a QFont with an integer point size
    f.size = std::trunc(distance(text, QStringLiteral("size")));
    if (f.size <= 0)
        f.size = 1;
    f.bold = settingBool(text, QStringLiteral("bold"));
    f.italic = settingBool(text, QStringLiteral("italic"));
    f.underline = settingBool(text, QStringLiteral("underline"));
    f.style = settingString(text, QStringLiteral("style"));
    return f;
}

QColor Context::textColor(const SettingsGroup& text) const {
    return color(settingString(text, QStringLiteral("color"), QStringLiteral("foreground")));
}

QColor Context::expressionColor(const QString& name) const {
    const QString text = expandTextExpressions(m_doc, name).trimmed();
    // (no expressions within expressions)
    return text.contains(QLatin1String("%{{")) ? m_colors.get(QStringLiteral("foreground"))
                                               : color(text);
}

double Context::distance(const QString& text, double fallback) const {
    return distanceToPt(text, maxdim()).value_or(fallback);
}

double Context::distance(const SettingsGroup& group, const QString& name) const {
    return distance(settingString(group, name));
}

namespace {

// Veusz Line.makeQPen(): a pen of `width` pt in `style`
Stroke makeStroke(const QColor& color, double width, const QString& style) {
    Stroke s;
    s.color = color;
    // Qt draws a 0 width pen as a hairline, which outputs cannot agree on
    // (plan §5.6): use the thinnest line that prints
    s.width = width > 0 ? width : 0.1;
    s.cap = Cap::Square; // QPen defaults
    s.join = Join::Bevel;
    s.miterLimit = 4;
    for (double d : dashPattern(style))
        s.dashes.push_back(d * s.width);
    return s;
}

} // namespace

std::optional<Stroke> Context::stroke(const SettingsGroup& line, bool ignoreHide) const {
    const int transparency = int(settingNumber(line, QStringLiteral("transparency")));
    if ((!ignoreHide && settingBool(line, QStringLiteral("hide"))) || transparency >= 100)
        return std::nullopt;
    const QColor c = withTransparency(
        color(settingString(line, QStringLiteral("color"), QStringLiteral("foreground"))),
        transparency);
    Stroke s = makeStroke(c, distance(line, QStringLiteral("width")),
                          settingString(line, QStringLiteral("style"), QStringLiteral("solid")));
    // (Feusz, Veusz #724) the ends' style, where the group has one
    const QString cap = settingString(line, QStringLiteral("cap"), QStringLiteral("square"));
    if (cap == QLatin1String("flat"))
        s.cap = Cap::Flat;
    else if (cap == QLatin1String("round"))
        s.cap = Cap::Round;
    return s;
}

namespace {

// Veusz extbrushfilling._hatchmap: (offset x, offset y, delta x, delta y)
// in units of the pattern spacing, for each set of lines
const QHash<QString, std::vector<std::array<double, 4>>>& hatchMap() {
    static const QHash<QString, std::vector<std::array<double, 4>>> map = {
        {QStringLiteral("horizontal"), {{0, 0, 0, 1}}},
        {QStringLiteral("vertical"), {{0, 0, 1, 0}}},
        {QStringLiteral("cross"), {{0, 0, 0, 1}, {0, 0, 1, 0}}},
        {QStringLiteral("forward diagonals"), {{0, 0, 0.7071, -0.7071}}},
        {QStringLiteral("backward diagonals"), {{0, 0, 0.7071, 0.7071}}},
        {QStringLiteral("diagonal cross"), {{0, 0, 0.7071, 0.7071}, {0, 0, 0.7071, -0.7071}}},
        {QStringLiteral("forward 2"), {{0, 0, 0.8660, -0.5}}},
        {QStringLiteral("backward 2"), {{0, 0, 0.8660, 0.5}}},
        {QStringLiteral("forward 3"), {{0, 0, 0.5, -0.8660}}},
        {QStringLiteral("backward 3"), {{0, 0, 0.5, 0.8660}}},
        {QStringLiteral("forward 4"), {{0, 0, 0.2588, -0.9659}}},
        {QStringLiteral("backward 4"), {{0, 0, 0.2588, 0.9659}}},
        {QStringLiteral("forward 5"), {{0, 0, 0.9659, -0.2588}}},
        {QStringLiteral("backward 5"), {{0, 0, 0.9659, 0.2588}}},
        {QStringLiteral("diagonal cross 2"), {{0, 0, 0.8660, -0.5}, {0, 0, 0.8660, 0.5}}},
        {QStringLiteral("diagonal cross 3"), {{0, 0, 0.5, -0.8660}, {0, 0, 0.5, 0.8660}}},
        {QStringLiteral("diagonal cross 4"), {{0, 0, 0.9659, -0.2588}, {0, 0, 0.9659, 0.2588}}},
        {QStringLiteral("diagonal cross 5"), {{0, 0, 0.2588, 0.9659}, {0, 0, 0.2588, -0.9659}}},
        {QStringLiteral("vertical forward"), {{0, 0, 1, 0}, {0, 0, 0.7071, -0.7071}}},
        {QStringLiteral("vertical backward"), {{0, 0, 1, 0}, {0, 0, 0.7071, 0.7071}}},
        {QStringLiteral("horizontal forward"), {{0, 0, 0, 1}, {0, 0, 0.7071, -0.7071}}},
        {QStringLiteral("horizontal backward"), {{0, 0, 0, 1}, {0, 0, 0.7071, 0.7071}}},
        {QStringLiteral("star"), {{0, 0, 2, 0}, {0, 0, 0, 2}, {0, 0, -1, 1}, {0, 0, 1, 1}}},
        {QStringLiteral("triangles 1"), {{0, 0, 2, 0}, {0, 0, 0, 2}, {0, 0, -1, 1}}},
        {QStringLiteral("triangles 2"), {{0, 0, 2, 0}, {0, 0, 0, 2}, {0, 0, 1, 1}}},
        {QStringLiteral("triangles 3"), {{0, 0, 0, 1}, {0, 0, -1, 1}, {0, 0, 1, 1}}},
        {QStringLiteral("triangles 4"), {{0, 0, 1, 0}, {0, 0, -1, 1}, {0, 0, 1, 1}}},
        {QStringLiteral("horizontal double"), {{0, 0, 0, 1}, {0, 0.2828, 0, 1}}},
        {QStringLiteral("vertical double"), {{0, 0, 1, 0}, {0.2828, 0, 1, 0}}},
        {QStringLiteral("forward double"), {{0, 0, 0.7071, -0.7071}, {0.4, 0, 0.7071, -0.7071}}},
        {QStringLiteral("backward double"), {{0, 0, 0.7071, 0.7071}, {0.4, 0, 0.7071, 0.7071}}},
        {QStringLiteral("double cross"),
         {{0, 0, 0, 1}, {0, 0.2828, 0, 1}, {0, 0, 1, 0}, {0.2828, 0, 1, 0}}},
        {QStringLiteral("double diagonal cross"),
         {{0, 0, 0.7071, -0.7071},
          {0.4, 0, 0.7071, -0.7071},
          {0, 0, 0.7071, 0.7071},
          {0.4, 0, 0.7071, 0.7071}}},
    };
    return map;
}

// The box Veusz' _hatcher() takes from QPainter::clipPath(): where the
// painter also clips to the plot (`outer`), that is the bounding box of
// the clip region (QPainter::clipRegion()), the device pixels whose
// centres the path covers (Veusz' exports are drawn at 90 dpi). Slivers
// thinner than a pixel do not count. Only where the hatch lines end
// outside the path depends on it.
QRectF clipRegionBounds(const QPainterPath& path, const QPainterPath* outer) {
    constexpr double pxPerPt = 90.0 / 72.0;
    const QTransform t = QTransform::fromScale(pxPerPt, pxPerPt);
    if (!outer)
        return path.boundingRect();
    auto regionOf = [&](const QPainterPath& p) {
        bool rect = p.elementCount() == 5;
        for (int i = 1; rect && i < 5; ++i) {
            const auto a = p.elementAt(i - 1), b = p.elementAt(i);
            rect = b.isLineTo() && (a.x == b.x || a.y == b.y);
        }
        if (rect) {
            // a rectangle: Qt rounds it to whole pixels
            return QRegion(t.mapRect(p.boundingRect()).toRect());
        }
        return QRegion(p.toFillPolygon(t).toPolygon(), p.fillRule());
    };
    const QRect b = (regionOf(*outer) & regionOf(path)).boundingRect();
    if (b.isEmpty())
        return path.boundingRect();
    return QRectF(b.x() / pxPerPt, b.y() / pxPerPt, b.width() / pxPerPt, b.height() / pxPerPt);
}

// Veusz extbrushfilling._hatcher(): the hatch lines over the bounding box
// of `path` (clipped to it by the caller), each clipped to the box grown
// by the line width as Veusz plotLinesToPainter() does
QPainterPath hatchLines(const QRectF& bb, double spacing,
                        const std::vector<std::array<double, 4>>& sets, double lineWidth) {
    const QRectF box = bb.adjusted(-lineWidth, -lineWidth, lineWidth, lineWidth);
    QPainterPath lines;
    for (const auto& params : sets) {
        const double offsetx = params[0] * spacing, offsety = params[1] * spacing;
        const double deltax = params[2] * spacing, deltay = params[3] * spacing;
        int numsteps = 0;
        if (deltax != 0)
            numsteps += int(bb.width() / std::abs(deltax)) + 4;
        if (deltay != 0)
            numsteps += int(bb.height() / std::abs(deltay)) + 4;
        const double mag = std::hypot(deltax, deltay);
        const double theta = std::atan2(deltay, deltax);
        const double s = std::sin(theta), c = std::cos(theta);
        double intervalx = 1, intervaly = 1;
        if (std::abs(c) > 1e-4)
            intervalx = std::abs(mag / c);
        if (std::abs(s) > 1e-4)
            intervaly = std::abs(mag / s);
        const double startx = std::trunc(bb.left() / intervalx) * intervalx + offsetx;
        const double starty = std::trunc(bb.top() / intervaly) * intervaly + offsety;
        const double linedx = -deltay / mag, linedy = deltax / mag;
        const double scale = std::max(bb.width(), bb.height()) * 4;
        for (int idx = -numsteps; idx < numsteps; ++idx) {
            const double x = idx * deltax + startx, y = idx * deltay + starty;
            QPointF p1(x - scale * linedx, y - scale * linedy);
            QPointF p2(x + scale * linedx, y + scale * linedy);
            if (!clipLine(box, p1, p2))
                continue;
            lines.moveTo(p1);
            lines.lineTo(p2);
        }
    }
    return lines;
}

} // namespace

Stroke Context::pen(const QColor& color, double width, const QString& style) const {
    return makeStroke(color, width, style);
}

BrushStyle Context::brushStyle(const SettingsGroup& brush) const {
    BrushStyle b;
    b.style = settingString(brush, QStringLiteral("style"), b.style);
    b.color = settingString(brush, QStringLiteral("color"), b.color);
    b.hide = settingBool(brush, QStringLiteral("hide"), b.hide);
    b.transparency = int(settingNumber(brush, QStringLiteral("transparency"), b.transparency));
    b.linewidth = distance(brush, QStringLiteral("linewidth"));
    b.linestyle = settingString(brush, QStringLiteral("linestyle"), b.linestyle);
    b.patternspacing = distance(brush, QStringLiteral("patternspacing"));
    b.backcolor = settingString(brush, QStringLiteral("backcolor"), b.backcolor);
    b.backtransparency =
        int(settingNumber(brush, QStringLiteral("backtransparency"), b.backtransparency));
    b.backhide = settingBool(brush, QStringLiteral("backhide"), b.backhide);
    b.gradient = settingString(brush, QStringLiteral("gradient"), b.gradient);
    b.gradientColor = settingString(brush, QStringLiteral("gradientColor"), b.gradientColor);
    return b;
}

void Context::fillPath(DisplayList& out, const SettingsGroup& brush, const QPainterPath& path,
                       const std::optional<Stroke>& outline, bool ignoreHide) const {
    fillPath(out, brushStyle(brush), path, outline, ignoreHide);
}

void Context::fillPath(DisplayList& out, const BrushStyle& brush, const QPainterPath& path,
                       const std::optional<Stroke>& outline, bool ignoreHide) const {
    if (!ignoreHide && brush.hide) {
        if (outline)
            out.strokePath(path, *outline);
        return;
    }
    const QString& style = brush.style;
    const int transparency = brush.transparency;
    const auto& hatches = hatchMap();
    if (!hatches.contains(style)) {
        // solid (Qt's "N% dense" patterns depend on device pixels and have
        // no vector equivalent: drawn solid for now)
        if (transparency >= 100) {
            return; // as Veusz: not even the outline
        }
        Fill fill{withTransparency(color(brush.color), transparency)};
        if (style == QLatin1String("solid") && brush.gradient != QLatin1String("none")) {
            // (Feusz) to the second colour, as transparent as the fill
            using Kind = Gradient::Kind;
            static const QHash<QString, Kind> kinds = {
                {QStringLiteral("horizontal"), Kind::Horizontal},
                {QStringLiteral("vertical"), Kind::Vertical},
                {QStringLiteral("diagonal down"), Kind::DiagonalDown},
                {QStringLiteral("diagonal up"), Kind::DiagonalUp},
                {QStringLiteral("radial"), Kind::Radial}};
            Gradient g;
            g.kind = kinds.value(brush.gradient, Kind::Horizontal);
            g.color2 = withTransparency(color(brush.gradientColor), transparency);
            // (to or from nothing: the other colour fading, not one going to
            // the white "transparent" is made of)
            const auto faded = [](QColor c) {
                c.setAlpha(0);
                return c;
            };
            if (g.color2.alpha() == 0)
                g.color2 = faded(fill.color);
            else if (fill.color.alpha() == 0)
                fill.color = faded(g.color2);
            g.box = path.boundingRect();
            fill.gradient = g;
        }
        out.drawPath(path, fill, outline);
        return;
    }
    if (!brush.backhide) {
        out.fillPath(path, withTransparency(color(brush.backcolor), brush.backtransparency));
    }
    const QColor c = withTransparency(color(brush.color), transparency);
    const Stroke pen = makeStroke(c, brush.linewidth, brush.linestyle);
    const double spacing = brush.patternspacing;
    if (spacing > 0) {
        // (before this clip opens)
        const QRectF bb = clipRegionBounds(path, out.currentClip());
        out.beginClip(path);
        out.strokePath(hatchLines(bb, spacing, hatches[style], pen.width), pen);
        out.endClip();
    }
    if (outline)
        out.strokePath(path, *outline);
}

std::optional<QStringList> datasetOrStrTexts(const Context& ctx, const Setting* st) {
    const QString val = st ? st->value().toString() : QString();
    const Document& doc = ctx.document();
    const SettingWidgetScope scope(st);
    if (doc.scopedDataset(val)) {
        const auto d = doc.scopedEvaluated(val);
        if (!d)
            return std::nullopt; // (computed by Python, which this build lacks)
        if (d->dimensions() == 1) {
            if (const auto* t = dynamic_cast<const DatasetText*>(d.get()))
                return t->data();
            // Veusz formatValsWithDatatypeToText(): dates as ISO text
            if (const auto* dd = dynamic_cast<const DatasetDateTime*>(d.get())) {
                QStringList out;
                for (double v : dd->data())
                    out << dateFloatToString(v);
                return out;
            }
            const auto* d1 = dynamic_cast<const Dataset1D*>(d.get());
            if (!d1)
                return std::nullopt;
            QStringList out;
            for (double v : d1->data())
                out << formatNumber(v, QStringLiteral("%Vg"), ctx.decimalPoint());
            return out;
        }
    }
    return QStringList{val};
}

} // namespace feusz::render
