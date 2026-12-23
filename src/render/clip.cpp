// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/clip.h"

#include <cmath>
#include <functional>

namespace feusz::render {

namespace {

enum : unsigned { Left = 1, Right = 2, Top = 4, Bottom = 8 };

QPointF horzIntersection(double y, const QPointF& p1, const QPointF& p2) {
    if (p1.y() == p2.y())
        return {p1.x(), y};
    return {p1.x() + (y - p1.y()) * (p2.x() - p1.x()) / (p2.y() - p1.y()), y};
}

QPointF vertIntersection(double x, const QPointF& p1, const QPointF& p2) {
    if (p1.x() == p2.x())
        return {x, p1.y()};
    return {x, p1.y() + (x - p1.x()) * (p2.y() - p1.y()) / (p2.x() - p1.x())};
}

unsigned code(const QRectF& c, const QPointF& p) {
    unsigned r = 0;
    if (p.x() < c.left())
        r |= Left;
    else if (p.x() > c.right())
        r |= Right;
    if (p.y() < c.top())
        r |= Top;
    else if (p.y() > c.bottom())
        r |= Bottom;
    return r;
}

// make line ends meet the clip box if close
void fixPt(const QRectF& c, QPointF& p) {
    if (std::abs(p.x() - c.left()) < 1e-4)
        p.setX(c.left());
    if (std::abs(p.x() - c.right()) < 1e-4)
        p.setX(c.right());
    if (std::abs(p.y() - c.top()) < 1e-4)
        p.setY(c.top());
    if (std::abs(p.y() - c.bottom()) < 1e-4)
        p.setY(c.bottom());
}

} // namespace

bool clipLine(const QRectF& clip, QPointF& pt1, QPointF& pt2) {
    for (double v : {pt1.x(), pt1.y(), pt2.x(), pt2.y()})
        if (!std::isfinite(v))
            return false;
    fixPt(clip, pt1);
    fixPt(clip, pt2);
    unsigned code1 = code(clip, pt1), code2 = code(clip, pt2);
    for (int count = 0; count < 16; ++count) {
        if ((code1 | code2) == 0)
            return true;
        if ((code1 & code2) != 0)
            return false;
        const unsigned c = code1 != 0 ? code1 : code2;
        QPointF pt;
        if (c & Left)
            pt = vertIntersection(clip.left(), pt1, pt2);
        else if (c & Right)
            pt = vertIntersection(clip.right(), pt1, pt2);
        else if (c & Top)
            pt = horzIntersection(clip.top(), pt1, pt2);
        else if (c & Bottom)
            pt = horzIntersection(clip.bottom(), pt1, pt2);
        if (c == code1) {
            pt1 = pt;
            code1 = code(clip, pt1);
        } else {
            pt2 = pt;
            code2 = code(clip, pt2);
        }
    }
    return false;
}

QList<QPolygonF> clipPolyline(const QRectF& clip, const QPolygonF& poly) {
    QList<QPolygonF> out;
    if (poly.size() < 2)
        return out;
    QPolygonF pout;
    auto flush = [&] {
        if (pout.size() >= 2)
            out << pout;
    };
    // where the line drawn so far ends. (D23: Veusz takes the last point
    // kept, so that it cuts the line at each step too small to keep, and
    // draws nothing of a line with small steps only.)
    QPointF end;
    QPointF last = poly.first();
    for (qsizetype i = 1; i < poly.size(); ++i) {
        QPointF p1 = last, p2 = poly[i];
        if (clipLine(clip, p1, p2)) {
            if (pout.isEmpty() || p1 != end) {
                flush();
                pout.clear();
                pout << p1;
            }
            if (!smallDelta(pout.last(), p2))
                pout << p2;
            end = p2;
        } else {
            flush();
            pout.clear();
        }
        last = poly[i];
    }
    flush();
    return out;
}

namespace {

constexpr double kTol = 1e-5;

QPointF interceptVert(double x, const QPointF& p1, const QPointF& p2) {
    const double g = (p2.y() - p1.y()) / (p2.x() - p1.x());
    return {x, (x - p1.x()) * g + p1.y()};
}

QPointF interceptHorz(double y, const QPointF& p1, const QPointF& p2) {
    const double g = (p2.x() - p1.x()) / (p2.y() - p1.y());
    return {(y - p1.y()) * g + p1.x(), y};
}

bool gtclose(double a, double b) { return a > b || std::abs(a - b) < kTol; }
bool ltclose(double a, double b) { return a < b || std::abs(a - b) < kTol; }

// one stage of the Sutherland-Hodgman pipeline
struct Stage {
    std::function<bool(const QPointF&)> inside;
    std::function<QPointF(const QPointF&, const QPointF&)> intercept;
    std::function<void(const QPointF&)> next;
    bool first = true;
    QPointF firstPt, last;

    void add(const QPointF& pt) {
        if (first) {
            firstPt = pt;
            first = false;
        } else if (inside(pt)) {
            if (!inside(last))
                next(intercept(pt, last));
            next(pt);
        } else if (inside(last)) {
            next(intercept(pt, last));
        }
        last = pt;
    }
};

} // namespace

QPolygonF clipPolygon(const QPolygonF& poly, const QRectF& clip) {
    QPolygonF out;
    auto write = [&](const QPointF& pt) {
        if (out.isEmpty() || std::abs(pt.x() - out.last().x()) > kTol ||
            std::abs(pt.y() - out.last().y()) > kTol)
            out << pt;
    };
    Stage bottom, top, right, left;
    bottom.inside = [&](const QPointF& p) { return ltclose(p.y(), clip.bottom()); };
    bottom.intercept = [&](const QPointF& a, const QPointF& b) { return interceptHorz(clip.bottom(), a, b); };
    bottom.next = write;
    top.inside = [&](const QPointF& p) { return gtclose(p.y(), clip.top()); };
    top.intercept = [&](const QPointF& a, const QPointF& b) { return interceptHorz(clip.top(), a, b); };
    top.next = [&](const QPointF& p) { bottom.add(p); };
    right.inside = [&](const QPointF& p) { return ltclose(p.x(), clip.right()); };
    right.intercept = [&](const QPointF& a, const QPointF& b) { return interceptVert(clip.right(), a, b); };
    right.next = [&](const QPointF& p) { top.add(p); };
    left.inside = [&](const QPointF& p) { return gtclose(p.x(), clip.left()); };
    left.intercept = [&](const QPointF& a, const QPointF& b) { return interceptVert(clip.left(), a, b); };
    left.next = [&](const QPointF& p) { right.add(p); };

    for (const QPointF& p : poly)
        left.add(p);
    left.add(left.firstPt);
    right.add(right.firstPt);
    top.add(top.firstPt);
    bottom.add(bottom.firstPt);
    return out;
}

QPolygonF polygonFrom(const std::vector<const std::vector<double>*>& cols) {
    QPolygonF poly;
    QPointF last(-1e6, -1e6);
    for (size_t row = 0;; ++row) {
        bool any = false;
        for (size_t c = 0; c + 1 < cols.size(); c += 2) {
            if (row < cols[c]->size() && row < cols[c + 1]->size()) {
                const QPointF pt((*cols[c])[row], (*cols[c + 1])[row]);
                if (!smallDelta(pt, last)) {
                    poly << pt;
                    last = pt;
                }
                any = true;
            }
        }
        if (!any)
            return poly;
    }
}

void addPolygonsToPath(QPainterPath& path, const std::vector<const std::vector<double>*>& cols,
                       const std::optional<QRectF>& clip) {
    for (size_t row = 0;; ++row) {
        QPolygonF poly;
        bool any = false;
        for (size_t c = 0; c + 1 < cols.size(); c += 2) {
            if (row < cols[c]->size() && row < cols[c + 1]->size()) {
                poly << QPointF((*cols[c])[row], (*cols[c + 1])[row]);
                any = true;
            }
        }
        if (!any)
            return;
        path.addPolygon(clip ? clipPolygon(poly, *clip) : poly);
        path.closeSubpath();
    }
}

} // namespace feusz::render
