// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/contour.h"

#include "render/axis.h"
#include "render/clip.h"
#include "render/contourtrace.h"
#include "render/data2d.h"
#include "render/numberformat.h"
#include "render/style.h"
#include "render/text.h"

#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

// the entries of a LineSet or FillSet setting
QVariantList setItems(const Widget& w, const QString& groupName, const QString& name) {
    const Setting* st = group(w, groupName).setting(name);
    return st ? sequenceItems(st->value()) : QVariantList{};
}

// Veusz LineSet.makePen(row): nullopt for no pen
std::optional<Stroke> lineSetPen(const Context& ctx, const QVariantList& lines, size_t row) {
    if (lines.isEmpty())
        return std::nullopt;
    const QVariantList v = sequenceItems(lines[qsizetype(row % size_t(lines.size()))]);
    if (v.size() < 4 || v[3].toBool())
        return std::nullopt;
    return ctx.pen(ctx.color(v[2].toString()), ctx.distance(v[1].toString()), v[0].toString());
}

// Veusz FillSet.returnBrushExtended(row)
BrushStyle fillSetBrush(const Context& ctx, const QVariantList& fills, size_t row) {
    BrushStyle b;
    if (fills.isEmpty()) {
        b.hide = true;
        return b;
    }
    const QVariantList v = sequenceItems(fills[qsizetype(row % size_t(fills.size()))]);
    if (v.size() >= 3) {
        b.style = v[0].toString();
        b.color = v[1].toString();
        b.hide = v[2].toBool();
    }
    if (v.size() == 10) {
        b.transparency = v[3].toInt();
        b.linewidth = ctx.distance(v[4].toString());
        b.linestyle = v[5].toString();
        b.patternspacing = ctx.distance(v[6].toString());
        b.backcolor = v[7].toString();
        b.backtransparency = v[8].toInt();
        b.backhide = v[9].toBool();
    }
    return b;
}

// Veusz qtloops LineLabeller (with Veusz ContourLineLabeller.drawAt()):
// lines clipped to a box, labelled where their labels do not overlap; the
// labels are cut out of the clip of the lines
class LineLabeller {
public:
    LineLabeller(const Context& ctx, DisplayList& out, const QRectF& clip, bool rotate,
                 const Font& font, const QColor& color)
        : m_ctx(ctx), m_out(out), m_clip(clip), m_rotate(rotate), m_font(font), m_color(color) {
        m_clipPath.addRect(clip);
    }

    void addLine(const QPolygonF& poly, QSizeF textSize, std::optional<QString> label) {
        m_polys.push_back(clipPolyline(m_clip, poly));
        m_sizes.push_back(textSize);
        m_labels.push_back(std::move(label));
    }

    // Veusz LineLabeller.process()
    void process() {
        static constexpr double positions[] = {0.5, 1 / 3., 2 / 3., 0.4, 0.6, 0.25, 0.75};
        OverlapTester rtest;
        for (size_t set = 0; set < m_polys.size(); ++set)
            for (const QPolygonF& poly : m_polys[set])
                for (double frac : positions) {
                    const RotatedRect r = findLinePosition(poly, frac, m_sizes[set]);
                    if (!r.isValid())
                        break;
                    if (!rtest.willOverlap(r)) {
                        drawAt(set, r);
                        rtest.add(r);
                        break; // only once
                    }
                }
    }

    const QPainterPath& clipPath() const { return m_clipPath; }
    size_t count() const { return m_polys.size(); }
    const QList<QPolygonF>& polySet(size_t i) const { return m_polys[i]; }

private:
    // Veusz findLinePosition(): a rectangle `frac` along the line, or an
    // invalid one if the line is too short
    RotatedRect findLinePosition(const QPolygonF& poly, double frac, QSizeF size) const {
        double total = 0;
        for (qsizetype i = 1; i < poly.size(); ++i)
            total += std::hypot(poly[i - 1].x() - poly[i].x(), poly[i - 1].y() - poly[i].y());
        if (total / 2 < std::max(size.width(), size.height()))
            return {};
        double length = 0;
        for (qsizetype i = 1; i < poly.size(); ++i) {
            const double seg =
                std::hypot(poly[i - 1].x() - poly[i].x(), poly[i - 1].y() - poly[i].y());
            if (length + seg >= total * frac) {
                const double f = (total * frac - length) / seg;
                const double xp = poly[i - 1].x() * (1 - f) + poly[i].x() * f;
                const double yp = poly[i - 1].y() * (1 - f) + poly[i].y() * f;
                const double angle = m_rotate ? std::atan2(poly[i].y() - poly[i - 1].y(),
                                                           poly[i].x() - poly[i - 1].x())
                                              : 0.;
                return {xp, yp, size.width(), size.height(), angle};
            }
            length += seg;
        }
        return {};
    }

    // Veusz ContourLineLabeller.drawAt()
    void drawAt(size_t set, const RotatedRect& r) {
        if (!m_labels[set] || m_labels[set]->isEmpty())
            return;
        double angle = r.angle * 180 / std::numbers::pi;
        if (angle < -90 || angle > 90)
            angle += 180;
        TextRenderer(m_ctx, m_font, m_color, r.cx, r.cy, *m_labels[set], 0, 0, angle)
            .render(m_out);
        if (r.xw > 0) {
            QPainterPath p;
            p.addPolygon(r.polygon());
            m_clipPath = m_clipPath.subtracted(p);
        }
    }

    const Context& m_ctx;
    DisplayList& m_out;
    QRectF m_clip;
    bool m_rotate;
    Font m_font;
    QColor m_color;
    QPainterPath m_clipPath;
    std::vector<QList<QPolygonF>> m_polys;
    std::vector<QSizeF> m_sizes;
    std::vector<std::optional<QString>> m_labels;
};

} // namespace

ContourLevels contourLevels(const Widget& w, double minval, double maxval) {
    const SettingsGroup& s = w.settings();
    ContourLevels out;
    if (!std::isfinite(minval))
        minval = 0.;
    if (!std::isfinite(maxval))
        maxval = 1.;
    if (const auto mn = floatOrAuto(s, QStringLiteral("min")))
        minval = *mn;
    if (const auto mx = floatOrAuto(s, QStringLiteral("max")))
        maxval = *mx;
    const int numlevels = int(settingNumber(s, QStringLiteral("numLevels"), 5));
    const QString scaling = settingString(s, QStringLiteral("scaling"), QStringLiteral("linear"));
    Vec& levels = out.levels;
    if (numlevels == 1 && scaling != QLatin1String("manual")) {
        levels = {minval};
    } else {
        if (minval == maxval) {
            minval = 0.;
            maxval = 1.;
        }
        const double n1 = numlevels - 1;
        for (int i = 0; i < numlevels && scaling != QLatin1String("manual"); ++i) {
            if (scaling == QLatin1String("sqrt")) {
                const double delta = std::sqrt(maxval - minval) / n1;
                levels.push_back(minval + std::pow(i * delta, 2));
            } else if (scaling == QLatin1String("log")) {
                if (minval == 0.)
                    minval = 1.;
                if (minval == maxval)
                    maxval = minval + 1;
                const double delta = std::log(maxval / minval) / n1;
                levels.push_back(std::exp(i * delta) * minval);
            } else if (scaling == QLatin1String("squared")) {
                const double delta = std::pow(maxval - minval, 2) / n1;
                levels.push_back(minval + std::sqrt(i * delta));
            } else {
                const double delta = (maxval - minval) / n1;
                levels.push_back(minval + i * delta);
            }
        }
        if (scaling == QLatin1String("manual"))
            levels = floatList(s, QStringLiteral("manualLevels"));
    }
    // (Feusz: such as logarithms of negative limits)
    const auto invalid = [](double v) { return !std::isfinite(v); };
    std::erase_if(levels, invalid);
    out.minval = minval;
    out.maxval = maxval;

    // Veusz calculateSubLevels()
    const SettingsGroup& sub = group(w, QStringLiteral("SubLines"));
    const int num = int(settingNumber(sub, QStringLiteral("numLevels"), 5));
    if (settingBool(sub, QStringLiteral("hide"), true) ||
        setItems(w, QStringLiteral("SubLines"), QStringLiteral("lines")).isEmpty() ||
        levels.size() <= 1 || num < 1)
        return out;
    const int numcont = int(levels.size() - 1) * num;
    for (int i = 0; i < numcont && scaling != QLatin1String("manual"); ++i) {
        if (i % num == 0)
            continue;
        if (scaling == QLatin1String("log")) {
            out.sublevels.push_back(std::exp(i * (std::log(maxval / minval) / numcont)) * minval);
        } else if (scaling == QLatin1String("sqrt")) {
            out.sublevels.push_back(minval +
                                    std::pow(i * (std::sqrt(maxval - minval) / numcont), 2));
        } else if (scaling == QLatin1String("squared")) {
            out.sublevels.push_back(minval +
                                    std::sqrt(i * (std::pow(maxval - minval, 2) / numcont)));
        } else {
            out.sublevels.push_back(i * ((maxval - minval) / numcont) + minval);
        }
    }
    if (scaling == QLatin1String("manual"))
        for (size_t k = 0; k + 1 < levels.size(); ++k) {
            const double delta = (levels[k + 1] - levels[k]) / num;
            for (int d = 1; d < num; ++d)
                out.sublevels.push_back(levels[k] + d * delta);
        }
    std::erase_if(out.sublevels, invalid);
    return out;
}

namespace {
// Veusz calculateLevels(): from numpy nanmin() and nanmax()
ContourLevels dataLevels(const Widget& w, const auto& data) {
    double dmin = std::numeric_limits<double>::quiet_NaN(), dmax = dmin;
    for (const auto& row : data.rows())
        for (double v : row)
            if (std::isfinite(v)) { // (Feusz: infinities too)
                dmin = std::isnan(dmin) ? v : std::min(dmin, v);
                dmax = std::isnan(dmax) ? v : std::max(dmax, v);
            }
    return contourLevels(w, dmin, dmax);
}
} // namespace

std::optional<QStringList> contourKeyTexts(const Context& ctx, const Widget& w) {
    const SettingsGroup& s = w.settings();
    if (!settingBool(s, QStringLiteral("keyLevels"))) {
        // (Feusz, Veusz #204) one entry for the contours, by its key text
        const QString key = settingString(s, QStringLiteral("key"));
        return key.isEmpty() ? QStringList{} : QStringList{key};
    }
    bool unknown = false;
    const auto data = data2D(ctx.document(), s.setting(QStringLiteral("data")), unknown);
    if (unknown)
        return std::nullopt;
    if (!data || data->size() == 0)
        return QStringList{};
    const SettingsGroup& cl = group(w, QStringLiteral("ContourLabels"));
    QStringList out;
    for (double level : dataLevels(w, *data).levels)
        out << formatNumber(level * settingNumber(cl, QStringLiteral("scale"), 1),
                            settingString(cl, QStringLiteral("format"), QStringLiteral("%.3Vg")),
                            ctx.decimalPoint());
    return out;
}

void drawContourKeySymbol(const Context& ctx, DisplayList& out, const Widget& w, int number,
                          double x, double y, double width, double height) {
    const auto pen = lineSetPen(ctx, setItems(w, QStringLiteral("Lines"), QStringLiteral("lines")),
                                size_t(number));
    if (!pen)
        return;
    QPainterPath p;
    p.moveTo(x, y + height / 2);
    p.lineTo(x + width, y + height / 2);
    out.strokePath(p, *pen);
}

QString drawContour(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                    const QRectF& posn) {
    const SettingsGroup& s = w.settings();
    bool unknown = false;
    const auto data = data2D(ctx.document(), s.setting(QStringLiteral("data")), unknown);
    if (unknown)
        return QStringLiteral("contour (data need Python)");
    if (!data || data->size() == 0)
        return {};
    const ContourLevels lev = dataLevels(w, *data);
    if (settingString(s, QStringLiteral("scaling")) == QLatin1String("log") && lev.levels.empty())
        ctx.warn(QStringLiteral("%1: the limits of log contour levels must be positive")
                     .arg(w.path()));

    // Veusz clipAxesBounds()
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    const QRectF clip(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));
    QPainterPath clipPath;
    clipPath.addRect(clip);
    out.beginClip(clipPath);

    const ContourTracer tracer(pixelCentres(data->xAxis(), data->columnCount()),
                               pixelCentres(data->yAxis(), data->rowCount()), data->rows());
    auto toPlotter = [&](const ContourLine& line) {
        Vec x, y;
        for (const QPointF& p : line) {
            x.push_back(p.x());
            y.push_back(p.y());
        }
        const Vec xp = xa.dataToPlotter(x), yp = ya.dataToPlotter(y);
        return polygonFrom({&xp, &yp});
    };

    // Veusz plotContourFills()
    const QVariantList fills = setItems(w, QStringLiteral("Fills"), QStringLiteral("fills"));
    if (!fills.isEmpty() && lev.levels.size() > 1 &&
        !settingBool(group(w, QStringLiteral("Fills")), QStringLiteral("hide")))
        for (size_t num = 0; num + 1 < lev.levels.size(); ++num) {
            QPainterPath path;
            // (Feusz: the lowest fill includes its level, usually the least
            // value there is)
            const bool lowest = std::min(lev.levels[num], lev.levels[num + 1]) ==
                                *std::min_element(lev.levels.begin(), lev.levels.end());
            for (const ContourLine& poly :
                 tracer.band(lev.levels[num], lev.levels[num + 1], lowest))
                path.addPolygon(clipPolygon(toPlotter(poly), clip));
            ctx.fillPath(out, fillSetBrush(ctx, fills, num), path);
        }

    // Veusz _plotContours() (Veusz draws the lines even if hidden)
    const SettingsGroup& cl = group(w, QStringLiteral("ContourLabels"));
    auto plotContours = [&](const QString& linesGroup, const Vec& levels, bool showLabels) {
        const QVariantList styles = setItems(w, linesGroup, QStringLiteral("lines"));
        if (styles.isEmpty() || levels.empty())
            return;
        const Font font = ctx.font(cl);
        const double descent = ctx.metrics().descent(font);
        LineLabeller labeller(ctx, out, clip, settingBool(cl, QStringLiteral("rotate"), true),
                              font, ctx.textColor(cl));
        std::vector<size_t> levelOf;
        for (size_t num = 0; num < levels.size(); ++num) {
            std::optional<QString> text;
            QSizeF dims(0, 0);
            if (showLabels) {
                text = formatNumber(levels[num] * settingNumber(cl, QStringLiteral("scale"), 1),
                                    settingString(cl, QStringLiteral("format"),
                                                  QStringLiteral("%.3Vg")),
                                    ctx.decimalPoint());
                dims = TextRenderer(ctx, font, ctx.textColor(cl), 0, 0, *text, 0, 0, 0)
                           .dimensions() +
                       QSizeF(descent * 2, descent * 2);
            }
            for (const ContourLine& curve : tracer.lines(levels[num])) {
                labeller.addLine(toPlotter(curve), dims, text);
                levelOf.push_back(num);
            }
        }
        labeller.process();
        out.beginClip(labeller.clipPath());
        for (size_t i = 0; i < labeller.count(); ++i) {
            const auto pen = lineSetPen(ctx, styles, levelOf[i]);
            if (!pen)
                continue;
            for (const QPolygonF& poly : labeller.polySet(i)) {
                QPainterPath p;
                p.addPolygon(poly);
                out.strokePath(p, *pen);
            }
        }
        out.endClip();
    };
    plotContours(QStringLiteral("Lines"), lev.levels,
                 !settingBool(cl, QStringLiteral("hide"), true));
    plotContours(QStringLiteral("SubLines"), lev.sublevels, false);

    out.endClip();
    return {};
}

} // namespace feusz::render
