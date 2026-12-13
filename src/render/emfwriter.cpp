// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/emfwriter.h"

#include "render/text.h"
#include "render/export.h"

#include <QFontMetricsF>
#include <QImage>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace feusz::render {

namespace {

// [MS-EMF] record types
enum : uint32_t {
    EMR_HEADER = 1,
    EMR_POLYBEZIERTO = 5,
    EMR_POLYLINETO = 6,
    EMR_EOF = 14,
    EMR_SETBKMODE = 18,
    EMR_SETPOLYFILLMODE = 19,
    EMR_SETSTRETCHBLTMODE = 21,
    EMR_MOVETOEX = 27,
    EMR_SAVEDC = 33,
    EMR_RESTOREDC = 34,
    EMR_SELECTOBJECT = 37,
    EMR_CREATEBRUSHINDIRECT = 39,
    EMR_DELETEOBJECT = 40,
    EMR_SETMITERLIMIT = 58,
    EMR_BEGINPATH = 59,
    EMR_ENDPATH = 60,
    EMR_CLOSEFIGURE = 61,
    EMR_FILLPATH = 62,
    EMR_STROKEANDFILLPATH = 63,
    EMR_STROKEPATH = 64,
    EMR_SELECTCLIPPATH = 67,
    EMR_STRETCHDIBITS = 81,
    EMR_EXTCREATEPEN = 95,
    EMR_ALPHABLEND = 114,
};

constexpr double kUnits = 100; // per pt: a reference device of 7200 dpi
constexpr uint32_t kNullBrush = 0x80000005, kNullPen = 0x80000008;
constexpr uint32_t kPen = 1, kBrush = 2; // object table indices

class Records {
public:
    QByteArray data;
    uint32_t count = 0;

    // a record: its type, then (once ended) its size
    void begin(uint32_t type) {
        m_start = data.size();
        u32(type);
        u32(0);
    }
    void end() {
        while ((data.size() - m_start) % 4)
            data.append('\0');
        put(m_start + 4, uint32_t(data.size() - m_start));
        ++count;
    }
    void simple(uint32_t type, std::initializer_list<uint32_t> values = {}) {
        begin(type);
        for (uint32_t v : values)
            u32(v);
        end();
    }
    void u32(uint32_t v) {
        char b[4] = {char(v & 0xff), char((v >> 8) & 0xff), char((v >> 16) & 0xff),
                     char((v >> 24) & 0xff)};
        data.append(b, 4);
    }
    void i32(int32_t v) { u32(uint32_t(v)); }
    void u16(uint16_t v) { data.append(char(v & 0xff)).append(char(v >> 8)); }
    void f32(float v) {
        uint32_t u;
        std::memcpy(&u, &v, 4);
        u32(u);
    }
    void put(qsizetype at, uint32_t v) {
        for (int i = 0; i < 4; ++i)
            data[at + i] = char((v >> (8 * i)) & 0xff);
    }
    void rect(const QRect& r) {
        i32(r.left());
        i32(r.top());
        i32(r.right());
        i32(r.bottom());
    }

private:
    qsizetype m_start = 0;
};

int32_t unit(double pt) {
    const double v = std::round(pt * kUnits);
    return int32_t(std::clamp(v, -1.0e9, 1.0e9));
}

QPoint units(const QPointF& p) {
    return {unit(p.x()), unit(p.y())};
}

QRect unitRect(const QRectF& r) {
    return QRect(units(r.topLeft()), units(r.bottomRight()));
}

uint32_t colorRef(const QColor& c) {
    return uint32_t(c.red()) | (uint32_t(c.green()) << 8) | (uint32_t(c.blue()) << 16);
}

struct Writer {
    Records& r;

    // Veusz EMFPaintEngine._createPath()
    void path(const QPainterPath& path) {
        r.simple(EMR_BEGINPATH);
        const int n = path.elementCount();
        int start = 0;
        for (int i = 0; i < n; ++i) {
            const QPainterPath::Element e = path.elementAt(i);
            if (e.type == QPainterPath::MoveToElement) {
                start = i;
                const QPoint p = units(e);
                r.begin(EMR_MOVETOEX);
                r.i32(p.x());
                r.i32(p.y());
                r.end();
            } else {
                // a run of lines, or of curves, as one record
                const bool curve = e.type == QPainterPath::CurveToElement;
                std::vector<QPoint> pts;
                int j = i;
                for (; j < n; ++j) {
                    const QPainterPath::Element f = path.elementAt(j);
                    if (curve ? f.type == QPainterPath::LineToElement ||
                                    f.type == QPainterPath::MoveToElement
                              : f.type != QPainterPath::LineToElement)
                        break;
                    pts.push_back(units(f));
                }
                i = j - 1;
                QRect bounds;
                for (const QPoint& p : pts)
                    bounds |= QRect(p, p);
                r.begin(curve ? EMR_POLYBEZIERTO : EMR_POLYLINETO);
                r.rect(bounds);
                r.u32(uint32_t(pts.size()));
                for (const QPoint& p : pts) {
                    r.i32(p.x());
                    r.i32(p.y());
                }
                r.end();
            }
            // a subpath ending where it began is closed
            if (i + 1 >= n || path.elementAt(i + 1).type == QPainterPath::MoveToElement) {
                const QPainterPath::Element s = path.elementAt(start);
                const QPainterPath::Element last = path.elementAt(i);
                if (i > start && s.x == last.x && s.y == last.y)
                    r.simple(EMR_CLOSEFIGURE);
            }
        }
        r.simple(EMR_ENDPATH);
    }

    void brush(const QColor& c) {
        r.simple(EMR_CREATEBRUSHINDIRECT, {kBrush, 0 /* BS_SOLID */, colorRef(c), 0});
        r.simple(EMR_SELECTOBJECT, {kBrush});
    }
    void dropBrush() {
        r.simple(EMR_SELECTOBJECT, {kNullBrush});
        r.simple(EMR_DELETEOBJECT, {kBrush});
    }

    // Veusz EMFPaintEngine._updatePen()
    void pen(const Stroke& s) {
        std::vector<uint32_t> dashes;
        for (double d : s.dashes)
            dashes.push_back(uint32_t(std::max(1, unit(d))));
        if (dashes.size() % 2) // (as SVG repeats an odd list)
            dashes.insert(dashes.end(), dashes.begin(), dashes.end());
        const uint32_t style = 0x00010000 /* PS_GEOMETRIC */ |
                               (dashes.empty() ? 0u : 7u /* PS_USERSTYLE */) |
                               (s.cap == Cap::Flat     ? 0x200u
                                : s.cap == Cap::Square ? 0x100u
                                                       : 0u) |
                               (s.join == Join::Miter   ? 0x2000u
                                : s.join == Join::Bevel ? 0x1000u
                                                        : 0u);
        if (s.join == Join::Miter)
            r.simple(EMR_SETMITERLIMIT, {uint32_t(std::max(1.0, std::round(s.miterLimit)))});
        r.begin(EMR_EXTCREATEPEN);
        for (uint32_t v : {kPen, 0u, 0u, 0u, 0u, style, uint32_t(std::max(1, unit(s.width))),
                           0u /* BS_SOLID */, colorRef(s.color), 0u, uint32_t(dashes.size())})
            r.u32(v);
        for (uint32_t d : dashes)
            r.u32(d);
        r.end();
        r.simple(EMR_SELECTOBJECT, {kPen});
    }
    void dropPen() {
        r.simple(EMR_SELECTOBJECT, {kNullPen});
        r.simple(EMR_DELETEOBJECT, {kPen});
    }

    void draw(uint32_t type, const QRectF& bounds) {
        r.begin(type);
        r.rect(unitRect(bounds));
        r.end();
    }

    void operator()(const PathItem& item) {
        const bool fill = item.fill && item.fill->color.alpha() > 0;
        const bool stroke = item.stroke && item.stroke->color.alpha() > 0;
        if ((!fill && !stroke) || item.path.isEmpty())
            return;
        if (fill) {
            r.simple(EMR_SETPOLYFILLMODE,
                     {item.path.fillRule() == Qt::OddEvenFill ? 1u /* ALTERNATE */
                                                              : 2u /* WINDING */});
            brush(item.fill->color);
        }
        if (stroke)
            pen(*item.stroke);
        path(item.path);
        draw(fill && stroke ? EMR_STROKEANDFILLPATH
             : fill         ? EMR_FILLPATH
                            : EMR_STROKEPATH,
             item.path.controlPointRect());
        if (fill)
            dropBrush();
        if (stroke)
            dropPen();
    }

    // Veusz EMFPaintEngine.drawTextItem(): the glyphs' outlines, filled
    void operator()(const TextItem& t) {
        if (t.text.isEmpty() || t.color.alpha() == 0)
            return;
        // (outlines at a size of 1000 px, scaled to the font's in points)
        QFont font = toQFont(Font{t.family, t.size, t.bold, t.italic, false, t.style});
        constexpr int kPixels = 1000;
        font.setPixelSize(kPixels);
        QPainterPath glyphs;
        glyphs.setFillRule(Qt::WindingFill);
        glyphs.addText(QPointF(0, 0), font, t.text);
        if (t.underline) {
            const QFontMetricsF fm(font);
            const double w = std::max(1.0, fm.lineWidth());
            glyphs.addRect(QRectF(0, fm.underlinePos(), fm.horizontalAdvance(t.text), w));
        }
        QTransform tr;
        tr.translate(t.origin.x(), t.origin.y());
        tr.rotate(t.angle);
        tr.scale(t.size / kPixels, t.size / kPixels);
        (*this)(PathItem{tr.map(glyphs), Fill{t.color}, std::nullopt});
    }

    // Veusz EMFPaintEngine.drawPixmap() (BitmapOut: StretchDIBits); with
    // transparency, AlphaBlend
    void operator()(const ImageItem& item) {
        if (item.image.isNull() || item.target.isEmpty())
            return;
        const bool alpha = item.image.hasAlphaChannel();
        const QImage img = item.image.convertToFormat(alpha ? QImage::Format_ARGB32_Premultiplied
                                                            : QImage::Format_RGB32);
        const int w = img.width(), h = img.height();
        const QRect dest = unitRect(item.target);
        r.simple(EMR_SETSTRETCHBLTMODE, {item.smooth ? 4u /* HALFTONE */ : 3u /* COLORONCOLOR */});
        const uint32_t fixed = alpha ? 108 : 80;
        const uint32_t bmiSize = 40, bitsSize = uint32_t(w) * uint32_t(h) * 4;
        r.begin(alpha ? EMR_ALPHABLEND : EMR_STRETCHDIBITS);
        r.rect(dest);
        if (alpha) {
            for (int32_t v : {dest.x(), dest.y(), dest.width(), dest.height()})
                r.i32(v);
            r.u32(0x01ff0000); // AC_SRC_OVER, constant alpha 255, AC_SRC_ALPHA
            r.i32(0);
            r.i32(0);
            for (float v : {1.f, 0.f, 0.f, 1.f, 0.f, 0.f})
                r.f32(v);
            r.u32(0); // background
            r.u32(0); // DIB_RGB_COLORS
            for (uint32_t v : {fixed, bmiSize, fixed + bmiSize, bitsSize})
                r.u32(v);
            r.i32(w);
            r.i32(h);
        } else {
            for (int32_t v : {dest.x(), dest.y(), 0, 0, w, h})
                r.i32(v);
            for (uint32_t v : {fixed, bmiSize, fixed + bmiSize, bitsSize})
                r.u32(v);
            r.u32(0);          // DIB_RGB_COLORS
            r.u32(0x00cc0020); // SRCCOPY
            r.i32(dest.width());
            r.i32(dest.height());
        }
        // BITMAPINFOHEADER: 32 bits, bottom-up rows
        for (uint32_t v : {40u, uint32_t(w), uint32_t(h)})
            r.u32(v);
        r.u16(1);
        r.u16(32);
        for (uint32_t v : {0u, bitsSize, 0u, 0u, 0u, 0u})
            r.u32(v);
        for (int y = h - 1; y >= 0; --y) {
            // (little-endian ARGB32 is B, G, R, A in memory, as a DIB's)
            const auto* line = reinterpret_cast<const uint32_t*>(img.constScanLine(y));
            for (int x = 0; x < w; ++x)
                r.u32(line[x]);
        }
        r.end();
    }

    // Veusz EMFPaintEngine._updateClipPath(), within the clips around
    void operator()(const ClipBegin& item) {
        r.simple(EMR_SAVEDC);
        r.simple(EMR_SETPOLYFILLMODE,
                 {item.path.fillRule() == Qt::OddEvenFill ? 1u /* ALTERNATE */ : 2u /* WINDING */});
        path(item.path);
        r.simple(EMR_SELECTCLIPPATH, {1u /* RGN_AND */});
    }
    void operator()(const ClipEnd&) { r.simple(EMR_RESTOREDC, {uint32_t(-1)}); }
    // (writeEmf() expands markers into paths first)
    void operator()(const MarkerItem&) {}
};

} // namespace

QByteArray writeEmf(const DisplayList& list, const EmfOptions& options) {
    // (markers held together: written as a path each)
    if (std::any_of(list.items().begin(), list.items().end(),
                    [](const Item& i) { return std::holds_alternative<MarkerItem>(i); }))
        return writeEmf(list.expanded(), options);
    // Classic GDI path records cannot represent partial opacity or
    // gradient stops. Composite in drawing order before encoding the DIB.
    const auto translucent = [](const QColor& c) { return c.alpha() > 0 && c.alpha() < 255; };
    for (const Item& item : list.items()) {
        const auto* path = std::get_if<PathItem>(&item);
        const auto* text = std::get_if<TextItem>(&item);
        if ((path && ((path->fill && (path->fill->gradient || translucent(path->fill->color))) ||
                      (path->stroke && translucent(path->stroke->color)))) ||
            (text && translucent(text->color))) {
            const QImage image = renderImage(list, 300, Qt::transparent);
            if (image.isNull())
                return {};
            DisplayList flat(list.pageSize());
            flat.drawImage(image, QRectF(QPointF(), list.pageSize()), true);
            return writeEmf(flat, options);
        }
    }
    Records r;
    const QSizeF size = list.pageSize();
    const int32_t w = std::max(1, unit(size.width())), h = std::max(1, unit(size.height()));
    QString description = QStringLiteral("Feusz") + QChar(0) + options.title + QChar(0) + QChar(0);
    if (description.size() % 2)
        description += QChar(0);
    // EMR_HEADER (with its extensions 1 and 2)
    r.begin(EMR_HEADER);
    r.rect(QRect(QPoint(0, 0), QPoint(w - 1, h - 1)));
    // (the frame in 1/100 mm)
    r.rect(QRect(QPoint(0, 0), QPoint(int(std::lround(size.width() * 2540 / 72)) - 1,
                                      int(std::lround(size.height() * 2540 / 72)) - 1)));
    r.u32(0x464D4520); // " EMF"
    r.u32(0x10000);
    r.u32(0); // bytes: below
    r.u32(0); // records: below
    r.u16(3); // handles: the table's (unused) 0, a pen and a brush
    r.u16(0);
    r.u32(uint32_t(description.size()));
    r.u32(108);
    r.u32(0);
    // the reference device: 254 mm square at 7200 dpi
    for (uint32_t v : {72000u, 72000u, 254u, 254u, 0u, 0u, 0u, 254000u, 254000u})
        r.u32(v);
    for (QChar c : description)
        r.u16(c.unicode());
    r.end();
    r.simple(EMR_SETBKMODE, {1u /* TRANSPARENT */});
    r.simple(EMR_SELECTOBJECT, {kNullPen});
    r.simple(EMR_SELECTOBJECT, {kNullBrush});
    Writer writer{r};
    int depth = 0;
    for (const Item& item : list.items()) {
        if (std::holds_alternative<ClipBegin>(item))
            ++depth;
        else if (std::holds_alternative<ClipEnd>(item))
            --depth;
        std::visit(writer, item);
    }
    for (; depth > 0; --depth)
        writer(ClipEnd{});
    r.simple(EMR_EOF, {0u, 16u, 20u});
    r.put(48, uint32_t(r.data.size()));
    r.put(52, r.count);
    return r.data;
}

} // namespace feusz::render
