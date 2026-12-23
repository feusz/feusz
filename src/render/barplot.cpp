// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/barplot.h"

#include "render/axis.h"
#include "render/clip.h"
#include "render/palette.h"
#include "render/plotters.h"
#include "render/style.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/expression.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

QString direction(const Widget& bar) {
    return settingString(bar.settings(), QStringLiteral("direction"), QStringLiteral("vertical"));
}

// numpy.nan_to_num()
Vec nanToNum(const Vec& v) {
    Vec out(v);
    for (double& x : out) {
        if (std::isnan(x))
            x = 0;
        else if (std::isinf(x))
            x = x > 0 ? std::numeric_limits<double>::max() : std::numeric_limits<double>::lowest();
    }
    return out;
}

// a list or tuple setting value (or an entry of one)
QVariantList items(const QVariant& v) {
    QVariantList out;
    pySequence(v, &out);
    return out;
}

// Veusz extend1DArray(): `v` cut or padded with zeros to `length`
Vec extended(Vec v, size_t length) {
    v.resize(length, 0.0);
    return v;
}

// Veusz Dataset1D.getRange(): the finite extremes of the points with
// their errors
std::optional<std::array<double, 2>> dataRange(const PlotData& d) {
    const auto [lo, hi] = d.pointRanges();
    double mn = std::numeric_limits<double>::infinity(), mx = -mn;
    bool anyLo = false, anyHi = false;
    for (double v : lo)
        if (std::isfinite(v)) {
            mn = std::min(mn, v);
            anyLo = true;
        }
    for (double v : hi)
        if (std::isfinite(v)) {
            mx = std::max(mx, v);
            anyHi = true;
        }
    if (!anyLo || !anyHi)
        return std::nullopt;
    return std::array<double, 2>{mn, mx};
}

void widen(std::array<double, 2>& range, double lo, double hi) {
    range[0] = std::min(range[0], lo);
    range[1] = std::max(range[1], hi);
}

// The values of one dataset, ready for drawing
struct Values {
    Vec data;
    std::optional<Vec> serr, nerr, perr;
};

class BarDrawer {
public:
    // (no axes for drawing key symbols)
    BarDrawer(const Context& ctx, DisplayList& out, const Widget& w, Axis* xa, Axis* ya,
              const QRectF& posn, QStringList autoNames)
        : m_ctx(ctx), m_out(out), m_w(w), m_s(w.settings()), m_posn(posn),
          m_autoNames(std::move(autoNames)), m_horz(direction(w) == QLatin1String("horizontal")),
          m_paxis(m_horz ? ya : xa), m_vaxis(m_horz ? xa : ya) {
        if (xa && ya)
            m_clip = QRectF(
                QPointF(std::min(xa->parr1(), xa->parr2()), std::min(ya->parr1(), ya->parr2())),
                QPointF(std::max(xa->parr1(), xa->parr2()), std::max(ya->parr1(), ya->parr2())));
    }

    QString draw() {
        const Document& doc = m_ctx.document();
        const Setting* posnSetting = m_s.setting(QStringLiteral("posn"));
        std::optional<PlotData> positions;
        bool unknown = false;
        if (!settingEmpty(posnSetting))
            positions = plotData(doc, posnSetting, unknown);
        const auto lens = namedDatasets(doc, m_w, QStringLiteral("lengths"));
        if (unknown || !lens)
            return QStringLiteral("bar (data needs Python)");
        if (lens->empty())
            return {};

        QPainterPath clipPath;
        clipPath.addRect(m_clip);
        m_out.beginClip(clipPath);

        // Veusz findBarPositions()
        Vec p;
        if (positions) {
            p = positions->data;
        } else {
            size_t n = 0;
            for (const PlotData& d : *lens)
                n = std::max(n, d.data.size());
            for (size_t i = 0; i < n; ++i)
                p.push_back(double(i) + 1);
        }
        const Vec all = m_paxis->dataToPlotter(p);
        double maxwidth;
        if (all.size() <= 1) {
            // (Feusz, Veusz #669) the axes' plotting area: Veusz takes the
            // widget's box with the graph's margins, so a single group of
            // bars is too wide for a small graph, and cropped
            const QRectF area = m_clip.isValid() ? m_clip : m_posn;
            maxwidth = m_horz ? area.height() : area.width();
        } else {
            maxwidth = std::numeric_limits<double>::quiet_NaN();
            for (size_t i = 1; i < all.size(); ++i) {
                const double d = std::abs(all[i] - all[i - 1]);
                if (!std::isnan(d) && !(d >= maxwidth))
                    maxwidth = d;
            }
        }
        // only bars at finite positions, with their data cut or padded
        std::vector<size_t> valid;
        for (size_t i = 0; i < all.size(); ++i)
            if (std::isfinite(all[i]))
                valid.push_back(i);
        auto select = [&](const Vec& v) {
            const Vec e = extended(nanToNum(v), all.size());
            Vec out;
            for (size_t i : valid)
                out.push_back(e[i]);
            return out;
        };
        const QString mode = settingString(m_s, QStringLiteral("mode"), QStringLiteral("grouped"));
        // (values that are missing stay so in relative stacks; elsewhere they
        // are 0, as in Veusz)
        const auto selectOrMissing = [&](const Vec& v) {
            Vec out;
            for (size_t i : valid)
                out.push_back(i < v.size() ? v[i] : std::numeric_limits<double>::quiet_NaN());
            return out;
        };
        Vec posns;
        for (size_t i : valid)
            posns.push_back(all[i]);
        std::vector<Values> dsvals;
        for (const PlotData& d : *lens) {
            Values v;
            v.data = mode == QLatin1String("stacked-relative") ? selectOrMissing(d.data)
                                                               : select(d.data);
            if (d.serr)
                v.serr = select(*d.serr);
            if (d.nerr)
                v.nerr = select(*d.nerr);
            if (d.perr)
                v.perr = select(*d.perr);
            dsvals.push_back(std::move(v));
        }

        if (mode == QLatin1String("stacked"))
            drawStacked(posns, maxwidth, dsvals);
        else if (mode == QLatin1String("stacked-area"))
            drawStackedArea(posns, maxwidth, dsvals);
        else if (mode == QLatin1String("stacked-relative"))
            drawStackedRelative(posns, maxwidth, dsvals);
        else
            drawGroups(posns, maxwidth, dsvals);
        m_out.endClip();
        return {};
    }

private:
    QString autoColor(const QString& name, int dsnum) const {
        // ((Feusz, colour design §1) a dataset's place on another palette)
        if (const QString pal = elementPalette(name); !pal.isEmpty()) {
            const auto key = std::make_pair(pal, dsnum);
            auto it = m_paletteNames.find(key);
            if (it == m_paletteNames.end())
                it = m_paletteNames
                         .emplace(key, autoPaletteColorName(m_ctx.document(), m_w, pal, dsnum))
                         .first;
            return it->second;
        }
        if (name.compare(QLatin1String("auto"), Qt::CaseInsensitive) != 0)
            return name;
        return m_autoNames.value(dsnum, QStringLiteral("foreground"));
    }

    // Veusz FillSet.returnBrushExtended(dsnum)
    BrushStyle brush(int dsnum) const {
        BrushStyle b;
        const Setting* st = group(m_w, QStringLiteral("BarFill")).setting(QStringLiteral("fills"));
        const QVariantList fills = st ? items(st->value()) : QVariantList{};
        if (fills.isEmpty()) {
            b.hide = true;
            return b;
        }
        const QVariantList v = items(fills[dsnum % fills.size()]);
        if (v.size() >= 3) {
            b.style = v[0].toString();
            b.color = v[1].toString();
            b.hide = v[2].toBool();
        }
        if (v.size() == 10) {
            b.transparency = v[3].toInt();
            b.linewidth = m_ctx.distance(v[4].toString());
            b.linestyle = v[5].toString();
            b.patternspacing = m_ctx.distance(v[6].toString());
            b.backcolor = v[7].toString();
            b.backtransparency = v[8].toInt();
            b.backhide = v[9].toBool();
        }
        b.color = autoColor(b.color, dsnum);
        b.backcolor = autoColor(b.backcolor, dsnum);
        return b;
    }

    // Veusz LineSet.makePen(dsnum): the pen and its width (a hidden pen
    // keeps its width, which widens the clip of the bars)
    std::pair<std::optional<Stroke>, double> pen(int dsnum) const {
        const Setting* st = group(m_w, QStringLiteral("BarLine")).setting(QStringLiteral("lines"));
        const QVariantList lines = st ? items(st->value()) : QVariantList{};
        if (lines.isEmpty())
            return {std::nullopt, 0.8}; // QPen(NoPen): 1 pixel
        const QVariantList v = items(lines[dsnum % lines.size()]);
        if (v.size() < 4)
            return {std::nullopt, 0.8};
        const double width = m_ctx.distance(v[1].toString());
        if (v[3].toBool())
            return {std::nullopt, width};
        // ((Feusz) "auto:<palette>" too; "auto" as Veusz)
        QString color = v[2].toString();
        if (!elementPalette(color).isEmpty())
            color = autoColor(color, dsnum);
        return {m_ctx.pen(m_ctx.colors().get(color), width, v[0].toString()), width};
    }

public:
    // Veusz BarPlotter.drawKeySymbol()
    void drawKeySymbol(int number, double x, double y, double width, double height) {
        m_clip = QRectF(0, 0, 32767, 32767);
        plotBars(number, {x}, {y + height * 0.1}, {x + width}, {y + height * 0.8});
    }

private:

    // Veusz plotBars(): boxes from the corners (x1, y1, x2, y2)
    void plotBars(int dsnum, const Vec& x1, const Vec& y1, const Vec& x2, const Vec& y2) {
        const auto [stroke, width] = pen(dsnum);
        const double lw = width * 2;
        const QRectF extclip = m_clip.adjusted(-lw, -lw, lw, lw);
        QPainterPath path;
        const size_t n = std::min({x1.size(), y1.size(), x2.size(), y2.size()});
        for (size_t i = 0; i < n; ++i) {
            const QPolygonF poly{{x1[i], y1[i]}, {x2[i], y1[i]}, {x2[i], y2[i]}, {x1[i], y2[i]}};
            path.addPolygon(clipPolygon(poly, extclip));
            path.closeSubpath();
        }
        m_ctx.fillPath(m_out, brush(dsnum), path, stroke);
    }

    // Veusz plotLinesToPainter() without a clip
    void lines(const Vec& x1, const Vec& y1, const Vec& x2, const Vec& y2, const Stroke& pen) {
        QPainterPath p;
        const size_t n = std::min({x1.size(), y1.size(), x2.size(), y2.size()});
        for (size_t i = 0; i < n; ++i) {
            if (!std::isfinite(x1[i]) || !std::isfinite(y1[i]) || !std::isfinite(x2[i]) ||
                !std::isfinite(y2[i]))
                continue;
            p.moveTo(x1[i], y1[i]);
            p.lineTo(x2[i], y2[i]);
        }
        if (!p.isEmpty())
            m_out.strokePath(p, pen);
    }

    // Veusz drawErrorBars()
    void errorBars(const Vec& posns, double barwidth, const Vec& yvals, const Values& d) {
        const QString style = settingString(m_s, QStringLiteral("errorstyle"), QStringLiteral("bar"));
        if (style == QLatin1String("none"))
            return;
        std::optional<Vec> minval, maxval;
        if (d.serr) {
            minval = maxval = yvals;
            for (size_t i = 0; i < yvals.size() && i < d.serr->size(); ++i) {
                (*minval)[i] -= (*d.serr)[i];
                (*maxval)[i] += (*d.serr)[i];
            }
        } else {
            if (d.nerr) {
                minval = yvals;
                for (size_t i = 0; i < yvals.size() && i < d.nerr->size(); ++i)
                    (*minval)[i] += (*d.nerr)[i];
            }
            if (d.perr) {
                maxval = yvals;
                for (size_t i = 0; i < yvals.size() && i < d.perr->size(); ++i)
                    (*maxval)[i] += (*d.perr)[i];
            }
        }
        if (!minval && !maxval)
            return;
        auto coords = [&](const Vec& v) {
            Vec c = m_vaxis->dataToPlotter(v);
            for (double& x : c)
                x = std::clamp(x, -32767.0, 32767.0);
            return c;
        };
        const Vec mincoord = coords(minval.value_or(yvals));
        const Vec maxcoord = coords(maxval.value_or(yvals));
        const SettingsGroup& ebl = group(m_w, QStringLiteral("ErrorBarLine"));
        const auto errPen = m_ctx.stroke(ebl);
        if (!errPen)
            return;
        const double w = barwidth * 0.25 * settingNumber(ebl, QStringLiteral("endsize"), 1);
        Vec lo(posns), hi(posns);
        for (size_t i = 0; i < posns.size(); ++i) {
            lo[i] -= w;
            hi[i] += w;
        }
        const bool ends = style == QLatin1String("barends");
        if (m_horz && !settingBool(ebl, QStringLiteral("hideHorz"))) {
            lines(mincoord, posns, maxcoord, posns, *errPen);
            if (ends) {
                lines(mincoord, lo, mincoord, hi, *errPen);
                lines(maxcoord, lo, maxcoord, hi, *errPen);
            }
        } else if (!m_horz && !settingBool(ebl, QStringLiteral("hideVert"))) {
            lines(posns, mincoord, posns, maxcoord, *errPen);
            if (ends) {
                lines(lo, mincoord, hi, mincoord, *errPen);
                lines(lo, maxcoord, hi, maxcoord, *errPen);
            }
        }
    }

    // Veusz barDrawGroup(): the datasets side by side
    void drawGroups(const Vec& posns, double maxwidth, const std::vector<Values>& dsvals) {
        const double groupfill = settingNumber(m_s, QStringLiteral("groupfill"), 0.9);
        const double barfill = settingNumber(m_s, QStringLiteral("barfill"), 0.75);
        const double usablewidth = maxwidth * groupfill;
        const double bardelta = usablewidth / double(dsvals.size());
        const double barwidth = bardelta * barfill;
        const double zeropt = m_vaxis->dataToPlotter({0.0})[0];
        for (size_t dsnum = 0; dsnum < dsvals.size(); ++dsnum) {
            const Values& d = dsvals[dsnum];
            const Vec lengthcoord = m_vaxis->dataToPlotter(d.data);
            Vec posns1(posns), posns2(posns), centres(posns);
            const Vec zero(posns.size(), zeropt);
            for (size_t i = 0; i < posns.size(); ++i) {
                posns1[i] = posns[i] + (-usablewidth * 0.5 + bardelta * double(dsnum) +
                                        (bardelta - barwidth) * 0.5);
                posns2[i] = posns1[i] + barwidth;
                centres[i] = posns2[i] - barwidth * 0.5;
            }
            if (m_horz)
                plotBars(int(dsnum), zero, posns1, lengthcoord, posns2);
            else
                plotBars(int(dsnum), posns1, zero, posns2, lengthcoord);
            errorBars(centres, barwidth, d.data, d);
        }
    }

    // Veusz calcStackedPoints(): the running totals (negative values
    // stack down from zero, positive up)
    // (and in `bases`, where each bar starts: the total below it)
    std::pair<std::vector<Vec>, std::vector<Vec>> stacked(const std::vector<Values>& dsvals,
                                                          std::vector<Vec>* bases = nullptr) {
        const size_t n = dsvals.front().data.size();
        Vec lastneg(n, 0.0), lastpos(n, 0.0);
        std::vector<Vec> vals, coords;
        for (const Values& d : dsvals) {
            Vec now(n), base(n);
            for (size_t i = 0; i < n; ++i) {
                const double v = i < d.data.size() ? d.data[i] : 0.0;
                base[i] = v < 0 ? lastneg[i] : lastpos[i];
                now[i] = base[i] + v;
                lastneg[i] = std::min(lastneg[i], now[i]);
                lastpos[i] = std::max(lastpos[i], now[i]);
            }
            coords.push_back(m_vaxis->dataToPlotter(now));
            if (bases)
                bases->push_back(m_vaxis->dataToPlotter(base));
            vals.push_back(std::move(now));
        }
        return {vals, coords};
    }

    // Veusz barDrawStacked(): the datasets on top of each other
    void drawStacked(const Vec& posns, double maxwidth, const std::vector<Values>& dsvals) {
        const double barwidth = maxwidth * settingNumber(m_s, QStringLiteral("barfill"), 0.75);
        // Veusz draws each bar from zero, the top ones first, so that a
        // translucent, patterned or unfilled bar shows the bars above it
        // through (Veusz #283, #453). Feusz then draws each from the bar
        // below it; opaque stacks it draws as Veusz, which looks the same.
        std::vector<Vec> bases;
        const auto [vals, coords] = stacked(dsvals, &bases);
        bool opaque = true;
        for (size_t k = 0; k < coords.size(); ++k) {
            const BrushStyle b = brush(int(k));
            opaque = opaque && !b.hide && b.style == QLatin1String("solid") &&
                     b.transparency == 0 && m_ctx.color(b.color).alpha() == 255;
        }
        if (opaque)
            for (Vec& base : bases)
                base = m_vaxis->dataToPlotter(Vec(posns.size(), 0.0));
        Vec posns1(posns), posns2(posns);
        for (size_t i = 0; i < posns.size(); ++i) {
            posns1[i] = posns[i] - barwidth * 0.5;
            posns2[i] = posns1[i] + barwidth;
        }
        for (size_t k = coords.size(); k-- > 0;) {
            if (m_horz)
                plotBars(int(k), bases[k], posns1, coords[k], posns2);
            else
                plotBars(int(k), posns1, bases[k], posns2, coords[k]);
        }
        for (size_t k = 0; k < vals.size(); ++k)
            errorBars(posns, barwidth, vals[k], dsvals[k]);
    }

    // (Feusz, plan §8.4) relative stacking, as pandas' and plotly's: at
    // each position the positive values stack up from 0 and the negative
    // ones down, each bar drawn from the end of the one beneath it (so
    // also right when transparent or hatched); a missing value adds no bar
    // and nothing to its stack; error bars at each bar's end
    void drawStackedRelative(const Vec& posns, double maxwidth,
                             const std::vector<Values>& dsvals) {
        const double barwidth = maxwidth * settingNumber(m_s, QStringLiteral("barfill"), 0.75);
        const size_t n = posns.size();
        Vec pos(n, 0.0), neg(n, 0.0);
        for (size_t k = 0; k < dsvals.size(); ++k) {
            const Vec& data = dsvals[k].data;
            Vec starts, ends, p1, p2;
            Vec tops(n, std::numeric_limits<double>::quiet_NaN());
            for (size_t i = 0; i < n; ++i) {
                const double v = i < data.size() ? data[i] : std::numeric_limits<double>::quiet_NaN();
                if (!std::isfinite(v))
                    continue;
                Vec& totals = v < 0 ? neg : pos;
                starts.push_back(totals[i]);
                totals[i] += v;
                ends.push_back(totals[i]);
                tops[i] = totals[i];
                p1.push_back(posns[i] - barwidth * 0.5);
                p2.push_back(posns[i] + barwidth * 0.5);
            }
            const Vec c1 = m_vaxis->dataToPlotter(starts), c2 = m_vaxis->dataToPlotter(ends);
            if (m_horz)
                plotBars(int(k), c1, p1, c2, p2);
            else
                plotBars(int(k), p1, c1, p2, c2);
            errorBars(posns, barwidth, tops, dsvals[k]);
        }
    }

    // Veusz areaDrawStacked(): the stacked totals as filled areas
    void drawStackedArea(const Vec& posns, double maxwidth, const std::vector<Values>& dsvals) {
        const auto [vals, coords] = stacked(dsvals);
        const Vec zero = m_vaxis->dataToPlotter(Vec(posns.size(), 0.0));
        if (zero.empty() || posns.empty())
            return;
        for (size_t k = coords.size(); k-- > 0;) {
            const Vec& c = coords[k];
            QPolygonF poly;
            auto add = [&](double along, double value) {
                poly << (m_horz ? QPointF(value, along) : QPointF(along, value));
            };
            add(posns.front(), zero.front());
            for (size_t i = 0; i < posns.size() && i < c.size(); ++i)
                add(posns[i], c[i]);
            add(posns.back(), zero.back());
            QPainterPath path;
            path.addPolygon(clipPolygon(poly, m_clip));
            path.closeSubpath();
            m_ctx.fillPath(m_out, brush(int(k)), path);

            const auto [stroke, width] = pen(int(k));
            if (stroke) {
                QPolygonF line;
                for (size_t i = 0; i < posns.size() && i < c.size(); ++i)
                    line << (m_horz ? QPointF(c[i], posns[i]) : QPointF(posns[i], c[i]));
                // Veusz plotClippedPolyline(): the clip grown by the pen
                const QRectF lineClip = m_clip.adjusted(-width, -width, width, width);
                for (const QPolygonF& part : clipPolyline(lineClip, line)) {
                    QPainterPath p;
                    p.addPolygon(part);
                    m_out.strokePath(p, *stroke);
                }
            }
        }
        const double barwidth = maxwidth * settingNumber(m_s, QStringLiteral("barfill"), 0.75);
        for (size_t k = 0; k < vals.size(); ++k)
            errorBars(posns, barwidth, vals[k], dsvals[k]);
    }

    const Context& m_ctx;
    DisplayList& m_out;
    const Widget& m_w;
    const SettingsGroup& m_s;
    QRectF m_posn;
    QStringList m_autoNames;
    mutable std::map<std::pair<QString, int>, QString> m_paletteNames;
    bool m_horz;
    Axis* m_paxis; // the axis of the positions
    Axis* m_vaxis; // the axis of the lengths
    QRectF m_clip;
};

} // namespace

bool barRange(const Document& doc, const Widget& bar, const QString& dep, bool logAxis,
              std::array<double, 2>& range) {
    const SettingsGroup& s = bar.settings();
    const bool horz = direction(bar) == QLatin1String("horizontal");
    if ((horz && dep == QLatin1String("sx")) || (!horz && dep == QLatin1String("sy"))) {
        const auto data = namedDatasets(doc, bar, QStringLiteral("lengths"));
        if (!data)
            return false;
        const QString mode = settingString(s, QStringLiteral("mode"), QStringLiteral("grouped"));
        if (mode == QLatin1String("grouped")) {
            for (const PlotData& d : *data)
                if (logAxis)
                    d.extendRange(range, true, PlotData::ErrorRange::Combined);
                else if (const auto r = dataRange(d))
                    widen(range, (*r)[0], (*r)[1]);
        } else if (!data->empty()) {
            // Veusz singleBarDataRange(): the totals of the values at each
            // position, positive and negative; in Veusz' modes up to the
            // end of the shortest dataset only, in Feusz' of the longest
            const bool relative = mode == QLatin1String("stacked-relative");
            size_t n = data->front().data.size();
            for (const PlotData& d : *data)
                n = relative ? std::max(n, d.data.size()) : std::min(n, d.data.size());
            double minv = 0, maxv = 0;
            double least = std::numeric_limits<double>::infinity(); // end above 0
            for (size_t i = 0; i < n; ++i) {
                double pos = 0, neg = 0;
                for (const PlotData& d : *data) {
                    if (relative && (i >= d.data.size() || !std::isfinite(d.data[i])))
                        continue;
                    if (d.data[i] > 0) {
                        pos += d.data[i];
                        if (std::isfinite(pos))
                            least = std::min(least, pos);
                    }
                    if (d.data[i] < 0)
                        neg += d.data[i];
                }
                minv = std::min(minv, neg);
                maxv = std::max(maxv, pos);
            }
            if (!logAxis)
                widen(range, minv, maxv);
            else if (std::isfinite(least))
                widen(range, least, maxv);
        }
        return true;
    }
    const Setting* posn = s.setting(QStringLiteral("posn"));
    if (!settingEmpty(posn)) {
        bool unknown = false;
        if (const auto d = plotData(doc, posn, unknown); d && logAxis)
            d->extendRange(range, true, PlotData::ErrorRange::Combined);
        else if (d)
            if (const auto r = dataRange(*d))
                widen(range, (*r)[0], (*r)[1]);
        return !unknown;
    }
    const auto data = namedDatasets(doc, bar, QStringLiteral("lengths"));
    if (!data)
        return false;
    if (!data->empty()) {
        size_t maxlen = 0;
        for (const PlotData& d : *data)
            maxlen = std::max(maxlen, d.data.size());
        widen(range, 1 - 0.5, double(maxlen) + 0.5);
    }
    return true;
}

int barAutoColors(const Document& doc, const Widget& bar) {
    const auto data = namedDatasets(doc, bar, QStringLiteral("lengths"));
    return data ? int(data->size()) : 0;
}

QString drawBar(const Context& ctx, DisplayList& out, const Widget& bar, Axis& xa, Axis& ya,
                const QRectF& posn, const QStringList& autoNames) {
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    BarDrawer d(ctx, out, bar, &xa, &ya, posn, autoNames);
    return d.draw();
}

bool barAxisLabels(const Context& ctx, const Widget& bar, bool horizontalAxis,
                   std::vector<std::pair<double, QString>>& out) {
    const bool barsHorizontal = direction(bar) == QLatin1String("horizontal");
    if (barsHorizontal == horizontalAxis)
        return true;
    const Setting* st = bar.settings().setting(QStringLiteral("labels"));
    if (!st || st->value().toString().isEmpty())
        return true;
    const auto labels = datasetOrStrTexts(ctx, st);
    if (!labels)
        return false;
    const Document& doc = ctx.document();
    bool unknown = false;
    std::optional<PlotData> positions;
    if (!settingEmpty(bar.settings().setting(QStringLiteral("posn"))))
        positions = plotData(doc, bar.settings().setting(QStringLiteral("posn")), unknown);
    if (unknown)
        return false;
    Vec p;
    if (positions && !positions->data.empty()) {
        p = positions->data;
    } else {
        const auto lens = namedDatasets(doc, bar, QStringLiteral("lengths"));
        if (!lens)
            return false;
        if (lens->empty())
            return true;
        size_t n = 0;
        for (const PlotData& d : *lens)
            n = std::max(n, d.data.size());
        for (size_t i = 0; i < n; ++i)
            p.push_back(double(i) + 1);
    }
    for (size_t i = 0; i < std::min(size_t(labels->size()), p.size()); ++i)
        out.emplace_back(p[i], (*labels)[qsizetype(i)]);
    return true;
}

int barKeyCount(const Document& doc, const Widget& bar) {
    const auto data = namedDatasets(doc, bar, QStringLiteral("lengths"));
    if (!data || data->empty())
        return 0;
    return std::min(int(barKeyTexts(bar).size()), int(data->size()));
}

QStringList barKeyTexts(const Widget& bar) {
    QStringList out;
    if (const Setting* st = bar.settings().setting(QStringLiteral("keys"))) {
        const QVariant v = st->value();
        if (v.typeId() == QMetaType::QString) {
            if (!v.toString().isEmpty())
                out << v.toString();
        } else {
            for (const QVariant& k : items(v))
                if (!k.toString().isEmpty())
                    out << k.toString();
        }
    }
    return out;
}

void drawBarKeySymbol(const Context& ctx, DisplayList& out, const Widget& bar, int number,
                      double x, double y, double width, double height, const QStringList& autoNames) {
    BarDrawer d(ctx, out, bar, nullptr, nullptr, QRectF(), autoNames);
    d.drawKeySymbol(number, x, y, width, height);
}

} // namespace feusz::render
