// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/vectorfield.h"

#include "render/axis.h"
#include "render/data2d.h"
#include "render/markers.h"
#include "render/style.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/expression.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <vector>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

} // namespace

bool vectorFieldRange(const Document& doc, const Widget& field, const QString& dep, bool logAxis,
                      std::array<double, 2>& range) {
    bool unknown = false;
    for (const char* name : {"data1", "data2"}) {
        const auto d = data2D(doc, field.settings().setting(QLatin1String(name)), unknown);
        if (!d)
            continue;
        const auto rangeOf = logAxis ? positiveRange : edgeRange;
        const auto [lo, hi] = dep == QLatin1String("sx") ? rangeOf(d->xAxis(), d->columnCount())
                                                         : rangeOf(d->yAxis(), d->rowCount());
        if (dep == QLatin1String("sx") || dep == QLatin1String("sy")) {
            range[0] = std::min(range[0], lo);
            range[1] = std::max(range[1], hi);
        }
    }
    return !unknown;
}

QString drawVectorField(const Context& ctx, DisplayList& out, const Widget& field, Axis& xa,
                        Axis& ya, const QRectF& posn) {
    const SettingsGroup& s = field.settings();
    const Document& doc = ctx.document();
    bool unknown = false;
    const auto data1 = data2D(doc, s.setting(QStringLiteral("data1")), unknown);
    const auto data2 = data2D(doc, s.setting(QStringLiteral("data2")), unknown);
    if (unknown)
        return QStringLiteral("vectorfield (data needs Python)");
    if (!data1 || !data2)
        return {};

    const QString front = settingString(s, QStringLiteral("arrowfront"), QStringLiteral("none"));
    const QString back = settingString(s, QStringLiteral("arrowback"), QStringLiteral("none"));
    const bool arrows = front != QLatin1String("none") || back != QLatin1String("none");
    const SettingsGroup& lineGroup = group(field, QStringLiteral("Line"));
    const std::optional<Stroke> pen = ctx.stroke(lineGroup);
    // Veusz makeQBrushWHide(); with the line hidden, the arrows are
    // filled without outlines
    MarkerStyle fillStyle;
    setMarkerFill(ctx, fillStyle, group(field, QStringLiteral("Fill")));

    // Veusz clipAxesBounds()
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    const QRectF clip(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));

    const double baselength = std::max(ctx.distance(s, QStringLiteral("baselength")), 1e-6);
    const qsizetype xw = std::min(data1->columnCount(), data2->columnCount());
    const qsizetype yw = std::min(data1->rowCount(), data2->rowCount());
    Vec xc = pixelCentres(data1->xAxis(), data1->columnCount());
    Vec yc = pixelCentres(data1->yAxis(), data1->rowCount());
    if (qsizetype(xc.size()) < xw || qsizetype(yc.size()) < yw)
        return {};
    Vec xs, ys, dx, dy;
    const bool polar = settingString(s, QStringLiteral("mode")) == QLatin1String("polar");
    for (qsizetype j = 0; j < yw; ++j)
        for (qsizetype i = 0; i < xw; ++i) {
            xs.push_back(xc[size_t(i)]);
            ys.push_back(yc[size_t(j)]);
            const double v1 = data1->rows()[size_t(j)][size_t(i)];
            const double v2 = data2->rows()[size_t(j)][size_t(i)];
            if (polar) {
                const double r = v1 * baselength;
                dx.push_back(r * std::cos(v2));
                dy.push_back(r * std::sin(v2));
            } else {
                dx.push_back(v1 * baselength);
                dy.push_back(v2 * baselength);
            }
        }
    const Vec xp = xa.dataToPlotter(xs), yp = ya.dataToPlotter(ys);

    const double rotate = settingNumber(s, QStringLiteral("rotate"), 0);
    if (rotate != 0.) {
        const double angle = -rotate / 180 * std::numbers::pi;
        for (size_t k = 0; k < dx.size(); ++k) {
            const double rx = dx[k] * std::cos(angle) - dy[k] * std::sin(angle);
            const double ry = dx[k] * std::sin(angle) + dy[k] * std::cos(angle);
            dx[k] = rx;
            dy[k] = ry;
        }
    }
    const bool reflectx = settingBool(s, QStringLiteral("reflectx"));
    const bool reflecty = settingBool(s, QStringLiteral("reflecty"));

    QPainterPath clipPath;
    clipPath.addRect(clip);
    out.beginClip(clipPath);
    if (!arrows) {
        if (pen) {
            Vec x1, y1, x2, y2;
            for (size_t k = 0; k < dx.size(); ++k) {
                const double ddx = reflectx ? -dx[k] : dx[k];
                const double ddy = reflecty ? -dy[k] : dy[k];
                x1.push_back(xp[k] - ddx);
                x2.push_back(xp[k] + ddx);
                y1.push_back(yp[k] + ddy);
                y2.push_back(yp[k] - ddy);
            }
            plotLines(out, x1, y1, x2, y2, *pen, clip);
        }
    } else {
        const double arrowsize = ctx.distance(s, QStringLiteral("arrowsize"));
        const bool scalearrow = settingBool(s, QStringLiteral("scalearrow"), true);
        for (size_t k = 0; k < dx.size(); ++k) {
            const double ddx = reflectx ? -dx[k] : dx[k];
            const double ddy = reflecty ? -dy[k] : dy[k];
            const double angle = 180 - std::atan2(ddy, ddx) * (180. / std::numbers::pi);
            const double length = std::sqrt(ddx * ddx + ddy * ddy) * 2;
            const double size = scalearrow ? (arrowsize / baselength / 2) * length : arrowsize;
            if (length != 0.)
                plotLineArrow(out, xp[k] + ddx, yp[k] - ddy, length, angle, size, front, back, pen,
                              fillStyle.fill, fillStyle.patternFill);
        }
    }
    out.endClip();
    return {};
}

void drawVectorFieldKeySymbol(const Context& ctx, DisplayList& out, const Widget& field, double x,
                              double y, double width, double height) {
    const SettingsGroup& s = field.settings();
    const std::optional<Stroke> pen = ctx.stroke(group(field, QStringLiteral("Line")));
    MarkerStyle fillStyle;
    setMarkerFill(ctx, fillStyle, group(field, QStringLiteral("Fill")));
    plotLineArrow(out, x + width, y + height * 0.5, width, 180, height * 0.25,
                  settingString(s, QStringLiteral("arrowfront"), QStringLiteral("none")),
                  settingString(s, QStringLiteral("arrowback"), QStringLiteral("none")), pen,
                  fillStyle.fill, fillStyle.patternFill);
}

} // namespace feusz::render
