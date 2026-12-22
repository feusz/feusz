// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/colorbar.h"

#include "render/axis.h"
#include "render/image.h"
#include "render/style.h"
#include "render/text.h"

#include "core/setting.h"
#include "core/expression.h"
#include "core/widget.h"

#include <QPainterPath>

#include <map>

namespace feusz::render {

namespace {

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

} // namespace

const Widget* colorbarTarget(const Widget& colorbar) {
    const QString name = settingString(colorbar.settings(), QStringLiteral("widgetName"));
    const auto widgets = widgetChoices(
        colorbar, {QStringLiteral("image"), QStringLiteral("xy"), QStringLiteral("nonorthpoint")});
    const auto it = widgets.find(name);
    return it == widgets.end() ? nullptr : it->second;
}

QString drawColorBar(const Context& ctx, DisplayList& out, const Widget& colorbar, Axis& axis,
                     const QRectF& parent) {
    const SettingsGroup& s = colorbar.settings();

    // the colour map first, so that nothing is drawn if Feusz cannot
    // know it
    const Widget* target = colorbarTarget(colorbar);
    std::optional<ColorbarParameters> params;
    if (target) {
        QString why;
        // ((Feusz, dataset hierarchy H3) the target's data in its scope)
        const ExpressionWidgetScope scope(*target);
        params = colorbarParameters(ctx, *target, why);
        if (!params)
            return why;
    }

    const double fontheight = ctx.metrics().height(ctx.font(group(colorbar, QStringLiteral("Label"))));
    const bool horz = axis.horizontal();
    auto isAuto = [&](const QString& name) {
        return settingString(s, name, QStringLiteral("Auto")) == QLatin1String("Auto");
    };
    double x1 = parent.left(), y1 = parent.top(), x2 = parent.right(), y2 = parent.bottom();
    // (Feusz, Veusz #617) an Auto length may span the graph's side
    const bool full = settingBool(s, QStringLiteral("fullLength"));
    const double endgap = full ? 0 : fontheight;
    const double totalwidth = !isAuto(QStringLiteral("width")) ? ctx.distance(s, QStringLiteral("width"))
                              : horz ? x2 - x1 - 2 * endgap
                                     : fontheight;
    const double totalheight = !isAuto(QStringLiteral("height"))
                                   ? ctx.distance(s, QStringLiteral("height"))
                               : horz ? fontheight
                                      : y2 - y1 - 2 * endgap;

    // (gaps from the graph's edges: across the bar a text height, and
    // along it `endgap`)
    const double hgap = horz ? endgap : fontheight, vgap = horz ? fontheight : endgap;
    const QString h = settingString(s, QStringLiteral("horzPosn"), QStringLiteral("right"));
    if (h == QLatin1String("left")) {
        x1 += hgap;
        x2 = x1 + totalwidth;
    } else if (h == QLatin1String("right")) {
        x2 -= hgap;
        x1 = x2 - totalwidth;
    } else if (h == QLatin1String("centre")) {
        const double delta = (x2 - x1 - totalwidth) / 2.;
        x1 += delta;
        x2 -= delta;
    } else if (h == QLatin1String("manual")) {
        x1 += (x2 - x1) * settingNumber(s, QStringLiteral("horzManual"), 0);
        x2 = x1 + totalwidth;
    }
    const QString v = settingString(s, QStringLiteral("vertPosn"), QStringLiteral("bottom"));
    if (v == QLatin1String("top")) {
        y1 += vgap;
        y2 = y1 + totalheight;
    } else if (v == QLatin1String("bottom")) {
        y2 -= vgap;
        y1 = y2 - totalheight;
    } else if (v == QLatin1String("centre")) {
        const double delta = (y2 - y1 - totalheight) / 2.;
        y1 += delta;
        y2 -= delta;
    } else if (v == QLatin1String("manual")) {
        y1 += (y2 - y1) * settingNumber(s, QStringLiteral("vertManual"), 0);
        y2 = y1 + totalheight;
    }
    const QRectF bounds(QPointF(x1, y1), QPointF(x2, y2));
    axis.updateLocation(bounds);

    const ColorbarParameters p = params.value_or(ColorbarParameters{});
    axis.setLog(p.scaling == QLatin1String("log"));
    axis.setAutoRange(std::array<double, 2>{p.min, p.max});
    axis.computePlottedRange();

    const double minpix = axis.toPlotter(p.min), maxpix = axis.toPlotter(p.max);
    if (params) {
        // Veusz makeColorbarImage(): 128 steps from min to max (a log
        // scale shows a linear map on a log axis)
        constexpr int barsize = 128;
        std::vector<double> vals;
        for (int i = 0; i < barsize; ++i)
            vals.push_back(double(i) / (barsize - 1.0) * (p.max - p.min) + p.min);
        std::vector<std::vector<double>> rows;
        if (horz)
            rows.push_back(vals);
        else
            for (double val : vals)
                rows.push_back({val});
        const QString scaling = p.scaling == QLatin1String("log") ? QStringLiteral("linear") : p.scaling;
        QImage img = applyColorMap(ctx, p.colorMap, p.invert, scaling, rows, p.min, p.max,
                                   p.transparency);
        QRectF r, rclip;
        if (horz) {
            r = QRectF(QPointF(minpix, y1), QPointF(maxpix, y2));
            rclip = QRectF(QPointF(axis.parr1(), y1), QPointF(axis.parr2(), y2));
        } else {
            r = QRectF(QPointF(x1, maxpix), QPointF(x2, minpix));
            rclip = QRectF(QPointF(x1, axis.parr1()), QPointF(x2, axis.parr2()));
        }
        // (a reversed axis draws the image mirrored)
        if (r.width() < 0 || r.height() < 0) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            img = img.flipped((r.width() < 0 ? Qt::Horizontal : Qt::Orientations()) |
                              (r.height() < 0 ? Qt::Vertical : Qt::Orientations()));
#else
            img = img.mirrored(r.width() < 0, r.height() < 0);
#endif
        }
        QPainterPath clip;
        clip.addRect(rclip.normalized() & bounds);
        out.beginClip(clip);
        out.drawImage(img, r.normalized(), false);
        out.endClip();
    }

    if (const std::optional<Stroke> border = ctx.stroke(group(colorbar, QStringLiteral("Border")))) {
        QPainterPath path;
        path.addRect(bounds);
        out.strokePath(path, *border);
    }

    axis.draw(out, bounds, std::nullopt);
    return {};
}

} // namespace feusz::render
