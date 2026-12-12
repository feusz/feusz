// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/qtloops/beziers.cpp (Schneider's algorithm from
// "Graphics Gems", Academic Press, 1990, as in Inkscape; GPL: Philip J.
// Schneider, Lauris Kaplinski, Ximian, Inc., Monash University, Jeremy
// Sanders), beziers_qtwrap.cpp and qtloops.cpp.
#include "render/beziers.h"

#include <QLineF>

#include <cmath>
#include <vector>

namespace feusz::render {

namespace {

using Pt = QPointF;

// (Veusz unconstrained_tangent)
const Pt kFree(0, 0);

bool isZero(const Pt& p) {
    return p.isNull();
}

Pt unitVector(const Pt& p) {
    return p / std::sqrt(p.x() * p.x() + p.y() * p.y());
}

double dot(const Pt& a, const Pt& b) {
    return a.x() * b.x() + a.y() * b.y();
}

double l2(const Pt& p) {
    return std::hypot(p.x(), p.y());
}

double lensq(const Pt& p) {
    return dot(p, p);
}

Pt rot90(const Pt& p) {
    return Pt(-p.y(), p.x());
}

// Bezier multipliers (Veusz B0 to B3)
double b0(double u) {
    return (1 - u) * (1 - u) * (1 - u);
}
double b1(double u) {
    return 3 * u * (1 - u) * (1 - u);
}
double b2(double u) {
    return 3 * u * u * (1 - u);
}
double b3(double u) {
    return u * u * u;
}

// Veusz bezier_pt(): the Bezier curve of `degree` (at most 3) at `t`
Pt bezierPt(int degree, const Pt v[], double t) {
    static const int pascal[4][4] = {{1}, {1, 1}, {1, 2, 1}, {1, 3, 3, 1}};
    const double s = 1 - t;
    double spow[4] = {1, s, 0, 0};
    double tpow[4] = {1, t, 0, 0};
    for (int i = 1; i < degree; ++i) {
        spow[i + 1] = spow[i] * s;
        tpow[i + 1] = tpow[i] * t;
    }
    Pt ret = spow[degree] * v[0];
    for (int i = 1; i <= degree; ++i)
        ret += pascal[degree][i] * spow[degree - i] * tpow[i] * v[i];
    return ret;
}

// Veusz sp_darray_left_tangent(d, len)
Pt leftTangent(const Pt d[]) {
    return unitVector(d[1] - d[0]);
}

// Veusz sp_darray_right_tangent(d, len): backwards, at the last point
Pt rightTangent(const Pt d[], int len) {
    return unitVector(d[len - 2] - d[len - 1]);
}

// Veusz sp_darray_left_tangent(d, len, tolerance_sq)
Pt leftTangent(const Pt d[], int len, double toleranceSq) {
    for (int i = 1;;) {
        const Pt t = d[i] - d[0];
        const double distsq = dot(t, t);
        if (toleranceSq < distsq)
            return unitVector(t);
        ++i;
        if (i == len)
            return distsq == 0 ? leftTangent(d) : unitVector(t);
    }
}

// Veusz sp_darray_right_tangent(d, len, tolerance_sq)
Pt rightTangent(const Pt d[], int len, double toleranceSq) {
    const int last = len - 1;
    for (int i = last - 1;; --i) {
        const Pt t = d[i] - d[last];
        const double distsq = dot(t, t);
        if (toleranceSq < distsq)
            return unitVector(t);
        if (i == 0)
            return distsq == 0 ? rightTangent(d, len) : unitVector(t);
    }
}

// Veusz sp_darray_center_tangent(): backwards, at d[center]
Pt centerTangent(const Pt d[], int center) {
    const Pt ret = d[center + 1] == d[center - 1] ? rot90(d[center] - d[center - 1])
                                                  : d[center - 1] - d[center + 1];
    return unitVector(ret);
}

// Veusz copy_without_nans_or_adjacent_duplicates()
std::vector<Pt> withoutNansOrDuplicates(const QPolygonF& src) {
    std::vector<Pt> out;
    for (const Pt& p : src)
        if (!std::isnan(p.x()) && !std::isnan(p.y()) && (out.empty() || p != out.back()))
            out.push_back(p);
    return out;
}

// Veusz chord_length_parameterize()
void chordLengthParameterize(const Pt d[], double u[], int len) {
    u[0] = 0;
    for (int i = 1; i < len; ++i)
        u[i] = u[i - 1] + l2(d[i] - d[i - 1]);
    const double total = u[len - 1];
    if (total == 0)
        return;
    if (std::isfinite(total))
        for (int i = 1; i < len; ++i)
            u[i] /= total;
    else
        for (int i = 1; i < len; ++i)
            u[i] = i / double(len - 1);
    u[len - 1] = 1;
}

// Veusz estimate_lengths(): the least-squares lengths of the tangents
void estimateLengths(Pt bezier[], const Pt data[], const double u[], int len, const Pt& tHat1,
                     const Pt& tHat2) {
    double c[2][2] = {{0, 0}, {0, 0}};
    double x[2] = {0, 0};
    bezier[0] = data[0];
    bezier[3] = data[len - 1];
    for (int i = 0; i < len; ++i) {
        const double v0 = b0(u[i]), v1 = b1(u[i]), v2 = b2(u[i]), v3 = b3(u[i]);
        const Pt a1 = v1 * tHat1;
        const Pt a2 = v2 * tHat2;
        c[0][0] += dot(a1, a1);
        c[0][1] += dot(a1, a2);
        c[1][0] = c[0][1];
        c[1][1] += dot(a2, a2);
        const Pt shortfall = data[i] - (v0 + v1) * bezier[0] - (v2 + v3) * bezier[3];
        x[0] += dot(a1, shortfall);
        x[1] += dot(a2, shortfall);
    }
    double alphaL = 0, alphaR = 0;
    const double detC0C1 = c[0][0] * c[1][1] - c[1][0] * c[0][1];
    if (detC0C1 != 0) {
        alphaL = (x[0] * c[1][1] - x[1] * c[0][1]) / detC0C1;
        alphaR = (c[0][0] * x[1] - c[0][1] * x[0]) / detC0C1;
    } else if (const double c0 = c[0][0] + c[0][1]; c0 != 0) {
        alphaL = alphaR = x[0] / c0;
    } else if (const double c1 = c[1][0] + c[1][1]; c1 != 0) {
        alphaL = alphaR = x[1] / c1;
    }
    // (the Wu/Barsky heuristic)
    if (alphaL < 1e-6 || alphaR < 1e-6)
        alphaL = alphaR = l2(data[len - 1] - data[0]) / 3;
    bezier[1] = alphaL * tHat1 + bezier[0];
    bezier[2] = alphaR * tHat2 + bezier[3];
}

// Veusz estimate_bi()
void estimateBi(Pt bezier[4], int ei, const Pt data[], const double u[], int len) {
    const int oi = 3 - ei;
    Pt num(0, 0);
    double den = 0;
    for (int i = 0; i < len; ++i) {
        const double b[4] = {b0(u[i]), b1(u[i]), b2(u[i]), b3(u[i])};
        num.rx() += b[ei] * (b[0] * bezier[0].x() + b[oi] * bezier[0].x() + b[3] * bezier[3].x() -
                             data[i].x());
        num.ry() += b[ei] * (b[0] * bezier[0].y() + b[oi] * bezier[0].y() + b[3] * bezier[3].y() -
                             data[i].y());
        den -= b[ei] * b[ei];
    }
    bezier[ei] = den != 0 ? num / den : (oi * bezier[0] + ei * bezier[3]) / 3;
}

// Veusz generate_bezier()
void generateBezier(Pt bezier[], const Pt data[], const double u[], int len, const Pt& tHat1,
                    const Pt& tHat2, double toleranceSq) {
    const bool est1 = isZero(tHat1);
    const bool est2 = isZero(tHat2);
    Pt estTHat1 = est1 ? leftTangent(data, len, toleranceSq) : tHat1;
    const Pt estTHat2 = est2 ? rightTangent(data, len, toleranceSq) : tHat2;
    estimateLengths(bezier, data, u, len, estTHat1, estTHat2);
    if (est1) {
        estimateBi(bezier, 1, data, u, len);
        if (bezier[1] != bezier[0])
            estTHat1 = unitVector(bezier[1] - bezier[0]);
        estimateLengths(bezier, data, u, len, estTHat1, estTHat2);
    }
}

// Veusz NewtonRaphsonRootFind()
double newtonRaphsonRootFind(const Pt q[], const Pt& p, double u) {
    Pt q1[3], q2[2];
    for (int i = 0; i < 3; ++i)
        q1[i] = 3.0 * (q[i + 1] - q[i]);
    for (int i = 0; i < 2; ++i)
        q2[i] = 2.0 * (q1[i + 1] - q1[i]);
    const Pt qu = bezierPt(3, q, u);
    const Pt q1u = bezierPt(2, q1, u);
    const Pt q2u = bezierPt(1, q2, u);
    const Pt diff = qu - p;
    const double numerator = dot(diff, q1u);
    const double denominator = dot(q1u, q1u) + dot(diff, q2u);
    double improved = u;
    if (denominator > 0)
        improved = u - numerator / denominator;
    else if (numerator > 0)
        improved = u * .98 - .01;
    else if (numerator < 0)
        improved = .031 + u * .98;
    if (!std::isfinite(improved))
        improved = u;
    else if (improved < 0)
        improved = 0;
    else if (improved > 1)
        improved = 1;
    // (not worse than `u`)
    const double diffLensq = lensq(diff);
    for (double proportion = .125;; proportion += .125) {
        if (lensq(bezierPt(3, q, improved) - p) <= diffLensq)
            break;
        if (proportion > 1) {
            improved = u;
            break;
        }
        improved = (1 - proportion) * improved + proportion * u;
    }
    return improved;
}

// Veusz reparameterize()
void reparameterize(const Pt d[], int len, double u[], const Pt bezier[]) {
    for (int i = 1; i < len - 1; ++i)
        u[i] = newtonRaphsonRootFind(bezier, d[i], u[i]);
}

// Veusz compute_hook()
double computeHook(const Pt& a, const Pt& b, double u, const Pt bezier[], double tolerance) {
    const Pt p = bezierPt(3, bezier, u);
    const double dist = l2(.5 * (a + b) - p);
    if (dist < tolerance)
        return 0;
    return dist / (l2(b - a) * 0.2 + tolerance);
}

// Veusz compute_max_error_ratio(): negative for a hook (a corner)
double computeMaxErrorRatio(const Pt d[], const double u[], int len, const Pt bezier[],
                            double tolerance, int* splitPoint) {
    double maxDistsq = 0, maxHookRatio = 0;
    int snapEnd = 0;
    Pt prev = bezier[0];
    for (int i = 1; i < len; ++i) {
        const Pt curr = bezierPt(3, bezier, u[i]);
        if (const double distsq = lensq(curr - d[i]); distsq > maxDistsq) {
            maxDistsq = distsq;
            *splitPoint = i;
        }
        if (const double hook = computeHook(prev, curr, .5 * (u[i - 1] + u[i]), bezier, tolerance);
            maxHookRatio < hook) {
            maxHookRatio = hook;
            snapEnd = i;
        }
        prev = curr;
    }
    const double distRatio = std::sqrt(maxDistsq) / tolerance;
    if (maxHookRatio <= distRatio)
        return distRatio;
    *splitPoint = snapEnd - 1;
    return -maxHookRatio;
}

// Veusz sp_bezier_fit_cubic_full(): the number of cubics, or -1
int fitCubicFull(Pt bezier[], const Pt data[], int len, const Pt& tHat1, const Pt& tHat2,
                 double error, int maxBeziers) {
    const int maxIterations = 4;
    if (len < 2)
        return 0;
    if (len == 2) {
        bezier[0] = data[0];
        bezier[3] = data[1];
        const double dist = l2(data[1] - data[0]) / 3;
        if (std::isnan(dist)) {
            bezier[1] = bezier[0];
            bezier[2] = bezier[3];
        } else {
            bezier[1] = isZero(tHat1) ? (2 * bezier[0] + bezier[3]) / 3 : bezier[0] + dist * tHat1;
            bezier[2] = isZero(tHat2) ? (bezier[0] + 2 * bezier[3]) / 3 : bezier[3] + dist * tHat2;
        }
        return 1;
    }
    int splitPoint = 0;
    bool isCorner = false;
    {
        std::vector<double> u(static_cast<size_t>(len));
        chordLengthParameterize(data, u.data(), len);
        if (u[size_t(len - 1)] == 0)
            return 0; // (every point the same)
        generateBezier(bezier, data, u.data(), len, tHat1, tHat2, error);
        reparameterize(data, len, u.data(), bezier);
        const double tolerance = std::sqrt(error + 1e-9);
        double ratio = computeMaxErrorRatio(data, u.data(), len, bezier, tolerance, &splitPoint);
        if (std::abs(ratio) <= 1)
            return 1;
        if (0 <= ratio && ratio <= 3)
            for (int i = 0; i < maxIterations; ++i) {
                generateBezier(bezier, data, u.data(), len, tHat1, tHat2, error);
                reparameterize(data, len, u.data(), bezier);
                ratio = computeMaxErrorRatio(data, u.data(), len, bezier, tolerance, &splitPoint);
                if (std::abs(ratio) <= 1)
                    return 1;
            }
        isCorner = ratio < 0;
    }
    if (isCorner) {
        if (splitPoint == 0) {
            if (isZero(tHat1))
                ++splitPoint; // (a spike even with a free tangent)
            else
                return fitCubicFull(bezier, data, len, kFree, tHat2, error, maxBeziers);
        } else if (splitPoint == len - 1) {
            if (isZero(tHat2))
                --splitPoint;
            else
                return fitCubicFull(bezier, data, len, tHat1, kFree, error, maxBeziers);
        }
    }
    if (maxBeziers <= 1)
        return -1;
    // split at the point of largest error and fit each side
    Pt recTHat1 = kFree, recTHat2 = kFree;
    if (isCorner) {
        if (!(0 < splitPoint && splitPoint < len - 1))
            return -1;
    } else {
        recTHat2 = centerTangent(data, splitPoint);
        recTHat1 = -recTHat2;
    }
    const int nsegs1 =
        fitCubicFull(bezier, data, splitPoint + 1, tHat1, recTHat2, error, maxBeziers - 1);
    if (nsegs1 < 0)
        return -1;
    const int nsegs2 = fitCubicFull(bezier + nsegs1 * 4, data + splitPoint, len - splitPoint,
                                    recTHat1, tHat2, error, maxBeziers - nsegs1);
    if (nsegs2 < 0)
        return -1;
    return nsegs1 + nsegs2;
}

} // namespace

QPolygonF bezierFitCubicTight(const QPolygonF& data, double looseness) {
    // (Veusz starts its result with as many zero points as it then adds:
    // QPolygonF(n) and then <<. They make a cubic at the origin with no
    // length, which draws nothing, so Feusz leaves them out.)
    const qsizetype len = data.size();
    QPolygonF out;
    if (len < 2)
        return out;
    if (len == 2) {
        out << data[0] << data[0] << data[1] << data[1];
        return out;
    }
    for (qsizetype i = 1; i < len; ++i) {
        const QPointF pt1 = data[i - 1], pt2 = data[i];
        QPointF pt0, pt3;
        double f1 = 0, f2 = 0;
        if (i == 1) {
            pt0 = data[i - 1];
            pt3 = data[i + 1];
            f1 = looseness / 1.5;
            f2 = looseness / 3.0;
        } else if (i == len - 1) {
            pt0 = data[i - 2];
            pt3 = data[i];
            f1 = looseness / 3.0;
            f2 = looseness / 1.5;
        } else {
            pt0 = data[i - 2];
            pt3 = data[i + 1];
            f1 = looseness / 3.0;
            f2 = looseness / 3.0;
        }
        const double d02 = QLineF(pt0, pt2).length();
        const double d12 = QLineF(pt1, pt2).length();
        const double d13 = QLineF(pt1, pt3).length();
        const bool c1 = d02 < d12 * 3.0;
        const bool c2 = d13 < d12 * 3.0;
        if (!(c1 && c2)) {
            f1 = d12 / d02 / 2.0;
            f2 = d12 / d13 / 2.0;
            if (c1)
                f1 = f2;
            if (c2)
                f2 = f1;
        }
        out << pt1 << pt1 + (pt2 - pt0) * f1 << pt2 + (pt1 - pt3) * f2 << pt2;
    }
    return out;
}

QPolygonF bezierFitCubicMulti(const QPolygonF& data, double error, int maxBeziers) {
    // (Veusz sp_bezier_fit_cubic_r())
    if (data.isEmpty() || maxBeziers < 1 || error < 0)
        return {};
    const std::vector<Pt> uniq = withoutNansOrDuplicates(data);
    if (uniq.size() < 2)
        return {};
    std::vector<Pt> out(size_t(maxBeziers) * 4);
    const int n =
        fitCubicFull(out.data(), uniq.data(), int(uniq.size()), kFree, kFree, error, maxBeziers);
    if (n < 0)
        return {};
    return QPolygonF(QList<QPointF>(out.begin(), out.begin() + ptrdiff_t(n) * 4));
}

void addCubicsToPainterPath(QPainterPath& path, const QPolygonF& cubics) {
    QPointF last(-999999, -999999);
    for (qsizetype i = 0; i + 3 < cubics.size(); i += 4) {
        if (last != cubics[i])
            path.moveTo(cubics[i]);
        path.cubicTo(cubics[i + 1], cubics[i + 2], cubics[i + 3]);
        last = cubics[i + 3];
    }
}

} // namespace feusz::render
