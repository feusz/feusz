// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/histo.h"

#include "render/axis.h"
#include "render/clip.h"
#include "render/errorbars.h"
#include "render/markers.h"
#include "render/plotters.h"
#include "render/style.h"

#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

// numpy's pairwise summation of float64 (a reduction starts from the
// first value)
double pairwise(const double* a, size_t n) {
    if (n < 8) {
        double res = 0.;
        for (size_t i = 0; i < n; ++i)
            res += a[i];
        return res;
    }
    if (n <= 128) {
        double r[8];
        for (size_t j = 0; j < 8; ++j)
            r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8)
            for (size_t j = 0; j < 8; ++j)
                r[j] += a[i + j];
        double res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i)
            res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwise(a, n2) + pairwise(a + n2, n - n2);
}
double npSum(const Vec& v) {
    return v.empty() ? 0. : v[0] + pairwise(v.data() + 1, v.size() - 1);
}
double npMean(const Vec& v) {
    return npSum(v) / double(v.size());
}
// numpy.std() (ddof 0)
double npStd(const Vec& v) {
    const double mean = npMean(v);
    Vec sq(v.size());
    for (size_t i = 0; i < v.size(); ++i)
        sq[i] = (v[i] - mean) * (v[i] - mean);
    return std::sqrt(npSum(sq) / double(v.size()));
}
// numpy.percentile(), linear method, of sorted values
double npPercentile(const Vec& sorted, double q) {
    const double virt = double(sorted.size() - 1) * (q / 100);
    const double prev = std::floor(virt);
    const size_t i = size_t(prev);
    const size_t inext = std::min(i + 1, sorted.size() - 1);
    const double t = virt - prev;
    // numpy _lerp()
    const double a = sorted[i], b = sorted[inext], diff = b - a;
    return t >= 0.5 ? b - diff * (1 - t) : a + diff * t;
}
double ptp(const Vec& x) {
    const auto [mn, mx] = std::minmax_element(x.begin(), x.end());
    return *mx - *mn;
}

// numpy _hist_bin_selectors: the bin width; nullopt for unknown ones
std::optional<double> binWidth(const QString& name, const Vec& x) {
    const double n = double(x.size());
    auto sturges = [&] { return ptp(x) / (std::log2(n) + 1.0); };
    auto fd = [&] {
        Vec s = x;
        std::sort(s.begin(), s.end());
        const double iqr = npPercentile(s, 75) - npPercentile(s, 25);
        return 2.0 * iqr * std::pow(n, -1.0 / 3.0);
    };
    if (name == QLatin1String("sqrt"))
        return ptp(x) / std::sqrt(n);
    if (name == QLatin1String("sturges"))
        return sturges();
    if (name == QLatin1String("rice"))
        return ptp(x) / (2.0 * std::pow(n, 1.0 / 3));
    if (name == QLatin1String("scott"))
        return std::pow(24.0 * std::pow(std::numbers::pi, 0.5) / n, 1.0 / 3.0) * npStd(x);
    if (name == QLatin1String("fd"))
        return fd();
    if (name == QLatin1String("auto")) {
        const double f = fd(), s = sturges();
        return f != 0 ? std::min(f, s) : s;
    }
    if (name == QLatin1String("doane")) {
        if (x.size() > 2) {
            const double sg1 = std::sqrt(6.0 * (n - 2) / ((n + 1.0) * (n + 3)));
            const double sigma = npStd(x);
            if (sigma > 0.0) {
                const double mean = npMean(x);
                Vec t(x.size());
                for (size_t i = 0; i < x.size(); ++i)
                    t[i] = std::pow((x[i] - mean) / sigma, 3);
                const double g1 = npMean(t);
                return ptp(x) / (1.0 + std::log2(n) + std::log2(1.0 + std::abs(g1) / sg1));
            }
        }
        return 0.0;
    }
    return std::nullopt; // (stone: stoneWidth())
}

// numpy.linspace(first, last, n + 1)
Vec linspace(double first, double last, size_t n) {
    Vec out(n + 1);
    const double delta = last - first;
    const double step = delta / double(n);
    for (size_t i = 0; i <= n; ++i)
        out[i] = step == 0 ? double(i) / double(n) * delta + first : double(i) * step + first;
    out[n] = last;
    return out;
}

// numpy.histogram(..., density=None): the counts, weighted if given
Vec countUniform(const Vec& a, const std::optional<Vec>& w, const Vec& edges, double first,
                 double last, size_t n) {
    Vec counts(n, 0.);
    const double denom = last - first;
    for (size_t k = 0; k < a.size(); ++k) {
        const double x = a[k];
        if (!(x >= first && x <= last))
            continue;
        const double f = ((x - first) / denom) * double(n);
        auto i = std::ptrdiff_t(f);
        if (i == std::ptrdiff_t(n))
            --i;
        if (x < edges[size_t(i)])
            --i;
        if (x >= edges[size_t(i) + 1] && i != std::ptrdiff_t(n) - 1)
            ++i;
        counts[size_t(i)] += w ? (*w)[k] : 1.;
    }
    return counts;
}

// numpy _hist_bin_stone(): the width of the number of bins, of 1 to
// max(100, sqrt(n)), with the least estimated L2 risk (the first if
// several), over `first` to `last`
double stoneWidth(const Vec& x, double first, double last) {
    const size_t n = x.size();
    const double ptpx = ptp(x);
    if (n <= 1 || ptpx == 0)
        return 0;
    auto jhat = [&](size_t nbins) {
        const double hh = ptpx / double(nbins);
        const Vec counts =
            countUniform(x, std::nullopt, linspace(first, last, nbins), first, last, nbins);
        double dot = 0;
        for (double c : counts)
            dot += (c / double(n)) * (c / double(n));
        return (2 - double(n + 1) * dot) / hh;
    };
    const size_t upper = std::max<size_t>(100, size_t(std::sqrt(double(n))));
    size_t best = 1;
    double bestRisk = jhat(1);
    for (size_t nbins = 2; nbins <= upper; ++nbins)
        if (const double r = jhat(nbins); r < bestRisk) {
            bestRisk = r;
            best = nbins;
        }
    return ptpx / double(best);
}

Vec countEdges(const Vec& a, const std::optional<Vec>& w, const Vec& edges) {
    std::vector<size_t> order(a.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t i, size_t j) { return a[i] < a[j]; });
    Vec sa(a.size()), cw(a.size() + 1, 0.);
    for (size_t i = 0; i < a.size(); ++i) {
        sa[i] = a[order[i]];
        cw[i + 1] = cw[i] + (w ? (*w)[order[i]] : 1.);
    }
    // numpy _search_sorted_inclusive()
    Vec cum(edges.size());
    for (size_t i = 0; i < edges.size(); ++i) {
        const auto it = i + 1 < edges.size()
                            ? std::lower_bound(sa.begin(), sa.end(), edges[i])
                            : std::upper_bound(sa.begin(), sa.end(), edges[i]);
        cum[i] = cw[size_t(it - sa.begin())];
    }
    Vec counts(edges.size() - 1);
    for (size_t i = 0; i + 1 < edges.size(); ++i)
        counts[i] = cum[i + 1] - cum[i];
    return counts;
}

// Veusz scaling_fwd and scaling_bkd
double scaleFwd(const QString& s, double x) {
    if (s == QLatin1String("sqrt"))
        return std::sqrt(x);
    if (s == QLatin1String("log"))
        return std::log(x);
    if (s == QLatin1String("arcsinh"))
        return std::asinh(x);
    if (s == QLatin1String("exp"))
        return std::exp(x);
    if (s == QLatin1String("sqr"))
        return x * x;
    if (s == QLatin1String("sinh"))
        return std::sinh(x);
    return x;
}
double scaleBkd(const QString& s, double x) {
    if (s == QLatin1String("sqrt"))
        return x * x;
    if (s == QLatin1String("log"))
        return std::exp(x);
    if (s == QLatin1String("arcsinh"))
        return std::sinh(x);
    if (s == QLatin1String("exp"))
        return std::log(x);
    if (s == QLatin1String("sqr"))
        return std::sqrt(x);
    if (s == QLatin1String("sinh"))
        return std::asinh(x);
    return x;
}

// (as the setting numbins allows; a value far from the others makes some
// estimators ask for billions)
constexpr double kMaxHistoBins = 100000;

// Veusz Histo.computeHisto() and doBinning()
struct Binned {
    Vec hist, edges; // edges scaled back
    std::optional<Vec> perr, nerr;
};

std::optional<Binned> computeHisto(const Document& doc, const Widget& w, bool& unknown,
                                   QString* error = nullptr) {
    const auto fail = [&](const QString& reason) {
        if (error)
            *error = w.path() + QStringLiteral(": ") + reason;
        return std::nullopt;
    };
    const SettingsGroup& s = w.settings();
    const Setting* dsetn = s.setting(QStringLiteral("data"));
    if (settingEmpty(dsetn))
        return std::nullopt;
    const auto ds = plotData(doc, dsetn, unknown);
    if (!ds)
        return fail(QStringLiteral("cannot evaluate histogram data"));
    if (ds->data.empty())
        return std::nullopt;
    Vec data = ds->data;
    std::optional<Vec> weights;
    if (const Setting* ws = s.setting(QStringLiteral("weights")); !settingEmpty(ws)) {
        const auto wd = plotData(doc, ws, unknown);
        if (!wd || wd->data.size() != data.size())
            return fail(QStringLiteral("histogram weights must match the data length"));
        weights = wd->data;
    }
    if (unknown)
        return std::nullopt;

    const QString scaling = settingString(s, QStringLiteral("scaling"), QStringLiteral("linear"));
    Vec sdata(data.size());
    for (size_t i = 0; i < data.size(); ++i)
        sdata[i] = scaleFwd(scaling, data[i]);
    // numpy nanmin(), nanmax() (nan if all are)
    double mn = kNaN, mx = kNaN;
    // (Feusz: and infinities, for which numpy raises)
    for (double v : sdata)
        if (std::isfinite(v)) {
            mn = std::isnan(mn) ? v : std::min(mn, v);
            mx = std::isnan(mx) ? v : std::max(mx, v);
        }
    if (const auto m = floatOrAuto(s, QStringLiteral("minval")))
        mn = scaleFwd(scaling, *m);
    if (const auto m = floatOrAuto(s, QStringLiteral("maxval")))
        mx = scaleFwd(scaling, *m);
    if (!std::isfinite(mn) || !std::isfinite(mx) || mx <= mn)
        return std::nullopt;
    for (double& v : sdata)
        if (!std::isfinite(v))
            v = kInf;

    const QString mode = settingString(s, QStringLiteral("binning"), QStringLiteral("constant"));
    std::optional<Histogram> h;
    if (mode == QLatin1String("manual")) {
        Vec bins;
        if (const Setting* m = s.setting(QStringLiteral("manual")))
            for (const QVariant& v : sequenceItems(m->value()))
                bins.push_back(v.toDouble());
        // numpy unique()
        std::sort(bins.begin(), bins.end());
        bins.erase(std::unique(bins.begin(), bins.end()), bins.end());
        if (bins.size() < 2)
            return std::nullopt;
        Vec edges;
        for (double v : bins)
            if (const double e = scaleFwd(scaling, v); std::isfinite(e))
                edges.push_back(e);
        h = numpyHistogram(sdata, weights, 0, {}, edges, mn, mx);
    } else if (mode == QLatin1String("constant")) {
        h = numpyHistogram(sdata, weights, int(settingNumber(s, QStringLiteral("numbins"), 10)), {},
                           std::nullopt, mn, mx);
    } else {
        h = numpyHistogram(sdata, weights, 0, mode, std::nullopt, mn, mx);
        if (!h && !weights)
            return fail(QStringLiteral("automatic binning needs more than %1 bins")
                            .arg(int(kMaxHistoBins)));
    }
    if (!h)
        return std::nullopt;
    Binned b;
    b.hist = h->counts;
    b.edges = h->edges;
    for (double& e : b.edges)
        e = scaleBkd(scaling, e);

    const QString calcmode = settingString(s, QStringLiteral("calcmode"), QStringLiteral("counts"));
    // Normalize by the mass actually binned, before cumulative summation.
    const double mass = std::accumulate(b.hist.begin(), b.hist.end(), 0.);
    if (calcmode.startsWith(QLatin1String("fraction")) || calcmode == QLatin1String("density")) {
        if (!(mass > 0) || !std::isfinite(mass) ||
            (weights && std::any_of(weights->begin(), weights->end(),
                                    [](double w) { return w < 0 || !std::isfinite(w); })))
            return fail(QStringLiteral("normalization requires finite nonnegative weights "
                                       "and positive in-range mass"));
    }
    if (calcmode == QLatin1String("counts-cumulative") ||
        calcmode == QLatin1String("fraction-cumulative")) {
        std::partial_sum(b.hist.begin(), b.hist.end(), b.hist.begin());
    } else if (calcmode == QLatin1String("counts-cumulative-reverse") ||
               calcmode == QLatin1String("fraction-cumulative-reverse")) {
        std::partial_sum(b.hist.rbegin(), b.hist.rend(), b.hist.rbegin());
    }
    if (!weights) {
        const QString errormode =
            settingString(s, QStringLiteral("errormode"), QStringLiteral("gehrels"));
        if (errormode == QLatin1String("sqrt")) {
            b.perr = b.nerr = Vec(b.hist.size());
            for (size_t i = 0; i < b.hist.size(); ++i) {
                (*b.perr)[i] = std::sqrt(b.hist[i]);
                (*b.nerr)[i] = -std::sqrt(b.hist[i]);
            }
        } else if (errormode == QLatin1String("gehrels")) {
            b.perr = b.nerr = Vec(b.hist.size());
            for (size_t i = 0; i < b.hist.size(); ++i) {
                (*b.perr)[i] = 1 + std::sqrt(b.hist[i] + 0.75);
                (*b.nerr)[i] = -std::sqrt(std::max(b.hist[i] - 0.25, 0.));
            }
        }
    }
    if (calcmode == QLatin1String("density")) {
        for (size_t i = 0; i < b.hist.size(); ++i) {
            const double width = b.edges[i + 1] - b.edges[i];
            if (!(width > 0) || !std::isfinite(width))
                return std::nullopt;
            const double scale = (1 / mass) / width;
            b.hist[i] *= scale;
            if (b.perr)
                (*b.perr)[i] *= scale;
            if (b.nerr)
                (*b.nerr)[i] *= scale;
        }
    }
    if (calcmode.startsWith(QLatin1String("fraction"))) {
        const double invcts = 1. / mass;
        for (Vec* v : {&b.hist, b.perr ? &*b.perr : nullptr, b.nerr ? &*b.nerr : nullptr})
            if (v)
                for (double& x : *v)
                    x *= invcts;
    }
    return b;
}

bool vertical(const Widget& w) {
    return settingString(w.settings(), QStringLiteral("direction"), QStringLiteral("vertical")) ==
           QLatin1String("vertical");
}

} // namespace

std::optional<Histogram> numpyHistogram(const Vec& a, const std::optional<Vec>& weights,
                                        int numbins, const QString& estimator,
                                        const std::optional<Vec>& binEdges, double first,
                                        double last) {
    if (weights && weights->size() != a.size())
        return std::nullopt;
    Histogram h;
    if (binEdges) {
        if (binEdges->size() < 2 || !std::is_sorted(binEdges->begin(), binEdges->end()))
            return std::nullopt;
        h.edges = *binEdges;
        h.counts = countEdges(a, weights, h.edges);
        return h;
    }
    size_t n = size_t(std::max(1, numbins));
    if (!estimator.isEmpty()) {
        if (weights)
            return std::nullopt;
        Vec kept;
        for (double v : a)
            if (v >= first && v <= last)
                kept.push_back(v);
        if (kept.empty()) {
            n = 1;
        } else {
            const auto width = estimator == QLatin1String("stone")
                                   ? std::optional<double>(stoneWidth(kept, first, last))
                                   : binWidth(estimator, kept);
            if (!width)
                return std::nullopt;
            const double bins = *width != 0 ? std::ceil((last - first) / *width) : 1;
            if (!(bins <= kMaxHistoBins))
                return std::nullopt;
            n = size_t(bins);
        }
    }
    h.edges = linspace(first, last, n);
    h.counts = countUniform(a, weights, h.edges, first, last, n);
    return h;
}

bool histoRange(const Document& doc, const Widget& w, const QString& dep, bool logAxis,
                std::array<double, 2>& range) {
    bool unknown = false;
    const auto b = computeHisto(doc, w, unknown);
    if (unknown)
        return false;
    if (!b)
        return true;
    Vec dlo, dhi;
    if (dep == QLatin1String("bins")) {
        dlo = dhi = b->edges;
    } else {
        dlo = dhi = b->hist;
        for (size_t i = 0; i < b->hist.size(); ++i) {
            if (b->perr)
                dhi[i] += (*b->perr)[i];
            if (b->nerr)
                dlo[i] += (*b->nerr)[i];
        }
    }
    // numpy min() and max() (nan if any is); Python min() and max()
    std::optional<double> minv, maxv;
    auto npmin = [](const Vec& v) {
        double m = v[0];
        for (double x : v)
            m = std::isnan(m) || std::isnan(x) ? kNaN : std::min(m, x);
        return m;
    };
    auto npmax = [](const Vec& v) {
        double m = v[0];
        for (double x : v)
            m = std::isnan(m) || std::isnan(x) ? kNaN : std::max(m, x);
        return m;
    };
    if (logAxis) {
        Vec lo, hi;
        for (double x : dlo)
            if (x > 0)
                lo.push_back(x);
        for (double x : dhi)
            if (x > 0)
                hi.push_back(x);
        if (!lo.empty())
            minv = npmin(lo);
        if (!hi.empty())
            maxv = npmax(hi);
    } else {
        if (!dlo.empty())
            minv = npmin(dlo);
        if (!dhi.empty())
            maxv = npmax(dhi);
    }
    if (minv && *minv < range[0])
        range[0] = *minv;
    if (maxv && *maxv > range[1])
        range[1] = *maxv;
    return true;
}

void drawHistoKeySymbol(const Context& ctx, DisplayList& out, const Widget& w, double x, double y,
                        double width, double height) {
    const double yp = y + height / 2;
    for (const char* name : {"Fill1", "Fill2"}) {
        const SettingsGroup& fill = group(w, QLatin1String(name));
        if (settingBool(fill, QStringLiteral("hide")))
            continue;
        const double y2 = settingString(fill, QStringLiteral("mode")) == QLatin1String("over")
                              ? yp - height * 0.45
                              : yp + height * 0.45;
        QPainterPath path;
        path.addRect(QRectF(QPointF(x, yp), QPointF(x + width, y2)));
        ctx.fillPath(out, fill, path);
    }
    const SettingsGroup& line = group(w, QStringLiteral("Line"));
    if (!settingBool(line, QStringLiteral("hide")))
        if (const auto pen = ctx.stroke(line, true)) {
            QPainterPath p;
            p.moveTo(x, yp);
            p.lineTo(x + width, yp);
            out.strokePath(p, *pen);
        }
}

QString drawHisto(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                  const QRectF& posn) {
    const SettingsGroup& s = w.settings();
    bool unknown = false;
    QString error;
    const auto b = computeHisto(ctx.document(), w, unknown, &error);
    if (!error.isEmpty())
        return error;
    if (unknown)
        return QStringLiteral("histo (data needs Python)");
    if (!b)
        return {};
    const QString scaling = settingString(s, QStringLiteral("scaling"), QStringLiteral("linear"));

    // Veusz GenericPlotter.draw(): clipped to the axes
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    const QRectF clip(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));
    const bool vert = vertical(w);
    Axis& binaxis = vert ? xa : ya;
    Axis& ctaxis = vert ? ya : xa;

    // the bins' midpoints in the scaling
    Vec midpts;
    for (size_t i = 0; i + 1 < b->edges.size(); ++i)
        midpts.push_back(scaleBkd(scaling, 0.5 * (scaleFwd(scaling, b->edges[i + 1]) +
                                                  scaleFwd(scaling, b->edges[i]))));
    const Vec midplot = binaxis.dataToPlotter(midpts);
    const Vec ctsplot = ctaxis.dataToPlotter(b->hist);
    const Vec edgeplot = binaxis.dataToPlotter(b->edges);
    const bool step = settingString(s, QStringLiteral("style"), QStringLiteral("step")) ==
                      QLatin1String("step");
    QPolygonF linepoly;
    if (step) {
        const Vec e0(edgeplot.begin(), edgeplot.end() - 1), e1(edgeplot.begin() + 1, edgeplot.end());
        linepoly = vert ? polygonFrom({&e0, &ctsplot, &e1, &ctsplot})
                        : polygonFrom({&ctsplot, &e0, &ctsplot, &e1});
    } else {
        linepoly = vert ? polygonFrom({&midplot, &ctsplot}) : polygonFrom({&ctsplot, &midplot});
    }
    const double zeropos = ctaxis.dataToPlotter({ctaxis.log() ? 1e-99 : 0.})[0];

    QPainterPath c;
    c.addRect(clip);
    out.beginClip(c);
    // fills above or below the line
    for (const char* name : {"Fill1", "Fill2"}) {
        const SettingsGroup& fill = group(w, QLatin1String(name));
        if (settingBool(fill, QStringLiteral("hide")) || linepoly.isEmpty())
            continue;
        const QString mode = settingString(fill, QStringLiteral("mode"), QStringLiteral("tozero"));
        const QPointF firstpt = linepoly.first(), lastpt = linepoly.last();
        QPolygonF fillpoly = linepoly;
        if (vert) {
            const double yfill = mode == QLatin1String("under") ? posn.bottom()
                                 : mode == QLatin1String("over") ? posn.top()
                                                                 : zeropos;
            fillpoly << QPointF(lastpt.x(), yfill) << QPointF(firstpt.x(), yfill);
        } else {
            const double xfill = mode == QLatin1String("under") ? posn.left()
                                 : mode == QLatin1String("over") ? posn.right()
                                                                 : zeropos;
            fillpoly << QPointF(xfill, lastpt.y()) << QPointF(xfill, firstpt.y());
        }
        QPainterPath path;
        path.addPolygon(clipPolygon(fillpoly, clip));
        ctx.fillPath(out, fill, path);
    }
    // posts down to zero from the line
    const SettingsGroup& postline = group(w, QStringLiteral("PostLine"));
    if (!settingBool(postline, QStringLiteral("hide")))
        if (const auto pen = ctx.stroke(postline, true)) {
            const Vec& pos = step ? edgeplot : midplot;
            const Vec zeros(pos.size(), zeropos);
            if (vert)
                plotLines(out, pos, ctsplot, pos, zeros, *pen, clip);
            else
                plotLines(out, ctsplot, pos, zeros, pos, *pen, clip);
        }
    // the line (Veusz plotClippedPolyline(): the clip grown by the pen)
    const SettingsGroup& line = group(w, QStringLiteral("Line"));
    if (!settingBool(line, QStringLiteral("hide")))
        if (const auto pen = ctx.stroke(line, true)) {
            const double lw = pen->width;
            for (const QPolygonF& part : clipPolyline(clip.adjusted(-lw, -lw, lw, lw), linepoly)) {
                QPainterPath p;
                p.addPolygon(part);
                out.strokePath(p, *pen);
            }
        }

    const Vec& xplt = vert ? midplot : ctsplot;
    const Vec& yplt = vert ? ctsplot : midplot;
    const double markersize = ctx.distance(s, QStringLiteral("markerSize"));
    const QString errorStyle = settingString(s, QStringLiteral("errorStyle"), QStringLiteral("none"));
    if (errorStyle != QLatin1String("none") && b->perr && b->nerr) {
        Vec lo = b->hist, hi = b->hist;
        for (size_t i = 0; i < lo.size(); ++i) {
            lo[i] += (*b->nerr)[i];
            hi[i] += (*b->perr)[i];
        }
        const Vec minv = ctaxis.dataToPlotter(lo), maxv = ctaxis.dataToPlotter(hi);
        ErrorBarDraw ebp(ctx, out, errorStyle, group(w, QStringLiteral("ErrorBarLine")),
                         group(w, QStringLiteral("Fill2")), group(w, QStringLiteral("Fill1")),
                         markersize, clip);
        if (vert)
            ebp.plot(std::nullopt, std::nullopt, minv, maxv, xplt, yplt);
        else
            ebp.plot(minv, maxv, std::nullopt, std::nullopt, xplt, yplt);
    }

    const SettingsGroup& ml = group(w, QStringLiteral("MarkerLine"));
    const SettingsGroup& mf = group(w, QStringLiteral("MarkerFill"));
    const bool lineHidden = settingBool(ml, QStringLiteral("hide"));
    const bool fillHidden = settingBool(mf, QStringLiteral("hide"));
    if (!lineHidden || !fillHidden) {
        MarkerStyle style;
        style.name = settingString(s, QStringLiteral("marker"), QStringLiteral("none"));
        style.size = markersize;
        setMarkerFill(ctx, style, mf);
        if (!lineHidden)
            style.stroke = ctx.stroke(ml, true);
        plotMarkers(out, xplt, yplt, style, clip);
    }
    out.endClip();
    return {};
}

} // namespace feusz::render
