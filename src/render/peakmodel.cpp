// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/peakmodel.h"

#include "core/curves.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;
using std::numbers::ln2;
using std::numbers::pi;

double median(Vec v) {
    if (v.empty())
        return 0;
    const auto middle = v.begin() + std::ptrdiff_t(v.size() / 2);
    std::nth_element(v.begin(), middle, v.end());
    return *middle;
}

} // namespace

QString PeakModel::width(int k) const {
    return oneWidth ? QStringLiteral("w") : QStringLiteral("w%1").arg(k);
}

QString PeakModel::mix(int k) const {
    return shape != Shape::PseudoVoigt ? QString()
           : oneWidth                  ? QStringLiteral("m")
                                       : QStringLiteral("m%1").arg(k);
}

QStringList PeakModel::names() const {
    QStringList out;
    for (int k = 1; k <= peaks; ++k) {
        out << position(k) << height(k);
        for (const QString& n : {width(k), mix(k)})
            if (!n.isEmpty() && !out.contains(n))
                out << n;
    }
    for (int i = 0; i < baseline; ++i)
        out << QStringLiteral("b%1").arg(i);
    return out;
}

QString PeakModel::peakText(int k) const {
    const QString distance = QStringLiteral("((x - %1)/%2)**2").arg(position(k), width(k));
    const QString gauss = QStringLiteral("exp(-4*log(2)*%1)").arg(distance);
    switch (shape) {
    case Shape::Gaussian:
        return QStringLiteral("%1*%2").arg(height(k), gauss);
    case Shape::Lorentzian:
        return QStringLiteral("%1/(1 + 4*%2)").arg(height(k), distance);
    case Shape::PseudoVoigt:
        break;
    }
    return QStringLiteral("%1*(%2/(1 + 4*%3) + (1 - %2)*%4)").arg(height(k), mix(k), distance, gauss);
}

QString PeakModel::baselineText() const {
    return baseline == 0   ? QString()
           : baseline == 1 ? QStringLiteral("b0")
                           : QStringLiteral("b0 + b1*x");
}

QString PeakModel::text() const {
    QStringList terms;
    if (baseline > 0)
        terms << baselineText();
    for (int k = 1; k <= peaks; ++k)
        terms << peakText(k);
    return terms.join(QStringLiteral(" + "));
}

FitFunction PeakModel::function(const QStringList& order) const {
    struct Place {
        size_t x, h, w, m;
    };
    std::vector<Place> places;
    const auto place = [&](const QString& n) { return size_t(std::max<qsizetype>(order.indexOf(n), 0)); };
    for (int k = 1; k <= peaks; ++k)
        places.push_back({place(position(k)), place(height(k)), place(width(k)), place(mix(k))});
    std::vector<size_t> line;
    for (int i = 0; i < baseline; ++i)
        line.push_back(place(QStringLiteral("b%1").arg(i)));
    return [places, line, shape = shape](const Vec& p, const Vec& at) {
        Vec out(at.size());
        for (size_t i = 0; i < at.size(); ++i) {
            double v = 0;
            for (size_t c = line.size(); c-- > 0;)
                v = v * at[i] + p[line[c]];
            for (const Place& k : places) {
                const double u = (at[i] - p[k.x]) / p[k.w];
                const double m = shape == Shape::Gaussian     ? 0
                                 : shape == Shape::Lorentzian ? 1
                                                              : p[k.m];
                double part = 0;
                if (m != 0)
                    part += m / (1 + 4 * u * u);
                if (m != 1)
                    part += (1 - m) * std::exp(-4 * ln2 * u * u);
                v += p[k.h] * part;
            }
            out[i] = v;
        }
        return out;
    };
}

double PeakModel::area(double mix) const {
    const double gauss = std::sqrt(pi / ln2) / 2, lorentz = pi / 2;
    return shape == Shape::Gaussian     ? gauss
           : shape == Shape::Lorentzian ? lorentz
                                        : gauss + mix * (lorentz - gauss);
}

double PeakModel::areaSlope() const {
    return shape == Shape::PseudoVoigt ? pi / 2 - std::sqrt(pi / ln2) / 2 : 0;
}

namespace {

// The data in the order of x, with the peaks upwards, and what is under them
struct Shown {
    Vec x, y, err;
    Vec over;              // y without the baseline
    double b0 = 0, b1 = 0; // the baseline
    double range = 0;      // of `over`
    double noise = 0;      // its standard deviation
    double step = 0;       // between the points

    size_t nearest(double at) const {
        const auto it = std::lower_bound(x.begin(), x.end(), at);
        if (it == x.end())
            return x.size() - 1;
        const size_t i = size_t(it - x.begin());
        return i > 0 && at - x[i - 1] < x[i] - at ? i - 1 : i;
    }
};

Shown shown(const PeakModel& model, const Vec& x, const Vec& y, const Vec& errors, double sign) {
    Shown s;
    std::vector<size_t> order(x.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return x[a] < x[b]; });
    for (const size_t i : order) {
        s.x.push_back(x[i]);
        s.y.push_back(sign * y[i]);
        s.err.push_back(errors.empty() ? 1. : errors[i]);
    }
    const size_t n = s.x.size();
    if (n == 0)
        return s;
    // a line with nearly all of the points over it: those over it count for
    // little (asymmetric least squares)
    if (model.baseline > 0) {
        const double middle = (s.x.front() + s.x.back()) / 2;
        Vec weight(n, 1.);
        double a = 0, b = 0;
        for (int round = 0; round < 50; ++round) {
            double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
            for (size_t i = 0; i < n; ++i) {
                const double u = s.x[i] - middle, w = weight[i];
                sw += w;
                sx += w * u;
                sy += w * s.y[i];
                sxx += w * u * u;
                sxy += w * u * s.y[i];
            }
            const double det = sw * sxx - sx * sx;
            b = model.baseline > 1 && det > 1e-12 * sw * sxx ? (sw * sxy - sx * sy) / det : 0;
            a = (sy - b * sx) / sw;
            bool same = true;
            for (size_t i = 0; i < n; ++i) {
                const double w = s.y[i] > a + b * (s.x[i] - middle) ? 0.01 : 0.99;
                same = same && w == weight[i];
                weight[i] = w;
            }
            if (same)
                break;
        }
        s.b0 = a - b * middle;
        s.b1 = b;
    }
    for (size_t i = 0; i < n; ++i)
        s.over.push_back(s.y[i] - s.b0 - s.b1 * s.x[i]);
    const auto [low, high] = std::minmax_element(s.over.begin(), s.over.end());
    s.range = *high - *low;
    // (how a point differs from the mean of its neighbours: 1.5 times its variance)
    Vec bends;
    for (size_t i = 1; i + 1 < n; ++i)
        bends.push_back(std::abs(s.over[i] - (s.over[i - 1] + s.over[i + 1]) / 2));
    if (n >= 10)
        s.noise = median(std::move(bends)) / 0.6745 / std::sqrt(1.5);
    s.step = n > 1 ? (s.x.back() - s.x.front()) / double(n - 1) : 1.;
    if (!(s.step > 0))
        s.step = 1;
    return s;
}

struct Guess {
    double x = 0, h = 0, w = 0;
};

// The peaks that stand out by `least`, the clearest first
std::vector<Guess> tops(const Shown& s, double least) {
    std::vector<CurvePeak> found = curvePeaks(s.x, s.over, least);
    std::stable_sort(found.begin(), found.end(), [](const CurvePeak& a, const CurvePeak& b) {
        return a.prominence > b.prominence;
    });
    std::vector<Guess> out;
    for (const CurvePeak& p : found)
        if (p.y > 0)
            out.push_back({p.x, p.y, std::max(p.width, s.step)});
    if (out.empty() && !s.x.empty()) {
        // (it may be at the end)
        const size_t i = size_t(std::max_element(s.over.begin(), s.over.end()) - s.over.begin());
        out.push_back({s.x[i], s.over[i], std::max((s.x.back() - s.x.front()) / 5, s.step)});
    }
    return out;
}

// The height and the width of what is at `at`
Guess about(const Shown& s, double at) {
    const size_t i = s.nearest(at), n = s.x.size();
    const double h = s.over[i] > 0 ? s.over[i] : std::max(s.range / 10, s.noise);
    // (to where it is half as high, on the nearer side)
    double half = s.x.back() - s.x.front();
    for (size_t j = i + 1; j < n; ++j)
        if (s.over[j] <= h / 2) {
            half = std::min(half, s.x[j] - s.x[i]);
            break;
        }
    for (size_t j = i; j-- > 0;)
        if (s.over[j] <= h / 2) {
            half = std::min(half, s.x[i] - s.x[j]);
            break;
        }
    return {at, h, std::max(2 * half, s.step)};
}

// The peaks fitted, with a baseline
struct Tried {
    std::vector<Guess> peaks;
    double b0 = 0, b1 = 0;
    double chi2 = std::numeric_limits<double>::infinity();
    Vec left; // over the peaks and the baseline
};

Tried tried(const PeakModel& like, const Shown& s, const std::vector<Guess>& from) {
    PeakModel model = like;
    model.peaks = int(from.size());
    model.oneWidth = false;
    // (with the parts of a pseudo-Voigt peak equal)
    const QStringList names = model.names();
    const FitFunction whole = model.function(names);
    std::vector<size_t> places;
    Vec start, all(size_t(names.size()), 0.5);
    for (qsizetype i = 0; i < names.size(); ++i) {
        const QChar kind = names[i][0];
        if (kind == QLatin1Char('m'))
            continue;
        const size_t k = size_t(names[i].mid(1).toInt());
        places.push_back(size_t(i));
        start.push_back(kind == QLatin1Char('x')   ? from[k - 1].x
                        : kind == QLatin1Char('h') ? from[k - 1].h
                        : kind == QLatin1Char('w') ? from[k - 1].w
                        : k == 0                   ? s.b0
                                                   : s.b1);
    }
    const FitFunction func = [&](const Vec& p, const Vec& at) {
        Vec q = all;
        for (size_t i = 0; i < places.size(); ++i)
            q[places[i]] = p[i];
        return whole(q, at);
    };
    Tried out;
    out.peaks = from;
    if (start.size() > s.x.size())
        return out;
    QStringList log;
    const FitLMResult r = fitLM(func, start, s.x, s.y, s.err, log, 1e-5, 40, 1e-3, true);
    bool good = std::isfinite(r.chi2);
    const double span = s.x.back() - s.x.front();
    std::vector<Guess> peaks = from;
    for (size_t i = 0; i < places.size(); ++i) {
        const QString& name = names[qsizetype(places[i])];
        const double v = r.params[i];
        const size_t k = size_t(name.mid(1).toInt());
        if (name[0] == QLatin1Char('x')) {
            peaks[k - 1].x = v;
            good = good && v >= s.x.front() && v <= s.x.back();
        } else if (name[0] == QLatin1Char('h')) {
            peaks[k - 1].h = v;
            good = good && v > 0 && v < 10 * s.range;
        } else if (name[0] == QLatin1Char('w')) {
            peaks[k - 1].w = std::abs(v);
            // (one point or everything is no peak)
            good = good && std::abs(v) > s.step / 2 && std::abs(v) < span;
        } else {
            (k == 0 ? out.b0 : out.b1) = v;
        }
    }
    if (!good) {
        out.b0 = s.b0;
        out.b1 = s.b1;
        return out;
    }
    out.peaks = std::move(peaks);
    out.chi2 = r.chi2;
    const Vec f = func(r.params, s.x);
    for (size_t i = 0; i < f.size(); ++i)
        out.left.push_back(s.y[i] - f[i]);
    return out;
}

// The peaks fitted from `from`, or if that fails from narrower or wider ones
Tried triedWidths(const PeakModel& model, const Shown& s, const std::vector<Guess>& from) {
    Tried first = tried(model, s, from);
    for (const double by : {0.6, 1.5}) {
        if (!first.left.empty())
            break;
        std::vector<Guess> other = from;
        for (Guess& g : other)
            g.w *= by;
        if (Tried t = tried(model, s, other); !t.left.empty())
            return t;
    }
    return first;
}

// One more peak than `now`: where the most is left, or one of them in two
std::vector<Guess> oneMore(const PeakModel& model, const Shown& s, const Tried& now) {
    const size_t n = s.x.size();
    Vec left = now.left;
    if (left.empty()) {
        // (the fit failed: without the peaks as they were guessed)
        PeakModel gauss;
        gauss.peaks = int(now.peaks.size());
        Vec p;
        for (const Guess& g : now.peaks)
            p.insert(p.end(), {g.x, g.h, g.w});
        const Vec f = gauss.function(gauss.names())(p, s.x);
        for (size_t i = 0; i < n; ++i)
            left.push_back(s.over[i] - f[i]);
    }
    Vec widths;
    for (const Guess& g : now.peaks)
        widths.push_back(g.w);
    const double usual = std::max(median(widths), s.step);
    // (the mean of neighbours, against the noise)
    size_t place = 0;
    double most = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < n; ++i) {
        double sum = 0, weight = 0;
        for (size_t j = i > 2 ? i - 2 : 0; j < std::min(n, i + 3); ++j) {
            const double w = std::abs(s.x[j] - s.x[i]) <= usual / 4 ? 1. : 0.;
            sum += w * left[j];
            weight += w;
        }
        if (sum / weight > most) {
            most = sum / weight;
            place = i;
        }
    }
    std::vector<Guess> added = now.peaks;
    added.push_back({s.x[place], std::max(most, s.range * 1e-3), usual});

    // (those with the most left about them)
    std::vector<std::pair<double, size_t>> about;
    for (size_t k = 0; k < now.peaks.size(); ++k) {
        double sum = 0;
        for (size_t i = 0; i < n; ++i)
            if (std::abs(s.x[i] - now.peaks[k].x) <= now.peaks[k].w)
                sum += left[i] * left[i] / (s.err[i] * s.err[i]);
        about.emplace_back(-sum, k);
    }
    std::sort(about.begin(), about.end());
    Tried best = triedWidths(model, s, added);
    for (size_t k = 0; k < std::min<size_t>(about.size(), 4); ++k) {
        std::vector<Guess> split = now.peaks;
        const Guess whole = split[about[k].second];
        split[about[k].second] = {whole.x - 0.35 * whole.w, 0.6 * whole.h, 0.7 * whole.w};
        split.push_back({whole.x + 0.35 * whole.w, 0.6 * whole.h, 0.7 * whole.w});
        if (Tried t = tried(model, s, split); t.chi2 < best.chi2)
            best = std::move(t);
    }
    return best.peaks;
}

} // namespace

int countPeaks(const PeakModel& model, const std::vector<double>& x, const std::vector<double>& y,
               double sign) {
    const Shown s = shown(model, x, y, {}, sign);
    if (s.x.empty())
        return 0;
    return int(tops(s, std::max(0.1 * s.range, 6 * s.noise)).size());
}

QVariantMap peakStarts(const PeakModel& model, const std::vector<double>& x,
                       const std::vector<double>& y, const std::vector<double>& errors, double sign,
                       const QVariantMap& given, const QVariantMap& lower,
                       const QVariantMap& upper) {
    const Shown s = shown(model, x, y, errors, sign);
    if (s.x.empty())
        return given;
    const size_t count = size_t(model.peaks);
    std::vector<std::optional<Guess>> chosen(count);
    std::vector<Guess> peaks; // those whose place is given, and then the others
    for (size_t k = 0; k < count; ++k) {
        const QString name = model.position(int(k) + 1);
        if (const auto it = given.find(name); it != given.end()) {
            chosen[k] = about(s, it->toDouble());
        } else if (lower.contains(name) && upper.contains(name)) {
            // (the highest there)
            const double from = lower.value(name).toDouble(), to = upper.value(name).toDouble();
            double at = (from + to) / 2, most = -std::numeric_limits<double>::infinity();
            for (size_t i = 0; i < s.x.size(); ++i)
                if (s.x[i] >= from && s.x[i] <= to && s.over[i] > most) {
                    most = s.over[i];
                    at = s.x[i];
                }
            chosen[k] = about(s, at);
        }
        if (chosen[k])
            peaks.push_back(*chosen[k]);
    }
    const size_t known = peaks.size();
    double b0 = s.b0, b1 = s.b1;
    if (known < count) {
        for (const Guess& g : tops(s, std::max(6 * s.noise, 1e-6 * s.range))) {
            if (peaks.size() == count)
                break;
            if (std::none_of(peaks.begin(), peaks.begin() + std::ptrdiff_t(known),
                             [&](const Guess& p) { return std::abs(p.x - g.x) < p.w / 2; }))
                peaks.push_back(g);
        }
        // (as wide as they are over the baseline, but not into the next)
        for (size_t k = known; k < peaks.size(); ++k) {
            double next = std::numeric_limits<double>::infinity();
            for (size_t j = 0; j < peaks.size(); ++j)
                if (j != k)
                    next = std::min(next, std::abs(peaks[j].x - peaks[k].x));
            peaks[k].w = std::max(std::min(about(s, peaks[k].x).w, 1.2 * next), s.step);
        }
        while (peaks.size() < count)
            peaks = oneMore(model, s, peaks.empty() ? Tried{} : triedWidths(model, s, peaks));
        const Tried all = triedWidths(model, s, peaks);
        peaks = all.peaks;
        if (!all.left.empty()) {
            b0 = all.b0;
            b1 = all.b1;
        }
        std::sort(peaks.begin() + std::ptrdiff_t(known), peaks.end(),
                  [](const Guess& a, const Guess& b) { return a.x < b.x; });
        for (size_t k = 0, next = known; k < count; ++k)
            if (!chosen[k])
                chosen[k] = peaks[next++];
    }

    QVariantMap out;
    Vec widths;
    for (size_t k = 0; k < count; ++k) {
        const int number = int(k) + 1;
        out[model.position(number)] = chosen[k]->x;
        out[model.height(number)] = sign * chosen[k]->h;
        out[model.width(number)] = chosen[k]->w;
        widths.push_back(chosen[k]->w);
        if (const QString m = model.mix(number); !m.isEmpty())
            out[m] = 0.5;
    }
    if (model.oneWidth && count > 0)
        out[model.width(1)] = median(widths);
    if (model.baseline > 0)
        out[QStringLiteral("b0")] = sign * b0;
    if (model.baseline > 1)
        out[QStringLiteral("b1")] = sign * b1;
    // (within the bounds, not at them: the fit would hardly leave)
    for (auto it = out.begin(); it != out.end(); ++it) {
        const auto lo = lower.find(it.key()), hi = upper.find(it.key());
        const double v = it->toDouble();
        if (lo != lower.end() && hi != upper.end()) {
            const double from = lo->toDouble(), to = hi->toDouble();
            if (!(v > from && v < to))
                *it = v <= from ? from + (to - from) / 10 : to - (to - from) / 10;
        } else if (lo != lower.end() && v <= lo->toDouble()) {
            *it = lo->toDouble() + 0.1 * std::max(std::abs(v), std::abs(lo->toDouble()));
        } else if (hi != upper.end() && v >= hi->toDouble()) {
            *it = hi->toDouble() - 0.1 * std::max(std::abs(v), std::abs(hi->toDouble()));
        }
    }
    for (auto it = given.begin(); it != given.end(); ++it)
        if (out.contains(it.key()))
            out[it.key()] = it->toDouble();
    return out;
}

} // namespace feusz::render
