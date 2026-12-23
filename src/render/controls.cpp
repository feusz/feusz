// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/controls.h"

#include "render/axis.h"
#include "render/threed/mmaths.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace feusz::render {

namespace {

// Veusz utils.nextfloat(): the mantissa raised by 2**-52
double nextfloat(double v) {
    int e = 0;
    const double m = std::frexp(v, &e);
    for (double d = std::ldexp(1.0, -52);; d *= 2) {
        const double out = std::ldexp(m + d, e);
        if (out != v)
            return out;
    }
}

} // namespace

double round2delt(double a, double b) {
    if (!std::isfinite(a) || !std::isfinite(b))
        return a;
    if (a == 0)
        return 0.0;
    // round up to next value to avoid 0.999999...
    double f1 = nextfloat(std::abs(a));
    double f2 = nextfloat(std::abs(b));
    if (!std::isfinite(f1) || !std::isfinite(f2))
        return a;
    const int maxlog = int(std::max(std::log10(f1), std::log10(f2)) + 1);
    std::string out1 = maxlog < 0 ? "0." + std::string(size_t(-1 - maxlog), '0') : std::string();
    for (int i = maxlog; i > -200; --i) {
        const double p = std::pow(10.0, i);
        const int d1 = int(f1 / p), d2 = int(f2 / p);
        f1 -= d1 * p;
        f2 -= d2 * p;
        out1 += char('0' + d1);
        if (d1 != d2 && p < std::abs(a)) { // at least 1 significant figure
            if (i > 0)
                out1 += std::string(size_t(i), '0'); // the missing zeros
            break;
        }
        if (i == 0)
            out1 += '.';
    }
    // (not std::stod: Qt sets the C locale from the environment)
    const double out = QString::fromStdString(out1).toDouble();
    return a > 0 ? out : -out;
}

double roundNear(double a, double b) {
    double step = b - a;
    for (int i = 0; i < 6; ++i, step /= 10) {
        const double r = round2delt(a, a + step);
        if (std::abs(r - a) <= std::abs(b - a))
            return r;
    }
    return a;
}

double AxisInverse::operator()(double p) const {
    const double f = p1 != p0 ? (p - p0) / (p1 - p0) : 0.0;
    if (log)
        return std::exp(std::log(v0) + f * (std::log(v1) - std::log(v0)));
    return v0 + f * (v1 - v0);
}

double AxisInverse::forward(double v) const {
    const double f =
        log ? (std::log(v) - std::log(v0)) / (std::log(v1) - std::log(v0)) : (v - v0) / (v1 - v0);
    return p0 + f * (p1 - p0);
}

bool axisInverse(const Axis& a, double p0, double p1, AxisInverse& inv) {
    if (a.isFunction() || a.isBroken() || !a.unsupported().isEmpty() || p0 == p1)
        return false;
    const std::vector<double> v = a.plotterToData({p0, p1});
    inv = {a.plottedLog(), p0, p1, v[0], v[1]};
    return std::isfinite(v[0]) && std::isfinite(v[1]) && v[0] != v[1] &&
           (!inv.log || (v[0] > 0 && v[1] > 0));
}

bool Placement::setAxes(const Axis& xa, const Axis& ya) {
    axes = true;
    return axisInverse(xa, posn.left(), posn.right(), x) &&
           axisInverse(ya, posn.bottom(), posn.top(), y);
}

std::array<double, 4> ShapeBox::values() const {
    if (!sizeAxes) {
        const QPointF pos = position(center);
        return {pos.x(), pos.y(), std::abs(size.width() / posn.width()),
                std::abs(size.height() / posn.height())};
    }
    // (the edges' values; the centre between them)
    const double x0 = sx(center.x() - size.width() / 2), x1 = sx(center.x() + size.width() / 2);
    const double y0 = sy(center.y() + size.height() / 2), y1 = sy(center.y() - size.height() / 2);
    const QPointF pos = position(QPointF(sx.forward((x0 + x1) / 2), sy.forward((y0 + y1) / 2)));
    return {pos.x(), pos.y(), std::abs(x1 - x0), std::abs(y1 - y0)};
}

namespace {

constexpr double pi = 3.14159265358979323846;

// (x, y) rotated clockwise on the page by `deg` degrees
QPointF rotated(QPointF p, double deg) {
    const double a = deg * pi / 180, s = std::sin(a), c = std::cos(a);
    return {p.x() * c - p.y() * s, p.x() * s + p.y() * c};
}

} // namespace

QPointF ShapeBox::corner(int i) const {
    static constexpr int signs[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    return center +
           rotated(QPointF(signs[i][0] * size.width() * 0.5, signs[i][1] * size.height() * 0.5),
                   angle);
}

QPointF ShapeBox::rotator() const {
    return center + rotated(QPointF(0, -size.height() * 0.5), angle);
}

void ShapeBox::dragCorner(QPointF point, bool fromCenter, bool keepAspect) {
    const QPointF t = rotated(point - center, -angle); // (rotated back)
    // (the side the corner is now on; what stays is on the other)
    const double xs = t.x() < 0 ? -1 : 1, ys = t.y() < 0 ? -1 : 1;
    const QPointF stays =
        fromCenter ? QPointF() : QPointF(-xs * size.width() * 0.5, -ys * size.height() * 0.5);
    const double k = fromCenter ? 2 : 1;
    double w = k * std::abs(t.x() - stays.x()), h = k * std::abs(t.y() - stays.y());
    if (keepAspect && size.width() > 0 && size.height() > 0) {
        const double f = std::max(w / size.width(), h / size.height());
        w = size.width() * f;
        h = size.height() * f;
    }
    if (!fromCenter)
        center += rotated(stays + QPointF(xs * w * 0.5, ys * h * 0.5), angle);
    size = QSizeF(w, h);
}

QPointF ShapeBox::edgeMiddle(int e) const {
    const double w = size.width() * 0.5, h = size.height() * 0.5;
    const QPointF local = e == 0   ? QPointF(0, -h)
                          : e == 1 ? QPointF(w, 0)
                          : e == 2 ? QPointF(0, h)
                                   : QPointF(-w, 0);
    return center + rotated(local, angle);
}

void ShapeBox::dragEdge(int e, QPointF point, bool fromCenter) {
    const QPointF t = rotated(point - center, -angle);
    const bool across = e == 1 || e == 3;
    const double at = across ? t.x() : t.y();
    const double extent = across ? size.width() : size.height();
    const double s = at < 0 ? -1 : 1;
    const double stays = fromCenter ? 0 : -s * extent * 0.5;
    const double length = (fromCenter ? 2 : 1) * std::abs(at - stays);
    if (!fromCenter) {
        const double mid = stays + s * length * 0.5;
        center += rotated(across ? QPointF(mid, 0) : QPointF(0, mid), angle);
    }
    if (across)
        size.setWidth(length);
    else
        size.setHeight(length);
}

void ShapeBox::dragRotator(QPointF point, double step) {
    const QPointF d = point - center;
    double deg = std::fmod(std::atan2(d.y(), d.x()) * 180 / pi + 90 + 360, 360.0);
    if (step > 0)
        deg = std::fmod(std::round(deg / step) * step, 360.0);
    angle = std::round(deg * 100) / 100;
}

void ShapeBox::scaleAbout(QPointF anchor, double fw, double fh) {
    const QSizeF to(size.width() * fw, size.height() * fh);
    center += rotated(QPointF(anchor.x() * (size.width() - to.width()) * 0.5,
                              anchor.y() * (size.height() - to.height()) * 0.5),
                      angle);
    size = to;
}

std::vector<LineBox::Value> LineBox::values(QPointF a, QPointF b, double pixel) const {
    const QPointF d(pixel, pixel);
    std::vector<Value> out;
    const auto point = [&](QPointF pt, const char* xname, const char* yname) {
        const QPointF v = position(pt), next = position(pt + d);
        out.push_back({QLatin1String(xname), v.x(), roundNear(v.x(), next.x()), true});
        out.push_back({QLatin1String(yname), v.y(), roundNear(v.y(), next.y()), true});
    };
    point(a, "xPos", "yPos");
    if (lengthAngle) {
        // the second end as a length (a fraction of the parent's width)
        // and angle (degrees clockwise)
        const auto la = [&](QPointF pt) {
            const QPointF r = pt - a;
            return std::pair{std::hypot(r.x(), r.y()) / posn.width(),
                             std::fmod(std::atan2(r.y(), r.x()) * 180 / pi + 360, 360.0)};
        };
        const auto [length, angle] = la(b);
        const auto [ldelt, adelt] = la(b + d);
        out.push_back({QStringLiteral("length"), length, roundNear(length, ldelt), false});
        out.push_back({QStringLiteral("angle"), angle, roundNear(angle, adelt), false});
    } else {
        point(b, "xPos2", "yPos2");
    }
    return out;
}

bool LineBox::changes(double current, const Value& v) {
    if (v.position) // numpy allclose(current, exact)
        return !(std::abs(current - v.exact) <= 1e-8 + 1e-5 * std::abs(v.exact));
    return std::abs(current - v.exact) > 1e-8;
}

int AxisBox::dragHandle(int handle, double pt) {
    double* const ends[4] = {&minpos, &maxpos, &minzoom, &maxzoom};
    *ends[handle] = pt;
    if (minpos > maxpos) {
        std::swap(minpos, maxpos);
        if (handle < 2)
            handle = 1 - handle;
    }
    clip();
    return handle;
}

void AxisBox::dragLine(double pt) {
    axispos = pt;
    clip();
}

void AxisBox::clip() {
    if (horizontal) {
        minpos = std::max(minpos, maxposn.left());
        maxpos = std::min(maxpos, maxposn.right());
        axispos = std::clamp(axispos, maxposn.top(), std::max(maxposn.top(), maxposn.bottom()));
    } else {
        minpos = std::max(minpos, maxposn.top());
        maxpos = std::min(maxpos, maxposn.bottom());
        axispos = std::clamp(axispos, maxposn.left(), std::max(maxposn.left(), maxposn.right()));
    }
}

AxisBox::Fractions AxisBox::fractions() const {
    // along: from the left, or the bottom; across: from the bottom, or
    // the left
    const QRectF& p = maxposn;
    const double a1 = horizontal ? p.left() : p.bottom(), a2 = horizontal ? p.right() : p.top();
    const double b1 = horizontal ? p.bottom() : p.left(), b2 = horizontal ? p.top() : p.right();
    double lo = std::abs((minpos - a1) / (a2 - a1));
    double hi = std::abs((maxpos - a1) / (a2 - a1));
    if (lo > hi)
        std::swap(lo, hi);
    return {lo, hi, std::abs((axispos - b1) / (b2 - b1))};
}

AxisBox::Range AxisBox::range(double pixel) const {
    double c1 = inverse(minzoom), c2 = inverse(maxzoom);
    double d1 = inverse(minzoom + pixel), d2 = inverse(maxzoom - pixel);
    if (c1 > c2) {
        std::swap(c1, c2);
        std::swap(d1, d2);
    }
    return {c1, c2, roundNear(c1, d1), roundNear(c2, d2)};
}

std::pair<double, double> AxisBox::zoomOnPoint(QPointF pt, double factor) const {
    // (Veusz: from the graph's bounds along the axis)
    const double rng = horizontal ? maxposn.width() : maxposn.height();
    const double click = horizontal ? pt.x() : pt.y();
    const double delta = rng / factor / 2;
    double lo = inverse(click - delta), hi = inverse(click + delta);
    if (!horizontal)
        std::swap(lo, hi);
    return {lo, hi};
}

std::pair<double, double> AxisBox::zoomRect(QPointF p1, QPointF p2, double pixel) const {
    const double a = horizontal ? p1.x() : p1.y(), b = horizontal ? p2.x() : p2.y();
    double r0 = inverse(a), r1 = inverse(b), r2 = inverse(a + pixel), r3 = inverse(b - pixel);
    // invert if min and max are inverted
    if (r1 < r0) {
        std::swap(r0, r1);
        std::swap(r2, r3);
    }
    return {roundNear(r0, r2), roundNear(r1, r3)};
}

int AxisBox::resetSetting(int handle) const {
    const int reset = handle == 2 ? 0 : 1;
    return inverse(minzoom) > inverse(maxzoom) ? 1 - reset : reset;
}

namespace {

threed::Mat4 mat4(const std::array<double, 16>& a) {
    threed::Mat4 m;
    for (unsigned i = 0; i < 16; ++i)
        m(i / 4, i % 4) = a[i];
    return m;
}

} // namespace

std::array<QPointF, 8> SceneBox::corners() const {
    const threed::Mat4 comb = mat4(camM) * mat4(rotM);
    threed::Mat3 screen;
    for (unsigned i = 0; i < 9; ++i)
        screen(i / 3, i % 3) = screenM[i];
    std::array<QPointF, 8> out;
    for (unsigned i = 0; i < 8; ++i) {
        const threed::Vec4 v(i % 2 ? 0.5 : -0.5, i / 2 % 2 ? 0.5 : -0.5, i / 4 ? 0.5 : -0.5, 1);
        const threed::Vec2 sp = threed::projVecToScreen(screen, threed::vec4to3(comb * v));
        out[i] = QPointF(sp(0), sp(1));
    }
    return out;
}

void SceneBox::rotate(QPointF delta, int mode, bool ctrl) {
    if (delta.isNull())
        return;
    const double r = pi / 180;
    threed::Mat4 d;
    switch (mode) {
    case 0:
        d = ctrl ? threed::rotate3M4(-delta.x() * r, 0, -delta.y() * r)
                 : threed::rotate3M4(-delta.y() * r, -delta.x() * r, 0);
        break;
    case 1:
        d = threed::rotate3M4(-delta.y() * r, 0, 0);
        break;
    case 2:
        d = threed::rotate3M4(0, -delta.x() * r, 0);
        break;
    default:
        d = threed::rotate3M4(0, 0, -delta.x() * r);
    }
    const threed::Mat4 m = d * mat4(rotM);
    for (unsigned i = 0; i < 16; ++i)
        rotM[i] = m(i / 4, i % 4);
}

std::array<double, 3> SceneBox::angles() const {
    const threed::Mat4 m = mat4(rotM);
    // (atan2 for the quadrants; for y the larger denominator)
    const double tz = std::atan2(m(1, 0), m(0, 0));
    const double tx = std::atan2(m(2, 1), m(2, 2));
    const double sz = std::sin(tz), cz = std::cos(tz);
    const double ty = std::abs(cz) > std::abs(sz) ? std::atan2(-m(2, 0), m(0, 0) / cz)
                                                  : std::atan2(-m(2, 0), m(1, 0) / sz);
    const auto deg = [](double a) { return std::round(a * 180 / pi * 10) / 10; };
    return {deg(tx), deg(ty), deg(tz)};
}

QPointF KeyBox::place(const QString& h, const QString& v) const {
    const double th = textheight;
    const QSizeF d = bounds.size();
    const double x = h == QLatin1String("left") ? parent.left() + th
                     : h == QLatin1String("centre")
                         ? parent.left() + 0.5 * (parent.width() - d.width())
                         : parent.right() - th - d.width();
    const double y = v == QLatin1String("top") ? parent.top() + th
                     : v == QLatin1String("centre")
                         ? parent.top() + 0.5 * (parent.height() - d.height())
                         : parent.bottom() - th - d.height();
    return {x, y};
}

std::optional<std::pair<QString, QString>> KeyBox::snap(const QRectF& moved,
                                                        double tolerance) const {
    // (Veusz takes the first of a dict's places: here left to right, top
    // to bottom)
    const QRectF near(moved.left() - tolerance, moved.top() - tolerance, 2 * tolerance,
                      2 * tolerance);
    for (const char* h : {"left", "centre", "right"})
        for (const char* v : {"top", "centre", "bottom"})
            if (near.contains(place(QLatin1String(h), QLatin1String(v))))
                return std::pair{QString::fromLatin1(h), QString::fromLatin1(v)};
    return std::nullopt;
}

KeyBox::Settings KeyBox::settings(const QRectF& moved, double tolerance) const {
    if (const auto s = snap(moved, tolerance))
        return {s->first, s->second, 0, 0};
    return {QStringLiteral("manual"), QStringLiteral("manual"),
            (moved.left() - parent.left()) / parent.width(),
            (parent.bottom() - moved.bottom()) / parent.height()};
}

QPointF Placement::position(QPointF point) const {
    if (axes)
        return {x(point.x()), y(point.y())};
    return {(point.x() - posn.left()) / posn.width(),
            (point.y() - posn.bottom()) / (posn.top() - posn.bottom())};
}

Snap snapRect(const QRectF& moving, const std::vector<QRectF>& targets, double tolerance,
              double grid) {
    using Lines = std::array<double, 3>;
    const auto xs = [](const QRectF& r) { return Lines{r.left(), r.center().x(), r.right()}; };
    const auto ys = [](const QRectF& r) { return Lines{r.top(), r.center().y(), r.bottom()}; };
    // the smallest move bringing one of `from` onto one of a target's
    const auto nearest = [&](const auto& lines) {
        std::optional<double> best;
        for (const QRectF& t : targets)
            for (double a : lines(moving))
                for (double b : lines(t))
                    if (std::abs(b - a) <= tolerance &&
                        (!best || std::abs(b - a) < std::abs(*best)))
                        best = b - a;
        if (grid > 0)
            for (double a : lines(moving))
                if (const double b = std::round(a / grid) * grid;
                    std::abs(b - a) <= tolerance && (!best || std::abs(b - a) < std::abs(*best)))
                    best = b - a;
        return best;
    };
    const std::optional<double> dx = nearest(xs), dy = nearest(ys);
    Snap s;
    s.offset = QPointF(dx.value_or(0), dy.value_or(0));
    const QRectF moved = moving.translated(s.offset);
    constexpr double same = 1e-9;
    for (const QRectF& t : targets) {
        for (double b : xs(t))
            for (double a : xs(moved))
                if (dx && std::abs(a - b) < same)
                    s.guides.emplace_back(b, std::min(moved.top(), t.top()), b,
                                          std::max(moved.bottom(), t.bottom()));
        for (double b : ys(t))
            for (double a : ys(moved))
                if (dy && std::abs(a - b) < same)
                    s.guides.emplace_back(std::min(moved.left(), t.left()), b,
                                          std::max(moved.right(), t.right()), b);
    }
    return s;
}

} // namespace feusz::render
