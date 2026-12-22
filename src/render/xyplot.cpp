// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/xyplot.h"

#include "core/document.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/beziers.h"
#include "render/clip.h"
#include "render/colormap.h"
#include "render/errorbars.h"
#include "render/image.h"
#include "render/markers.h"
#include "render/picker.h"
#include "render/plotters.h"
#include "render/style.h"
#include "render/text.h"

#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

Vec thinned(const Vec& v, int thin) {
    if (thin <= 1)
        return v;
    Vec out;
    for (size_t i = 0; i < v.size(); i += size_t(thin))
        out.push_back(v[i]);
    return out;
}

class XYDrawer {
public:
    // (no axes for drawing key symbols)
    XYDrawer(const Context& ctx, DisplayList& out, const Widget& w, Axis* xa, Axis* ya,
             const QRectF& posn)
        : m_ctx(ctx), m_out(out), m_w(w), m_s(w.settings()), m_xa(xa), m_ya(ya), m_posn(posn) {}

    // Veusz PointPlotter.dataDraw(); the points for the data picker to
    // `pick`
    QString draw(PickSet* pick = nullptr) {
        bool unknown = false;
        const Setting* xs = m_s.setting(QStringLiteral("xData"));
        const Setting* ys = m_s.setting(QStringLiteral("yData"));
        std::optional<PlotData> xv = plotData(m_ctx.document(), xs, unknown);
        std::optional<PlotData> yv = plotData(m_ctx.document(), ys, unknown);
        QStringList missing;
        for (const auto& [setting, values] :
             {std::pair{xs, &xv}, std::pair{ys, &yv}}) {
            if (settingEmpty(setting))
                continue;
            const QString name = setting->value().toString();
            if (!*values || (!name.isEmpty() && !m_ctx.document().scopedEvaluationLog(name).isEmpty()))
                missing << name;
        }
        if (!missing.isEmpty())
            return QStringLiteral("%1: cannot evaluate %2").arg(m_w.path(), missing.join(QStringLiteral(", ")));
        if (unknown)
            return QStringLiteral("xy (data needs Python)");
        auto empty = [](const std::optional<PlotData>& d) { return !d || d->data.empty(); };
        // (Veusz DiscretePickable: only with both)
        const bool pickable = !empty(xv) && !empty(yv);
        auto indexes = [](size_t n) {
            PlotData d;
            for (size_t i = 0; i < n; ++i)
                d.data.push_back(double(i + 1));
            return d;
        };
        if (!empty(xv) && empty(yv) && settingEmpty(ys))
            yv = indexes(xv->data.size());
        else if (!empty(yv) && empty(xv) && settingEmpty(xs))
            xv = indexes(yv->data.size());
        if (empty(xv) || empty(yv))
            return {};
        // Veusz s.Color.get('points').getData()
        std::optional<PlotData> cv;
        if (const SettingsGroup* c = m_s.group(QStringLiteral("Color")))
            cv = plotData(m_ctx.document(), c->setting(QStringLiteral("points")), unknown);
        if (unknown)
            return QStringLiteral("xy (colours need Python)");
        if (cv && cv->data.empty())
            cv.reset();
        // Veusz s.get('scalePoints').getData()
        std::optional<PlotData> sv =
            plotData(m_ctx.document(), m_s.setting(QStringLiteral("scalePoints")), unknown);
        if (unknown)
            return QStringLiteral("xy (point sizes need Python)");
        if (sv && sv->data.empty())
            sv.reset();

        // the labels, repeated for every point
        QStringList texts;
        if (const Setting* lst = m_s.setting(QStringLiteral("labels"));
            lst && !lst->value().toString().isEmpty()) {
            const auto t = datasetOrStrTexts(m_ctx, lst);
            if (!t)
                return QStringLiteral("xy (labels need Python)");
            const qsizetype length = qsizetype(std::min(xv->data.size(), yv->data.size()));
            if (!t->isEmpty())
                for (qsizetype i = 0; i < length; ++i)
                    texts << (*t)[i % t->size()];
            for (const QString& text : texts)
                if (text.contains(QLatin1String("%{{")) && !canExpandTextExpressions())
                    return QStringLiteral("xy (labels with an expression)");
        }

        // (Feusz) a marker for each point: a text dataset, or names
        // separated by commas; repeated
        m_allMarkers.clear();
        if (const Setting* ms = m_s.setting(QStringLiteral("markers"));
            ms && !ms->value().toString().isEmpty()) {
            const auto t = datasetOrStrTexts(m_ctx, ms);
            if (!t)
                return QStringLiteral("xy (markers need Python)");
            QStringList names = *t;
            if (!m_ctx.document().scopedDataset(ms->value().toString()))
                names = ms->value().toString().split(u',');
            const qsizetype length = qsizetype(std::min(xv->data.size(), yv->data.size()));
            if (!names.isEmpty())
                for (qsizetype i = 0; i < length; ++i)
                    m_allMarkers << names[i % names.size()];
        }

        // Veusz clipAxesBounds()
        m_xa->updateLocation(m_posn);
        m_ya->updateLocation(m_posn);
        if (pick && pickable)
            setPickable(*pick, *xs, *ys, xv->data, yv->data);
        m_clip = QRectF(QPointF(std::min(m_xa->parr1(), m_xa->parr2()), std::min(m_ya->parr1(), m_ya->parr2())),
                        QPointF(std::max(m_xa->parr1(), m_xa->parr2()), std::max(m_ya->parr1(), m_ya->parr2())));
        // (Feusz, Veusz #355, #406, #516) cut at the axes (Veusz), all but
        // the markers of points inside them, or nothing
        m_clipMode = settingString(m_s, QStringLiteral("clip"), QStringLiteral("axes"));
        if (m_clipMode == QLatin1String("none"))
            m_clip = QRectF(-32767, -32767, 65534, 65534);
        QPainterPath clipPath;
        clipPath.addRect(m_clip);
        m_out.beginClip(clipPath);

        // Veusz generateValidDatasetParts()
        size_t n = std::min(xv->data.size(), yv->data.size());
        if (cv)
            n = std::min(n, cv->data.size());
        if (sv)
            n = std::min(n, sv->data.size());
        // (Feusz, Veusz #383) points of colour values outside the colour
        // range left out, as if missing
        std::optional<std::pair<double, double>> colorRange;
        if (const SettingsGroup* c = m_s.group(QStringLiteral("Color"));
            c && cv && settingBool(*c, QStringLiteral("hideOutside"))) {
            const double a = settingNumber(*c, QStringLiteral("min"), 0);
            const double b = settingNumber(*c, QStringLiteral("max"), 1);
            colorRange = std::pair(std::min(a, b), std::max(a, b));
        }
        std::vector<bool> bad(n);
        bool anyBad = false;
        for (size_t i = 0; i < n; ++i) {
            bad[i] = xv->invalid(i) || yv->invalid(i) || (cv && cv->invalid(i)) ||
                     (sv && sv->invalid(i)) ||
                     (colorRange && !(cv->data[i] >= colorRange->first &&
                                      cv->data[i] <= colorRange->second));
            anyBad = anyBad || bad[i];
        }
        auto partOf = [](const std::optional<PlotData>& d, auto&& part) -> std::optional<PlotData> {
            if (!d)
                return std::nullopt;
            return part(*d);
        };
        auto textsOf = [&](const std::vector<size_t>& rows) {
            QStringList out;
            for (size_t r : rows)
                if (qsizetype(r) < texts.size())
                    out << texts[qsizetype(r)];
            return out;
        };
        if (!anyBad) {
            m_rows.resize(n);
            std::iota(m_rows.begin(), m_rows.end(), size_t(0));
            drawPart(*xv, *yv, texts, cv, sv);
        } else if (settingString(m_s, QStringLiteral("nanHandling"), QStringLiteral("break-on")) ==
                   QLatin1String("break-on")) {
            size_t last = 0;
            for (size_t i = 0; i <= n; ++i) {
                if (i < n && !bad[i])
                    continue;
                m_rows.resize(i - last);
                std::iota(m_rows.begin(), m_rows.end(), last);
                if (i != last)
                    drawPart(xv->slice(last, i), yv->slice(last, i),
                             texts.mid(qsizetype(last), qsizetype(i - last)),
                             partOf(cv, [&](const PlotData& d) { return d.slice(last, i); }),
                             partOf(sv, [&](const PlotData& d) { return d.slice(last, i); }));
                last = i + 1;
            }
        } else {
            std::vector<size_t> rows;
            for (size_t i = 0; i < n; ++i)
                if (!bad[i])
                    rows.push_back(i);
            m_rows = rows;
            drawPart(xv->select(rows), yv->select(rows), textsOf(rows),
                     partOf(cv, [&](const PlotData& d) { return d.select(rows); }),
                     partOf(sv, [&](const PlotData& d) { return d.select(rows); }));
        }
        m_out.endClip();
        return {};
    }

private:
    // Veusz DiscretePickable: the points as given, labelled by xData and
    // yData
    void setPickable(PickSet& pick, const Setting& xs, const Setting& ys, const Vec& x,
                     const Vec& y) const {
        const size_t n = std::min(x.size(), y.size());
        pick.path = m_w.path();
        pick.xlabel = xs.toUIText();
        pick.ylabel = ys.toUIText();
        pick.xdate = settingNamesDates(m_ctx.document(), &xs);
        pick.ydate = settingNamesDates(m_ctx.document(), &ys);
        pick.indexed = true;
        pick.x.assign(x.begin(), x.begin() + ptrdiff_t(n));
        pick.y.assign(y.begin(), y.begin() + ptrdiff_t(n));
        pick.px = toX(pick.x);
        pick.py = toY(pick.y);
    }

    Vec toX(const Vec& v) const { return m_xa->dataToPlotter(v); }
    Vec toY(const Vec& v) const { return m_ya->dataToPlotter(v); }

    void drawPart(const PlotData& xd, const PlotData& yd, const QStringList& texts,
                  const std::optional<PlotData>& cd, const std::optional<PlotData>& sd) {
        m_markerNames.clear();
        if (!m_allMarkers.isEmpty())
            for (size_t r : m_rows)
                m_markerNames << m_allMarkers.value(qsizetype(r));
        const Vec xplt = toX(xd.data), yplt = toY(yd.data);
        const SettingsGroup& line = group(m_w, QStringLiteral("PlotLine"));
        const QString steps = settingString(line, QStringLiteral("steps"), QStringLiteral("off"));
        Vec xpoint = xplt;
        if (steps == QLatin1String("right-shift-points")) {
            for (size_t i = 1; i < xplt.size(); ++i)
                xpoint[i] = 0.5 * (xplt[i - 1] + xplt[i]);
        } else if (steps == QLatin1String("left-shift-points")) {
            for (size_t i = 0; i + 1 < xplt.size(); ++i)
                xpoint[i] = 0.5 * (xplt[i] + xplt[i + 1]);
        }
        const QString errorStyle = settingString(m_s, QStringLiteral("errorStyle"), QStringLiteral("bar"));
        const bool filledErrors =
            errorStyle == QLatin1String("fillvert") || errorStyle == QLatin1String("fillhorz");
        if (filledErrors)
            plotErrors(xpoint, yplt, xd, yd, cd ? &cd->data : nullptr);
        if (!settingBool(line, QStringLiteral("hide")) ||
            !settingBool(group(m_w, QStringLiteral("FillAbove")), QStringLiteral("hide")) ||
            !settingBool(group(m_w, QStringLiteral("FillBelow")), QStringLiteral("hide")))
            drawPlotLine(xplt, yplt, xd, yd, steps, cd ? &cd->data : nullptr);
        if (!filledErrors)
            plotErrors(xpoint, yplt, xd, yd, cd ? &cd->data : nullptr);
        drawMarkers(xpoint, yplt, cd ? &cd->data : nullptr, sd ? &sd->data : nullptr);
        const SettingsGroup& lab = group(m_w, QStringLiteral("Label"));
        if (!texts.isEmpty() && !settingBool(lab, QStringLiteral("hide")))
            drawLabels(xpoint, yplt, texts);
    }

    void drawLabels(const Vec& x, const Vec& y, const QStringList& texts) {
        drawPointLabels(m_ctx, m_out, m_w, x, y, texts);
    }

    // Veusz _getLinePoints()
    QPolygonF linePoints(const Vec& x, const Vec& y, const PlotData& xd, const PlotData& yd,
                         const QString& steps) const {
        if (steps == QLatin1String("off"))
            return polygonFrom({&x, &y});
        const size_t n = std::min(x.size(), y.size());
        const Vec x1(x.begin(), x.begin() + std::max<size_t>(n, 1) - 1);
        const Vec x2(x.begin() + std::min<size_t>(1, n), x.begin() + n);
        const Vec y1(y.begin(), y.begin() + std::max<size_t>(n, 1) - 1);
        const Vec y2(y.begin() + std::min<size_t>(1, n), y.begin() + n);
        if (steps.startsWith(QLatin1String("left")))
            return polygonFrom({&x1, &y1, &x2, &y1, &x2, &y2});
        if (steps.startsWith(QLatin1String("right")))
            return polygonFrom({&x1, &y1, &x1, &y2, &x2, &y2});
        if (steps.startsWith(QLatin1String("centre"))) {
            if (xd.hasErrors()) {
                const auto [lo, hi] = xd.pointRanges();
                const Vec xmin = toX(lo), xmax = toX(hi);
                return polygonFrom({&xmin, &y, &xmax, &y});
            }
            Vec xc(x1.size());
            for (size_t i = 0; i < xc.size(); ++i)
                xc[i] = 0.5 * (x1[i] + x2[i]);
            QPolygonF p = polygonFrom({&x1, &y1, &xc, &y1, &xc, &y2});
            if (n > 0)
                p << QPointF(x[n - 1], y[n - 1]);
            return p;
        }
        if (steps.startsWith(QLatin1String("vcentre"))) {
            if (yd.hasErrors()) {
                const auto [lo, hi] = yd.pointRanges();
                const Vec ymin = toY(lo), ymax = toY(hi);
                return polygonFrom({&x, &ymin, &x, &ymax});
            }
            Vec yc(y1.size());
            for (size_t i = 0; i < yc.size(); ++i)
                yc[i] = 0.5 * (y1[i] + y2[i]);
            QPolygonF p = polygonFrom({&x1, &y1, &x1, &yc, &x2, &yc});
            if (n > 0)
                p << QPointF(x[n - 1], y[n - 1]);
            return p;
        }
        return {};
    }

    // Veusz brushExtFillPolygon()
    void fillPolygon(const SettingsGroup& fill, const QPolygonF& poly, bool ignoreHide) {
        QPainterPath path;
        path.addPolygon(clipPolygon(poly, m_clip));
        m_ctx.fillPath(m_out, fill, path, std::nullopt, ignoreHide);
    }

    // Veusz plotClippedPolyline(): clipped to the box grown by the pen
    void clippedPolyline(const QPolygonF& pts, const Stroke& pen) {
        const double lw = pen.width;
        const QRectF clip = m_clip.adjusted(-lw, -lw, lw, lw);
        for (const QPolygonF& part : clipPolyline(clip, pts)) {
            QPainterPath p;
            p.addPolygon(part);
            m_out.strokePath(p, pen);
        }
    }

    // Veusz fillPtsToEdge() and _drawBezierLine(): where the filling of
    // the line `pts` meets the edge, below its first and last points
    std::pair<QPointF, QPointF> fillEnds(const SettingsGroup& fill, const QPolygonF& pts) const {
        const QString to = settingString(fill, QStringLiteral("fillto"), QStringLiteral("top"));
        if (to == QLatin1String("top"))
            return {{pts.first().x(), m_posn.top()}, {pts.last().x(), m_posn.top()}};
        if (to == QLatin1String("bottom"))
            return {{pts.first().x(), m_posn.bottom()}, {pts.last().x(), m_posn.bottom()}};
        if (to == QLatin1String("left"))
            return {{m_posn.left(), pts.first().y()}, {m_posn.left(), pts.last().y()}};
        return {{m_posn.right(), pts.first().y()}, {m_posn.right(), pts.last().y()}};
    }

    // Veusz _drawPlotLine() and fillPtsToEdge()
    void drawPlotLine(const Vec& x, const Vec& y, const PlotData& xd, const PlotData& yd,
                      const QString& steps, const Vec* cvals = nullptr) {
        const QPolygonF pts = linePoints(x, y, xd, yd, steps);
        if (pts.size() < 2)
            return;
        const SettingsGroup& line = group(m_w, QStringLiteral("PlotLine"));
        const QString interp =
            settingString(line, QStringLiteral("interpType"), QStringLiteral("linear"));
        if (interp != QLatin1String("linear")) {
            drawBezierLine(pts, x, y, yd, interp);
            return;
        }
        for (const char* name : {"FillBelow", "FillAbove"}) {
            const SettingsGroup& fill = group(m_w, QLatin1String(name));
            if (settingBool(fill, QStringLiteral("hide")))
                continue;
            if (const Setting* to = fill.setting(QStringLiteral("toData")); to && !settingEmpty(to)) {
                fillBetween(fill, x, y, yd.data, *to, qstrcmp(name, "FillAbove") == 0);
                continue;
            }
            const auto [p1, p2] = fillEnds(fill, pts);
            QPolygonF poly;
            poly << p1 << pts << p2;
            fillPolygon(fill, poly, false);
        }
        if (!settingBool(line, QStringLiteral("hide")))
            if (const auto pen = m_ctx.stroke(line, true)) {
                const QString cmapname =
                    settingString(line, QStringLiteral("colorMap"), QStringLiteral("none"));
                if (cvals && cmapname != QLatin1String("none"))
                    coloredLine(x, y, *cvals, *pen, cmapname,
                                settingBool(line, QStringLiteral("colorMapInvert")));
                else
                    clippedPolyline(pts, *pen);
            }
    }

    // Veusz _drawBezierLine() and _getBezierLine(): the points joined by
    // Bezier curves, fitted to each part inside twice the clipping box,
    // filled to the edge as the line is. (Feusz: the Fill toData of plan
    // §8.4 joins the points straight; the line is not coloured by a
    // colour map.)
    void drawBezierLine(const QPolygonF& pts, const Vec& x, const Vec& y, const PlotData& yd,
                        const QString& interp) {
        const QRectF bigclip(m_clip.left() - m_clip.width() * 0.5,
                             m_clip.top() - m_clip.height() * 0.5, m_clip.width() * 2,
                             m_clip.height() * 2);
        QPainterPath path;
        for (const QPolygonF& part : clipPolyline(bigclip, pts))
            if (part.size() >= 2)
                addCubicsToPainterPath(path,
                                       interp == QLatin1String("tight-Bezier")
                                           ? bezierFitCubicTight(part, 0.5)
                                           : bezierFitCubicMulti(part, 0.1, int(part.size()) + 1));
        for (const char* name : {"FillBelow", "FillAbove"}) {
            const SettingsGroup& fill = group(m_w, QLatin1String(name));
            if (settingBool(fill, QStringLiteral("hide")))
                continue;
            if (const Setting* to = fill.setting(QStringLiteral("toData"));
                to && !settingEmpty(to)) {
                fillBetween(fill, x, y, yd.data, *to, qstrcmp(name, "FillAbove") == 0);
                continue;
            }
            const auto [p1, p2] = fillEnds(fill, pts);
            QPainterPath temp(path);
            temp.lineTo(p2);
            temp.lineTo(p1);
            m_ctx.fillPath(m_out, fill, temp, std::nullopt, false);
        }
        const SettingsGroup& line = group(m_w, QStringLiteral("PlotLine"));
        if (!settingBool(line, QStringLiteral("hide")))
            if (const auto pen = m_ctx.stroke(line, true))
                m_out.strokePath(path, *pen);
    }

    // (Feusz, plan §8.4; matplotlib fill_between(x, y, y2, where=...,
    // interpolate=True)) the area between the line and the values of
    // `to` at the same rows, where the line is above them (below them if
    // `whereBelow`), split where the two cross. The points are joined
    // straight.
    void fillBetween(const SettingsGroup& fill, const Vec& x, const Vec& y, const Vec& ydata,
                     const Setting& to, bool whereBelow) {
        bool unknown = false;
        const std::optional<PlotData> other = plotData(m_ctx.document(), &to, unknown);
        if (!other || unknown)
            return;
        const size_t n = std::min({x.size(), y.size(), ydata.size()});
        Vec y2(n, std::numeric_limits<double>::quiet_NaN());
        for (size_t i = 0; i < n; ++i)
            if (const size_t r = i < m_rows.size() ? m_rows[i] : i; r < other->data.size())
                y2[i] = other->data[r];
        const Vec y2plt = toY(y2);
        const auto valid = [&](size_t i) {
            return std::isfinite(x[i]) && std::isfinite(y[i]) && std::isfinite(y2plt[i]) &&
                   std::isfinite(ydata[i] - y2[i]);
        };
        const auto wanted = [&](size_t i) {
            return whereBelow ? ydata[i] <= y2[i] : ydata[i] >= y2[i];
        };
        QPolygonF line, base;
        const auto flush = [&] {
            if (line.size() >= 2) {
                QPolygonF poly = line;
                for (qsizetype k = base.size() - 1; k >= 0; --k)
                    poly << base[k];
                fillPolygon(fill, poly, false);
            }
            line.clear();
            base.clear();
        };
        for (size_t i = 0; i < n; ++i) {
            if (!valid(i)) {
                flush();
                continue;
            }
            if (wanted(i)) {
                line << QPointF(x[i], y[i]);
                base << QPointF(x[i], y2plt[i]);
            }
            if (i + 1 >= n || !valid(i + 1)) {
                flush();
                continue;
            }
            if (wanted(i) != wanted(i + 1)) {
                // where the straight segments cross (in plotter coordinates)
                const double e0 = y[i] - y2plt[i], e1 = y[i + 1] - y2plt[i + 1];
                const double t = e0 == e1 ? 0 : e0 / (e0 - e1);
                const QPointF cross(x[i] + t * (x[i + 1] - x[i]), y[i] + t * (y[i + 1] - y[i]));
                line << cross;
                base << cross;
                if (wanted(i))
                    flush();
            }
        }
        flush();
    }

    // (Feusz, plan §8.3) the line coloured by the Color dataset, as Veusz
    // colours 3D lines (PointPlotter3D.dataDrawLine(): PolyLine.setRGBs):
    // the segment from point i to i + 1 in the colour of value i. The
    // points are joined straight (no steps or Bezier curves).
    void coloredLine(const Vec& x, const Vec& y, const Vec& cvals, Stroke pen,
                     const QString& cmapname, bool invert) {
        const size_t n = std::min({x.size(), y.size(), cvals.size()});
        const std::vector<QColor> colors =
            dataColors(m_ctx, m_w, Vec(cvals.begin(), cvals.begin() + ptrdiff_t(n)), cmapname,
                       invert, (1 - pen.color.alphaF()) * 100);
        for (size_t i = 0; i + 1 < n; ++i) {
            if (!std::isfinite(x[i]) || !std::isfinite(y[i]) || !std::isfinite(x[i + 1]) ||
                !std::isfinite(y[i + 1]) || !std::isfinite(cvals[i]))
                continue;
            pen.color = colors[i];
            clippedPolyline(QPolygonF{QPointF(x[i], y[i]), QPointF(x[i + 1], y[i + 1])}, pen);
        }
    }

    // Veusz _plotErrors() and ErrorBarDraw
    void plotErrors(Vec xplt, Vec yplt, const PlotData& xd, const PlotData& yd,
                    const Vec* cvals = nullptr) {
        const QString style = settingString(m_s, QStringLiteral("errorStyle"), QStringLiteral("bar"));
        if (style == QLatin1String("none"))
            return;
        const int thin = std::max(1, int(settingNumber(m_s, QStringLiteral("errorthin"), 1)));
        std::optional<Vec> xmin, xmax, ymin, ymax;
        if (xd.hasErrors()) {
            const auto [lo, hi] = xd.pointRanges();
            xmin = toX(thinned(lo, thin));
            xmax = toX(thinned(hi, thin));
        }
        if (yd.hasErrors()) {
            const auto [lo, hi] = yd.pointRanges();
            ymin = toY(thinned(lo, thin));
            ymax = toY(thinned(hi, thin));
        }
        if (!xmin && !ymin)
            return;
        const Vec xs = thinned(xplt, thin), ys = thinned(yplt, thin);
        // ((Feusz, colour design §1) each point's bars in its colour, for
        // the styles drawn point by point)
        const SettingsGroup& el = group(m_w, QStringLiteral("ErrorBarLine"));
        const QString cmap = settingString(el, QStringLiteral("colorMap"), QStringLiteral("none"));
        const std::optional<Stroke> pen = m_ctx.stroke(el);
        if (cvals && pen && cmap != QLatin1String("none") &&
            !style.startsWith(QLatin1String("fill")) && !style.startsWith(QLatin1String("line"))) {
            const std::vector<QColor> colors =
                dataColors(m_ctx, m_w, thinned(*cvals, thin), cmap,
                           settingBool(el, QStringLiteral("colorMapInvert")),
                           (1 - pen->color.alphaF()) * 100);
            auto one = [](const std::optional<Vec>& v, size_t i) -> std::optional<Vec> {
                if (!v)
                    return std::nullopt;
                return Vec{i < v->size() ? (*v)[i] : std::nan("")};
            };
            const size_t n = std::min({xs.size(), ys.size(), colors.size()});
            for (size_t i = 0; i < n; ++i) {
                ErrorBarDraw draw(m_ctx, m_out, style, el, group(m_w, QStringLiteral("FillAbove")),
                                  group(m_w, QStringLiteral("FillBelow")),
                                  m_ctx.distance(m_s, QStringLiteral("markerSize")), m_clip);
                draw.setColor(colors[i]);
                draw.plot(one(xmin, i), one(xmax, i), one(ymin, i), one(ymax, i), {xs[i]}, {ys[i]});
            }
            return;
        }
        errorBars(style, xmin, xmax, ymin, ymax, xs, ys);
    }

    // Veusz ErrorBarDraw.plot()
    void errorBars(const QString& style, const std::optional<Vec>& xmin,
                   const std::optional<Vec>& xmax, const std::optional<Vec>& ymin,
                   const std::optional<Vec>& ymax, const Vec& xplt, const Vec& yplt) {
        ErrorBarDraw(m_ctx, m_out, style, group(m_w, QStringLiteral("ErrorBarLine")),
                     group(m_w, QStringLiteral("FillAbove")), group(m_w, QStringLiteral("FillBelow")),
                     m_ctx.distance(m_s, QStringLiteral("markerSize")), m_clip)
            .plot(xmin, xmax, ymin, ymax, xplt, yplt);
    }

public:
    // Veusz PointPlotter.drawKeySymbol(): fills, error bars, line and
    // marker in the box (x, y, width, height), clipped to it
    QString drawKeySymbol(double x, double y, double width, double height) {
        bool unknown = false;
        const auto xv = plotData(m_ctx.document(), m_s.setting(QStringLiteral("xData")), unknown);
        const auto yv = plotData(m_ctx.document(), m_s.setting(QStringLiteral("yData")), unknown);
        if (unknown)
            return QStringLiteral("key (of xy data needing Python)");
        bool xerrs = xv && !xv->data.empty() && xv->hasErrors();
        bool yerrs = yv && !yv->data.empty() && yv->hasErrors();
        QString style = settingString(m_s, QStringLiteral("errorStyle"), QStringLiteral("bar"));
        if (style == QLatin1String("linehorz") || style == QLatin1String("fillhorz") ||
            style == QLatin1String("linehorzbar")) {
            style.replace(QLatin1String("horz"), QLatin1String("vert"));
            std::swap(xerrs, yerrs);
        }
        const double yp = y + height / 2;
        const Vec xpts{x - width, x + width / 2, x + 2 * width};
        const Vec ypts{yp, yp, yp};
        m_clip = QRectF(QPointF(x, y), QPointF(x + width, y + height));
        QPainterPath clip;
        clip.addRect(m_clip);
        m_out.beginClip(clip);

        const SettingsGroup& below = group(m_w, QStringLiteral("FillBelow"));
        if (!settingBool(below, QStringLiteral("hide"))) {
            QPainterPath p;
            p.addRect(QRectF(QPointF(x, yp), QPointF(x + width, yp + height * 0.45)));
            m_ctx.fillPath(m_out, below, p);
        }
        const SettingsGroup& above = group(m_w, QStringLiteral("FillAbove"));
        if (!settingBool(above, QStringLiteral("hide"))) {
            QPainterPath p;
            p.moveTo(x, yp);
            p.lineTo(x + width, yp);
            p.lineTo(x + width, yp - height * 0.45);
            p.lineTo(x, yp - height * 0.45);
            p.closeSubpath();
            m_ctx.fillPath(m_out, above, p);
        }

        // (Veusz draws every error style here, with or without errors)
        const double errorsize = height * 0.4;
        Vec xneg = xpts, xpos = xpts, yneg = ypts, ypos = ypts;
        if (xerrs) {
            xneg = {x - width, x + width / 2 - errorsize, x + 2 * width};
            xpos = {x - width, x + width / 2 + errorsize, x + 2 * width};
        }
        if (yerrs) {
            yneg = Vec(3, yp - errorsize);
            ypos = Vec(3, yp + errorsize);
        }
        if (style != QLatin1String("none"))
            errorBars(style, xneg, xpos, yneg, ypos, xpts, ypts);

        const SettingsGroup& line = group(m_w, QStringLiteral("PlotLine"));
        if (!settingBool(line, QStringLiteral("hide")))
            if (const auto pen = m_ctx.stroke(line, true)) {
                QPainterPath p;
                p.moveTo(x, yp);
                p.lineTo(x + width, yp);
                m_out.strokePath(p, *pen);
            }
        m_clip = QRectF(-32767, -32767, 65534, 65534);
        m_markerNames.clear(); // (the key shows Marker)
        drawMarkers({x + width / 2}, {yp});
        m_out.endClip();
        return {};
    }

private:
    void drawMarkers(const Vec& x, const Vec& y, const Vec* cvals = nullptr,
                     const Vec* sizes = nullptr) {
        const int thin = std::max(1, int(settingNumber(m_s, QStringLiteral("thinfactor"), 1)));
        if (m_clipMode == QLatin1String("points")) {
            // the markers whole, of points inside the axes (plotMarkers
            // takes those up to a marker's size outside its box)
            QRectF inside = m_clip;
            if (const auto shape = markerShape(
                    settingString(m_s, QStringLiteral("marker"), QStringLiteral("circle")),
                    m_ctx.distance(m_s, QStringLiteral("markerSize")), 0)) {
                const QRectF box = shape->path.boundingRect();
                inside.adjust(-box.left(), -box.top(), -box.bottom(), -box.right());
            }
            m_out.endClip();
            drawPointMarkers(m_ctx, m_out, m_w, x, y, cvals, sizes, inside, thin,
                             m_markerNames.isEmpty() ? nullptr : &m_markerNames);
            QPainterPath clipPath;
            clipPath.addRect(m_clip);
            m_out.beginClip(clipPath);
            return;
        }
        drawPointMarkers(m_ctx, m_out, m_w, x, y, cvals, sizes, m_clip, thin,
                         m_markerNames.isEmpty() ? nullptr : &m_markerNames);
    }

    const Context& m_ctx;
    DisplayList& m_out;
    const Widget& m_w;
    const SettingsGroup& m_s;
    Axis* m_xa;
    Axis* m_ya;
    QRectF m_posn;
    QRectF m_clip;
    QString m_clipMode = QStringLiteral("axes");
    std::vector<size_t> m_rows; // the rows of the part being drawn
    QStringList m_allMarkers;   // (Feusz) the markers setting, for every row
    QStringList m_markerNames;  // ... for the rows of the part
};

} // namespace

// Veusz applyColorMap(cmap, 'linear', vals, 0, 1, trans) of the values
// scaled by the widget's Color group (min, max, scaling)
std::vector<QColor> dataColors(const Context& ctx, const Widget& w, const Vec& vals,
                               const QString& cmapname, bool invert, double transparency) {
    const SettingsGroup& c = group(w, QStringLiteral("Color"));
    const QString scaling = settingString(c, QStringLiteral("scaling"), QStringLiteral("linear"));
    const double cmin = settingNumber(c, QStringLiteral("min"), 0);
    const double cmax = settingNumber(c, QStringLiteral("max"), 1);
    warnLogLimits(ctx, w.path(), scaling, cmin, cmax);
    const ColorMap cmap =
        transparentColorMap(colorMap(ctx.document(), cmapname, invert), transparency);
    std::vector<QColor> colors;
    colors.reserve(vals.size());
    for (double v : vals)
        colors.push_back(colorOfFraction(
            applyScaling(applyScaling(v, scaling, cmin, cmax), QStringLiteral("linear"), 0, 1),
            cmap));
    return colors;
}

// Veusz PointPlotter.drawLabels(): the texts beside the points
void drawPointLabels(const Context& ctx, DisplayList& out, const Widget& w, const Vec& x,
                     const Vec& y, const QStringList& texts) {
    const SettingsGroup& s = w.settings();
    const SettingsGroup& lab = group(w, QStringLiteral("Label"));
    const double markersize = ctx.distance(s, QStringLiteral("markerSize"));
    const QString h = settingString(lab, QStringLiteral("posnHorz"), QStringLiteral("centre"));
    const QString v = settingString(lab, QStringLiteral("posnVert"), QStringLiteral("centre"));
    const int sh = h == QLatin1String("left") ? -1 : h == QLatin1String("right") ? 1 : 0;
    const int sv = v == QLatin1String("top") ? -1 : v == QLatin1String("bottom") ? 1 : 0;
    const double dx = markersize * 1.5 * sh, dy = markersize * 1.5 * sv;
    const Font font = ctx.font(lab);
    const QColor color = ctx.textColor(lab);
    const double angle = settingNumber(lab, QStringLiteral("angle"), 0);
    const size_t n = std::min({x.size(), y.size(), size_t(texts.size())});
    for (size_t i = 0; i < n; ++i)
        TextRenderer(ctx, font, color, x[i] + dx, y[i] + dy, texts[qsizetype(i)], -sh, sv,
                     angle)
            .render(out);
}

// Veusz plotMarkers() for a point plotter
void drawPointMarkers(const Context& ctx, DisplayList& out, const Widget& w, const Vec& x,
                      const Vec& y, const Vec* cvals, const Vec* sizes,
                      const std::optional<QRectF>& clip, int thin, const QStringList* names) {
    const SettingsGroup& s = w.settings();
    const SettingsGroup& ml = group(w, QStringLiteral("MarkerLine"));
    const SettingsGroup& mf = group(w, QStringLiteral("MarkerFill"));
    const bool lineHidden = settingBool(ml, QStringLiteral("hide"));
    const bool fillHidden = settingBool(mf, QStringLiteral("hide"));
    if (lineHidden && fillHidden)
        return;
    MarkerStyle style;
    style.name = settingString(s, QStringLiteral("marker"), QStringLiteral("circle"));
    style.size = ctx.distance(s, QStringLiteral("markerSize"));
    style.equalArea = settingBool(mf, QStringLiteral("newMarkerSizes"));
    setMarkerFill(ctx, style, mf);
    if (!lineHidden)
        style.stroke = ctx.stroke(ml, true);
    // colour points individually
    std::vector<QColor> colors;
    const QString cmapname =
        settingString(mf, QStringLiteral("colorMap"), QStringLiteral("grey"));
    const bool colored = cvals && !fillHidden && cmapname != QLatin1String("none");
    if (colored) {
        // (as transparent as the fill colour)
        QColor c = ctx.color(settingString(mf, QStringLiteral("color"), QStringLiteral("auto")));
        if (const double t = settingNumber(mf, QStringLiteral("transparency")); t > 0)
            c.setAlphaF((100 - t) / 100.0);
        colors =
            dataColors(ctx, w, thinned(*cvals, thin), cmapname,
                       settingBool(mf, QStringLiteral("colorMapInvert")), (1 - c.alphaF()) * 100);
    }
    // ((Feusz, colour design §1) the borders too, with their own map)
    std::vector<QColor> lineColors;
    const QString lineMap = settingString(ml, QStringLiteral("colorMap"), QStringLiteral("none"));
    const bool lineColored = cvals && style.stroke && lineMap != QLatin1String("none");
    if (lineColored)
        lineColors = dataColors(ctx, w, thinned(*cvals, thin), lineMap,
                                settingBool(ml, QStringLiteral("colorMapInvert")),
                                (1 - style.stroke->color.alphaF()) * 100);
    const Vec scales = sizes ? thinned(*sizes, thin) : Vec();
    const bool scaleLine = settingBool(ml, QStringLiteral("scaleLine"), true);
    const Vec xs = thinned(x, thin), ys = thinned(y, thin);
    if (!names || names->isEmpty()) {
        plotMarkers(out, xs, ys, style, clip, sizes ? &scales : nullptr, scaleLine,
                    colored ? &colors : nullptr, lineColored ? &lineColors : nullptr);
        return;
    }
    // (Feusz, plan §8.4) a marker for each point: the points drawn by
    // marker, in the order each marker first appears
    std::vector<std::pair<QString, std::vector<size_t>>> byName;
    for (size_t i = 0; i < xs.size(); ++i) {
        const qsizetype row = qsizetype(i) * thin;
        QString name = row < names->size() ? (*names)[row].trimmed() : QString();
        if (name.isEmpty() || (name != QLatin1String("none") && !markerShape(name, 1, 1)))
            name = style.name;
        auto it = std::find_if(byName.begin(), byName.end(),
                               [&](const auto& g) { return g.first == name; });
        if (it == byName.end())
            it = byName.insert(byName.end(), {name, {}});
        it->second.push_back(i);
    }
    for (const auto& [name, rows] : byName) {
        MarkerStyle st = style;
        st.name = name;
        Vec px, py, pscale;
        std::vector<QColor> pcolors, plines;
        for (size_t i : rows) {
            px.push_back(xs[i]);
            py.push_back(ys[i]);
            if (sizes && i < scales.size())
                pscale.push_back(scales[i]);
            if (colored && i < colors.size())
                pcolors.push_back(colors[i]);
            if (lineColored && i < lineColors.size())
                plines.push_back(lineColors[i]);
        }
        plotMarkers(out, px, py, st, clip, sizes ? &pscale : nullptr, scaleLine,
                    colored ? &pcolors : nullptr, lineColored ? &plines : nullptr);
    }
}

bool xyAxisLabels(const Context& ctx, const Widget& xy, bool horizontalAxis,
                  std::vector<std::pair<double, QString>>& out) {
    const SettingsGroup& s = xy.settings();
    const Setting* lst = s.setting(QStringLiteral("labels"));
    if (!lst || lst->value().toString().isEmpty())
        return true;
    const auto labels = datasetOrStrTexts(ctx, lst);
    if (!labels)
        return false;
    bool unknown = false;
    const Setting* xs = s.setting(QStringLiteral("xData"));
    const Setting* ys = s.setting(QStringLiteral("yData"));
    std::optional<PlotData> xv = plotData(ctx.document(), xs, unknown);
    std::optional<PlotData> yv = plotData(ctx.document(), ys, unknown);
    if (unknown)
        return false;
    auto indexes = [](size_t n) {
        PlotData d;
        for (size_t i = 0; i < n; ++i)
            d.data.push_back(double(i + 1));
        return d;
    };
    if (yv && !xv && settingEmpty(xs))
        xv = indexes(yv->data.size());
    else if (xv && !yv && settingEmpty(ys))
        yv = indexes(xv->data.size());
    if (!xv || !yv)
        return true;
    const Vec& p = horizontalAxis ? xv->data : yv->data;
    for (size_t i = 0; i < std::min(size_t(labels->size()), p.size()); ++i)
        out.emplace_back(p[i], (*labels)[qsizetype(i)]);
    return true;
}

QString drawXYKeySymbol(const Context& ctx, DisplayList& out, const Widget& xy, double x,
                        double y, double width, double height) {
    XYDrawer d(ctx, out, xy, nullptr, nullptr, QRectF(x, y, width, height));
    return d.drawKeySymbol(x, y, width, height);
}

QString drawXY(const Context& ctx, DisplayList& out, const Widget& xy, Axis& xaxis, Axis& yaxis,
               const QRectF& posn, PickSet* pick) {
    XYDrawer d(ctx, out, xy, &xaxis, &yaxis, posn);
    return d.draw(pick);
}

} // namespace feusz::render
