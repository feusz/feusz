// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/recorder.h"

#include <QPaintEngine>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>

#include <cmath>
#include <numbers>

namespace feusz::render {

std::optional<Stroke> strokeOfPen(const QPen& pen, const QTransform& transform,
                                  double devicePixel) {
    if (pen.style() == Qt::NoPen)
        return std::nullopt;
    Stroke s;
    s.color = pen.color();
    // Veusz svg_export strokeFillState(): width 0 is one device pixel
    double w = pen.widthF();
    if (w == 0)
        w = devicePixel;
    // (the SVG keeps the width inside the transform; a cosmetic pen is
    // not transformed)
    const double scale =
        pen.isCosmetic() ? 1.0 : std::sqrt(std::abs(transform.determinant()));
    s.width = w * scale;
    switch (pen.capStyle()) {
    case Qt::FlatCap:
        s.cap = Cap::Flat;
        break;
    case Qt::RoundCap:
        s.cap = Cap::Round;
        break;
    default:
        s.cap = Cap::Square;
        break;
    }
    switch (pen.joinStyle()) {
    case Qt::MiterJoin:
    case Qt::SvgMiterJoin:
        s.join = Join::Miter;
        break;
    case Qt::RoundJoin:
        s.join = Join::Round;
        break;
    default:
        s.join = Join::Bevel;
        break;
    }
    s.miterLimit = pen.miterLimit();
    // dash lengths are in pen widths (svg_export: scale*w*x)
    if (pen.style() != Qt::SolidLine)
        for (double d : pen.dashPattern())
            s.dashes.push_back(d * s.width);
    return s;
}

class RecordingEngine : public QPaintEngine {
public:
    RecordingEngine(DisplayList& out, double devicePixel)
        : QPaintEngine(QPaintEngine::AllFeatures), m_out(out), m_pixel(devicePixel) {}

    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    Type type() const override { return QPaintEngine::User; }

    void updateState(const QPaintEngineState& st) override {
        const DirtyFlags f = st.state();
        if (f & DirtyTransform)
            m_transform = st.transform();
        if (f & DirtyPen)
            m_pen = st.pen();
        if (f & DirtyBrush)
            m_brush = st.brush();
    }

    using QPaintEngine::drawEllipse;
    using QPaintEngine::drawLines;
    using QPaintEngine::drawPolygon;
    using QPaintEngine::drawRects;

    void drawPath(const QPainterPath& path) override { record(path, true); }

    void drawPolygon(const QPointF* points, int count, PolygonDrawMode mode) override {
        QPainterPath path;
        path.addPolygon(QPolygonF(QList<QPointF>(points, points + count)));
        if (mode == PolylineMode) {
            record(path, false);
            return;
        }
        // (not closed: as Veusz' SVG <polygon> is read back)
        path.setFillRule(mode == WindingMode ? Qt::WindingFill : Qt::OddEvenFill);
        record(path, true);
    }

    void drawLines(const QLineF* lines, int count) override {
        QPainterPath path;
        for (int i = 0; i < count; ++i) {
            path.moveTo(lines[i].p1());
            path.lineTo(lines[i].p2());
        }
        record(path, false);
    }

    void drawRects(const QRectF* rects, int count) override {
        QPainterPath path;
        for (int i = 0; i < count; ++i)
            path.addRect(rects[i]);
        record(path, true);
    }

    void drawEllipse(const QRectF& rect) override {
        QPainterPath path;
        path.addEllipse(rect);
        record(path, true);
    }

    void drawImage(const QRectF& r, const QImage& image, const QRectF& sr,
                   Qt::ImageConversionFlags) override {
        const QImage part = sr == QRectF(image.rect()) ? image : image.copy(sr.toAlignedRect());
        m_out.drawImage(part, m_transform.mapRect(r), state->renderHints() &
                                                          QPainter::SmoothPixmapTransform);
    }

    void drawPixmap(const QRectF& r, const QPixmap& pm, const QRectF& sr) override {
        drawImage(r, pm.toImage(), sr, Qt::AutoColor);
    }

private:
    void record(const QPainterPath& path, bool fillable) {
        std::optional<Fill> fill;
        if (fillable && m_brush.style() != Qt::NoBrush)
            fill = Fill{m_brush.color()};
        std::optional<Stroke> stroke = strokeOfPen(m_pen, m_transform, m_pixel);
        if (!fill && !stroke)
            return;
        m_out.drawPath(m_transform.map(path), fill, stroke);
    }

    DisplayList& m_out;
    double m_pixel;
    QTransform m_transform;
    QPen m_pen;
    QBrush m_brush;
};

DisplayListDevice::DisplayListDevice(DisplayList& out, QSizeF size, double devicePixel)
    : m_out(out), m_size(size), m_engine(std::make_unique<RecordingEngine>(out, devicePixel)) {}

DisplayListDevice::~DisplayListDevice() = default;

QPaintEngine* DisplayListDevice::paintEngine() const {
    return m_engine.get();
}

int DisplayListDevice::metric(PaintDeviceMetric metric) const {
    switch (metric) {
    case PdmWidth:
        return int(std::ceil(m_size.width()));
    case PdmHeight:
        return int(std::ceil(m_size.height()));
    case PdmWidthMM:
        return int(std::ceil(m_size.width() * 25.4 / 72));
    case PdmHeightMM:
        return int(std::ceil(m_size.height() * 25.4 / 72));
    case PdmNumColors:
        return 0x7fffffff;
    case PdmDepth:
        return 32;
    case PdmDpiX:
    case PdmDpiY:
    case PdmPhysicalDpiX:
    case PdmPhysicalDpiY:
        return 72;
    case PdmDevicePixelRatio:
        return 1;
    case PdmDevicePixelRatioScaled:
        return int(QPaintDevice::devicePixelRatioFScale());
    default:
        return QPaintDevice::metric(metric);
    }
}

void appendTransformed(DisplayList& out, const DisplayList& src, const QTransform& transform) {
    const double angle =
        std::atan2(transform.m12(), transform.m11()) * 180 / std::numbers::pi;
    const double scale = std::sqrt(std::abs(transform.determinant()));
    // (markers as a path each, transformed one by one)
    const DisplayList flat = src.expanded();
    for (const Item& item : flat.items()) {
        if (const auto* p = std::get_if<PathItem>(&item)) {
            PathItem q = *p;
            q.path = transform.map(p->path);
            if (q.fill && q.fill->gradient) // (Feusz: its box, with the path)
                q.fill->gradient->box = transform.mapRect(q.fill->gradient->box);
            if (q.stroke) {
                q.stroke->width *= scale;
                for (double& d : q.stroke->dashes)
                    d *= scale;
            }
            out.add(std::move(q));
        } else if (const auto* t = std::get_if<TextItem>(&item)) {
            TextItem u = *t;
            u.origin = transform.map(t->origin);
            u.angle += angle;
            out.add(std::move(u));
        } else if (const auto* i = std::get_if<ImageItem>(&item)) {
            ImageItem j = *i;
            j.target = transform.mapRect(i->target);
            out.add(std::move(j));
        } else if (const auto* c = std::get_if<ClipBegin>(&item)) {
            out.beginClip(transform.map(c->path));
        } else if (std::holds_alternative<ClipEnd>(item)) {
            out.endClip();
        }
    }
}

} // namespace feusz::render
