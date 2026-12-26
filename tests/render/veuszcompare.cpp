// SPDX-License-Identifier: GPL-3.0-or-later
#include "veuszcompare.h"

#include "render/clip.h"

#include <QHash>
#include <QRegularExpression>
#include <QTransform>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <optional>

namespace feusz::render::test {

namespace {

constexpr double kPxToPt = 72.0 / 90.0;

QString asciiRefs(const QString& text) {
    QString out;
    for (const char32_t c : text.toUcs4()) {
        if (c < 128)
            out += QChar(char16_t(c));
        else
            out += QStringLiteral("&#%1;").arg(quint32(c));
    }
    return out;
}

// subpaths of a path, as the points of its elements
std::vector<std::vector<QPointF>> subpaths(const QPainterPath& path) {
    std::vector<std::vector<QPointF>> out;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        if (e.type == QPainterPath::MoveToElement || out.empty())
            out.emplace_back();
        out.back().push_back(QPointF(e.x, e.y));
    }
    // a lone moveTo draws nothing
    std::erase_if(out, [](const auto& s) { return s.size() < 2; });
    return out;
}

// Straight lines are compared clipped to the box of the clip region they
// are drawn in (hatching and grid lines run beyond it; only the visible
// part matters). `clip` is in points.
void addPathUnits(std::vector<Unit>& out, const QPainterPath& path, const QTransform& t,
                  const QColor* fill, const QColor* stroke, double width,
                  const std::optional<QRectF>& clip = std::nullopt) {
    for (auto sub : subpaths(t.map(path))) {
        bool open[2] = {false, false};
        // a fill of a single line has no area: nothing is drawn (Veusz
        // draws lines while a brush is set, as for arrows)
        const bool filled = fill && fill->alpha() > 0 && sub.size() > 2;
        if (clip && sub.size() == 2) {
            // (a stroke within half its width of the clip is still seen)
            const double m = 0.05 + (stroke ? width / 2 : 0);
            const QRectF box = clip->adjusted(-m, -m, m, m);
            const QPointF a = sub[0], b = sub[1];
            if (!clipLine(box, sub[0], sub[1]))
                continue;
            open[0] = sub[0] != a;
            open[1] = sub[1] != b;
        }
        if (filled) {
            Unit u;
            u.kind = Unit::Fill;
            u.color = *fill;
            u.points = sub;
            out.push_back(std::move(u));
        }
        if (stroke && stroke->alpha() > 0) {
            Unit u;
            u.kind = Unit::Stroke;
            u.color = *stroke;
            u.width = width;
            u.points = sub;
            u.openEnd[0] = open[0];
            u.openEnd[1] = open[1];
            out.push_back(std::move(u));
        }
    }
}

// --------------------------------------------------------------------------
// Veusz' SVG

struct Style {
    QColor fill = Qt::black; // SVG defaults
    bool hasFill = true;
    QColor stroke;
    bool hasStroke = false;
    double strokeWidth = 1; // px
    QTransform transform;
    std::optional<QRectF> clip; // points
};

void applyStyle(Style& s, const QXmlStreamAttributes& a) {
    if (a.hasAttribute(QStringLiteral("fill"))) {
        const QString f = a.value(QStringLiteral("fill")).toString();
        s.hasFill = f != QLatin1String("none");
        if (s.hasFill)
            s.fill = QColor(f);
    }
    if (a.hasAttribute(QStringLiteral("fill-opacity")))
        s.fill.setAlphaF(a.value(QStringLiteral("fill-opacity")).toDouble());
    if (a.hasAttribute(QStringLiteral("stroke"))) {
        const QString f = a.value(QStringLiteral("stroke")).toString();
        s.hasStroke = f != QLatin1String("none");
        if (s.hasStroke)
            s.stroke = QColor(f);
    }
    if (a.hasAttribute(QStringLiteral("stroke-opacity")))
        s.stroke.setAlphaF(a.value(QStringLiteral("stroke-opacity")).toDouble());
    if (a.hasAttribute(QStringLiteral("stroke-width")))
        s.strokeWidth = a.value(QStringLiteral("stroke-width")).toDouble();
    if (a.hasAttribute(QStringLiteral("transform"))) {
        static const QRegularExpression num(
            QStringLiteral(R"([-+]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][-+]?[0-9]+)?)"));
        const QString t = a.value(QStringLiteral("transform")).toString();
        std::vector<double> v;
        for (auto it = num.globalMatch(t); it.hasNext();)
            v.push_back(it.next().captured().toDouble());
        QTransform local;
        if (t.startsWith(QLatin1String("translate")) && v.size() == 2)
            local.translate(v[0], v[1]);
        else if (t.startsWith(QLatin1String("matrix")) && v.size() == 6)
            local = QTransform(v[0], v[1], v[2], v[3], v[4], v[5]);
        s.transform = local * s.transform;
    }
}

QPainterPath parsePathData(const QString& d) {
    static const QRegularExpression tok(
        QStringLiteral(R"([MmLlCcZz]|[-+]?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?)"));
    QStringList toks;
    for (auto it = tok.globalMatch(d); it.hasNext();)
        toks << it.next().captured();
    QPainterPath p;
    QPointF cur;
    QChar cmd;
    qsizetype i = 0;
    auto num = [&] { return i < toks.size() ? toks[i++].toDouble() : 0.0; };
    while (i < toks.size()) {
        if (toks[i][0].isLetter())
            cmd = toks[i++][0];
        const bool rel = cmd.isLower();
        const QPointF base = rel ? cur : QPointF();
        switch (cmd.toLower().unicode()) {
        case 'm': {
            const double x = num(), y = num();
            cur = base + QPointF(x, y);
            p.moveTo(cur);
            cmd = rel ? QLatin1Char('l') : QLatin1Char('L');
            break;
        }
        case 'l': {
            const double x = num(), y = num();
            cur = base + QPointF(x, y);
            p.lineTo(cur);
            break;
        }
        case 'c': {
            const double x1 = num(), y1 = num(), x2 = num(), y2 = num(), x = num(), y = num();
            p.cubicTo(base + QPointF(x1, y1), base + QPointF(x2, y2), base + QPointF(x, y));
            cur = base + QPointF(x, y);
            break;
        }
        case 'z':
            p.closeSubpath();
            cur = p.currentPosition();
            break;
        default:
            ++i;
        }
    }
    return p;
}

} // namespace

// Veusz' self-test output does not escape the contents of its text
// elements (e.g. "<<file>>" in label_functions): escapes them as XML
static QByteArray escapeTextContents(const QByteArray& svg) {
    static const QRegularExpression text(QStringLiteral("(<text[^>]*>)(.*?)(</text>)"));
    QString s = QString::fromUtf8(svg);
    QString out;
    qsizetype last = 0;
    for (auto it = text.globalMatch(s); it.hasNext();) {
        const auto m = it.next();
        QString body = m.captured(2);
        if (!body.contains(QLatin1Char('<')) && !body.contains(QLatin1Char('>')))
            continue;
        body.replace(QLatin1Char('<'), QStringLiteral("&lt;"))
            .replace(QLatin1Char('>'), QStringLiteral("&gt;"));
        out += s.mid(last, m.capturedStart(2) - last) + body;
        last = m.capturedEnd(2);
    }
    if (last == 0)
        return svg;
    out += s.mid(last);
    return out.toUtf8();
}

std::vector<Unit> veuszUnits(const QByteArray& rawSvg, QString* error) {
    const QByteArray svg = escapeTextContents(rawSvg);
    std::vector<Unit> out;
    QHash<QString, QPainterPath> ids, clips;
    QString clipId;
    std::vector<Style> stack{Style{}};
    int defsDepth = 0;
    QXmlStreamReader r(svg);
    const QTransform toPt = QTransform::fromScale(kPxToPt, kPxToPt);
    while (!r.atEnd()) {
        const auto tt = r.readNext();
        if (tt == QXmlStreamReader::EndElement) {
            if (r.name() == QLatin1String("defs") || r.name() == QLatin1String("clipPath"))
                --defsDepth;
            stack.pop_back();
            continue;
        }
        if (tt != QXmlStreamReader::StartElement)
            continue;
        const auto name = r.name();
        const QXmlStreamAttributes a = r.attributes();
        Style s = stack.back();
        applyStyle(s, a);
        if (a.hasAttribute(QStringLiteral("clip-path"))) {
            const QString ref = a.value(QStringLiteral("clip-path")).toString().mid(5).chopped(1);
            const QRectF box = (s.transform * toPt).mapRect(clips.value(ref).boundingRect());
            s.clip = s.clip ? s.clip->intersected(box) : box;
        }
        if (name == QLatin1String("clipPath"))
            clipId = a.value(QStringLiteral("id")).toString();
        stack.push_back(s);
        if (name == QLatin1String("defs") || name == QLatin1String("clipPath")) {
            ++defsDepth;
            continue;
        }
        if (defsDepth > 0) {
            if (name == QLatin1String("path") && !clipId.isEmpty())
                clips[clipId].addPath(parsePathData(a.value(QStringLiteral("d")).toString()));
            continue;
        }
        const QTransform t = s.transform * toPt;
        const QColor* fill = s.hasFill ? &s.fill : nullptr;
        const QColor* stroke = s.hasStroke ? &s.stroke : nullptr;
        // (a stroke width is scaled by the transform it is drawn in, as
        // Veusz' scaled markers are)
        const double width =
            s.strokeWidth * kPxToPt * std::sqrt(std::abs(s.transform.determinant()));
        if (name == QLatin1String("path")) {
            const QPainterPath p = parsePathData(a.value(QStringLiteral("d")).toString());
            if (a.hasAttribute(QStringLiteral("id")))
                ids.insert(a.value(QStringLiteral("id")).toString(), p);
            addPathUnits(out, p, t, fill, stroke, width, s.clip);
        } else if (name == QLatin1String("use")) {
            const QString ref = a.value(QStringLiteral("xlink:href")).toString().mid(1);
            const QPainterPath p = ids.value(ref).translated(
                a.value(QStringLiteral("x")).toDouble(), a.value(QStringLiteral("y")).toDouble());
            addPathUnits(out, p, t, fill, stroke, width, s.clip);
        } else if (name == QLatin1String("polyline") || name == QLatin1String("polygon")) {
            static const QRegularExpression num(QStringLiteral(R"([-+0-9.eE]+)"));
            std::vector<double> v;
            for (auto it = num.globalMatchView(a.value(QStringLiteral("points"))); it.hasNext();)
                v.push_back(it.next().captured().toDouble());
            // (addPolygon keeps repeated points, which lineTo would drop)
            QPolygonF poly;
            for (size_t k = 0; k + 1 < v.size(); k += 2)
                poly << QPointF(v[k], v[k + 1]);
            QPainterPath p;
            p.addPolygon(poly);
            addPathUnits(out, p, t, fill, stroke, width, s.clip);
        } else if (name == QLatin1String("ellipse")) {
            QPainterPath p;
            p.addEllipse(QPointF(a.value(QStringLiteral("cx")).toDouble(),
                                 a.value(QStringLiteral("cy")).toDouble()),
                         a.value(QStringLiteral("rx")).toDouble(),
                         a.value(QStringLiteral("ry")).toDouble());
            addPathUnits(out, p, t, fill, stroke, width, s.clip);
        } else if (name == QLatin1String("text")) {
            Unit u;
            u.kind = Unit::Text;
            u.color = s.fill;
            u.size = a.value(QStringLiteral("font-size"))
                         .toString()
                         .remove(QStringLiteral("pt"))
                         .toInt();
            u.points = {t.map(QPointF(a.value(QStringLiteral("x")).toDouble(),
                                      a.value(QStringLiteral("y")).toDouble()))};
            u.angle = std::atan2(s.transform.m12(), s.transform.m11()) * 180 / std::numbers::pi;
            u.text = asciiRefs(r.readElementText());
            stack.pop_back(); // readElementText() consumed the end element
            out.push_back(std::move(u));
        } else if (name == QLatin1String("image")) {
            Unit u;
            u.kind = Unit::Image;
            const QRectF rect(a.value(QStringLiteral("x")).toDouble(),
                              a.value(QStringLiteral("y")).toDouble(),
                              a.value(QStringLiteral("width")).toDouble(),
                              a.value(QStringLiteral("height")).toDouble());
            u.points = {t.map(rect.topLeft()), t.map(rect.bottomRight())};
            out.push_back(std::move(u));
        }
    }
    if (r.hasError() && error)
        *error = r.errorString();
    return out;
}

// --------------------------------------------------------------------------
// Display lists

// Veusz svg_export.fltStr() with the self-test precision (1 decimal):
// truncates, not rounds
double veuszFloat(double v) {
    v = std::round(v * 1e3) / 1e3; // round(v, prec + 2)
    char buf[64];
    std::snprintf(buf, sizeof buf, "% 20.10f", v);
    buf[11] = 0; // [:10 + prec]
    return std::atof(buf);
}

// A path as Veusz' SVG writer encodes it (svg_export.createPath():
// steps relative to the previous point, each truncated), read back.
// Truncation errors add up along paths of many shapes.
QPainterPath veuszEncoded(const QPainterPath& path) {
    constexpr double scale = 1 / kPxToPt;
    QPainterPath out;
    out.setFillRule(path.fillRule());
    double ox = 0, oy = 0; // exact previous point (px)
    QPointF cur;           // decoded previous point (px)
    auto step = [&](double nx, double ny) {
        return cur + QPointF(veuszFloat(nx - ox), veuszFloat(ny - oy));
    };
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element e = path.elementAt(i);
        const double nx = e.x * scale, ny = e.y * scale;
        if (e.isMoveTo() || e.isLineTo()) {
            const QPointF p = step(nx, ny);
            if (e.isMoveTo())
                out.moveTo(p / scale);
            else
                out.lineTo(p / scale);
            cur = p;
            ox = nx;
            oy = ny;
        } else if (e.isCurveTo()) {
            const QPainterPath::Element e1 = path.elementAt(i + 1);
            const QPainterPath::Element e2 = path.elementAt(i + 2);
            const QPointF c1 = step(nx, ny);
            const QPointF c2 = step(e1.x * scale, e1.y * scale);
            const QPointF end = step(e2.x * scale, e2.y * scale);
            out.cubicTo(c1 / scale, c2 / scale, end / scale);
            cur = end;
            ox = e2.x * scale;
            oy = e2.y * scale;
            i += 2;
        }
    }
    return out;
}

// Fills, closed shapes and curves: Veusz draws these with drawPath(),
// written relative; open lines (ticks, plot lines) go through
// drawLines() and drawPolyline(), written absolute
bool drawnAsPath(const PathItem& item) {
    if (item.fill)
        return true;
    for (int i = 0; i < item.path.elementCount(); ++i)
        if (item.path.elementAt(i).isCurveTo())
            return true;
    const auto subs = subpaths(item.path);
    if (subs.empty())
        return false;
    for (const auto& s : subs)
        if (s.size() < 3 ||
            std::hypot(s.front().x() - s.back().x(), s.front().y() - s.back().y()) > 1e-6)
            return false;
    return true;
}

// A filled triangle drawn with QPainter::drawPolygon() (by a 3D scene,
// recorded as one open straight subpath of three points): Veusz writes it
// as an SVG <polygon>, with absolute coordinates and all its points, even
// repeated ones. (Other open fills are drawn as paths.)
bool drawnAsPolygon(const PathItem& item) {
    if (!item.fill || item.path.elementCount() != 3)
        return false;
    for (int i = 0; i < item.path.elementCount(); ++i) {
        const QPainterPath::Element e = item.path.elementAt(i);
        if (i == 0 ? !e.isMoveTo() : !e.isLineTo())
            return false;
    }
    const QPainterPath::Element first = item.path.elementAt(0);
    const QPainterPath::Element last = item.path.elementAt(item.path.elementCount() - 1);
    return first.x != last.x || first.y != last.y;
}

std::vector<Unit> listUnits(const DisplayList& unexpanded) {
    std::vector<Unit> out;
    std::vector<std::optional<QRectF>> clips{std::nullopt};
    // (markers as a path each, as Veusz draws them)
    const DisplayList list = unexpanded.expanded();
    for (const Item& item : list.items()) {
        if (const auto* c = std::get_if<ClipBegin>(&item)) {
            // (Veusz writes clip paths relative too, drifting the same way)
            const QRectF box = veuszEncoded(c->path).boundingRect();
            clips.push_back(clips.back() ? clips.back()->intersected(box) : box);
        } else if (std::holds_alternative<ClipEnd>(item)) {
            if (clips.size() > 1)
                clips.pop_back();
        } else if (const auto* p = std::get_if<PathItem>(&item)) {
            const QColor fill = p->fill ? p->fill->color : QColor();
            const QColor stroke = p->stroke ? p->stroke->color : QColor();
            const bool asPath = drawnAsPath(*p) && !drawnAsPolygon(*p);
            QPainterPath path = asPath ? veuszEncoded(p->path) : p->path;
            // Veusz writes scaled markers in a transform, their coordinates
            // unscaled, so tiny ones do not collapse to a point as their
            // scaled coordinates would
            if (path.boundingRect().isNull() && !p->path.boundingRect().isNull())
                path = p->path;
            const size_t first = out.size();
            addPathUnits(out, path, QTransform(), p->fill ? &fill : nullptr,
                         p->stroke ? &stroke : nullptr, p->stroke ? p->stroke->width : 0,
                         clips.back());
            // a closed line without a fill may be a polyline (Veusz
            // plotClippedPolyline(), as for function plots coming back to
            // their start), written absolute
            if (asPath && !p->fill) {
                std::vector<Unit> alt;
                addPathUnits(alt, p->path, QTransform(), nullptr, p->stroke ? &stroke : nullptr,
                             p->stroke ? p->stroke->width : 0, clips.back());
                if (alt.size() == out.size() - first)
                    for (size_t i = 0; i < alt.size(); ++i)
                        out[first + i].altPoints = std::move(alt[i].points);
            }
            // lines about as short as the precision of Veusz' output
            // (0.1px) may round away in it; triangles with no area (the
            // corners of 3D surfaces), whose colour, lit by their normal,
            // is only rounding error, as is whether they are drawn at all
            for (size_t i = first; i < out.size(); ++i) {
                const Unit& u = out[i];
                const auto& q = u.points;
                const bool shortLine =
                    u.kind == Unit::Stroke && q.size() == 2 &&
                    std::hypot(q[0].x() - q[1].x(), q[0].y() - q[1].y()) <= 0.1 * kPxToPt;
                const bool flatTriangle =
                    q.size() == 3 && std::abs((q[1].x() - q[0].x()) * (q[2].y() - q[0].y()) -
                                              (q[2].x() - q[0].x()) * (q[1].y() - q[0].y())) <
                                         1e-9;
                out[i].optional = shortLine || flatTriangle;
            }
        } else if (const auto* t = std::get_if<TextItem>(&item)) {
            Unit u;
            u.kind = Unit::Text;
            u.color = t->color;
            u.text = asciiRefs(t->text);
            u.size = qRound(t->size);
            u.angle = t->angle;
            u.points = {t->origin};
            out.push_back(std::move(u));
        } else if (const auto* im = std::get_if<ImageItem>(&item)) {
            Unit u;
            u.kind = Unit::Image;
            u.points = {im->target.topLeft(), im->target.bottomRight()};
            out.push_back(std::move(u));
        }
    }
    return out;
}

QString Unit::describe() const {
    static const char* const kinds[] = {"fill", "stroke", "text", "image"};
    QString s = QString::fromLatin1(kinds[kind]);
    if (kind == Text)
        s += QStringLiteral(" '%1' size %2 angle %3").arg(text).arg(size).arg(angle);
    if (kind != Image)
        s += QLatin1Char(' ') + color.name(QColor::HexArgb);
    if (kind == Stroke)
        s += QStringLiteral(" width %1").arg(width);
    s += QStringLiteral(" [%1 pts]").arg(points.size());
    for (size_t i = 0; i < std::min<size_t>(points.size(), 3); ++i)
        s += QStringLiteral(" (%1,%2)").arg(points[i].x(), 0, 'f', 1).arg(points[i].y(), 0, 'f', 1);
    return s;
}

namespace {

bool sameColor(const QColor& a, const QColor& b) {
    return a.rgb() == b.rgb() && std::abs(a.alphaF() - b.alphaF()) < 0.01;
}

// distance of `p` from the infinite line through a and b
double lineDistance(const QPointF& p, const QPointF& a, const QPointF& b) {
    const QPointF d = b - a;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-9)
        return std::hypot(p.x() - a.x(), p.y() - a.y());
    return std::abs(d.x() * (p.y() - a.y()) - d.y() * (p.x() - a.x())) / len;
}

// Lines cut by a clip region: on the same line, ends that were not cut
// in the same place, and overlapping
bool sameClippedLine(const Unit& f, const Unit& v, double tol) {
    const auto& fp = f.points;
    const auto& vp = v.points;
    for (int i = 0; i < 2; ++i) {
        if (lineDistance(fp[i], vp[0], vp[1]) > tol || lineDistance(vp[i], fp[0], fp[1]) > tol)
            return false;
        if (!f.openEnd[i] && !v.openEnd[i] &&
            (std::abs(fp[i].x() - vp[i].x()) > tol || std::abs(fp[i].y() - vp[i].y()) > tol))
            return false;
    }
    // same direction, and overlapping along the line
    const QPointF d = fp[1] - fp[0];
    const double len2 = QPointF::dotProduct(d, d);
    if (len2 < 1e-12)
        return true;
    if (QPointF::dotProduct(d, vp[1] - vp[0]) < 0)
        return false;
    const double t0 = QPointF::dotProduct(vp[0] - fp[0], d) / len2;
    const double t1 = QPointF::dotProduct(vp[1] - fp[0], d) / len2;
    return std::max(t0, 0.0) < std::min(t1, 1.0);
}

bool matches(const Unit& f, const Unit& v, double tol);

// a line with `points` in either direction, and a closed one starting
// anywhere (Feusz traces contours its own way, Veusz with matplotlib's
// tracer)
bool matchesLine(const Unit& f, const std::vector<QPointF>& points, const Unit& v, double tol) {
    Unit a = f;
    a.points = points;
    if (matches(a, v, tol))
        return true;
    if (f.kind != Unit::Stroke || points.size() < 2 || points.size() != v.points.size())
        return false;
    std::vector<QPointF> rev(points.rbegin(), points.rend());
    a.points = rev;
    if (matches(a, v, tol))
        return true;
    auto near = [&](const QPointF& p, const QPointF& q) {
        return std::abs(p.x() - q.x()) <= tol && std::abs(p.y() - q.y()) <= tol;
    };
    if (!near(points.front(), points.back()) || !near(v.points.front(), v.points.back()))
        return false;
    const size_t m = points.size() - 1; // the ring, without its repeated start
    const std::vector<QPointF>* rings[] = {&points, &rev};
    for (const std::vector<QPointF>* ring : rings)
        for (size_t k = 1; k < m; ++k) {
            if (!near((*ring)[k], v.points.front()))
                continue;
            std::vector<QPointF> rot;
            for (size_t i = 0; i <= m; ++i)
                rot.push_back((*ring)[(k + i) % m]);
            a.points = rot;
            if (matches(a, v, tol))
                return true;
        }
    return false;
}

// with the alternative points of `f`, if it has them
bool matchesEither(const Unit& f, const Unit& v, double tol) {
    return matchesLine(f, f.points, v, tol) ||
           (!f.altPoints.empty() && matchesLine(f, f.altPoints, v, tol));
}

bool matches(const Unit& f, const Unit& v, double tol) {
    if (f.kind != v.kind || f.points.size() != v.points.size())
        return false;
    if (f.kind != Unit::Image && !sameColor(f.color, v.color))
        return false;
    // (Veusz writes widths in pixels truncated to one decimal: 0.08pt)
    if (f.kind == Unit::Stroke && std::abs(f.width - v.width) > 0.085)
        return false;
    if (f.kind == Unit::Text && (f.text != v.text || f.size != v.size ||
                                 std::abs(std::remainder(f.angle - v.angle, 360.0)) > 0.5))
        return false;
    if (f.points.size() == 2 && (f.openEnd[0] || f.openEnd[1] || v.openEnd[0] || v.openEnd[1]))
        return sameClippedLine(f, v, tol);
    for (size_t i = 0; i < f.points.size(); ++i)
        if (std::abs(f.points[i].x() - v.points[i].x()) > tol ||
            std::abs(f.points[i].y() - v.points[i].y()) > tol)
            return false;
    return true;
}

// A straight line covered by Veusz lines of its colour and width along
// it: the same line divided elsewhere. (3D lines are cut into pieces of at
// most a fixed length; for the many lines a whole number of pieces long,
// whether there is one piece more is decided by rounding, which differs
// between platforms.)
bool coveredAlongLine(const Unit& f, const std::vector<Unit>& veusz, double tol) {
    if (f.kind != Unit::Stroke || f.points.size() != 2)
        return false;
    const QPointF a = f.points[0], b = f.points[1];
    std::vector<const Unit*> along;
    for (const Unit& v : veusz)
        if (v.kind == Unit::Stroke && v.points.size() == 2 && sameColor(f.color, v.color) &&
            std::abs(f.width - v.width) <= 0.085 && lineDistance(v.points[0], a, b) <= tol &&
            lineDistance(v.points[1], a, b) <= tol)
            along.push_back(&v);
    if (along.empty())
        return false;
    // every point along it on one of them
    constexpr int kSamples = 16;
    for (int k = 0; k <= kSamples; ++k) {
        const QPointF p = a + (b - a) * (double(k) / kSamples);
        const bool on = std::any_of(along.begin(), along.end(), [&](const Unit* v) {
            const QPointF d = v->points[1] - v->points[0];
            const double len2 = QPointF::dotProduct(d, d);
            const double t =
                len2 < 1e-12 ? 0 : QPointF::dotProduct(p - v->points[0], d) / len2;
            const QPointF nearest = v->points[0] + d * std::clamp(t, 0.0, 1.0);
            return std::hypot(p.x() - nearest.x(), p.y() - nearest.y()) <= tol;
        });
        if (!on)
            return false;
    }
    return true;
}

} // namespace

Comparison compareUnits(const std::vector<Unit>& feusz, const std::vector<Unit>& veusz,
                        double tolerance) {
    Comparison c;
    c.feuszUnits = int(feusz.size());
    c.veuszUnits = int(veusz.size());
    std::vector<bool> used(veusz.size(), false);
    std::vector<const Unit*> matchedFeusz;
    // candidates by kind and size, in drawing order
    QHash<QPair<int, int>, std::vector<size_t>> buckets;
    for (size_t i = 0; i < veusz.size(); ++i)
        buckets[{int(veusz[i].kind), int(veusz[i].points.size())}].push_back(i);
    // per bucket, the first candidate not yet used: both lists are in
    // drawing order, so the match is usually there (keeping the search
    // linear for the tens of thousands of triangles of a 3D surface)
    QHash<QPair<int, int>, size_t> firstUnused;
    auto search = [&](const QPair<int, int>& key, const Unit& f) {
        const auto it = buckets.constFind(key);
        if (it == buckets.constEnd())
            return false;
        const std::vector<size_t>& candidates = *it;
        size_t& start = firstUnused[key];
        while (start < candidates.size() && used[candidates[start]])
            ++start;
        for (size_t k = start; k < candidates.size(); ++k) {
            const size_t i = candidates[k];
            if (!used[i] && matchesEither(f, veusz[i], tolerance)) {
                used[i] = true;
                return true;
            }
        }
        return false;
    };
    for (const Unit& f : feusz) {
        bool found = search({int(f.kind), int(f.points.size())}, f);
        if (!found && !f.altPoints.empty() && f.altPoints.size() != f.points.size())
            found = search({int(f.kind), int(f.altPoints.size())}, f);
        if (found) {
            ++c.matched;
            if (f.kind == Unit::Stroke) // (only strokes are checked for repeats)
                matchedFeusz.push_back(&f);
            continue;
        }
        // the same opaque line drawn again changes nothing (Veusz' output
        // sometimes leaves such repeats out): not counted
        const bool repeat =
            f.kind == Unit::Stroke && f.color.alpha() == 255 &&
            std::any_of(matchedFeusz.begin(), matchedFeusz.end(), [&](const Unit* m) {
                return m->kind == f.kind && m->color == f.color && m->width == f.width &&
                       m->points == f.points;
            });
        if (repeat || f.optional || coveredAlongLine(f, veusz, tolerance))
            --c.feuszUnits;
        else
            c.unmatched << f.describe();
    }
    for (size_t i = 0; i < veusz.size(); ++i) {
        if (used[i])
            continue;
        const Unit& unit = veusz[i];
        // (a line cut at other places, as above, the other way round: all of
        // it is drawn)
        if (unit.color.alpha() == 255 && coveredAlongLine(unit, feusz, tolerance)) {
            ++c.matched;
            continue;
        }
        const auto& points = unit.points;
        if ((unit.kind == Unit::Fill || unit.kind == Unit::Stroke) && points.size() == 3 &&
            (points[0] == points[1] || points[1] == points[2] || points[2] == points[0]))
            ++c.missingCollapsedTriangles;
        if (c.missing.size() < 20)
            c.missing << unit.describe();
    }
    return c;
}

} // namespace feusz::render::test
