// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/axis.h"

#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/axisticks.h"
#include "render/clip.h"
#include "render/numberformat.h"
#include "render/style.h"
#include "render/text.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <limits>
#include <optional>

namespace feusz::render {

namespace {

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    if (!g)
        return w.settings(); // never: the spec defines the groups
    return *g;
}

} // namespace

std::optional<std::pair<double, double>> autoRangeFracs(const QString& rng) {
    static const QRegularExpression plusminus(
        QStringLiteral(R"(^\s*([+-][0-9]+(?:\.[0-9]+)?)\s*%\s*$)"));
    static const QRegularExpression percrange(
        QStringLiteral(R"(^\s*(-?[0-9]+(?:\.[0-9]+)?)\s*-\s*([0-9]+(?:\.[0-9]+)?)\s*%\s*$)"));
    static const QRegularExpression lower(
        QStringLiteral(R"(^\s*<\s*([0-9]+(?:\.[0-9]+)?)\s*%\s*$)"));
    static const QRegularExpression upper(
        QStringLiteral(R"(^\s*>\s*([0-9]+(?:\.[0-9]+)?)\s*%\s*$)"));
    if (auto m = plusminus.match(rng); m.hasMatch()) {
        const double v = m.captured(1).toDouble() * 0.01;
        return std::pair{v, v};
    }
    if (auto m = percrange.match(rng); m.hasMatch())
        return std::pair{-m.captured(1).toDouble() * 0.01, -(1 - m.captured(2).toDouble() * 0.01)};
    if (auto m = lower.match(rng); m.hasMatch())
        return std::pair{0.0, -(1 - m.captured(1).toDouble() * 0.01)};
    if (auto m = upper.match(rng); m.hasMatch())
        return std::pair{-(m.captured(1).toDouble() * 0.01), 0.0};
    return std::nullopt;
}

namespace {

using Vec = std::vector<double>;

// numpy interp() of an increasing `xp`
double interp(double x, const Vec& xp, const Vec& fp) {
    if (xp.empty())
        return std::nan("");
    if (std::isnan(x))
        return x;
    if (x <= xp.front())
        return fp.front();
    if (x >= xp.back())
        return fp.back();
    const size_t j = size_t(std::upper_bound(xp.begin(), xp.end(), x) - xp.begin()) - 1;
    if (xp[j + 1] == xp[j])
        return fp[j];
    const double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
    return slope * (x - xp[j]) + fp[j];
}

// numpy linspace(start, stop, num, endpoint=False)
void linspaceOpen(Vec& out, double start, double stop, int num) {
    const double step = (stop - start) / num;
    for (int i = 0; i < num; ++i)
        out.push_back(i * step + start);
}

// Veusz FunctionError (the function is unusable) and AxisError (no
// solution for a value)
enum class SolveError { None, Function, Axis };

// Veusz solveFunction(): t giving each of `vals`, searched for over a
// wide range of t, then by bisection
Vec solveFunction(const std::function<Vec(const Vec&)>& fn, const Vec& vals,
                  std::optional<double> mint, std::optional<double> maxt, SolveError& err) {
    static const Vec all{-1e90,  -1e70,  -1e50,  -1e40,  -1e30,  -1e20,  -1e10,  -1e8,   -1e6,
                         -1e5,   -1e4,   -1e3,   -1e2,   -1e1,   -4e0,   -2e0,   -1e0,   -1e-1,
                         -1e-2,  -1e-3,  -1e-4,  -1e-6,  -1e-8,  -1e-10, -1e-12, -1e-14, -1e-18,
                         -1e-22, -1e-26, -1e-30, -1e-34, -1e-40, -1e-50, -1e-70, -1e-90, 0,
                         1e-90,  1e-70,  1e-50,  1e-40,  1e-34,  1e-30,  1e-26,  1e-22,  1e-18,
                         1e-14,  1e-12,  1e-10,  1e-8,   1e-6,   1e-4,   1e-3,   1e-2,   1e-1,
                         1e0,    2e0,    4e0,    1e1,    1e2,    1e3,    1e4,    1e5,    1e6,
                         1e8,    1e10,   1e20,   1e30,   1e40,   1e50,   1e70,   1e90};
    err = SolveError::None;
    Vec xvals;
    if (mint)
        xvals.push_back(*mint);
    for (double x : all)
        if ((!mint || x > *mint) && (!maxt || x < *maxt))
            xvals.push_back(x);
    if (maxt)
        xvals.push_back(*maxt);
    Vec yvals = fn(xvals);
    if (yvals.size() == 1 && xvals.size() != 1)
        yvals.assign(xvals.size(), yvals[0]); // (a constant broadcast)
    if (yvals.size() != xvals.size()) {
        err = SolveError::Function;
        return {};
    }
    Vec xf, yf;
    for (size_t i = 0; i < yvals.size(); ++i) {
        if (std::isnan(yvals[i])) {
            err = SolveError::Function; // invalid regions
            return {};
        }
        if (std::isfinite(yvals[i])) {
            xf.push_back(xvals[i]);
            yf.push_back(yvals[i]);
        }
    }
    if (yf.size() < 2) {
        err = SolveError::Function;
        return {};
    }
    bool pos = true, neg = true;
    for (size_t i = 0; i + 1 < yf.size(); ++i) {
        const double d = yf[i + 1] - yf[i];
        pos = pos && d >= 0;
        neg = neg && d <= 0;
    }
    if (pos == neg) {
        err = SolveError::Function; // not monotonic, or constant
        return {};
    }
    if (neg) {
        std::reverse(xf.begin(), xf.end());
        std::reverse(yf.begin(), yf.end());
    }
    Vec out;
    for (double thisval : vals) {
        // numpy searchsorted(ydelta, 0.)
        size_t idx = size_t(std::lower_bound(yf.begin(), yf.end(), thisval,
                                             [&](double y, double v) { return y - v < 0.; }) -
                            yf.begin());
        if (idx == 0) {
            if (yf[0] - thisval == 0.) {
                idx = 1;
            } else {
                err = SolveError::Axis;
                return {};
            }
        } else if (idx == yf.size()) {
            err = SolveError::Axis;
            return {};
        }
        double x1 = xf[idx - 1], x2 = xf[idx];
        double y1 = yf[idx - 1] - thisval, y2 = yf[idx] - thisval;
        const double tol = std::abs(1e-6 * thisval);
        for (int i = 0; i < 30; ++i) {
            if (std::abs(y1) <= tol && std::abs(y1) < std::abs(y2)) {
                x2 = x1;
                y2 = y1;
                break;
            }
            if (std::abs(y2) <= tol) {
                x1 = x2;
                y1 = y2;
                break;
            }
            if (y1 == y2 || (y1 < 0 && y2 < 0) || (y1 > 0 && y2 > 0)) {
                err = SolveError::Axis;
                return {};
            }
            const double x3 = 0.5 * (x1 + x2);
            const Vec f3 = fn({x3});
            const double y3 = (f3.empty() ? std::nan("") : f3[0]) - thisval;
            if (!std::isfinite(y3)) {
                err = SolveError::Axis;
                return {};
            }
            if (y3 < 0) {
                x1 = x3;
                y1 = y3;
            } else {
                x2 = x3;
                y2 = y3;
            }
        }
        out.push_back(0.5 * (x1 + x2));
    }
    return out;
}

// Veusz' test that values go one way: all deltas >= 0 or all <= 0, not
// both (NaNs fail)
bool monotonic(const Vec& v) {
    bool pos = true, neg = true;
    for (size_t i = 0; i + 1 < v.size(); ++i) {
        const double d = v[i + 1] - v[i];
        pos = pos && d >= 0.;
        neg = neg && d <= 0.;
    }
    return pos != neg;
}

// (Feusz, Veusz #452, #601) which of the major tick values `v` are
// labelled when only every nth is: evenly spaced values by their number
// of steps from zero, values of a constant ratio (log axes) by their
// powers of it, others by their place
std::vector<bool> everyNth(const std::vector<double>& v, int n) {
    std::vector<bool> out(v.size(), true);
    if (n <= 1 || v.size() < 2)
        return out;
    const auto even = [&](const std::function<double(double)>& f) -> std::optional<double> {
        const double step = f(v[1]) - f(v[0]);
        if (!std::isfinite(step) || step == 0.)
            return std::nullopt;
        for (size_t i = 1; i + 1 < v.size(); ++i)
            if (std::abs((f(v[i + 1]) - f(v[i])) - step) > 1e-6 * std::abs(step))
                return std::nullopt;
        return step;
    };
    std::function<double(double)> f = [](double x) { return x; };
    std::optional<double> step = even(f);
    if (!step && std::all_of(v.begin(), v.end(), [](double x) { return x > 0.; })) {
        f = [](double x) { return std::log(x); };
        step = even(f);
    }
    for (size_t i = 0; i < v.size(); ++i) {
        const long long k = step ? std::llround(f(v[i]) / *step) : (long long)i;
        out[i] = ((k % n) + n) % n == 0;
    }
    return out;
}

} // namespace

// ---- function axes (Veusz AxisFunction)

Vec Axis::function(const Vec& t) const {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        return Vec(t.size(), std::nan(""));
    QStringList log;
    try {
        Vec out =
            evaluator->evaluateFunction(m_ctx.document(), m_expr, QStringLiteral("t"), t, log);
        if (out.size() == 1 && t.size() != 1)
            out.assign(t.size(), out[0]);
        return out;
    } catch (const Error&) {
        return Vec(t.size(), std::nan("")); // (Veusz: N.nan + t)
    }
}

// Veusz getFunction() is not None: the function can be solved
bool Axis::functionValid() const {
    if (!m_functionValid) {
        SolveError err;
        solveFunction([this](const Vec& t) { return function(t); }, {0.}, m_mint, m_maxt, err);
        m_functionValid = err != SolveError::Function;
    }
    return *m_functionValid;
}

std::optional<Vec> Axis::invertFunctionVals(const Vec& vals) const {
    if (!m_function || !functionValid())
        return std::nullopt;
    SolveError err;
    Vec out =
        solveFunction([this](const Vec& t) { return function(t); }, vals, m_mint, m_maxt, err);
    if (err != SolveError::None)
        return std::nullopt;
    return out;
}

// Veusz _orderCoordinates()
void Axis::setTable(const Vec& graph, const Vec& pix) {
    if (graph.empty())
        return;
    m_haveTable = true;
    m_graphc = m_graphInv = graph;
    m_pixc = m_pixInv = pix;
    if (m_graphc.front() > m_graphc.back()) {
        std::reverse(m_graphc.begin(), m_graphc.end());
        std::reverse(m_pixc.begin(), m_pixc.end());
    }
    if (m_pixInv.front() > m_pixInv.back()) {
        std::reverse(m_pixInv.begin(), m_pixInv.end());
        std::reverse(m_graphInv.begin(), m_graphInv.end());
    }
}

// Veusz AxisFunction.updateAxisLocation(): the lookup for these bounds
void Axis::updateFunctionTable(const QRectF& bounds) {
    if (m_tableBounds && *m_tableBounds == bounds)
        return;
    m_tableBounds = bounds;
    m_haveTable = false;
    Vec frac;
    linspaceOpen(frac, -10., -2.0, 5);
    linspaceOpen(frac, -2.0, -0.2, 25);
    linspaceOpen(frac, -0.2, +1.2, 250);
    linspaceOpen(frac, +1.2, +3.0, 25);
    linspaceOpen(frac, +3.0, +11., 5);
    if (m_linked)
        updateLinkedTable(bounds, std::move(frac));
    else
        updateFreeTable(std::move(frac));
}

// Veusz _updateLinkedAxis()
void Axis::updateLinkedTable(const QRectF& bounds, Vec frac) {
    Axis* link = m_link;
    if (!link || !link->m_located || !functionValid())
        return;
    link->computePlottedRange();
    const double linkwidth = link->m_parr2 - link->m_parr1;
    const double linkorigin = link->m_parr1;
    Vec linkpix, linkgraph;
    for (double f : frac)
        linkpix.push_back(f * linkwidth + linkorigin);
    for (double p : linkpix)
        linkgraph.push_back(link->toGraph(p));
    if (linkgraph.front() > linkgraph.back()) {
        std::reverse(linkgraph.begin(), linkgraph.end());
        std::reverse(linkpix.begin(), linkpix.end());
        std::reverse(frac.begin(), frac.end());
    }
    if (m_mint && *m_mint > linkgraph.front()) {
        const double mintpix = link->toPlotter(*m_mint);
        Vec g{*m_mint}, p{mintpix}, f{(mintpix - linkorigin) / linkwidth};
        for (size_t i = 0; i < linkgraph.size(); ++i)
            if (linkgraph[i] > *m_mint) {
                g.push_back(linkgraph[i]);
                p.push_back(linkpix[i]);
                f.push_back(frac[i]);
            }
        linkgraph = std::move(g);
        linkpix = std::move(p);
        frac = std::move(f);
    }
    if (m_maxt && *m_maxt < linkgraph.back()) {
        const double maxtpix = link->toPlotter(*m_maxt);
        Vec g, p, f;
        for (size_t i = 0; i < linkgraph.size(); ++i)
            if (linkgraph[i] < *m_maxt) {
                g.push_back(linkgraph[i]);
                p.push_back(linkpix[i]);
                f.push_back(frac[i]);
            }
        g.push_back(*m_maxt);
        p.push_back(maxtpix);
        f.push_back((maxtpix - linkorigin) / linkwidth);
        linkgraph = std::move(g);
        linkpix = std::move(p);
        frac = std::move(f);
    }
    const Vec ours = function(linkgraph);
    if (ours.size() != linkgraph.size() || !monotonic(ours))
        return;
    const bool samePlace = link->m_horizontal == m_horizontal && link->m_bounds == bounds;
    Vec graph, pix;
    for (size_t i = 0; i < ours.size(); ++i) {
        if (!std::isfinite(linkgraph[i] + ours[i]))
            continue;
        graph.push_back(ours[i]);
        pix.push_back(samePlace ? linkpix[i] : frac[i] * (m_parr2 - m_parr1) + m_parr1);
    }
    setTable(graph, pix);
}

// Veusz _updateFreeAxis()
void Axis::updateFreeTable(Vec frac) {
    computePlottedRange();
    const auto trange = invertFunctionVals({m_range[0], m_range[1]});
    if (!trange)
        return;
    const double t0 = (*trange)[0], t1 = (*trange)[1];
    Vec tvals;
    for (double f : frac)
        tvals.push_back(f * (t1 - t0) + t0);
    if (tvals.front() > tvals.back()) {
        std::reverse(tvals.begin(), tvals.end());
        std::reverse(frac.begin(), frac.end());
    }
    if (m_mint && *m_mint > tvals.front()) {
        Vec t{*m_mint}, f{(*m_mint - t0) / (t1 - t0)};
        for (size_t i = 0; i < tvals.size(); ++i)
            if (tvals[i] > *m_mint) {
                t.push_back(tvals[i]);
                f.push_back(frac[i]);
            }
        tvals = std::move(t);
        frac = std::move(f);
    }
    if (m_maxt && *m_maxt < tvals.back()) {
        Vec t, f;
        for (size_t i = 0; i < tvals.size(); ++i)
            if (tvals[i] < *m_maxt) {
                t.push_back(tvals[i]);
                f.push_back(frac[i]);
            }
        t.push_back(*m_maxt);
        f.push_back((*m_maxt - t0) / (t1 - t0));
        tvals = std::move(t);
        frac = std::move(f);
    }
    const Vec ours = function(tvals);
    if (ours.size() != tvals.size() || !monotonic(ours))
        return;
    Vec graph, pix;
    for (size_t i = 0; i < ours.size(); ++i) {
        if (!std::isfinite(ours[i]))
            continue;
        graph.push_back(ours[i]);
        pix.push_back(frac[i] * (m_parr2 - m_parr1) + m_parr1);
    }
    setTable(graph, pix);
}

Axis::Axis(const Context& ctx, const Widget& widget) : m_ctx(ctx), m_w(widget) {
    const SettingsGroup& s = widget.settings();
    m_horizontal = settingString(s, QStringLiteral("direction"), QStringLiteral("horizontal")) ==
                   QLatin1String("horizontal");
    m_labelMode = settingString(s, QStringLiteral("mode")) == QLatin1String("labels");
    m_dateMode = settingString(s, QStringLiteral("mode")) == QLatin1String("datetime");
    m_log = settingBool(s, QStringLiteral("log"));
    const auto mn = floatOrAuto(s, QStringLiteral("min"));
    const auto mx = floatOrAuto(s, QStringLiteral("max"));
    m_minAuto = !mn;
    m_maxAuto = !mx;
    m_min = mn.value_or(0);
    m_max = mx.value_or(1);
    if (widget.typeName() == QLatin1String("axis-function")) {
        m_function = true;
        m_linked = settingBool(s, QStringLiteral("linked"));
        m_expr = settingString(s, QStringLiteral("function"), QStringLiteral("t")).trimmed();
        m_mint = floatOrAuto(s, QStringLiteral("mint"));
        m_maxt = floatOrAuto(s, QStringLiteral("maxt"));
    }
    m_broken = widget.typeName() == QLatin1String("axis-broken");
    setAutoRange(std::nullopt);
}

bool Axis::hidden() const {
    return settingBool(m_w.settings(), QStringLiteral("hide"));
}

QString Axis::unsupported() const {
    const SettingsGroup& s = m_w.settings();
    if (m_w.typeName() != QLatin1String("axis") && m_w.typeName() != QLatin1String("colorbar") &&
        m_w.typeName() != QLatin1String("axis-function") &&
        m_w.typeName() != QLatin1String("axis-broken"))
        return m_w.typeName();
    if (m_function && !expressionEvaluator())
        return QStringLiteral("axis-function (needs Python)");
    const QString mode = settingString(s, QStringLiteral("mode"), QStringLiteral("numeric"));
    if (mode != QLatin1String("numeric") && mode != QLatin1String("labels") &&
        mode != QLatin1String("datetime"))
        return QStringLiteral("axis (%1 mode)").arg(mode);
    if (m_dateMode && !m_dateTicksOk)
        return QStringLiteral("axis (dates out of range)");
    if (m_match && !m_match->unsupported().isEmpty())
        return QStringLiteral("axis (matched)");
    return {};
}

void Axis::setAutoRange(std::optional<std::array<double, 2>> range) {
    if (range) {
        const double scale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
        m_autorange = {(*range)[0] * scale, (*range)[1] * scale};
        if (m_log)
            m_autorange[0] = std::max(1e-99, m_autorange[0]);
    } else {
        m_autorange = m_log ? std::array<double, 2>{1e-2, 1.0} : std::array<double, 2>{0.0, 1.0};
    }
    m_computed = false;
}

void Axis::computePlottedRange() {
    if (m_computed)
        return;
    m_computed = true;
    const SettingsGroup& s = m_w.settings();
    m_range = {m_minAuto ? m_autorange[0] : m_min, m_maxAuto ? m_autorange[1] : m_max};
    // Veusz AxisFunction.computePlottedRange(): a linked axis shows the
    // function of the linked axis' range
    if (m_function && m_linked && m_link && functionValid()) {
        m_link->computePlottedRange();
        const Vec r = function({m_link->m_range[0], m_link->m_range[1]});
        if (r.size() == 2 && std::isfinite(r[0]) && std::isfinite(r[1]))
            m_range = {r[0], r[1]};
    }
    // Veusz computePlottedRange(): the range of the axis matched, as it
    // is plotted
    if (m_match) {
        m_match->computePlottedRange();
        m_range = m_match->m_broken ? m_match->m_origRange : m_match->m_range;
    }

    if (std::abs(m_range[0] - m_range[1]) < (std::abs(m_range[0]) + std::abs(m_range[1])) * 1e-12)
        m_range[1] = m_range[0] + std::max(1.0, m_range[0] * 0.1);

    const bool invert = m_range[0] > m_range[1];
    if (invert)
        std::swap(m_range[0], m_range[1]);

    if (m_log) {
        m_range[0] = std::max(m_range[0], 1e-99);
        m_range[1] = std::max(m_range[1], 1e-99);
        if (m_range[0] == m_range[1])
            m_range[1] = m_range[0] * 2;
    }

    // Veusz AutoRange.adjustPlottedRange()
    const QString rng = settingString(s, QStringLiteral("autoRange"), QStringLiteral("next-tick"));
    if (rng != QLatin1String("exact") && rng != QLatin1String("next-tick")) {
        const auto fracs = autoRangeFracs(rng).value_or(std::pair{0.0, 0.0});
        const auto orig = m_range;
        if (m_log) {
            const double logrng = std::abs(std::log(m_range[1]) - std::log(m_range[0]));
            if (m_minAuto)
                m_range[0] /= std::exp(logrng * fracs.first);
            if (m_maxAuto)
                m_range[1] *= std::exp(logrng * fracs.second);
        } else {
            const double r = m_range[1] - m_range[0];
            if (m_minAuto)
                m_range[0] -= r * fracs.first;
            if (m_maxAuto)
                m_range[1] += r * fracs.second;
        }
        if (m_range[1] <= m_range[0])
            m_range = orig;
    }

    computeTicks();
    if (invert)
        std::swap(m_range[0], m_range[1]);
    if (m_broken)
        computeBreaks();
}

// Veusz AxisBroken.computePlottedRange(): the breaks within the range,
// and ticks for each part
void Axis::computeBreaks() {
    const std::array<double, 2> r = m_origRange = m_range;
    std::vector<double> points = floatList(m_w.settings(), QStringLiteral("breakPoints"));
    std::sort(points.begin(), points.end());
    if (r[1] < r[0])
        std::reverse(points.begin(), points.end());
    std::vector<double> list{r[0]};
    for (size_t i = 0; i + 1 < points.size(); i += 2)
        if (points[i] >= std::min(r[0], r[1]) && points[i + 1] <= std::max(r[0], r[1])) {
            list.push_back(points[i]);
            list.push_back(points[i + 1]);
        }
    list.push_back(r[1]);
    const size_t num = list.size() / 2;
    m_breakStarts.clear();
    m_breakStops.clear();
    m_breakMajor.clear();
    m_breakMinor.clear();
    for (size_t i = 0; i < num; ++i) {
        m_breakStarts.push_back(list[i * 2]);
        m_breakStops.push_back(list[i * 2 + 1]);
    }
    // (dates: ticks for every part, or the axis is not drawn)
    bool datesOk = m_dateTicksOk;
    for (size_t i = 0; i < num; ++i) {
        m_range = {m_breakStarts[i], m_breakStops[i]};
        const bool reverse = m_range[0] > m_range[1];
        if (reverse)
            std::swap(m_range[0], m_range[1]);
        computeTicks(false);
        datesOk = datesOk && m_dateTicksOk;
        m_breakMajor.push_back(m_major);
        m_breakMinor.push_back(m_minor);
    }
    m_dateTicksOk = datesOk;
    m_range = m_origRange;
}

// Veusz AxisBroken.updateAxisLocation(): the fractions of the axis where
// each part starts and stops, with gaps of 0.05 between
void Axis::computeBreakPositions() {
    const SettingsGroup& s = m_w.settings();
    const size_t num = floatList(s, QStringLiteral("breakPoints")).size() / 2;
    std::vector<double> posns = floatList(s, QStringLiteral("breakPosns"));
    std::sort(posns.begin(), posns.end());
    if (posns.size() < num) {
        const double start = posns.empty() ? 0. : posns.back();
        const size_t k = num - posns.size();
        // (as Veusz, start is added to the step)
        for (size_t j = 1; j <= k; ++j)
            posns.push_back(double(j) * ((1. - start) / double(k + 1) + start));
    }
    constexpr double breakgap = 0.05;
    std::vector<double> starts{0.}, stops;
    for (double pos : posns) {
        stops.push_back(pos - breakgap / 2.);
        starts.push_back(pos + breakgap / 2.);
    }
    stops.push_back(1.);
    const double lower = settingNumber(s, QStringLiteral("lowerPosition"), 0);
    const double d = settingNumber(s, QStringLiteral("upperPosition"), 1) - lower;
    m_posStarts.clear();
    m_posStops.clear();
    for (double v : starts)
        m_posStarts.push_back(v * d + lower);
    for (double v : stops)
        m_posStops.push_back(v * d + lower);
}

// Veusz AxisBroken.switchBreak(): to part `num`, or the whole axis
void Axis::switchBreak(std::optional<size_t> num, const QRectF& bounds,
                       std::optional<double> otherPosition) {
    m_switch = num;
    m_range = num ? std::array<double, 2>{m_breakStarts[*num], m_breakStops[*num]} : m_origRange;
    updateLocation(bounds, otherPosition);
}

// a fraction along the bounds as a page coordinate
double Axis::breakParr(double frac) const {
    return m_horizontal ? m_bounds.left() + m_bounds.width() * frac
                        : m_bounds.bottom() - m_bounds.height() * frac;
}

void Axis::computeTicks(bool allowAuto) {
    const SettingsGroup& s = m_w.settings();
    const SettingsGroup& major = group(m_w, QStringLiteral("MajorTicks"));
    const SettingsGroup& minor = group(m_w, QStringLiteral("MinorTicks"));
    const bool nexttick = settingString(s, QStringLiteral("autoRange"),
                                        QStringLiteral("next-tick")) == QLatin1String("next-tick");
    if (m_dateMode) {
        DateTicks t;
        t.minval = m_range[0];
        t.maxval = m_range[1];
        t.numticks = int(settingNumber(major, QStringLiteral("number"), 6));
        t.numminorticks = int(settingNumber(minor, QStringLiteral("number"), 20));
        t.extendmin = nexttick && m_minAuto && allowAuto;
        t.extendmax = nexttick && m_maxAuto && allowAuto;
        m_dateTicksOk = t.compute();
        if (m_dateTicksOk) {
            m_range = {t.minval, t.maxval};
            m_major = t.tickvals;
            m_minor = t.minorticks;
            m_autoformat = t.autoformat;
        }
    } else {
        const std::array<double, 2> dataRange = m_range;
        AxisTicks t;
        t.minval = m_range[0];
        t.maxval = m_range[1];
        t.numticks = int(settingNumber(major, QStringLiteral("number"), 6));
        t.numminorticks = int(settingNumber(minor, QStringLiteral("number"), 20));
        t.extendmin = nexttick && m_minAuto && allowAuto;
        t.extendmax = nexttick && m_maxAuto && allowAuto;
        t.logaxis = m_log;
        t.compute();
        m_range = {t.minval, t.maxval};
        m_major = t.tickvals;
        m_minor = t.minorticks;
        m_autoformat = t.autoformat;
        if (!m_log)
            fixedTicks(major, minor, dataRange, t.extendmin, t.extendmax);
    }

    auto manual = [&](const SettingsGroup& g, std::vector<double>& out) {
        const std::vector<double> list = floatList(g, QStringLiteral("manualTicks"));
        if (list.empty())
            return;
        out.clear();
        for (double v : list)
            if (v >= m_range[0] && v <= m_range[1])
                out.push_back(v);
    };
    manual(major, m_major);
    manual(minor, m_minor);

    // (Feusz, Veusz #663, #73) major ticks added to those chosen, and some
    // of them left out
    const std::vector<double> extra = floatList(major, QStringLiteral("extraTicks"));
    const std::vector<double> suppress = floatList(major, QStringLiteral("suppressTicks"));
    if (!extra.empty() || !suppress.empty()) {
        const double tol = 1e-9 * std::max(std::abs(m_range[1] - m_range[0]),
                                           std::max(std::abs(m_range[0]), std::abs(m_range[1])));
        const auto near = [&](const std::vector<double>& list, double v) {
            return std::any_of(list.begin(), list.end(),
                               [&](double w) { return std::abs(w - v) <= tol; });
        };
        for (double v : extra)
            if (std::isfinite(v) && v >= m_range[0] && v <= m_range[1] && !near(m_major, v))
                m_major.push_back(v);
        std::erase_if(m_major, [&](double v) { return near(suppress, v); });
        std::sort(m_major.begin(), m_major.end());
    }
}

// (Feusz, plan §8.4; matplotlib MultipleLocator(step, offset) and
// AutoMinorLocator(divisions)) major ticks at offset + k step, the range
// ends extended to them as Veusz extends to its own ticks; minor ticks
// dividing each major interval
void Axis::fixedTicks(const SettingsGroup& major, const SettingsGroup& minor,
                      const std::array<double, 2>& dataRange, bool extendMin, bool extendMax) {
    const double step = settingNumber(major, QStringLiteral("step"), 0);
    double offset = settingNumber(major, QStringLiteral("offset"), 0);
    if (step > 0 && std::isfinite(step) && std::isfinite(offset)) {
        // (the same ticks from an offset near 0: with a large one, the k
        // of neighbouring ticks could not be told apart)
        if (std::abs(offset) > step * 1e6)
            offset = std::remainder(offset, step);
        const auto at = [&](double k) {
            const double v = offset + k * step;
            return std::abs(v) < step * 1e-9 ? 0.0 : v;
        };
        std::array<double, 2> range = dataRange;
        if (extendMin)
            range[0] = at(std::floor((range[0] - offset) / step + 1e-9));
        if (extendMax)
            range[1] = at(std::ceil((range[1] - offset) / step - 1e-9));
        const double first = std::ceil((range[0] - offset) / step - 1e-9);
        const double last = std::floor((range[1] - offset) / step + 1e-9);
        if (last - first <= 1000) { // (else too many: Veusz' ticks)
            m_range = range;
            m_major.clear();
            // (counted, and each tick once: on an axis of very large
            // values, adding 1 to k may not change it)
            for (int i = 0, n = int(last - first); i <= n; ++i)
                if (const double v = at(first + i); m_major.empty() || v > m_major.back())
                    m_major.push_back(v);
            m_minor.clear();
        }
    }
    int divisions = int(settingNumber(minor, QStringLiteral("divisions"), 0));
    if (divisions <= 0 && step > 0 && m_minor.empty() && m_major.size() >= 2) {
        // (an exact step without divisions: 2, 4, 5 or 10 of them, the
        // closest to Veusz' number of minor ticks)
        const double wanted =
            settingNumber(minor, QStringLiteral("number"), 20) / double(m_major.size() - 1);
        divisions = 2;
        for (int d : {4, 5, 10})
            if (std::abs(d - wanted) < std::abs(divisions - wanted))
                divisions = d;
    }
    if (divisions > 0 && m_major.size() >= 2) {
        const double interval = m_major[1] - m_major[0];
        const double sub = interval / divisions;
        m_minor.clear();
        const double lo = std::min(m_range[0], m_range[1]), hi = std::max(m_range[0], m_range[1]);
        // (from the interval before the first major tick to after the last;
        // counted, as the major ticks)
        const double start = m_major.front() - interval;
        const double intervals = std::min(std::floor((m_major.back() - start) / interval + 0.5),
                                          double(m_major.size()) + 2000);
        for (int i = 0; interval > 0 && i <= intervals; ++i)
            for (int j = 1; j < divisions; ++j)
                if (const double v = start + i * interval + j * sub;
                    v >= lo - sub * 1e-9 && v <= hi + sub * 1e-9)
                    m_minor.push_back(v);
    }
}

void Axis::updateLocation(const QRectF& b, std::optional<double> otherPosition) {
    const SettingsGroup& s = m_w.settings();
    double p1 = settingNumber(s, QStringLiteral("lowerPosition"), 0);
    double p2 = settingNumber(s, QStringLiteral("upperPosition"), 1);
    if (m_broken) {
        computeBreakPositions();
        if (m_switch) {
            p1 = m_posStarts[*m_switch];
            p2 = m_posStops[*m_switch];
        }
    }
    const double other =
        otherPosition.value_or(settingNumber(s, QStringLiteral("otherPosition"), 0));
    const double x1 = b.left(), y1 = b.top(), x2 = b.right(), y2 = b.bottom();
    const double dx = x2 - x1, dy = y2 - y1;
    if (m_horizontal) {
        m_parr1 = x1 + dx * p1;
        m_parr2 = x1 + dx * p2;
        m_perp = y2 - dy * other;
        m_perp1 = y1;
        m_perp2 = y2;
    } else {
        m_parr1 = y2 - dy * p1;
        m_parr2 = y2 - dy * p2;
        m_perp = x1 + dx * other;
        m_perp1 = x1;
        m_perp2 = x2;
    }
    const bool reflect = settingBool(s, QStringLiteral("reflect"));
    m_reflected = other > 0.5 ? !reflect : reflect;
    m_located = true;
    m_bounds = b;
    if (m_function)
        updateFunctionTable(b);
}

double Axis::toPlotterIn(double v, double r0, double r1, double p1, double p2) const {
    double frac;
    if (plottedLog()) {
        const double l1 = std::log(r0), l2 = std::log(r1);
        frac = (std::log(std::clamp(v, 1e-99, 1e99)) - l1) / (l2 - l1);
    } else {
        frac = (v - r0) / (r1 - r0);
    }
    return p1 + frac * (p2 - p1);
}

double Axis::toGraphIn(double c, double r0, double r1, double p1, double p2) const {
    const double frac = (c - p1) / (p2 - p1);
    return plottedLog() ? r0 * std::pow(r1 / r0, frac) : r0 + frac * (r1 - r0);
}

// Python bisect_left()
static size_t bisectLeft(const std::vector<double>& a, double x) {
    size_t lo = 0, hi = a.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (a[mid] < x)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

double Axis::toPlotter(double v) const {
    if (m_haveTable)
        return interp(v, m_graphc, m_pixc);
    if (m_broken && !m_switch && !m_breakStarts.empty()) {
        // Veusz AxisBroken._graphToPlotter(): in the part the value is
        // in, or the middle of the gap it falls in
        const auto i = std::ptrdiff_t(bisectLeft(m_breakStarts, v)) - 1;
        const auto num = std::ptrdiff_t(m_breakStarts.size());
        if (i < 0 || i >= num || size_t(i) >= m_posStarts.size())
            return std::numeric_limits<double>::quiet_NaN();
        const size_t k = size_t(i);
        if (v > m_breakStops[k] && i < num - 1) {
            const double c = 0.5 * (m_posStops[k] + m_posStarts[k + 1]);
            // (D23: Veusz measures it from the top of a vertical axis, whose
            // parts are measured from the bottom)
            return m_horizontal ? c * m_bounds.width() + m_bounds.left()
                                : m_bounds.bottom() - c * m_bounds.height();
        }
        return toPlotterIn(v, m_breakStarts[k], m_breakStops[k], breakParr(m_posStarts[k]),
                           breakParr(m_posStops[k]));
    }
    return toPlotterIn(v, m_range[0], m_range[1], m_parr1, m_parr2);
}

std::array<double, 2> Axis::dataRange() {
    computePlottedRange();
    const std::array<double, 2>& r = m_broken ? m_origRange : m_range;
    const double datascale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    const double scale = datascale == 0 ? 0 : 1 / datascale;
    const double a = r[0] * scale, b = r[1] * scale;
    return {std::min(a, b), std::max(a, b)};
}

std::vector<double> Axis::plotterToData(const std::vector<double>& coords) const {
    const double datascale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    const double scale = datascale == 0 ? 0 : 1 / datascale;
    std::vector<double> out;
    out.reserve(coords.size());
    for (double c : coords)
        out.push_back(scale * toGraph(c));
    return out;
}

double Axis::toGraph(double c) const {
    if (m_haveTable)
        return interp(c, m_pixInv, m_graphInv);
    if (m_broken && !m_switch && !m_breakStarts.empty()) {
        // Veusz AxisBroken.plotterToGraphCoords(): in the part the
        // coordinate is in (nan in gaps)
        const double sval = m_horizontal
                                ? (c - m_bounds.left()) / (m_bounds.right() - m_bounds.left())
                                : (c - m_bounds.bottom()) / (m_bounds.top() - m_bounds.bottom());
        const auto i = std::ptrdiff_t(bisectLeft(m_posStarts, sval)) - 1;
        if (i < 0 || i >= std::ptrdiff_t(m_breakStarts.size()) || sval > m_posStops[size_t(i)])
            return std::numeric_limits<double>::quiet_NaN();
        const size_t k = size_t(i);
        return toGraphIn(c, m_breakStarts[k], m_breakStops[k], breakParr(m_posStarts[k]),
                         breakParr(m_posStops[k]));
    }
    return toGraphIn(c, m_range[0], m_range[1], m_parr1, m_parr2);
}

std::vector<double> Axis::dataToPlotter(const std::vector<double>& values) const {
    const double scale = settingNumber(m_w.settings(), QStringLiteral("datascale"), 1);
    std::vector<double> out;
    out.reserve(values.size());
    for (double v : values)
        out.push_back(toPlotter(v * scale));
    return out;
}

void Axis::lines(DisplayList& out, const std::vector<double>& a1, const std::vector<double>& b1,
                 const std::vector<double>& a2, const std::vector<double>& b2,
                 const Stroke& stroke) {
    QPainterPath p;
    for (size_t i = 0; i < a1.size(); ++i) {
        if (!std::isfinite(a1[i]) || !std::isfinite(b1[i]) || !std::isfinite(a2[i]) ||
            !std::isfinite(b2[i]))
            continue;
        if (m_horizontal) {
            p.moveTo(a1[i], b1[i]);
            p.lineTo(a2[i], b2[i]);
        } else {
            p.moveTo(b1[i], a1[i]);
            p.lineTo(b2[i], a2[i]);
        }
    }
    out.strokePath(p, stroke);
}

void Axis::drawLine(DisplayList& out) {
    std::optional<Stroke> pen = m_ctx.stroke(group(m_w, QStringLiteral("Line")), true);
    if (!pen)
        return;
    pen->cap = Cap::Flat;
    if (!m_broken) {
        lines(out, {m_parr1}, {m_perp}, {m_parr2}, {m_perp}, *pen);
        return;
    }
    // Veusz AxisBroken._drawAxisLine(): a triangle marks each break
    std::vector<double> p1{m_posStarts[0]}, p2{0.};
    const double markdirn = m_reflected ? 1 : -1;
    for (size_t i = 1; i < m_posStarts.size() && i - 1 < m_posStops.size(); ++i) {
        const double start = m_posStarts[i], stop = m_posStops[i - 1];
        p1.insert(p1.end(), {stop, (start + stop) * 0.5, start});
        p2.insert(p2.end(), {0, markdirn * (start - stop) * 0.5, 0});
    }
    p1.push_back(m_posStops.back());
    p2.push_back(0.);
    const double delta =
        m_horizontal ? m_bounds.right() - m_bounds.left() : m_bounds.top() - m_bounds.bottom();
    const double minv = m_horizontal ? m_bounds.left() : m_bounds.bottom();
    for (double& v : p1)
        v = v * delta + minv;
    for (double& v : p2)
        v = v * delta + m_perp;
    const QPolygonF poly = m_horizontal ? polygonFrom({&p1, &p2}) : polygonFrom({&p2, &p1});
    QPainterPath path;
    path.addPolygon(poly);
    out.strokePath(path, *pen);
}

void Axis::drawTicks(DisplayList& out, const QString& name, const std::vector<double>& coords,
                     bool major) {
    const SettingsGroup& g = group(m_w, name);
    double delta = m_ctx.distance(g, QStringLiteral("length"));
    if (!m_horizontal)
        delta = -delta;
    if (m_reflected)
        delta = -delta;
    const bool outer = settingBool(m_w.settings(), QStringLiteral("outerticks"));
    if (outer)
        delta = -delta;
    if (std::optional<Stroke> pen = m_ctx.stroke(g, true)) {
        pen->cap = Cap::Flat;
        const std::vector<double> y(coords.size(), m_perp), y2(coords.size(), m_perp - delta);
        lines(out, coords, y, coords, y2, *pen);
    }
    if (major && outer && !m_reflected)
        m_deltaAxis += std::abs(delta);
}

void Axis::drawGrid(DisplayList& out, const QRectF& bounds, bool onTop) {
    const SettingsGroup& major = group(m_w, QStringLiteral("GridLines"));
    const SettingsGroup& minor = group(m_w, QStringLiteral("MinorGridLines"));
    const bool majorHide = settingBool(major, QStringLiteral("hide"), true);
    const bool minorHide = settingBool(minor, QStringLiteral("hide"), true);
    if (hidden() || (majorHide && minorHide) ||
        settingBool(major, QStringLiteral("onTop")) != onTop)
        return;
    updateLocation(bounds);
    computePlottedRange();
    QPainterPath clip;
    clip.addRect(bounds);
    out.beginClip(clip);
    auto gridLines = [&](const SettingsGroup& g, const std::vector<double>& vals) {
        std::vector<double> coords;
        // leave out lines on the graph's border, if it has one (Veusz:
        // within 1e-3 of it in device units, here those of its 90 dpi
        // SVG and self-test output)
        constexpr double near = 1e-3 * 72. / 90.;
        const Widget* parent = m_w.parent();
        const bool border = parent && parent->typeName() == QLatin1String("graph") &&
                            !settingBool(parent->settings(), QStringLiteral("Border/hide"));
        for (double v : vals) {
            const double c = toPlotter(v);
            if (border) {
                const double lo = m_horizontal ? bounds.left() : bounds.top();
                const double hi = m_horizontal ? bounds.right() : bounds.bottom();
                if (std::abs(c - lo) <= near || std::abs(c - hi) <= near)
                    continue;
            }
            coords.push_back(c);
        }
        if (std::optional<Stroke> pen = m_ctx.stroke(g, true)) {
            lines(out, coords, std::vector<double>(coords.size(), m_perp1), coords,
                  std::vector<double>(coords.size(), m_perp2), *pen);
        }
    };
    if (!m_broken) {
        if (!minorHide)
            gridLines(minor, m_minor);
        if (!majorHide)
            gridLines(major, m_major);
    } else {
        // Veusz AxisBroken.drawGrid(): those of each part
        for (size_t i = 0; i < m_breakStarts.size(); ++i) {
            switchBreak(i, bounds);
            if (!minorHide)
                gridLines(minor, m_breakMinor[i]);
            if (!majorHide)
                gridLines(major, m_breakMajor[i]);
        }
        switchBreak(std::nullopt, bounds);
    }
    out.endClip();
}

bool Axis::suppressText(const QRectF& parent, const std::optional<QRectF>& outer) const {
    if (!outer)
        return false;
    const double height = m_ctx.metrics().height(m_ctx.font(group(m_w, QStringLiteral("Label"))));
    const double other = settingNumber(m_w.settings(), QStringLiteral("otherPosition"), 0);
    if (!m_horizontal)
        return (other < 0.01 && std::abs(parent.left() - outer->left()) < height) ||
               (other > 0.99 && std::abs(parent.right() - outer->right()) < height);
    return (other < 0.01 && std::abs(parent.bottom() - outer->bottom()) < height) ||
           (other > 0.99 && std::abs(parent.top() - outer->top()) < height);
}

std::optional<AxisBox> Axis::controlBox(const QRectF& bounds) {
    updateLocation(bounds);
    if (hidden())
        return std::nullopt;
    computePlottedRange();
    AxisBox b;
    b.path = m_w.path();
    b.horizontal = m_horizontal;
    b.maxposn = bounds;
    b.minpos = b.minorig = b.minzoom = std::min(m_parr1, m_parr2);
    b.maxpos = b.maxorig = b.maxzoom = std::max(m_parr1, m_parr2);
    b.axispos = b.axisorig = m_perp;
    // graph values (not data: Veusz plotterToGraphCoords())
    const double p0 = toPlotter(m_range[0]), p1 = toPlotter(m_range[1]);
    b.inverse = {plottedLog(), p0, p1, m_range[0], m_range[1]};
    b.zoomable = !m_function && !m_broken && !m_haveTable && std::isfinite(p0) &&
                 std::isfinite(p1) && p0 != p1 &&
                 (!plottedLog() || (m_range[0] > 0 && m_range[1] > 0));
    if (!m_broken)
        for (double v : m_major)
            if (const double c = toPlotter(v);
                std::isfinite(c) && c >= b.minpos - 1e-6 && c <= b.maxpos + 1e-6)
                b.ticks.push_back(c);
    return b;
}

void Axis::draw(DisplayList& out, const QRectF& bounds, const std::optional<QRectF>& outer) {
    updateLocation(bounds);
    if (hidden())
        return;
    computePlottedRange();
    const SettingsGroup& s = m_w.settings();

    double sign = 1;
    if (!m_horizontal)
        sign = -sign;
    if (m_reflected)
        sign = -sign;

    if (!settingBool(s, QStringLiteral("Line/hide")))
        drawLine(out);

    std::deque<TextRenderer> texts; // the label first
    bool suppress = false;
    // the ticks and their labels (of each part of a broken axis, Veusz
    // AxisBroken._axisDraw())
    auto ticks = [&](const std::vector<double>& majorVals, const std::vector<double>& minorVals) {
        std::vector<double> coords, minorCoords;
        for (double v : majorVals)
            coords.push_back(toPlotter(v));
        for (double v : minorVals)
            minorCoords.push_back(toPlotter(v));
        m_deltaAxis = 0;
        if (!settingBool(s, QStringLiteral("MinorTicks/hide")))
            drawTicks(out, QStringLiteral("MinorTicks"), minorCoords, false);
        if (!settingBool(s, QStringLiteral("MajorTicks/hide")))
            drawTicks(out, QStringLiteral("MajorTicks"), coords, true);
        suppress = suppressText(bounds, outer);

        // Veusz _drawTickLabels()
        const SettingsGroup& tl = group(m_w, QStringLiteral("TickLabels"));
        if (!settingBool(tl, QStringLiteral("hide")) && !suppress) {
            const Font font = m_ctx.font(tl);
            const QColor color = m_ctx.textColor(tl);
            const TextMetrics& m = m_ctx.metrics();
            const double spacing = m.leading(font) + m.descent(font);
            int angle = settingString(tl, QStringLiteral("rotate"), QStringLiteral("0")).toInt();
            if (!m_reflected && angle != 0)
                angle = 360 - angle;
            int ax = m_horizontal ? 0 : 1, ay = m_horizontal ? 1 : 0;
            if (m_reflected) {
                ax = -ax;
                ay = -ay;
            }
            const double scale = settingNumber(tl, QStringLiteral("scale"), 1);
            m_deltaAxis += m_ctx.distance(tl, QStringLiteral("offset"));
            QString format = settingString(tl, QStringLiteral("format"), QStringLiteral("Auto"));
            if (format.toLower() == QLatin1String("auto"))
                format = m_autoformat;
            const double perpposn = m_perp + sign * (m_deltaAxis + spacing);
            double maxdim = 0;
            std::vector<std::pair<double, QString>> ticklabels;
            if (m_labelMode) {
                for (const auto& [coord, text] : m_labels)
                    // (D23: in Veusz none is shown if the axis is reversed)
                    if (std::isfinite(coord) && std::min(m_range[0], m_range[1]) <= coord &&
                        coord <= std::max(m_range[0], m_range[1]))
                        ticklabels.emplace_back(toPlotter(coord), text);
            } else {
                // (Feusz, Veusz #452, #601) only every nth tick labelled
                const int every = std::max(1, int(settingNumber(tl, QStringLiteral("every"), 1)));
                const std::vector<bool> shown = everyNth(majorVals, every);
                for (size_t i = 0; i < coords.size(); ++i)
                    if (shown[i])
                        ticklabels.emplace_back(coords[i], formatNumber(majorVals[i] * scale,
                                                                        format,
                                                                        m_ctx.decimalPoint()));
            }
            for (const auto& [parlposn, text] : ticklabels) {
                const double x = m_horizontal ? parlposn : perpposn;
                const double y = m_horizontal ? perpposn : parlposn;
                TextRenderer r(m_ctx, font, color, x, y, text, ax, ay, angle);
                if (outer) {
                    if (!m_horizontal)
                        r.ensureInBox(-32767, 32767, outer->top(), outer->bottom(), true);
                    else
                        r.ensureInBox(outer->left(), outer->right(), -32767, 32767, true);
                }
                const auto b = r.bounds();
                maxdim = std::max(maxdim, m_horizontal ? b[3] - b[1] : b[2] - b[0]);
                texts.push_back(std::move(r));
            }
            m_deltaAxis += 2 * spacing + maxdim;
        }
    };
    if (!m_broken) {
        ticks(m_major, m_minor);
    } else {
        double maxDelta = 0;
        for (size_t i = 0; i < m_breakStarts.size(); ++i) {
            switchBreak(i, bounds);
            if (m_range[0] == m_range[1])
                continue;
            ticks(m_breakMajor[i], m_breakMinor[i]);
            maxDelta = std::max(maxDelta, m_deltaAxis);
        }
        switchBreak(std::nullopt, bounds);
        m_deltaAxis = maxDelta;
    }

    // Veusz _drawAxisLabel()
    const SettingsGroup& lab = group(m_w, QStringLiteral("Label"));
    const QString label = settingString(s, QStringLiteral("label"));
    if (!settingBool(lab, QStringLiteral("hide")) && !suppress) {
        const Font font = m_ctx.font(lab);
        const TextMetrics& m = m_ctx.metrics();
        const double spacing = m.leading(font) + m.descent(font);
        m_deltaAxis += m_ctx.distance(lab, QStringLiteral("offset"));
        if (!label.isEmpty()) {
            const QString position =
                settingString(lab, QStringLiteral("position"), QStringLiteral("centre"));
            const int align1 = 1;
            const int align2 = position == QLatin1String("at-minimum")   ? -1
                               : position == QLatin1String("at-maximum") ? 1
                                                                         : 0;
            int ax = m_horizontal ? align2 : align1;
            int ay = m_horizontal ? align1 : align2;
            if (m_reflected) {
                if (m_horizontal)
                    ay = -ay;
                else
                    ax = -ax;
            }
            int angle = settingString(lab, QStringLiteral("rotate"), QStringLiteral("0")).toInt();
            if (m_horizontal) {
                if (!m_reflected)
                    angle = 360 - angle;
            } else {
                angle += 270;
                if (m_reflected)
                    angle = 360 - angle;
            }
            angle = ((angle % 360) + 360) % 360;
            double x = position == QLatin1String("centre")       ? 0.5 * (m_parr1 + m_parr2)
                       : position == QLatin1String("at-minimum") ? m_parr1
                                                                 : m_parr2;
            double y = m_perp + sign * (m_deltaAxis + spacing);
            if (!m_horizontal)
                std::swap(x, y);
            const double other = settingNumber(s, QStringLiteral("otherPosition"), 0);
            if (outer && settingBool(lab, QStringLiteral("atEdge"))) {
                if (std::abs(other) < 1e-4 && !m_reflected) {
                    if (m_horizontal) {
                        y = outer->bottom();
                        ay = -ay;
                    } else {
                        x = outer->left();
                        ax = -ax;
                    }
                } else if (std::abs(other - 1.0) < 1e-4 && m_reflected) {
                    if (m_horizontal) {
                        y = outer->top();
                        ay = -ay;
                    } else {
                        x = outer->right();
                        ax = -ax;
                    }
                }
            }
            TextRenderer r(m_ctx, font, m_ctx.textColor(lab), x, y, label, ax, ay, angle, true);
            r.alignLinesAlongText(); // (Veusz #496)
            if (outer)
                r.ensureInBox(outer->left(), outer->right(), outer->top(), outer->bottom());
            texts.push_front(std::move(r));
        }
    }

    // Veusz _drawTextWithoutOverlap()
    OverlapTester overlaps;
    for (TextRenderer& r : texts) {
        const RotatedRect rect = r.tightBounds();
        if (!overlaps.willOverlap(rect)) {
            r.render(out);
            overlaps.add(rect);
        }
    }
}

void Axis::drawAutoMirror(DisplayList& out, const QRectF& bounds, const std::vector<Axis*>& all) {
    const SettingsGroup& s = m_w.settings();
    int count = 0;
    for (const Axis* a : all)
        if (a->m_horizontal == m_horizontal && !a->hidden())
            ++count;
    if (count > 1 || !settingBool(s, QStringLiteral("autoMirror"), true) || hidden())
        return;
    updateLocation(bounds);
    computePlottedRange();
    const double other = settingNumber(s, QStringLiteral("otherPosition"), 0);
    const double otheredge = other < 0.5 ? 1.0 : 0.0;
    if (m_broken) {
        // Veusz AxisBroken._drawAutoMirrorTicks(): the ticks of each part
        updateLocation(bounds, otheredge);
        if (!settingBool(s, QStringLiteral("Line/hide")))
            drawLine(out);
        for (size_t i = 0; i < m_breakStarts.size(); ++i) {
            switchBreak(i, bounds, otheredge);
            std::vector<double> coords, minorCoords;
            for (double v : m_breakMajor[i])
                coords.push_back(toPlotter(v));
            for (double v : m_breakMinor[i])
                minorCoords.push_back(toPlotter(v));
            if (!settingBool(s, QStringLiteral("MinorTicks/hide")))
                drawTicks(out, QStringLiteral("MinorTicks"), minorCoords, false);
            if (!settingBool(s, QStringLiteral("MajorTicks/hide")))
                drawTicks(out, QStringLiteral("MajorTicks"), coords, true);
        }
        switchBreak(std::nullopt, bounds);
        return;
    }
    std::vector<double> coords, minorCoords;
    for (double v : m_major)
        coords.push_back(toPlotter(v));
    for (double v : m_minor)
        minorCoords.push_back(toPlotter(v));
    updateLocation(bounds, otheredge);
    if (!settingBool(s, QStringLiteral("Line/hide")))
        drawLine(out);
    if (!settingBool(s, QStringLiteral("MinorTicks/hide")))
        drawTicks(out, QStringLiteral("MinorTicks"), minorCoords, false);
    if (!settingBool(s, QStringLiteral("MajorTicks/hide")))
        drawTicks(out, QStringLiteral("MajorTicks"), coords, true);
}

} // namespace feusz::render
