// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/textlabel.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/numberformat.h"
#include "render/plotters.h"
#include "render/style.h"
#include "render/text.h"

#include <QPainterPath>

#include <cmath>
#include <optional>

namespace feusz::render {

namespace {

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

int alignHorz(const QString& a) {
    return a == QLatin1String("centre") ? 0 : a == QLatin1String("right") ? 1 : -1;
}
int alignVert(const QString& a) {
    return a == QLatin1String("centre") ? 0 : a == QLatin1String("top") ? 1 : -1;
}

} // namespace

QString drawLabel(const Context& ctx, DisplayList& out, const Widget& w, const QRectF& posn,
                  Axis* xa, Axis* ya, std::vector<LabelBox>* boxes) {
    const SettingsGroup& s = w.settings();
    const SettingsGroup& text = group(w, QStringLiteral("Text"));
    if (settingBool(text, QStringLiteral("hide")))
        return {};
    const auto texts = datasetOrStrTexts(ctx, s.setting(QStringLiteral("label")));
    if (!texts)
        return QStringLiteral("label (text needs Python)");
    for (const QString& t : *texts)
        if (t.contains(QLatin1String("%{{")) && !canExpandTextExpressions())
            return QStringLiteral("label (with an expression)");

    // Veusz FreePlotter._getPlotterCoords()
    bool unknown = false;
    const auto xd = plotData(ctx.document(), s.setting(QStringLiteral("xPos")), unknown);
    const auto yd = plotData(ctx.document(), s.setting(QStringLiteral("yPos")), unknown);
    if (unknown)
        return QStringLiteral("label (position needs Python)");
    if (!xd || !yd)
        return {};
    std::vector<double> xp, yp;
    // Veusz isnotdataset: only positions given as numbers can be dragged;
    // and (in Feusz) only on axes that are linear or log
    const auto literal = [&](const char* name) {
        const Setting* st = s.setting(QLatin1String(name));
        return st && st->value().typeId() != QMetaType::QString;
    };
    LabelBox box;
    box.path = w.path();
    box.posn = posn;
    bool movable = boxes && literal("xPos") && literal("yPos");
    if (settingString(s, QStringLiteral("positioning"), QStringLiteral("relative")) ==
        QLatin1String("axes")) {
        if (!xa || !ya)
            return {};
        xa->updateLocation(posn);
        ya->updateLocation(posn);
        xp = xa->dataToPlotter(xd->data);
        yp = ya->dataToPlotter(yd->data);
        movable = movable && box.setAxes(*xa, *ya);
    } else {
        for (double x : xd->data)
            xp.push_back(posn.left() + posn.width() * x);
        for (double y : yd->data)
            yp.push_back(posn.bottom() - posn.height() * y);
    }
    if (texts->isEmpty())
        return {};

    const bool clip = settingBool(s, QStringLiteral("clip"));
    if (clip) {
        QPainterPath c;
        c.addRect(posn);
        out.beginClip(c);
    }
    const SettingsGroup& border = group(w, QStringLiteral("Border"));
    const SettingsGroup& background = group(w, QStringLiteral("Background"));
    const bool borderOrFill = !settingBool(border, QStringLiteral("hide")) ||
                              !settingBool(background, QStringLiteral("hide"));
    const Font font = ctx.font(text);
    const QColor color = ctx.textColor(text);
    const double margin = ctx.distance(s, QStringLiteral("margin"));
    const int ah = alignHorz(settingString(s, QStringLiteral("alignHorz"), QStringLiteral("left")));
    const int av =
        alignVert(settingString(s, QStringLiteral("alignVert"), QStringLiteral("bottom")));
    const double angle = settingNumber(s, QStringLiteral("angle"), 0);
    const size_t n = std::min(xp.size(), yp.size());
    for (size_t i = 0; i < n; ++i) {
        double dx = 0, dy = 0;
        if (borderOrFill) {
            dx = -ah * margin;
            dy = av * margin;
        }
        TextRenderer r(ctx, font, color, xp[i] + dx, yp[i] + dy,
                       (*texts)[qsizetype(i % size_t(texts->size()))], ah, av, angle);
        if (borderOrFill) {
            const auto b = r.bounds();
            QPainterPath path;
            path.addRect(QRectF(QPointF(b[0] - margin, b[1] - margin),
                                QPointF(b[2] + margin, b[3] + margin)));
            ctx.fillPath(out, background, path, ctx.stroke(border));
        }
        r.render(out);
        if (movable && std::isfinite(xp[i]) && std::isfinite(yp[i])) {
            // Veusz tbounds: the text, with the margin round a border
            const auto b = r.bounds();
            const double m = borderOrFill ? margin : 0;
            box.index = int(i);
            box.bounds = QRectF(QPointF(b[0] - m, b[1] - m), QPointF(b[2] + m, b[3] + m));
            box.cross = QPointF(xp[i], yp[i]);
            boxes->push_back(box);
        }
    }
    if (clip)
        out.endClip();
    return {};
}

} // namespace feusz::render
