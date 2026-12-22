// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/errorbars.h"

#include "render/clip.h"
#include "render/markers.h"
#include "render/style.h"

#include "core/setting.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>

namespace feusz::render {

namespace {

using Vec = ErrorBarDraw::Vec;

Vec offset(const Vec& v, double d) {
    Vec o = v;
    for (double& x : o)
        x += d;
    return o;
}

Vec reversed(const Vec& v) { return Vec(v.rbegin(), v.rend()); }

} // namespace

void ErrorBarDraw::lines(const Vec& x1, const Vec& y1, const Vec& x2, const Vec& y2) {
    if (m_errPen)
        plotLines(m_out, x1, y1, x2, y2, *m_errPen, m_clip);
}

void ErrorBarDraw::strokePath(const QPainterPath& p) {
    if (m_errPen && !p.isEmpty())
        m_out.strokePath(p, *m_errPen);
}

void ErrorBarDraw::fillPolygon(const SettingsGroup& fill, const QPolygonF& poly, bool ignoreHide) {
    QPainterPath path;
    path.addPolygon(clipPolygon(poly, m_clip));
    m_ctx.fillPath(m_out, fill, path, std::nullopt, ignoreHide);
}

void ErrorBarDraw::clippedPolyline(const QPolygonF& pts, const Stroke& pen) {
    const double lw = pen.width;
    const QRectF clip = m_clip.adjusted(-lw, -lw, lw, lw);
    for (const QPolygonF& part : clipPolyline(clip, pts)) {
        QPainterPath p;
        p.addPolygon(part);
        m_out.strokePath(p, pen);
    }
}

void ErrorBarDraw::plot(const std::optional<Vec>& xmin, const std::optional<Vec>& xmax,
                        const std::optional<Vec>& ymin, const std::optional<Vec>& ymax,
                        const Vec& xplt, const Vec& yplt) {
    const QString& style = m_style;
    const SettingsGroup& el = m_line;
    m_errPen = m_ctx.stroke(el);
    if (m_errPen)
        m_errPen->cap = Cap::Flat;
    if (m_errPen && m_color)
        m_errPen->color = *m_color;
    const bool hideVert = settingBool(el, QStringLiteral("hideVert"));
    const bool hideHorz = settingBool(el, QStringLiteral("hideHorz"));
    const bool vert = ymin && !hideVert;
    const bool horz = xmin && !hideHorz;
    const double markersize = m_markersize;
    const double size = markersize * settingNumber(el, QStringLiteral("endsize"), 1);
    const SettingsGroup& above = m_above;
    const SettingsGroup& below = m_below;
    const bool all = xmin && ymin;

    auto bar = [&] {
        if (vert)
            lines(xplt, *ymin, xplt, *ymax);
        if (horz)
            lines(*xmin, yplt, *xmax, yplt);
    };
    auto barHi = [&] {
        if (vert)
            lines(xplt, yplt, xplt, *ymax);
        if (horz)
            lines(xplt, yplt, *xmax, yplt);
    };
    auto barLo = [&] {
        if (vert)
            lines(xplt, yplt, xplt, *ymin);
        if (horz)
            lines(xplt, yplt, *xmin, yplt);
    };
    auto ends = [&](bool lo, bool hi) {
        if (vert) {
            const Vec a = offset(xplt, -size), b = offset(xplt, size);
            if (lo)
                lines(a, *ymin, b, *ymin);
            if (hi)
                lines(a, *ymax, b, *ymax);
        }
        if (horz) {
            const Vec a = offset(yplt, -size), b = offset(yplt, size);
            if (lo)
                lines(*xmin, a, *xmin, b);
            if (hi)
                lines(*xmax, a, *xmax, b);
        }
    };
    auto box = [&] {
        if (!all || !m_errPen)
            return;
        const double lw = m_errPen->width;
        const QRectF clip = m_clip.adjusted(-lw, -lw, lw, lw);
        const size_t n = std::min({xmin->size(), xmax->size(), ymin->size(), ymax->size()});
        for (size_t i = 0; i < n; ++i) {
            const QRectF r(QPointF((*xmin)[i], (*ymin)[i]), QPointF((*xmax)[i], (*ymax)[i]));
            if (clip.intersects(r)) {
                QPainterPath p;
                p.addRect(clip.intersected(r));
                m_out.strokePath(p, *m_errPen);
            }
        }
    };
    auto boxFilled = [&] {
        if (!all)
            return;
        if (!settingBool(below, QStringLiteral("hideerror"))) {
            QPainterPath p;
            addPolygonsToPath(p, {&*xmin, &*ymin, &*xmin, &yplt, &*xmax, &yplt, &*xmax, &*ymin}, m_clip);
            m_ctx.fillPath(m_out, below, p, std::nullopt, true);
        }
        if (!settingBool(above, QStringLiteral("hideerror"))) {
            QPainterPath p;
            addPolygonsToPath(p, {&*xmin, &yplt, &*xmax, &yplt, &*xmax, &*ymax, &*xmin, &*ymax}, m_clip);
            m_ctx.fillPath(m_out, above, p, std::nullopt, true);
        }
    };
    auto diamond = [&] {
        if (!all)
            return;
        const double pw = m_errPen ? m_errPen->width * 2 : 0.8 * 2;
        const QRectF clip(QPointF(m_clip.left() - pw, m_clip.top() - pw),
                          QPointF(m_clip.right() + pw, m_clip.bottom() + pw));
        QPainterPath p;
        addPolygonsToPath(p, {&*xmin, &yplt, &xplt, &*ymax, &*xmax, &yplt, &xplt, &*ymin}, clip);
        strokePath(p);
    };
    auto diamondFilled = [&] {
        if (!all)
            return;
        if (!settingBool(below, QStringLiteral("hideerror"))) {
            QPainterPath p;
            addPolygonsToPath(p, {&*xmin, &yplt, &xplt, &*ymin, &*xmax, &yplt}, m_clip);
            m_ctx.fillPath(m_out, below, p, std::nullopt, true);
        }
        if (!settingBool(above, QStringLiteral("hideerror"))) {
            QPainterPath p;
            addPolygonsToPath(p, {&*xmin, &yplt, &xplt, &*ymax, &*xmax, &yplt}, m_clip);
            m_ctx.fillPath(m_out, above, p, std::nullopt, true);
        }
    };
    auto arc = [](QPainterPath& p, double cx, double cy, double rx, double ry, double start) {
        p.arcTo(QRectF(cx - rx, cy - ry, rx * 2, ry * 2), start, 90);
    };
    auto curve = [&] {
        if (!all)
            return;
        const size_t n = std::min({xplt.size(), yplt.size(), xmin->size(), ymin->size(),
                                   xmax->size(), ymax->size()});
        for (size_t i = 0; i < n; ++i) {
            const double xp = xplt[i], yp = yplt[i], xmn = (*xmin)[i], ymn = (*ymin)[i],
                         xmx = (*xmax)[i], ymx = (*ymax)[i];
            QPainterPath p;
            p.moveTo(xp + (xmx - xp), yp);
            arc(p, xp, yp, xmx - xp, yp - ymx, 0);
            arc(p, xp, yp, xp - xmn, yp - ymx, 90);
            arc(p, xp, yp, xp - xmn, ymn - yp, 180);
            arc(p, xp, yp, xmx - xp, ymn - yp, 270);
            strokePath(p);
        }
    };
    auto curveFilled = [&] {
        if (!all)
            return;
        const size_t n = std::min({xplt.size(), yplt.size(), xmin->size(), ymin->size(),
                                   xmax->size(), ymax->size()});
        for (size_t i = 0; i < n; ++i) {
            const double xp = xplt[i], yp = yplt[i], xmn = (*xmin)[i], ymn = (*ymin)[i],
                         xmx = (*xmax)[i], ymx = (*ymax)[i];
            if (!settingBool(above, QStringLiteral("hideerror"))) {
                QPainterPath p;
                p.moveTo(xp + (xmx - xp), yp);
                arc(p, xp, yp, xmx - xp, yp - ymx, 0);
                arc(p, xp, yp, xp - xmn, yp - ymx, 90);
                m_ctx.fillPath(m_out, above, p, std::nullopt, true);
            }
            if (!settingBool(below, QStringLiteral("hideerror"))) {
                QPainterPath p;
                p.moveTo(xp + (xp - xmn), yp);
                arc(p, xp, yp, xp - xmn, ymn - yp, 180);
                arc(p, xp, yp, xmx - xp, ymn - yp, 270);
                m_ctx.fillPath(m_out, below, p, std::nullopt, true);
            }
        }
    };
    auto filled = [&] {
        QPolygonF ptsabove, ptsbelow;
        bool shown = false;
        const bool lo = !style.endsWith(QLatin1String("hi"));
        const bool hi = !style.endsWith(QLatin1String("lo"));
        if (style.contains(QLatin1String("vert")) && vert) {
            shown = true;
            if (lo)
                ptsbelow = polygonFrom({&xplt, &*ymin});
            if (hi)
                ptsabove = polygonFrom({&xplt, &*ymax});
        } else if (style.contains(QLatin1String("horz")) && horz) {
            shown = true;
            if (lo)
                ptsbelow = polygonFrom({&*xmin, &yplt});
            if (hi)
                ptsabove = polygonFrom({&*xmax, &yplt});
        }
        if (style.contains(QLatin1String("fill")) && shown) {
            const Vec rx = reversed(xplt), ry = reversed(yplt);
            const QPolygonF back = polygonFrom({&rx, &ry});
            if (!settingBool(below, QStringLiteral("hideerror")) && !ptsbelow.isEmpty())
                fillPolygon(below, ptsbelow + back, true);
            if (!settingBool(above, QStringLiteral("hideerror")) && !ptsabove.isEmpty())
                fillPolygon(above, ptsabove + back, true);
        }
        if (m_errPen) {
            if (!ptsabove.isEmpty())
                clippedPolyline(ptsabove, *m_errPen);
            if (!ptsbelow.isEmpty())
                clippedPolyline(ptsbelow, *m_errPen);
        }
    };

    // Veusz ErrorBarDraw.error_functions
    const QString& s = style;
    if (s == QLatin1String("bar")) {
        bar();
    } else if (s == QLatin1String("bardiamond")) {
        bar();
        diamond();
    } else if (s == QLatin1String("barcurve")) {
        bar();
        curve();
    } else if (s == QLatin1String("barbox")) {
        bar();
        box();
    } else if (s == QLatin1String("barends")) {
        bar();
        ends(true, true);
    } else if (s == QLatin1String("box")) {
        box();
    } else if (s == QLatin1String("boxfill")) {
        boxFilled();
        box();
    } else if (s == QLatin1String("diamond")) {
        diamond();
    } else if (s == QLatin1String("diamondfill")) {
        diamond();
        diamondFilled();
    } else if (s == QLatin1String("curve")) {
        curve();
    } else if (s == QLatin1String("curvefill")) {
        curveFilled();
        curve();
    } else if (s == QLatin1String("linehorzbar") || s == QLatin1String("linevertbar")) {
        bar();
        filled();
    } else if (s == QLatin1String("barhi")) {
        barHi();
    } else if (s == QLatin1String("barlo")) {
        barLo();
    } else if (s == QLatin1String("barendshi")) {
        barHi();
        ends(false, true);
    } else if (s == QLatin1String("barendslo")) {
        barLo();
        ends(true, false);
    } else if (s.startsWith(QLatin1String("fill")) || s.startsWith(QLatin1String("line"))) {
        filled();
    }
}

} // namespace feusz::render
