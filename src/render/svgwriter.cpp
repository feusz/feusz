// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/svgwriter.h"

#include <QBuffer>
#include <QXmlStreamWriter>

#include <cmath>

namespace feusz::render {

namespace {

// "%.4f" without trailing zeros (and without a trailing point)
void appendSvgNumber(QString& out, double v) {
    if (!std::isfinite(v)) {
        out += QLatin1Char('0');
        return;
    }
    // 1/10000 pt is far below anything visible, and keeps files small
    double r = std::round(v * 10000.0) / 10000.0;
    if (r == 0.0)
        r = 0.0; // no "-0"
    // (QString::number() ignores the C locale, which may use a comma)
    const QString text = QString::number(r, 'f', 4);
    qsizetype n = text.size();
    // (always has a point: trim its zeros, then the point itself)
    while (n > 0 && text[n - 1] == QLatin1Char('0'))
        --n;
    if (n > 0 && text[n - 1] == QLatin1Char('.'))
        --n;
    out += QStringView(text).first(n);
}

} // namespace

QString svgNumber(double v) {
    QString out;
    appendSvgNumber(out, v);
    return out;
}

QString svgPathData(const QPainterPath& path) {
    QString out;
    const int n = path.elementCount();
    out.reserve(n * 20);
    const auto word = [&](QLatin1Char c) {
        if (!out.isEmpty())
            out += QLatin1Char(' ');
        out += c;
    };
    const auto point = [&](double x, double y) {
        out += QLatin1Char(' ');
        appendSvgNumber(out, x);
        out += QLatin1Char(' ');
        appendSvgNumber(out, y);
    };
    int start = 0; // the element starting the current subpath
    for (int i = 0; i < n; ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        switch (e.type) {
        case QPainterPath::MoveToElement:
            start = i;
            word(QLatin1Char('M'));
            point(e.x, e.y);
            break;
        case QPainterPath::LineToElement:
            word(QLatin1Char('L'));
            point(e.x, e.y);
            break;
        case QPainterPath::CurveToElement: {
            word(QLatin1Char('C'));
            point(e.x, e.y);
            for (int k = 1; k <= 2 && i + 1 < n; ++k) {
                const QPainterPath::Element d = path.elementAt(++i);
                point(d.x, d.y);
            }
            break;
        }
        case QPainterPath::CurveToDataElement: // consumed above
            break;
        }
        // a closed subpath ends where it started: say so
        if (i + 1 < n ? path.elementAt(i + 1).type == QPainterPath::MoveToElement : true) {
            const QPainterPath::Element s = path.elementAt(start);
            const QPainterPath::Element last = path.elementAt(i);
            if (i > start && s.x == last.x && s.y == last.y)
                word(QLatin1Char('Z'));
        }
    }
    return out;
}

namespace {

QString colorName(const QColor& c) { return c.name(QColor::HexRgb); }

void colorAttrs(QXmlStreamWriter& w, const char* what, const QColor& c) {
    w.writeAttribute(QLatin1String(what), colorName(c));
    if (c.alpha() != 255)
        w.writeAttribute(QLatin1String(what) + QLatin1String("-opacity"), svgNumber(c.alphaF()));
}

void strokeAttrs(QXmlStreamWriter& w, const Stroke& s) {
    colorAttrs(w, "stroke", s.color);
    w.writeAttribute(QStringLiteral("stroke-width"), svgNumber(s.width));
    w.writeAttribute(QStringLiteral("stroke-linecap"), s.cap == Cap::Flat     ? QStringLiteral("butt")
                                                       : s.cap == Cap::Square ? QStringLiteral("square")
                                                                              : QStringLiteral("round"));
    w.writeAttribute(QStringLiteral("stroke-linejoin"),
                     s.join == Join::Miter   ? QStringLiteral("miter")
                     : s.join == Join::Bevel ? QStringLiteral("bevel")
                                             : QStringLiteral("round"));
    if (s.join == Join::Miter)
        w.writeAttribute(QStringLiteral("stroke-miterlimit"), svgNumber(s.miterLimit));
    if (!s.dashes.empty()) {
        QStringList d;
        for (double v : s.dashes)
            d << svgNumber(v);
        w.writeAttribute(QStringLiteral("stroke-dasharray"), d.join(QLatin1Char(' ')));
        if (s.dashOffset != 0)
            w.writeAttribute(QStringLiteral("stroke-dashoffset"), svgNumber(s.dashOffset));
    }
}

QString fillRule(const QPainterPath& p) {
    return p.fillRule() == Qt::OddEvenFill ? QStringLiteral("evenodd") : QStringLiteral("nonzero");
}

struct Writer {
    QXmlStreamWriter& w;
    int& clipId;

    void operator()(const PathItem& item) const {
        QString gradient;
        if (item.fill && item.fill->gradient) {
            // (a paint server, referred to by the path)
            const Gradient& g = *item.fill->gradient;
            const QRectF& b = g.box;
            gradient = QStringLiteral("grad%1").arg(++clipId);
            const bool radial = g.kind == Gradient::Kind::Radial;
            w.writeStartElement(radial ? QStringLiteral("radialGradient")
                                       : QStringLiteral("linearGradient"));
            w.writeAttribute(QStringLiteral("id"), gradient);
            w.writeAttribute(QStringLiteral("gradientUnits"), QStringLiteral("userSpaceOnUse"));
            if (radial) {
                w.writeAttribute(QStringLiteral("cx"), svgNumber(b.center().x()));
                w.writeAttribute(QStringLiteral("cy"), svgNumber(b.center().y()));
                w.writeAttribute(QStringLiteral("r"),
                                 svgNumber(std::max(b.width(), b.height()) / 2));
            } else {
                const bool vertical = g.kind == Gradient::Kind::Vertical;
                w.writeAttribute(QStringLiteral("x1"), svgNumber(b.left()));
                w.writeAttribute(QStringLiteral("y1"), svgNumber(b.top()));
                w.writeAttribute(QStringLiteral("x2"), svgNumber(vertical ? b.left() : b.right()));
                w.writeAttribute(QStringLiteral("y2"), svgNumber(vertical ? b.bottom() : b.top()));
            }
            const auto stop = [&](const char* offset, const QColor& c) {
                w.writeEmptyElement(QStringLiteral("stop"));
                w.writeAttribute(QStringLiteral("offset"), QLatin1String(offset));
                w.writeAttribute(QStringLiteral("stop-color"), colorName(c));
                if (c.alpha() != 255)
                    w.writeAttribute(QStringLiteral("stop-opacity"), svgNumber(c.alphaF()));
            };
            stop("0", item.fill->color);
            stop("1", g.color2);
            w.writeEndElement();
        }
        w.writeEmptyElement(QStringLiteral("path"));
        w.writeAttribute(QStringLiteral("d"), svgPathData(item.path));
        if (item.fill && !gradient.isEmpty()) {
            w.writeAttribute(QStringLiteral("fill"), QStringLiteral("url(#%1)").arg(gradient));
            w.writeAttribute(QStringLiteral("fill-rule"), fillRule(item.path));
        } else if (item.fill) {
            colorAttrs(w, "fill", item.fill->color);
            w.writeAttribute(QStringLiteral("fill-rule"), fillRule(item.path));
        } else {
            w.writeAttribute(QStringLiteral("fill"), QStringLiteral("none"));
        }
        if (item.stroke)
            strokeAttrs(w, *item.stroke);
    }
    void operator()(const MarkerItem& m) const {
        // (a path each, as the markers were before Feusz held them together)
        for (size_t i = 0; i < m.size(); ++i)
            if (const auto p = m.path(i))
                (*this)(*p);
    }
    void operator()(const TextItem& t) const {
        w.writeStartElement(QStringLiteral("text"));
        w.writeAttribute(QStringLiteral("x"), svgNumber(t.origin.x()));
        w.writeAttribute(QStringLiteral("y"), svgNumber(t.origin.y()));
        if (t.angle != 0)
            w.writeAttribute(QStringLiteral("transform"),
                             QStringLiteral("rotate(%1 %2 %3)")
                                 .arg(svgNumber(t.angle), svgNumber(t.origin.x()),
                                      svgNumber(t.origin.y())));
        w.writeAttribute(QStringLiteral("font-family"), t.family);
        w.writeAttribute(QStringLiteral("font-size"), svgNumber(t.size));
        if (t.bold)
            w.writeAttribute(QStringLiteral("font-weight"), QStringLiteral("bold"));
        if (t.italic)
            w.writeAttribute(QStringLiteral("font-style"), QStringLiteral("italic"));
        if (t.underline)
            w.writeAttribute(QStringLiteral("text-decoration"), QStringLiteral("underline"));
        colorAttrs(w, "fill", t.color);
        w.writeAttribute(QStringLiteral("xml:space"), QStringLiteral("preserve"));
        w.writeCharacters(t.text);
        w.writeEndElement();
    }
    void operator()(const ImageItem& item) const {
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        item.image.save(&buf, "PNG");
        w.writeEmptyElement(QStringLiteral("image"));
        w.writeAttribute(QStringLiteral("x"), svgNumber(item.target.x()));
        w.writeAttribute(QStringLiteral("y"), svgNumber(item.target.y()));
        w.writeAttribute(QStringLiteral("width"), svgNumber(item.target.width()));
        w.writeAttribute(QStringLiteral("height"), svgNumber(item.target.height()));
        w.writeAttribute(QStringLiteral("preserveAspectRatio"), QStringLiteral("none"));
        if (!item.smooth)
            w.writeAttribute(QStringLiteral("image-rendering"), QStringLiteral("pixelated"));
        w.writeAttribute(QStringLiteral("xlink:href"),
                         QStringLiteral("data:image/png;base64,") +
                             QString::fromLatin1(png.toBase64()));
    }
    void operator()(const ClipBegin& item) const {
        const QString id = QStringLiteral("clip%1").arg(++clipId);
        w.writeStartElement(QStringLiteral("defs"));
        w.writeStartElement(QStringLiteral("clipPath"));
        w.writeAttribute(QStringLiteral("id"), id);
        w.writeEmptyElement(QStringLiteral("path"));
        w.writeAttribute(QStringLiteral("d"), svgPathData(item.path));
        w.writeAttribute(QStringLiteral("clip-rule"), fillRule(item.path));
        w.writeEndElement();
        w.writeEndElement();
        w.writeStartElement(QStringLiteral("g"));
        w.writeAttribute(QStringLiteral("clip-path"), QStringLiteral("url(#%1)").arg(id));
    }
    void operator()(const ClipEnd&) const { w.writeEndElement(); }
};

} // namespace

QByteArray writeSvg(const DisplayList& list, const SvgOptions& options) {
    QByteArray out;
    QXmlStreamWriter w(&out);
    w.setAutoFormatting(true);
    w.setAutoFormattingIndent(1);
    w.writeStartDocument();
    w.writeStartElement(QStringLiteral("svg"));
    w.writeDefaultNamespace(QStringLiteral("http://www.w3.org/2000/svg"));
    w.writeNamespace(QStringLiteral("http://www.w3.org/1999/xlink"), QStringLiteral("xlink"));
    w.writeAttribute(QStringLiteral("version"), QStringLiteral("1.1"));
    const QSizeF size = list.pageSize();
    w.writeAttribute(QStringLiteral("width"), svgNumber(size.width()) + QStringLiteral("pt"));
    w.writeAttribute(QStringLiteral("height"), svgNumber(size.height()) + QStringLiteral("pt"));
    w.writeAttribute(QStringLiteral("viewBox"), QStringLiteral("0 0 %1 %2")
                                                    .arg(svgNumber(size.width()),
                                                         svgNumber(size.height())));
    if (!options.title.isEmpty())
        w.writeTextElement(QStringLiteral("title"), options.title);
    int clipId = 0;
    int depth = 0;
    for (const Item& item : list.items()) {
        if (std::holds_alternative<ClipBegin>(item))
            ++depth;
        else if (std::holds_alternative<ClipEnd>(item))
            --depth;
        std::visit(Writer{w, clipId}, item);
    }
    for (; depth > 0; --depth)
        w.writeEndElement();
    w.writeEndElement();
    w.writeEndDocument();
    return out;
}

} // namespace feusz::render
