// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/picker.h"

#include "core/dates.h"

#include <cmath>

namespace feusz::render {

namespace {

bool finite(const PickSet& s, size_t i) {
    return std::isfinite(s.px[i]) && std::isfinite(s.py[i]);
}

// Veusz pickPoint(), pickIndex(): finite and not off the bounds
bool usable(const PickSet& s, size_t i) {
    const QRectF& b = s.bounds;
    return finite(s, i) && s.px[i] >= b.left() && s.px[i] <= b.right() && s.py[i] >= b.top() &&
           s.py[i] <= b.bottom();
}

// Veusz GenericPickable._pickSign() and _chooseOrderingSign(): 1 if the
// next finite point is to the right of (or above) the previous one
int pickSign(const PickSet& s, size_t i) {
    const size_t n = s.px.size();
    if (n <= 1)
        return 1;
    ptrdiff_t m = ptrdiff_t(i) - 1;
    while (m >= 0 && !finite(s, size_t(m)))
        --m;
    size_t p = i + 1;
    while (p < n && !finite(s, p))
        ++p;
    const bool hasM = m >= 0, hasP = p < n;
    if (hasM && hasP)
        return s.px[p] > s.px[size_t(m)] ||
                       (s.px[p] == s.px[size_t(m)] && s.py[p] < s.py[size_t(m)])
                   ? 1
                   : -1;
    if (hasP)
        return s.px[p] > s.px[i] ? 1 : -1;
    if (hasM)
        return s.px[size_t(m)] < s.px[i] ? 1 : -1;
    return 1;
}

PickInfo infoAt(const PickSet& s, int set, size_t i) {
    PickInfo info;
    info.set = set;
    info.pos = QPointF(s.px[i], s.py[i]);
    info.x = s.x[i];
    info.y = s.y[i];
    info.index = qsizetype(i);
    return info;
}

QString format(double v, bool date, int sigFigs) {
    // Veusz fmt(): dates as ISO text, numbers by "%.<sigfigs>g"
    if (date)
        return dateFloatToString(v);
    return QString::asprintf("%.*g", sigFigs, v);
}

} // namespace

PickInfo pickPoint(const std::vector<PickSet>& sets, int set, QPointF pt, bool horizontal) {
    const PickSet& s = sets[size_t(set)];
    PickInfo best;
    for (size_t i = 0; i < s.px.size(); ++i) {
        if (!usable(s, i))
            continue;
        const double dx = s.px[i] - pt.x(), dy = s.py[i] - pt.y();
        const double d = horizontal ? std::abs(dx) : std::sqrt(dx * dx + dy * dy);
        // (the first of points as near)
        if (!best || d < best.distance) {
            best = infoAt(s, set, i);
            best.distance = d;
        }
    }
    if (best)
        best.sign = pickSign(s, size_t(best.index));
    return best;
}

PickInfo pickNearest(const std::vector<PickSet>& sets, QPointF pt) {
    PickInfo best;
    for (size_t k = 0; k < sets.size(); ++k)
        if (const PickInfo info = pickPoint(sets, int(k), pt);
            info && info.distance < best.distance)
            best = info;
    return best;
}

PickInfo pickNext(const std::vector<PickSet>& sets, const PickInfo& from, bool right) {
    if (!from || size_t(from.set) >= sets.size())
        return {};
    const PickSet& s = sets[size_t(from.set)];
    const ptrdiff_t incr = right ? from.sign : -from.sign;
    ptrdiff_t i = from.index + incr;
    while (i >= 0 && size_t(i) < s.px.size() && !usable(s, size_t(i)))
        i += incr;
    if (i < 0 || size_t(i) >= s.px.size())
        return {};
    PickInfo info = infoAt(s, from.set, size_t(i));
    info.sign = from.sign;
    return info;
}

PickInfo pickVertical(const std::vector<PickSet>& sets, const PickInfo& from, double atX, bool up) {
    PickInfo best;
    double dist = std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < sets.size(); ++k) {
        if (int(k) == from.set)
            continue;
        const PickInfo info = pickPoint(sets, int(k), QPointF(atX, from.pos.y()), true);
        if (!info)
            continue;
        // the nearest above (up) or below
        const double dy = from.pos.y() - info.pos.y();
        if (std::abs(dy) < dist && (up ? dy > 0 : dy < 0)) {
            best = info;
            dist = std::abs(dy);
        }
    }
    return best;
}

QString pickText(const PickSet& set, const PickInfo& info, const QString& name, int sigFigs) {
    // Veusz Index.__str__(): 1-based, for xy plotters only
    const QString ix = set.indexed ? QStringLiteral("[%1]").arg(info.index + 1) : QString();
    return QStringLiteral("%1: %2%3 = %4, %5%3 = %6")
        .arg(name, set.xlabel, ix, format(info.x, set.xdate, sigFigs), set.ylabel,
             format(info.y, set.ydate, sigFigs));
}

} // namespace feusz::render
