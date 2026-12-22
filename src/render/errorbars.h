// SPDX-License-Identifier: GPL-3.0-or-later
// Error bars in their Veusz styles (Veusz widgets/point.py ErrorBarDraw),
// for xy plots and histograms.
#pragma once

#include "render/displaylist.h"

#include <QColor>
#include <QRectF>
#include <QString>

#include <optional>
#include <vector>

namespace feusz {
class SettingsGroup;
}

namespace feusz::render {

class Context;

class ErrorBarDraw {
public:
    using Vec = std::vector<double>;

    // `style` is a Veusz ErrorStyle; `line` the ErrorBarLine settings,
    // `fillAbove` and `fillBelow` the fills of filled styles; bar ends are
    // `markersize` (times the line's endsize) long. Drawing is clipped to
    // `clip`.
    ErrorBarDraw(const Context& ctx, DisplayList& out, const QString& style,
                 const SettingsGroup& line, const SettingsGroup& fillAbove,
                 const SettingsGroup& fillBelow, double markersize, const QRectF& clip)
        : m_ctx(ctx), m_out(out), m_style(style), m_line(line), m_above(fillAbove),
          m_below(fillBelow), m_markersize(markersize), m_clip(clip) {}

    // Veusz ErrorBarDraw.plot(): the extents of the errors (page
    // coordinates; nullopt in a direction without errors) about the
    // points (xplt, yplt)
    void plot(const std::optional<Vec>& xmin, const std::optional<Vec>& xmax,
              const std::optional<Vec>& ymin, const std::optional<Vec>& ymax, const Vec& xplt,
              const Vec& yplt);
    // (Feusz) the lines in this colour rather than the line's
    void setColor(const QColor& c) { m_color = c; }

private:
    // Veusz plotLinesToPainter() with a clip grown by the pen width
    void lines(const Vec& x1, const Vec& y1, const Vec& x2, const Vec& y2);
    void strokePath(const QPainterPath& p);
    // Veusz brushExtFillPolygon()
    void fillPolygon(const SettingsGroup& fill, const QPolygonF& poly, bool ignoreHide);
    // Veusz plotClippedPolyline(): clipped to the box grown by the pen
    void clippedPolyline(const QPolygonF& pts, const Stroke& pen);

    const Context& m_ctx;
    DisplayList& m_out;
    QString m_style;
    const SettingsGroup& m_line;
    const SettingsGroup& m_above;
    const SettingsGroup& m_below;
    double m_markersize;
    QRectF m_clip;
    std::optional<Stroke> m_errPen;
    std::optional<QColor> m_color;
};

} // namespace feusz::render
