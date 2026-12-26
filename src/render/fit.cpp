// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/fit.h"

#include "core/analysis.h"
#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/parts.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/controls.h"
#include "render/numberformat.h"
#include "render/peakmodel.h"
#include "render/plotters.h"
#include "render/renderer.h"
#include "render/style.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;

double chi2Of(const Vec& f, const Vec& y, const Vec& inve2) {
    if (f.size() != y.size())
        return std::numeric_limits<double>::quiet_NaN();
    double c = 0;
    for (size_t i = 0; i < y.size(); ++i)
        c += (f[i] - y[i]) * (f[i] - y[i]) * inve2[i];
    return c;
}

// numpy.linalg.solve(a, b) for an n * n matrix `a` (row order), by
// Gaussian elimination with partial pivoting; false if singular
bool solve(std::vector<double> a, Vec& b) {
    const size_t n = b.size();
    for (size_t col = 0; col < n; ++col) {
        size_t pivot = col;
        for (size_t r = col + 1; r < n; ++r)
            if (std::abs(a[r * n + col]) > std::abs(a[pivot * n + col]))
                pivot = r;
        if (a[pivot * n + col] == 0 || !std::isfinite(a[pivot * n + col]))
            return false;
        if (pivot != col) {
            for (size_t c = 0; c < n; ++c)
                std::swap(a[col * n + c], a[pivot * n + c]);
            std::swap(b[col], b[pivot]);
        }
        for (size_t r = col + 1; r < n; ++r) {
            const double f = a[r * n + col] / a[col * n + col];
            for (size_t c = col; c < n; ++c)
                a[r * n + c] -= f * a[col * n + c];
            b[r] -= f * b[col];
        }
    }
    for (size_t i = n; i-- > 0;) {
        double v = b[i];
        for (size_t c = i + 1; c < n; ++c)
            v -= a[i * n + c] * b[c];
        b[i] = v / a[i * n + i];
    }
    return true;
}

// The function's derivatives by parameter `i` at each `x`, where its values
// are `f0`; `weights` (1 / errors, or empty for 1) say what of them counts.
//
// (D23: Veusz' fitLM changes each parameter by 1e-5, which only suits
// parameters around 1.) The first step is relative to the parameter. This
// says nothing of the scale if it is 0, or nearly so by rounding, so the
// step then grows or shrinks until the change of the function is well above
// the rounding, and small.
//
// Differences are central, or to one side if the function is not defined on
// the other. With `leaveExtremum`, also where the function is the same on
// both sides, such as at a parameter's bound: a fit starting there would
// not move otherwise. The parameter stays between `lower` and `upper`.
Vec derivative(const FitFunction& func, const Vec& params, size_t i, const Vec& x, const Vec& f0,
               const Vec& weights, bool leaveExtremum,
               double lower = -std::numeric_limits<double>::infinity(),
               double upper = std::numeric_limits<double>::infinity()) {
    constexpr double smallChange = 1e-12, largeChange = 1e-3;
    constexpr double rounding = 10 * std::numeric_limits<double>::epsilon();
    const size_t n = x.size();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (f0.size() != n)
        return Vec(n, nan);

    // the largest weighted size of a vector's finite values
    const auto size = [&](const auto& value) {
        double out = 0;
        for (size_t k = 0; k < n; ++k)
            if (std::isfinite(f0[k]))
                out = std::max(out, std::abs(value(k)) * (weights.empty() ? 1. : weights[k]));
        return out;
    };
    const double whole = size([&](size_t k) { return f0[k]; });

    struct Side {
        double param;
        Vec f;
        bool usable; // (allowed, and defined wherever the function is at the parameters)
    };
    const auto side = [&](double param) {
        Vec p = params;
        p[i] = param;
        if (!std::isfinite(param) || param < lower || param > upper)
            return Side{param, {}, false};
        Side s{param, func(p, x), true};
        s.usable = s.f.size() == n;
        for (size_t k = 0; s.usable && k < n; ++k)
            s.usable = std::isfinite(s.f[k]) || !std::isfinite(f0[k]);
        return s;
    };

    const double p0 = params[i];
    double h = p0 != 0 ? 1e-6 * std::abs(p0) : 1e-6;
    Vec best(n, nan);
    int direction = 0; // of the changes of the step
    double lastChange = 0;
    for (int tries = 0; tries < 60; ++tries) {
        const Side up = side(p0 + h), down = side(p0 - h);
        const double changeUp = up.usable ? size([&](size_t k) { return up.f[k] - f0[k]; }) : 0;
        const double changeDown =
            down.usable ? size([&](size_t k) { return down.f[k] - f0[k]; }) : 0;
        const double change = std::max(changeUp, changeDown);

        // (a function that is 0 has no size to compare with)
        const bool shrink =
            (!up.usable && !down.usable) || (whole > 0 && change > largeChange * whole);
        const bool grow = !shrink && change <= smallChange * whole;
        // grown too far: the function is no longer in proportion
        if (direction > 0 &&
            (shrink || (lastChange > rounding * whole && change < 10 * lastChange)))
            break;
        lastChange = change;

        if (up.usable || down.usable) {
            const Vec *a = up.usable ? &up.f : &f0, *c = down.usable ? &down.f : &f0;
            double from = down.usable ? down.param : p0;
            const double to = up.usable ? up.param : p0;
            if (leaveExtremum && up.usable && down.usable &&
                size([&](size_t k) { return up.f[k] - down.f[k]; }) < 1e-3 * change) {
                c = &f0;
                from = p0;
            }
            if (to > from)
                for (size_t k = 0; k < n; ++k)
                    best[k] = ((*a)[k] - (*c)[k]) / (to - from);
        }

        if ((!shrink && !grow) || (grow && direction < 0))
            break;
        direction = shrink ? -1 : 1;
        h *= shrink ? 0.1 : 100;
        if (!std::isfinite(p0 + h) || p0 + h == p0)
            break;
    }
    return best;
}

std::vector<double> alphaMatrix(const std::vector<Vec>& derivs, const Vec& inve2) {
    const size_t n = derivs.size();
    std::vector<double> alpha(n * n);
    for (size_t j = 0; j < n; ++j)
        for (size_t k = 0; k <= j; ++k) {
            double v = 0;
            for (size_t p = 0; p < inve2.size(); ++p)
                v += derivs[j][p] * derivs[k][p] * inve2[p];
            alpha[j * n + k] = alpha[k * n + j] = v;
        }
    return alpha;
}

// Python "%g"
QString g(double v) {
    return QString::asprintf("%g", v);
}

} // namespace

FitLMResult fitLM(const FitFunction& func, std::vector<double> params, const std::vector<double>& x,
                  const std::vector<double>& y, const std::vector<double>& errors, QStringList& log,
                  double stopdeltalambda, int maxiters, double lambda, bool relative) {
    const size_t n = params.size();
    Vec inve2(errors.size());
    Vec weights(errors.size());
    for (size_t i = 0; i < errors.size(); ++i) {
        inve2[i] = 1. / (errors[i] * errors[i]);
        weights[i] = 1. / errors[i];
    }

    Vec oldfunc = func(params, x);
    double chi2 = chi2Of(oldfunc, y, inve2);
    Vec beta(n);
    std::vector<Vec> derivs(n);

    bool done = false;
    int iters = 0;
    // (Feusz: rejected steps are bounded too, where Veusz relies on lambda
    // growing until a step is no worse)
    for (int rejected = 0; iters < maxiters && !done && rejected < 1000;) {
        for (size_t i = 0; i < n; ++i) {
            derivs[i] = derivative(func, params, i, x, oldfunc, weights, true);
            // -0.5 dchi2 / dparam (Veusz: from the change of chi2, in which
            // small changes are lost)
            beta[i] = 0;
            for (size_t k = 0; k < y.size(); ++k)
                beta[i] += derivs[i][k] * (y[k] - oldfunc[k]) * inve2[k];
        }
        std::vector<double> alpha = alphaMatrix(derivs, inve2);
        // twiddle alpha using lambda (its diagonal)
        for (size_t j = 0; j < n; ++j)
            alpha[j * n + j] *= 1. + lambda;
        Vec deltas = beta;
        if (!solve(alpha, deltas)) {
            log << QStringLiteral("Singular matrix. Aborting fit.");
            break;
        }
        Vec newParams(n);
        for (size_t i = 0; i < n; ++i)
            newParams[i] = params[i] + deltas[i];
        const Vec newFunc = func(newParams, x);
        const double newChi2 = chi2Of(newFunc, y, inve2);
        if (std::isnan(newChi2)) {
            log << QStringLiteral("Chi2 is NaN. Aborting fit.");
            break;
        }
        if (newChi2 > chi2) {
            lambda *= 10.;
            ++rejected;
        } else {
            done = relative ? chi2 - newChi2 <= stopdeltalambda * newChi2
                            : chi2 - newChi2 < stopdeltalambda;
            chi2 = newChi2;
            params = newParams;
            oldfunc = newFunc;
            lambda *= 0.1;
            ++iters;
            QString line = QString::asprintf("%5i ", iters) + QString::asprintf("%8g ", chi2);
            for (double p : params)
                line += QString::asprintf("%8g ", p);
            log << line;
        }
    }
    if (!done)
        log << QStringLiteral("Warning: maximum number of iterations reached");

    FitLMResult r;
    r.dof = int(y.size()) - int(n);
    r.converged = done;
    log << QStringLiteral("chi^2 = %1, dof = %2, reduced-chi^2 = %3")
               .arg(g(chi2))
               .arg(r.dof)
               .arg(g(r.dof != 0 ? chi2 / r.dof : std::numeric_limits<double>::infinity()));

    r.params = std::move(params);
    r.chi2 = chi2;
    return r;
}

namespace {

QChar documentDecimalPoint(const Document& doc) {
    // (as Context::decimalPoint(): Veusz' document locale)
    if (const Setting* s = doc.root()->settings().setting(QStringLiteral("englishlocale")))
        if (s->value().toBool())
            return QLatin1Char('.');
    const QString dp = QLocale::system().decimalPoint();
    return dp.size() == 1 ? dp.at(0) : QLatin1Char('.');
}

// Veusz str() of a setting's value
QString pyStr(const QVariant& v) {
    if (v.typeId() == QMetaType::QString)
        return v.toString();
    return pyRepr(v);
}

void keep(Vec& v, const std::vector<bool>& mask) {
    Vec out;
    for (size_t i = 0; i < v.size(); ++i)
        if (mask[i])
            out.push_back(v[i]);
    v = std::move(out);
}

struct FitData {
    QStringList names; // the parameters, sorted
    Vec params;        // their values
    Vec x, y, err;     // the data to fit
    FitFunction func;
    QString function, variable;
    // (Feusz) which parameters vary, and their bounds (+-inf for none)
    std::vector<bool> vary;
    Vec lower, upper;
    size_t nvary() const { return size_t(std::count(vary.begin(), vary.end(), true)); }
};

// The range of the data on the axis named `name` of the fit (Veusz
// getPlottedRange(), which does not remove the axis' datascale: D23)
std::array<double, 2> plottedRange(const Document& doc, const Widget& fit, const QString& name) {
    const Widget* axis = lookupAxis(fit, name);
    const Widget* page = &fit;
    while (page && page->typeName() != QLatin1String("page"))
        page = page->parent();
    if (axis && page) {
        // (the page's layout gives the range, which "next-tick" rounding
        // makes depend on the axis' length; nothing needs drawing)
        RenderOptions options;
        options.layoutOnly = true;
        const RenderResult result = renderPage(doc, *page, options);
        if (const auto it = result.axisDataRanges.find(axis->path());
            it != result.axisDataRanges.end())
            return it->second;
    }
    throw Error(QStringLiteral("Cannot find the plotted range of axis '%1' to fit in").arg(name));
}

// What a fit is made from: a fit widget, or an operation
struct FitInput {
    QString function, variable = QStringLiteral("x");
    QVariantMap values; // the parameters, and what they start from
    std::optional<PlotData> x, y; // the independent and the dependent data
    double defErr = 0.05;
    bool fractional = false; // defErr
    // the range to fit in (an axis' plotted range), if any
    std::function<std::array<double, 2>()> range = {};
    std::optional<double> min = {}, max = {};
    QStringList fixed = {};
    QVariantMap lower = {}, upper = {};
    // the function itself, for the parameters in order (else `function` is
    // evaluated)
    FitFunction model = {};
    // parameters that count by their size only, and are shown positive
    QStringList positive = {};
};

FitInput fitInput(const Document& doc, const Widget& w,
                  const std::function<std::array<double, 2>(const QString& axis)>& range) {
    const SettingsGroup& s = w.settings();
    FitInput in;
    in.function = settingString(s, QStringLiteral("function"));
    in.values = s.setting(QStringLiteral("values"))->value().toMap();
    in.variable = settingString(s, QStringLiteral("variable"), QStringLiteral("x"));
    const bool varX = in.variable == QLatin1String("x");
    bool unknown = false;
    in.x = plotData(doc, s.setting(varX ? QStringLiteral("xData") : QStringLiteral("yData")), unknown);
    in.y = plotData(doc, s.setting(varX ? QStringLiteral("yData") : QStringLiteral("xData")), unknown);
    in.defErr = settingNumber(s, QStringLiteral("defErr"), 0.05);
    in.fractional = settingString(s, QStringLiteral("defErrType"), QStringLiteral("absolute")) !=
                    QLatin1String("absolute");
    if (settingBool(s, QStringLiteral("fitRange")))
        in.range = [axis = settingString(s, varX ? QStringLiteral("xAxis") : QStringLiteral("yAxis")),
                    range] { return range(axis); };
    in.min = floatOrAuto(s, QStringLiteral("fitMin"));
    in.max = floatOrAuto(s, QStringLiteral("fitMax"));
    if (const Setting* fixed = s.setting(QStringLiteral("fixed"))) {
        const QVariant v = fixed->value();
        const QVariantList items =
            v.typeId() == qMetaTypeId<PyTuple>() ? v.value<PyTuple>().items : v.toList();
        for (const QVariant& item : items)
            in.fixed << item.toString();
    }
    for (const auto& [setting, bound] : {std::pair{QStringLiteral("lowerBounds"), &in.lower},
                                         std::pair{QStringLiteral("upperBounds"), &in.upper}})
        if (const Setting* b = s.setting(setting))
            *bound = b->value().toMap();
    return in;
}

// Veusz Fit.actionFit() up to the fitting: the parameters and the data
// to fit (masked by the range), with the function of the parameters.
// Throws feusz::Error.
FitData fitData(const Document& doc, const FitInput& in, QStringList& log) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator && !in.model)
        throw Error(QStringLiteral("Fitting needs Python, which this build of Feusz lacks"));
    const QString &function = in.function, &variable = in.variable;

    // populate the input parameters
    const QStringList names = in.values.keys(); // (sorted)
    Vec params;
    for (const QString& n : names)
        params.push_back(in.values.value(n).toDouble());

    const std::optional<PlotData>&xdata = in.x, &ydata = in.y;
    if (!xdata || !ydata)
        throw Error(QStringLiteral("No data to fit"));
    Vec xvals = xdata->data, yvals = ydata->data;
    Vec yserr;
    if (ydata->serr) {
        yserr = *ydata->serr;
    } else if (ydata->perr && ydata->nerr) {
        log << QStringLiteral("Warning: Symmeterising positive and negative errors");
        for (size_t i = 0; i < ydata->perr->size(); ++i)
            yserr.push_back(std::sqrt(0.5 * ((*ydata->perr)[i] * (*ydata->perr)[i] +
                                             (*ydata->nerr)[i] * (*ydata->nerr)[i])));
    } else {
        const double err = in.defErr;
        if (!in.fractional) {
            log << QStringLiteral("Warning: No errors on values. Assuming absolute %1 errors.")
                       .arg(pyReprFloat(err));
            yserr.assign(yvals.size(), err);
        } else {
            log << QStringLiteral("Warning: No errors on values. Assuming fractional %1 errors.")
                       .arg(pyReprFloat(err));
            for (double y : yvals)
                yserr.push_back(std::max(std::abs(y) * err, 1e-8));
        }
    }
    // (Veusz would fail on masking unequal arrays before its own check)
    if (xvals.size() != yvals.size() || xvals.size() != yserr.size())
        throw Error(QStringLiteral("Fit data not equal in length. Not fitting."));

    // xvals already contains the independent coordinate for either orientation.
    const auto mask = [&](const Vec& by, auto keepIf) {
        std::vector<bool> m(by.size());
        for (size_t i = 0; i < by.size(); ++i)
            m[i] = keepIf(by[i]);
        keep(xvals, m);
        keep(yvals, m);
        keep(yserr, m);
    };
    if (in.range) {
        const auto drange = in.range();
        mask(xvals, [&](double v) { return v >= std::min(drange[0], drange[1]) &&
                                            v <= std::max(drange[0], drange[1]); });
        log << QStringLiteral("Fitting %1 from %2 to %3").arg(variable, g(drange[0]), g(drange[1]));
    }
    const std::optional<double>&fitMin = in.min, &fitMax = in.max;
    if (fitMin)
        mask(xvals, [&](double v) { return v >= *fitMin; });
    if (fitMax)
        mask(xvals, [&](double v) { return v <= *fitMax; });
    if (fitMin || fitMax)
        log << QStringLiteral("Fitting %1 between %2 and %3")
                   .arg(variable, fitMin ? pyReprFloat(*fitMin) : QStringLiteral("Auto"),
                        fitMax ? pyReprFloat(*fitMax) : QStringLiteral("Auto"));

    // (Feusz) the fixed parameters, and bounds
    std::vector<bool> vary(names.size(), true);
    Vec lower(names.size(), -std::numeric_limits<double>::infinity());
    Vec upper(names.size(), std::numeric_limits<double>::infinity());
    for (const QString& item : in.fixed) {
        const qsizetype i = names.indexOf(item);
        if (i < 0)
            throw Error(QStringLiteral("No parameter '%1' to fix").arg(item));
        vary[size_t(i)] = false;
    }
    for (const auto& [bounds, bound] : {std::pair{&in.lower, &lower}, std::pair{&in.upper, &upper}})
        for (const auto& [name, value] : bounds->asKeyValueRange()) {
            const qsizetype i = names.indexOf(name);
            if (i < 0)
                throw Error(QStringLiteral("No parameter '%1' to bound").arg(name));
            (*bound)[size_t(i)] = value.toDouble();
        }
    for (size_t i = 0; i < size_t(names.size()); ++i)
        if (!(lower[i] < upper[i]))
            throw Error(QStringLiteral("The bounds of '%1' are empty").arg(names[qsizetype(i)]));

    // only consider finite values
    std::vector<bool> finite(xvals.size());
    for (size_t i = 0; i < xvals.size(); ++i)
        finite[i] = std::isfinite(xvals[i]) && std::isfinite(yvals[i]) && std::isfinite(yserr[i]);
    keep(xvals, finite);
    keep(yvals, finite);
    keep(yserr, finite);
    if (xvals.empty())
        throw Error(QStringLiteral("No data values. Not fitting."));

    if (size_t(std::count(vary.begin(), vary.end(), true)) > xvals.size())
        throw Error(QStringLiteral("Too few finite observations for the free parameters"));
    for (double error : yserr) {
        const double variance = error * error;
        if (!(error > 0 && variance > 0 && std::isfinite(variance) && std::isfinite(1. / variance)))
            throw Error(QStringLiteral("Fit uncertainties must be positive and finite"));
    }

    // Veusz evalfunc(): the function with the fit's values and the
    // parameters set
    const FitFunction evalfunc = [&doc, evaluator, function, variable, names](const Vec& p,
                                                                              const Vec& x) -> Vec {
        std::vector<std::pair<QString, double>> constants;
        for (int i = 0; i < names.size(); ++i)
            constants.emplace_back(names[i], p[size_t(i)]);
        QStringList evalLog;
        try {
            return evaluator->evaluateFunction(doc, function, variable, x, evalLog, constants);
        } catch (const Error&) {
            return Vec(x.size(), std::numeric_limits<double>::quiet_NaN());
        }
    };
    return FitData{names,    params,   xvals, yvals, yserr, in.model ? in.model : evalfunc,
                   function, variable, vary,  lower, upper};
}

} // namespace

namespace {

// the model's derivatives by the varying parameters at `x` (a vector
// each); `weights` as for derivative(). Parameters stay within their
// bounds, `lower` and `upper` (empty for none).
std::vector<Vec> jacobian(const FitFunction& func, const Vec& params, const std::vector<bool>& vary,
                          const Vec& lower, const Vec& upper, const Vec& x,
                          const Vec& weights = {}) {
    constexpr double inf = std::numeric_limits<double>::infinity();
    const Vec f0 = func(params, x);
    std::vector<Vec> out;
    for (size_t i = 0; i < params.size(); ++i)
        if (vary[i])
            // (values set by hand may be outside)
            out.push_back(derivative(func, params, i, x, f0, weights, false,
                                     lower.empty() ? -inf : std::min(lower[i], params[i]),
                                     upper.empty() ? inf : std::max(upper[i], params[i])));
    return out;
}

// (J^T W J)^-1 of the varying parameters at `params` (row order), times
// `scale`; empty if singular
Vec covariance(const FitData& d, const Vec& params, double scale) {
    Vec weights;
    for (double e : d.err)
        weights.push_back(1. / e);
    const std::vector<Vec> jac = jacobian(d.func, params, d.vary, d.lower, d.upper, d.x, weights);
    const size_t np = jac.size();
    Vec alpha(np * np);
    for (size_t j = 0; j < np; ++j)
        for (size_t k = 0; k <= j; ++k) {
            double v = 0;
            for (size_t p = 0; p < d.x.size(); ++p)
                v += jac[j][p] * jac[k][p] / (d.err[p] * d.err[p]);
            alpha[j * np + k] = alpha[k * np + j] = v;
        }
    Vec cov(np * np);
    for (size_t c = 0; c < np; ++c) {
        Vec e(np, 0.);
        e[c] = 1;
        if (!solve(alpha, e))
            return {};
        for (size_t r = 0; r < np; ++r)
            cov[r * np + c] = e[r] * scale;
    }
    return cov;
}

// MINUIT's (and lmfit's) transforms between a bounded parameter and an
// unbounded one varied by the fitter
// (written so that small distances from a bound keep their digits)
double toExternal(double u, double lo, double hi) {
    const bool l = std::isfinite(lo), h = std::isfinite(hi);
    if (l && h)
        return lo + (std::sin(u) + 1) * (hi - lo) / 2;
    const double distance = u * u / (std::sqrt(u * u + 1) + 1); // sqrt(u^2 + 1) - 1
    if (l)
        return lo + distance;
    if (h)
        return hi - distance;
    return u;
}

double toInternal(double p, double lo, double hi) {
    p = std::clamp(p, lo, hi);
    const bool l = std::isfinite(lo), h = std::isfinite(hi);
    if (l && h)
        return std::asin(std::clamp(2 * (p - lo) / (hi - lo) - 1, -1., 1.));
    if (l)
        return std::sqrt((p - lo) * (p - lo + 2));
    if (h)
        return std::sqrt((hi - p) * (hi - p + 2));
    return p;
}

} // namespace

namespace {

// Fits `d` by `fitter` ("auto", "lm" or "iminuit"). `closely`: Feusz' own
// goes on for longer than Veusz', and until chi^2 stays the same. Throws
// feusz::Error.
FitReport fitted(const FitData& d, const QString& fitter, QStringList& log, bool closely = false) {
    const QStringList& names = d.names;
    const Vec& params = d.params;
    const Vec &xvals = d.x, &yvals = d.y, &yserr = d.err;
    const FitFunction& evalfunc = d.func;

    // Veusz: iminuit if installed, else its own fitter; (Feusz) the
    // fitter setting chooses
    const size_t n = params.size();
    std::optional<ExpressionEvaluator::MinuitResult> minuit;
    if (fitter != QLatin1String("lm") && expressionEvaluator()) {
        Vec inve2;
        for (double e : yserr)
            inve2.push_back(1. / (e * e));
        minuit = expressionEvaluator()->minuitFit(
            [&](const Vec& p) { return chi2Of(evalfunc(p, xvals), yvals, inve2); }, names, params,
            d.vary, d.lower, d.upper);
    }
    if (!minuit && fitter == QLatin1String("iminuit"))
        throw Error(QStringLiteral("iminuit is not installed. Not fitting."));
    FitLMResult r;
    Vec errors(n, 0.), cov;
    if (minuit) {
        log << minuit->log;
        r.params = minuit->values;
        r.chi2 = minuit->chi2;
        r.dof = int(yvals.size()) - int(d.nvary());
        r.converged = minuit->valid;
        cov = minuit->covariance;
        if (minuit->errors.size() == n)
            errors = minuit->errors;
    } else {
        log << (fitter == QLatin1String("lm")
                    ? QStringLiteral("Simple L-M fitting:")
                    : QStringLiteral("Minuit not available, falling back to simple L-M fitting:"));
        // (Feusz) the varying parameters, as unbounded ones: Veusz' fit
        // when none is fixed or bounded
        std::vector<size_t> free;
        Vec u0;
        for (size_t i = 0; i < n; ++i)
            if (d.vary[i]) {
                free.push_back(i);
                u0.push_back(toInternal(params[i], d.lower[i], d.upper[i]));
            }
        const auto external = [&](const Vec& u) {
            Vec p = params;
            for (size_t k = 0; k < free.size(); ++k)
                p[free[k]] = toExternal(u[k], d.lower[free[k]], d.upper[free[k]]);
            return p;
        };
        r = fitLM([&](const Vec& u, const Vec& x) { return evalfunc(external(u), x); }, u0, xvals,
                  yvals, yserr, log, closely ? 1e-10 : 1e-5, closely ? 200 : 20, 1e-4, closely);
        r.params = external(r.params);
        // the covariance of all the parameters (0 for fixed ones)
        const Vec freeCov = covariance(d, r.params, 1);
        if (!freeCov.empty()) {
            cov.assign(n * n, 0.);
            for (size_t j = 0; j < free.size(); ++j)
                for (size_t k = 0; k < free.size(); ++k)
                    cov[free[j] * n + free[k]] = freeCov[j * free.size() + k];
            for (size_t i = 0; i < n; ++i)
                errors[i] = std::sqrt(cov[i * n + i]);
        } else {
            for (size_t i : free)
                errors[i] = std::numeric_limits<double>::quiet_NaN();
        }
    }

    if (!r.converged || !std::isfinite(r.chi2) || r.params.size() != n ||
        !std::all_of(r.params.begin(), r.params.end(), [](double p) { return std::isfinite(p); }))
        throw Error(QStringLiteral("Fit did not converge to a finite solution. Settings unchanged."));
    if (!minuit && d.nvary() && cov.empty())
        throw Error(QStringLiteral("Singular fit. Check parameter independence."));

    FitReport report;
    report.names = names;
    report.values = r.params;
    report.covariance = cov;
    report.errors = errors;
    report.chi2 = r.chi2;
    report.dof = r.dof;
    report.converged = r.converged;
    report.points = int(xvals.size());
    return report;
}

} // namespace

FitReport fitWidget(Document& doc, const QString& path, QStringList& log) {
    FitReport report;
    doc.applyOperation(fitOperation(doc, path, log, &report));
    return report;
}

std::unique_ptr<Operation> fitOperation(const Document& doc, const QString& path,
                                        QStringList& log, FitReport* reportOut) {
    const Widget* w = doc.resolveWidget(doc.root(), path);
    // ((Feusz, dataset hierarchy H3) its data and expressions in its scope)
    const ExpressionWidgetScope scope(*w);
    const SettingsGroup& s = w->settings();
    const FitData d =
        fitData(
        doc, fitInput(doc, *w, [&](const QString& axis) { return plottedRange(doc, *w, axis); }), log);
    const QStringList& names = d.names;
    const QString& function = d.function;
    const bool varX = d.variable == QLatin1String("x");

    const FitReport report =
        fitted(d, settingString(s, QStringLiteral("fitter"), QStringLiteral("auto")), log);
    const FitReport& r = report;

    QVariantMap vals;
    for (int i = 0; i < names.size(); ++i)
        vals.insert(names[i], r.values[size_t(i)]);
    auto ops = std::make_unique<OperationMultiple>(QStringLiteral("fit"));
    const QString base = w->path() + QLatin1Char('/');
    ops->add(OperationSettingSet::value(base + QStringLiteral("values"), vals));
    ops->add(OperationSettingSet::value(base + QStringLiteral("chi2"), r.chi2));
    ops->add(OperationSettingSet::value(base + QStringLiteral("dof"), qlonglong(r.dof)));
    double redchi2 = -1.;
    if (r.dof <= 0)
        log << QStringLiteral("No degrees of freedom in fit.");
    else
        redchi2 = r.chi2 / r.dof;
    ops->add(OperationSettingSet::value(base + QStringLiteral("redchi2"), redchi2));

    // Veusz generateOutputExpr(): the function with the values put in,
    // and the data's name for the variable. (D23: Veusz splits names at
    // "_", and writes negative values without brackets, so that a**2
    // becomes -1.5**2.)
    QMap<QString, QString> paramvals;
    for (int i = 0; i < names.size(); ++i)
        paramvals.insert(names[i], pyReprFloat(r.values[size_t(i)]));
    paramvals.insert(
        varX ? QStringLiteral("x") : QStringLiteral("y"),
        pyStr(s.setting(varX ? QStringLiteral("xData") : QStringLiteral("yData"))->value()));
    QString expr;
    // `dataset names`, texts, and names that are not part of a number or
    // attributes
    static const QRegularExpression token(
        QStringLiteral(R"(`[^`]*`|'[^']*'|"[^"]*"|(?<![\w.])[^\W\d]\w*)"),
        QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression binds(QStringLiteral(R"(^\s*(\*\*|\.|\[))"));
    qsizetype from = 0;
    for (auto it = token.globalMatch(function); it.hasNext();) {
        const auto m = it.next();
        expr += function.mid(from, m.capturedStart() - from);
        from = m.capturedEnd();
        const auto value = paramvals.constFind(m.captured());
        if (value == paramvals.constEnd()) {
            expr += m.captured();
            continue;
        }
        const bool brackets =
            names.contains(m.captured())
                ? value->startsWith(u'-') && binds.match(function.mid(from)).hasMatch()
                : !isIdentifier(*value) && !doc.dataset(*value) && !value->startsWith(u'[');
        expr += brackets ? u'(' + *value + u')' : *value;
    }
    expr += function.mid(from);
    ops->add(OperationSettingSet::value(base + QStringLiteral("outExpr"), expr));

    // Veusz updateOutputLabel()
    const QString labelName = settingString(s, QStringLiteral("outLabel"));
    const auto labels = widgetChoices(*w, {QStringLiteral("label")});
    if (auto it = labels.find(labelName); it != labels.end()) {
        const QChar dp = documentDecimalPoint(doc);
        QStringList txt;
        for (int i = 0; i < names.size(); ++i)
            txt << QStringLiteral("%1 = %2").arg(
                names[i], formatNumber(r.values[size_t(i)], QStringLiteral("%.4Vg"), dp));
        txt << QStringLiteral("\\chi^{2}_{\\nu} = %1/%2 = %3")
                   .arg(formatNumber(r.chi2, QStringLiteral("%.4Vg"), dp))
                   .arg(r.dof)
                   .arg(formatNumber(r.dof != 0 ? r.chi2 / r.dof
                                                : std::numeric_limits<double>::infinity(),
                                     QStringLiteral("%.4Vg"), dp));
        ops->add(OperationSettingSet::value(it->second->path() + QStringLiteral("/label"),
                                            txt.join(QStringLiteral("\\\\"))));
    }
    if (reportOut)
        *reportOut = report;
    return ops;
}

namespace {

// the regularised incomplete beta function I_x(a, b) (by Lentz' continued
// fraction)
double betaContinuedFraction(double a, double b, double x) {
    constexpr double tiny = 1e-300;
    double c = 1, d = 1 - (a + b) * x / (a + 1);
    d = 1 / (std::abs(d) < tiny ? tiny : d);
    double h = d;
    for (int m = 1; m < 300; ++m) {
        const double m2 = 2. * m;
        double aa = m * (b - m) * x / ((a + m2 - 1) * (a + m2));
        d = 1 + aa * d;
        d = 1 / (std::abs(d) < tiny ? tiny : d);
        c = 1 + aa / c;
        c = std::abs(c) < tiny ? tiny : c;
        h *= d * c;
        aa = -(a + m) * (a + b + m) * x / ((a + m2) * (a + m2 + 1));
        d = 1 + aa * d;
        d = 1 / (std::abs(d) < tiny ? tiny : d);
        c = 1 + aa / c;
        c = std::abs(c) < tiny ? tiny : c;
        const double del = d * c;
        h *= del;
        if (std::abs(del - 1) < 1e-15)
            break;
    }
    return h;
}

double incompleteBeta(double a, double b, double x) {
    if (x <= 0)
        return 0;
    if (x >= 1)
        return 1;
    const double front = std::exp(std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) +
                                  a * std::log(x) + b * std::log1p(-x));
    if (x < (a + 1) / (a + b + 2))
        return front * betaContinuedFraction(a, b, x) / a;
    return 1 - front * betaContinuedFraction(b, a, 1 - x) / b;
}

// Student's t distribution: the probability above t >= 0
double studentTTail(double t, double dof) {
    if (t > 1e100) {
        // the leading term, where t * t has no size
        const double a = dof / 2;
        return 0.5 * std::exp(std::lgamma(a + 0.5) - std::lgamma(a) - std::lgamma(0.5) +
                              a * (std::log(dof) - 2 * std::log(t)) - std::log(a));
    }
    return 0.5 * incompleteBeta(dof / 2, 0.5, dof / (dof + t * t));
}

// the t with the probability `tail` (0 to 0.5) above it; NaN if beyond
// what numbers can tell
double studentTUpper(double tail, double dof) {
    if (!(tail > 0 && tail <= 0.5) || !(dof > 0))
        return std::numeric_limits<double>::quiet_NaN();
    double lo = 0, hi = 1;
    while (studentTTail(hi, dof) > tail) {
        lo = hi;
        hi *= 2;
        if (!std::isfinite(hi))
            return std::numeric_limits<double>::quiet_NaN();
    }
    for (int i = 0; i < 200 && hi - lo > 1e-14 * std::max(1., hi); ++i) {
        const double mid = 0.5 * (lo + hi);
        (studentTTail(mid, dof) > tail ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

} // namespace

double studentTQuantile(double p, double dof) {
    if (!(p > 0 && p < 1) || !(dof > 0))
        return std::numeric_limits<double>::quiet_NaN();
    return p < 0.5 ? -studentTUpper(p, dof) : studentTUpper(1 - p, dof);
}

namespace {
FitStatistics statisticsOf(const FitData& d);
}

FitStatistics fitStatistics(const Document& doc, const QString& path,
                            const std::function<std::array<double, 2>(const QString&)>& range,
                            QStringList* log) {
    const Widget* w = doc.resolveWidget(doc.root(), path);
    const ExpressionWidgetScope scope(*w);
    QStringList ownLog;
    return statisticsOf(
        fitData(doc,
                fitInput(doc, *w,
                         range ? range
                               : std::function<std::array<double, 2>(const QString&)>(
                                     [&](const QString& axis) { return plottedRange(doc, *w, axis); })),
                log ? *log : ownLog));
}

namespace {

FitStatistics statisticsOf(const FitData& d) {
    FitStatistics st;
    st.names = d.names;
    st.values = d.params;
    st.ndata = int(d.x.size());
    st.nvarys = int(d.nvary());
    st.vary = d.vary;
    st.lower = d.lower;
    st.upper = d.upper;
    for (size_t i = 0; i < d.vary.size(); ++i)
        if (d.vary[i])
            st.varNames << d.names[qsizetype(i)];
    st.nfree = st.ndata - st.nvarys;
    st.x = d.x;
    st.data = d.y;
    for (double e : d.err)
        st.weights.push_back(1. / e);
    st.best_fit = d.func(d.params, d.x);
    if (st.best_fit.size() != d.x.size())
        throw Error(QStringLiteral("The fit's function cannot be evaluated"));
    double mean = 0;
    double weightSum = 0;
    const double maxWeight = *std::max_element(st.weights.begin(), st.weights.end());
    for (size_t i = 0; i < d.y.size(); ++i) {
        const double ratio = st.weights[i] / maxWeight;
        const double normalizedWeight = ratio * ratio;
        if (normalizedWeight > 0) {
            weightSum += normalizedWeight;
            mean = std::lerp(mean, d.y[i], normalizedWeight / weightSum);
        }
    }
    double sstot = 0;
    for (size_t i = 0; i < d.x.size(); ++i) {
        const double r = (st.best_fit[i] - d.y[i]) * st.weights[i];
        st.residual.push_back(r);
        st.chisqr += r * r;
        // Apply the weight before squaring, as for the residual above.
        const double centered = (d.y[i] - mean) * st.weights[i];
        sstot += centered * centered;
    }
    st.redchi = st.nfree > 0 ? st.chisqr / st.nfree : -1.;
    st.rsquared = sstot > 0 ? 1 - st.chisqr / sstot : std::numeric_limits<double>::quiet_NaN();
    const double n = st.ndata;
    // (an exact fit: with lmfit's least chi^2)
    const double loglik = n * std::log(std::max(st.chisqr / n, 1e-250));
    st.aic = loglik + 2 * st.nvarys;
    st.bic = loglik + std::log(n) * st.nvarys;

    // covariance of the varying parameters: (J^T W J)^-1, scaled by
    // redchi
    if (st.nfree > 0)
        st.covar = covariance(d, d.params, 1);
    const size_t nv = d.nvary();
    st.stderrs.assign(d.params.size(), std::numeric_limits<double>::quiet_NaN());
    if (!st.covar.empty()) {
        // (the correlation before scaling, which gives 0 for exact fits)
        for (size_t i = 0; i < nv; ++i)
            for (size_t j = 0; j < nv; ++j)
                st.correl.push_back(
                    st.covar[i * nv + j] /
                    (std::sqrt(st.covar[i * nv + i]) * std::sqrt(st.covar[j * nv + j])));
        for (double& c : st.covar)
            c *= st.redchi;
        for (size_t i = 0, k = 0; i < d.params.size(); ++i)
            if (d.vary[i]) {
                st.stderrs[i] = std::sqrt(st.covar[k * nv + k]);
                ++k;
            }
    }
    st.func = d.func;
    return st;
}

// The half-widths at `x` of a band of the model `func` at `params`:
// `factor` standard deviations of what its varying parameters'
// covariance `covar` and `variance` (of new data, or 0) make
std::vector<double> bandOf(const FitFunction& func, const Vec& params, const std::vector<bool>& vary,
                           const Vec& lower, const Vec& upper, const Vec& covar, double variance,
                           double factor, const Vec& x) {
    const std::vector<Vec> jac = jacobian(func, params, vary, lower, upper, x);
    const size_t np = jac.size();
    Vec out(x.size(), std::numeric_limits<double>::quiet_NaN());
    if (covar.size() != np * np || np == 0)
        return out;
    for (size_t k = 0; k < x.size(); ++k) {
        double df2 = variance;
        for (size_t i = 0; i < np; ++i)
            for (size_t j = 0; j < np; ++j)
                df2 += jac[i][k] * jac[j][k] * covar[i * np + j];
        out[k] = factor * std::sqrt(df2);
    }
    return out;
}

// lmfit: prob = erf(sigma / sqrt(2)); scale = t.ppf((prob + 1) / 2, dof)
// (here from the probability outside, as `prob` is 1 from 8 sigma on)
double studentFactor(double sigma, double dof) {
    return std::copysign(studentTUpper(std::erfc(std::abs(sigma) / std::sqrt(2.)) / 2, dof), sigma);
}

} // namespace

std::vector<double> fitBand(const FitStatistics& st, const std::vector<double>& x, double sigma,
                            bool prediction) {
    const size_t np = size_t(st.varNames.size());
    if (st.covar.size() != np * np || np == 0 || st.nfree <= 0 || !st.func)
        return Vec(x.size(), std::numeric_limits<double>::quiet_NaN());
    double meanErr2 = 0;
    for (double w : st.weights)
        meanErr2 += 1. / (w * w) / double(st.weights.size());
    return bandOf(st.func, st.values, st.vary, st.lower, st.upper, st.covar,
                  prediction ? st.redchi * meanErr2 : 0, studentFactor(sigma, st.nfree), x);
}

// --------------------------------------------------------------------------
// (plan §7.6) The operations "Fit" and "Fit peaks"

namespace {

const QString kFitKind = QStringLiteral("Fit");
const QString kPeaksKind = QStringLiteral("Fit peaks");
// what a fit gives beside its parameters; a parameter of the name takes
// its place
const char* const kFitStatistics[] = {"chi2", "redchi2", "dof", "r2", "r"};

QString text(const QVariantMap& settings, const char* name) {
    return settings.value(QLatin1String(name)).toString().trimmed();
}

QStringList textList(const QVariant& v) {
    QVariantList items;
    if (!pySequence(v, &items) && !v.toString().isEmpty())
        items = {v};
    QStringList out;
    for (const QVariant& i : std::as_const(items))
        out << i.toString();
    return out;
}

double numberOf(const QVariant& v, const QString& what) {
    double out = 0;
    if (v.typeId() == QMetaType::QString ? !plainNumber(v.toString(), &out)
                                         : (out = v.toDouble(), !v.canConvert<double>()))
        throw Error(QStringLiteral("%1 is not a number").arg(what));
    return out;
}

// the function fitted, with the parameters and what they start from
struct FitModel {
    Function function;
    QVariantMap start;
};
FitModel fitModel(const Document& doc, const QVariantMap& settings) {
    const QString model = text(settings, "model");
    if (model.isEmpty())
        throw Error(QStringLiteral("there is no function to fit"));
    const QVariantMap given = settings.value(QStringLiteral("start")).toMap();
    FitModel out;
    if (const Function* f = functionNamed(doc, model); f && !model.contains(QLatin1Char('('))) {
        if (f->over.size() != 1 || f->exprs.size() != 1)
            throw Error(QStringLiteral("'%1' is not a function of one variable").arg(model));
        out.function = *f;
        for (const auto& [name, value] : f->params) {
            if (given.contains(name)) {
                out.start[name] = given.value(name);
                continue;
            }
            Variable v;
            v.value = value;
            const VariableValue now = computeVariable(doc, v);
            out.start[name] = now.ok && std::isfinite(now.number) ? now.number : 1.;
        }
    } else {
        const QString variable = text(settings, "variable");
        out.function.over = {variable.isEmpty() ? QStringLiteral("x") : variable};
        out.function.exprs = {model};
        for (const auto& [name, value] : given.asKeyValueRange())
            if (!out.function.over.contains(name) && expressionNamesDataset(model, name)) {
                out.start[name] = value;
                out.function.params[name] = pyRepr(value);
            }
        for (const QString& name : unknownNames(doc, out.function))
            out.start[name] = 1.;
    }
    for (const auto& [name, value] : out.start.asKeyValueRange()) {
        if (name == QLatin1String("model") || name == QLatin1String("residuals"))
            throw Error(QStringLiteral("a parameter cannot be called '%1' here").arg(name));
        out.function.params[name] = QStringLiteral("0"); // (given by the outputs)
    }
    return out;
}

QVariantMap completeFit(const Document& doc, QVariantMap settings, bool strict) {
    FitModel m;
    try {
        m = fitModel(doc, settings);
    } catch (const Error&) {
        return settings; // (its result says why)
    }
    settings[QStringLiteral("variable")] = m.function.over.first();
    const auto known = [&](const QString& name) {
        if (!m.start.contains(name) && strict)
            throw Error(QStringLiteral("The function to fit has no parameter '%1'").arg(name));
        return m.start.contains(name);
    };
    for (const char* key : {"start", "lower", "upper"}) {
        QVariantMap kept;
        for (const auto& [name, value] :
             settings.value(QLatin1String(key)).toMap().asKeyValueRange())
            if (known(name) && value.isValid() && !value.isNull())
                kept[name] = value;
        settings[QLatin1String(key)] = kept;
    }
    QVariantList fixed;
    for (const QString& name : textList(settings.value(QStringLiteral("fixed"))))
        if (known(name))
            fixed << name;
    settings[QStringLiteral("fixed")] = fixed;
    settings[QStringLiteral("start")] = m.start;
    return settings;
}

std::vector<AnalysisOutput> fitOutputs(const Document& doc, const QVariantMap& settings) {
    const FitModel m = fitModel(doc, settings);
    std::vector<AnalysisOutput> out;
    Function f = m.function;
    const QStringList names = parameterOrder(f);
    for (const QString& name : names)
        out.push_back({name});
    const bool line =
        expressionEvaluator() && expressionEvaluator()->isStraightLine(f.exprs.first(), f.over.first());
    for (const char* name : kFitStatistics)
        if (!names.contains(QLatin1String(name)) && (qstrcmp(name, "r") != 0 || line))
            out.push_back({QLatin1String(name)});
    AnalysisOutput model{QStringLiteral("model"), AnalysisOutput::What::Function};
    model.function = f;
    model.params = names;
    out.push_back(std::move(model));
    out.push_back({QStringLiteral("residuals"), AnalysisOutput::What::Dataset});
    return out;
}

// the settings of a fit beside its function: the data, the range, what is known
void readData(const Document& doc, const QVariantMap& settings, FitInput& in) {
    const auto data = [&](const char* key) -> std::optional<PlotData> {
        const QString expr = text(settings, key);
        if (expr.isEmpty())
            return std::nullopt;
        QStringList log;
        const auto ds = evaluateDataset1D(doc, expr, log);
        if (const QString why = doc.inputProblem(expr); !why.isEmpty())
            throw Error(why);
        if (!ds)
            throw Error(log.isEmpty() ? QStringLiteral("'%1' gives no numbers").arg(expr)
                                      : log.join(QStringLiteral("; ")));
        PlotData out;
        out.data = ds->data();
        out.serr = ds->serr();
        out.perr = ds->perr();
        out.nerr = ds->nerr();
        return out;
    };
    in.y = data("y");
    if (!in.y)
        throw Error(QStringLiteral("no data is chosen"));
    in.x = data("x");
    if (!in.x) {
        // (as plots do: against the number of the point)
        in.x.emplace();
        for (size_t i = 0; i < in.y->data.size(); ++i)
            in.x->data.push_back(double(i + 1));
    }
    in.defErr = numberOf(settings.value(QStringLiteral("defErr")), QStringLiteral("the error"));
    in.fractional = text(settings, "defErrType") == QLatin1String("fractional");
    for (const auto& [key, bound] : {std::pair{"min", &in.min}, std::pair{"max", &in.max}})
        if (const QString t = text(settings, key);
            !t.isEmpty() && t.compare(QLatin1String("auto"), Qt::CaseInsensitive) != 0)
            *bound = numberOf(settings.value(QLatin1String(key)), QStringLiteral("the range"));
    in.fixed = textList(settings.value(QStringLiteral("fixed")));
    in.lower = settings.value(QStringLiteral("lower")).toMap();
    in.upper = settings.value(QStringLiteral("upper")).toMap();
}

FitInput fitInput(const Document& doc, const QVariantMap& settings) {
    const FitModel m = fitModel(doc, settings);
    FitInput in;
    in.function = text(settings, "model");
    in.variable = m.function.over.first();
    for (const auto& [name, value] : m.start.asKeyValueRange())
        in.values[name] = numberOf(value, QStringLiteral("the start of '%1'").arg(name));
    readData(doc, settings, in);
    return in;
}

VariableValue numberValue(double v, double error = std::numeric_limits<double>::quiet_NaN()) {
    VariableValue out;
    out.ok = true;
    out.number = v;
    out.error = error;
    return out;
}

// What the fit gives at the values of `d` (with `errors` of them, unless
// they are to be found from the scatter of the data)
AnalysisResult fitResult(const FitInput& in, const FitData& d, const Vec& errors, Vec covariance,
                         const QVariantMap& settings) {
    const FitStatistics st = statisticsOf(d);
    const QString scaling = text(settings, "scaleErrors");
    // (without errors of the data, those assumed say nothing of the
    // parameters': the scatter does)
    const bool scaled = scaling == QLatin1String("yes") ||
                        (scaling != QLatin1String("no") && !in.y->hasErrors());
    AnalysisResult out;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const auto put = [&](const char* name, double v) {
        if (std::isfinite(v))
            out.variables[QLatin1String(name)] = numberValue(v);
    };
    put("chi2", st.chisqr);
    if (st.nfree > 0)
        put("redchi2", st.redchi);
    put("dof", st.nfree);
    put("r2", st.rsquared);
    // the correlation of the data, with their weights
    double sw = 0, mx = 0, my = 0, sxx = 0, syy = 0, sxy = 0;
    const double most = *std::max_element(st.weights.begin(), st.weights.end());
    const auto weight = [&](size_t i) { return (st.weights[i] / most) * (st.weights[i] / most); };
    for (size_t i = 0; i < st.x.size(); ++i) {
        sw += weight(i);
        mx += weight(i) * st.x[i];
        my += weight(i) * st.data[i];
    }
    for (size_t i = 0; i < st.x.size(); ++i) {
        const double dx = st.x[i] - mx / sw, dy = st.data[i] - my / sw;
        sxx += weight(i) * dx * dx;
        syy += weight(i) * dy * dy;
        sxy += weight(i) * dx * dy;
    }
    put("r", sxy / std::sqrt(sxx) / std::sqrt(syy));

    QVariantList free, covar;
    const size_t nv = size_t(st.varNames.size());
    if (scaled)
        covariance = st.covar;
    for (qsizetype i = 0; i < d.names.size(); ++i) {
        const bool varies = d.vary[size_t(i)];
        const double error = !varies ? nan : scaled ? st.stderrs[size_t(i)] : errors.at(size_t(i));
        out.variables[d.names[i]] = numberValue(d.params[size_t(i)], error);
        if (varies)
            free << d.names[i];
    }
    double meanErr2 = 0;
    for (double w : st.weights)
        meanErr2 += 1. / (w * w) / double(st.weights.size());
    bool finite = covariance.size() == nv * nv && std::isfinite(meanErr2);
    for (double c : covariance) {
        finite = finite && std::isfinite(c);
        covar << c;
    }
    if (finite)
        out.extra = {{QStringLiteral("free"), free},
                     {QStringLiteral("covariance"), covar},
                     // of a new point; 0 degrees of freedom: the errors are known
                     {QStringLiteral("variance"), scaled ? st.redchi * meanErr2 : meanErr2},
                     {QStringLiteral("dof"), scaled ? qlonglong(st.nfree) : qlonglong(0)}};

    if (!in.y->hasErrors())
        out.extra[QStringLiteral("assumed")] = true; // (chi^2 is of the errors assumed)

    // the points left out of the fit have none
    const Vec& xs = in.x->data;
    const Vec model = d.func(d.params, xs);
    Column residuals(in.y->data.size(), nan);
    for (size_t i = 0; i < residuals.size() && i < model.size(); ++i)
        if (!(in.min && !(xs[i] >= *in.min)) && !(in.max && !(xs[i] <= *in.max)))
            residuals[i] = in.y->data[i] - model[i];
    out.datasets[QStringLiteral("residuals")] =
        std::make_shared<Dataset1D>(std::move(residuals), in.y->serr, in.y->perr, in.y->nerr);
    out.ok = true;
    return out;
}

AnalysisResult fitOf(const Document& doc, const FitInput& in, const QVariantMap& settings) {
    QStringList log;
    FitData d = fitData(doc, in, log);
    const QString fitter = text(settings, "fitter");
    FitReport report = fitted(d, fitter, log, true);
    d.params = report.values;
    bool turned = false;
    for (const QString& name : in.positive)
        if (const size_t i = size_t(d.names.indexOf(name)); d.params[i] < 0) {
            d.params[i] = -d.params[i];
            turned = true;
        }
    if (turned) {
        // (from there, for the covariance)
        report = fitted(d, fitter, log, true);
        d.params = report.values;
    }
    if (const double redchi = report.dof > 0 ? report.chi2 / report.dof : 0;
        !in.y->hasErrors() && std::isfinite(redchi) && redchi > 1e-200) {
        // The errors assumed say when a fitter is close enough. Once more
        // with those the scatter shows, or the result depends on them.
        FitData again = d;
        const double scale = std::sqrt(redchi);
        for (double& e : again.err)
            e *= scale;
        QStringList repeated;
        try {
            report = fitted(again, fitter, repeated, true);
            d.params = report.values;
            for (double& e : report.errors)
                e /= scale;
            for (double& c : report.covariance)
                c /= redchi;
        } catch (const Error&) {
            // (the first will do)
        }
    }
    // (of the parameters that vary)
    Vec covariance;
    const size_t n = d.params.size();
    if (report.covariance.size() == n * n) {
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j)
                if (d.vary[i] && d.vary[j])
                    covariance.push_back(report.covariance[i * n + j]);
    } else {
        covariance = report.covariance;
    }
    AnalysisResult out = fitResult(in, d, report.errors, std::move(covariance), settings);
    for (const QString& line : std::as_const(log))
        if (line.startsWith(QLatin1String("Warning")) || line.startsWith(QLatin1String("Fitting")))
            out.log << line;
    for (qsizetype i = 0; i < d.names.size(); ++i)
        for (const double bound : {d.lower[size_t(i)], d.upper[size_t(i)]})
            if (d.vary[size_t(i)] && std::isfinite(bound) &&
                std::abs(d.params[size_t(i)] - bound) <= 1e-4 * std::max(std::abs(bound), 1e-6))
                out.log << QStringLiteral("Warning: %1 is at its bound: the errors say little")
                               .arg(d.names[i]);
    return out;
}

AnalysisResult runFit(const Document& doc, const QVariantMap& settings) {
    return fitOf(doc, fitInput(doc, settings), settings);
}

// R^2 and chi^2 of a fit, but for those of `taken`, which are its parameters
QStringList fitStatisticLines(const Document& doc, const QString& name, const QStringList& taken) {
    const Analysis* a = doc.analysis(name);
    const bool assumed = doc.analysisResult(name)->extra.value(QStringLiteral("assumed")).toBool();
    QStringList lines;
    const auto statistic = [&](const QString& output, const QString& shown) {
        if (taken.contains(output))
            return QString(); // (a parameter)
        const auto v = doc.variableValue(datapath::joined(name, output));
        if (!v || !v->ok)
            return QString();
        const QString format = a->formats.value(output);
        return shown + QStringLiteral(" = ") +
               formatNumber(v->number, format.isEmpty() ? QStringLiteral("%.4Vg") : format);
    };
    for (const QString& line :
         {statistic(QStringLiteral("r2"), QStringLiteral("R^{2}")),
          // (of errors assumed it says nothing)
          assumed ? QString()
                  : statistic(QStringLiteral("redchi2"), QStringLiteral("\\chi^{2}_{\\nu}"))})
        if (!line.isEmpty())
            lines << line;
    return lines;
}

// the equation, the parameters, R^2 and chi^2
QString fitSummary(const Document& doc, const QString& name) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    const Analysis* a = doc.analysis(name);
    const Function* model = doc.function(datapath::joined(name, QStringLiteral("model")));
    if (!evaluator || !a || !model)
        return {};
    const QString equation = partReference(datapath::joined(name, QStringLiteral("model")));
    QStringList lines{
        evaluator->evaluateText(doc, QStringLiteral("EQ(%1, 'symbols')").arg(equation))};
    const QStringList names = parameterOrder(*model);
    const auto value = [&](const QString& output) -> QString {
        const auto v = doc.variableValue(datapath::joined(name, output));
        return v && v->ok ? variableText(*v, Variable::Kind::Number, a->formats.value(output))
                          : QString();
    };
    for (const QString& p : names)
        lines << QStringLiteral("%1 = %2").arg(evaluator->nameMarkup(p), value(p));
    lines << fitStatisticLines(doc, name, names);
    return lines.join(QStringLiteral("\\\\"));
}

// --- "Fit peaks"

constexpr int kMostPeaks = 50;

double peaksUp(const QVariantMap& settings) {
    return text(settings, "kind") == QLatin1String("minima") ? -1. : 1.;
}

PeakModel peakModel(const QVariantMap& settings) {
    PeakModel m;
    const QString shape = text(settings, "shape"), baseline = text(settings, "baseline");
    if (shape == QLatin1String("lorentzian"))
        m.shape = PeakModel::Shape::Lorentzian;
    else if (shape == QLatin1String("pseudo-voigt"))
        m.shape = PeakModel::Shape::PseudoVoigt;
    else if (shape != QLatin1String("gaussian"))
        throw Error(QStringLiteral("there is no peak shape '%1'").arg(shape));
    m.baseline = baseline == QLatin1String("line") ? 2 : baseline == QLatin1String("constant") ? 1 : 0;
    if (m.baseline == 0 && baseline != QLatin1String("none"))
        throw Error(QStringLiteral("there is no baseline '%1'").arg(baseline));
    m.oneWidth = settings.value(QStringLiteral("onewidth")).toBool();
    m.peaks = settings.value(QStringLiteral("peaks")).toInt();
    if (m.peaks < 0 || m.peaks > kMostPeaks)
        throw Error(QStringLiteral("the number of peaks is from 1 to %1").arg(kMostPeaks));
    return m;
}

// The data that a fit of `m` would use
FitData peakData(const Document& doc, const PeakModel& m, FitInput& in) {
    in.values.clear();
    for (const QString& name : m.names())
        in.values[name] = 0.;
    in.model = m.function(in.values.keys());
    QStringList log;
    return fitData(doc, in, log);
}

QVariantMap completePeaks(const Document& doc, QVariantMap settings, bool strict) {
    PeakModel m;
    try {
        m = peakModel(settings);
        if (m.peaks == 0) {
            // as many as the data show
            FitInput in;
            readData(doc, settings, in);
            in.fixed.clear();
            in.lower.clear();
            in.upper.clear();
            const FitData d = peakData(doc, m, in);
            m.peaks = std::min(countPeaks(m, d.x, d.y, peaksUp(settings)), kMostPeaks);
            settings[QStringLiteral("peaks")] = m.peaks;
        }
    } catch (const Error&) {
        return settings; // (its result says why)
    }
    if (m.peaks == 0)
        return settings;
    const QStringList names = m.names();
    const auto known = [&](const QString& name) {
        if (!names.contains(name) && strict)
            throw Error(QStringLiteral("The peaks to fit have no parameter '%1'").arg(name));
        return names.contains(name);
    };
    for (const char* key : {"start", "lower", "upper"}) {
        QVariantMap kept;
        for (const auto& [name, value] :
             settings.value(QLatin1String(key)).toMap().asKeyValueRange())
            if (known(name) && value.isValid() && !value.isNull())
                kept[name] = value;
        settings[QLatin1String(key)] = kept;
    }
    QVariantList fixed;
    for (const QString& name : textList(settings.value(QStringLiteral("fixed"))))
        if (known(name))
            fixed << name;
    settings[QStringLiteral("fixed")] = fixed;
    return settings;
}

// the areas, and all peaks' values in datasets
QString areaName(int k) {
    return QStringLiteral("area%1").arg(k);
}
const char* const kPeakLists[] = {"positions", "heights", "widths", "areas"};

std::vector<AnalysisOutput> peakOutputs(const Document&, const QVariantMap& settings) {
    const PeakModel m = peakModel(settings);
    std::vector<AnalysisOutput> out;
    QStringList done;
    const auto number = [&](const QString& name) {
        if (!name.isEmpty() && !done.contains(name)) {
            out.push_back({name});
            done << name;
        }
    };
    for (int k = 1; k <= m.peaks; ++k)
        for (const QString& name : {m.position(k), m.height(k), m.width(k), m.mix(k), areaName(k)})
            number(name);
    for (const QString& name : m.names()) // (the baseline's)
        number(name);
    for (const char* name : kFitStatistics)
        if (qstrcmp(name, "r") != 0)
            out.push_back({QLatin1String(name)});
    const auto function = [&](const QString& name, const QString& expr, const QStringList& params) {
        AnalysisOutput f{name, AnalysisOutput::What::Function};
        f.function.over = {QStringLiteral("x")};
        f.function.exprs = {expr};
        for (const QString& p : params)
            f.function.params[p] = QStringLiteral("0"); // (given by the outputs)
        f.params = params;
        out.push_back(std::move(f));
    };
    if (m.peaks > 0) {
        function(QStringLiteral("model"), m.text(), m.names());
        if (m.baseline > 0)
            function(QStringLiteral("baseline"), m.baselineText(), m.names().last(m.baseline));
        for (int k = 1; k <= m.peaks; ++k) {
            QStringList params{m.position(k), m.height(k), m.width(k), m.mix(k)};
            params.removeAll(QString());
            function(QStringLiteral("peak%1").arg(k), m.peakText(k), params);
        }
    }
    for (const char* name : kPeakLists)
        out.push_back({QLatin1String(name), AnalysisOutput::What::Dataset});
    out.push_back({QStringLiteral("residuals"), AnalysisOutput::What::Dataset});
    return out;
}

AnalysisResult runPeaks(const Document& doc, const QVariantMap& settings) {
    const PeakModel m = peakModel(settings);
    FitInput in;
    readData(doc, settings, in);
    if (m.peaks == 0)
        throw Error(QStringLiteral("the number of peaks is from 1 to %1").arg(kMostPeaks));
    const QStringList names = m.names();
    QVariantMap given;
    for (const auto& [name, value] :
         settings.value(QStringLiteral("start")).toMap().asKeyValueRange())
        given[name] = numberOf(value, QStringLiteral("the start of '%1'").arg(name));
    for (const QString& name : std::as_const(in.fixed))
        if (!given.contains(name))
            throw Error(QStringLiteral("'%1' is fixed, but has no value to start from").arg(name));
    for (int k = 1; k <= m.peaks; ++k) {
        const QString width = m.width(k), mix = m.mix(k);
        if (given.contains(width) && !(given.value(width).toDouble() > 0))
            throw Error(QStringLiteral("the start of '%1' is not positive").arg(width));
        if (!in.positive.contains(width))
            in.positive << width;
        // (a part of the whole)
        if (!mix.isEmpty() && !in.lower.contains(mix))
            in.lower[mix] = 0.;
        if (!mix.isEmpty() && !in.upper.contains(mix))
            in.upper[mix] = 1.;
    }
    const FitData data = peakData(doc, m, in);
    in.values = peakStarts(m, data.x, data.y, data.err, peaksUp(settings), given, in.lower, in.upper);
    AnalysisResult out = fitOf(doc, in, settings);

    // The areas with their errors. They are of the heights, the widths and the
    // parts, so they are correlated with those and, through them, with each other:
    // the covariance is that of all of them.
    const QStringList free = textList(out.extra.value(QStringLiteral("free")));
    QVariantList items;
    pySequence(out.extra.value(QStringLiteral("covariance")), &items);
    const size_t nf = size_t(free.size());
    std::vector<Vec> rows; // each area by the free parameters
    QStringList areas;
    const auto value = [&](const QString& name) { return out.variables[name].number; };
    for (int k = 1; k <= m.peaks; ++k) {
        const double h = value(m.height(k)), w = value(m.width(k));
        const double mix = m.mix(k).isEmpty() ? 0 : value(m.mix(k));
        Vec row(nf, 0.);
        const auto slope = [&](const QString& name, double v) {
            if (const qsizetype i = name.isEmpty() ? -1 : free.indexOf(name); i >= 0)
                row[size_t(i)] = v;
        };
        slope(m.height(k), w * m.area(mix));
        slope(m.width(k), h * m.area(mix));
        slope(m.mix(k), h * w * m.areaSlope());
        out.variables[areaName(k)] = numberValue(h * w * m.area(mix));
        if (nf > 0 && size_t(items.size()) == nf * nf &&
            std::any_of(row.begin(), row.end(), [](double v) { return v != 0; })) {
            rows.push_back(std::move(row));
            areas << areaName(k);
        }
    }
    if (!rows.empty()) {
        const size_t na = rows.size();
        const auto c = [&](size_t i, size_t j) { return items[qsizetype(i * nf + j)].toDouble(); };
        std::vector<Vec> mixed(na, Vec(nf, 0.)); // rows * covariance
        for (size_t a = 0; a < na; ++a)
            for (size_t j = 0; j < nf; ++j)
                for (size_t i = 0; i < nf; ++i)
                    mixed[a][j] += rows[a][i] * c(i, j);
        const auto areaBy = [&](size_t a, size_t b) {
            return std::inner_product(mixed[a].begin(), mixed[a].end(), rows[b].begin(), 0.);
        };
        QVariantList covar;
        for (size_t i = 0; i < nf + na; ++i)
            for (size_t j = 0; j < nf + na; ++j)
                covar << (i < nf && j < nf ? c(i, j)
                          : i < nf         ? mixed[j - nf][i]
                          : j < nf         ? mixed[i - nf][j]
                                           : areaBy(i - nf, j - nf));
        for (size_t a = 0; a < na; ++a)
            out.variables[areas[qsizetype(a)]].error = std::sqrt(areaBy(a, a));
        QVariantList all;
        for (const QString& name : free + areas)
            all << name;
        out.extra[QStringLiteral("free")] = all;
        out.extra[QStringLiteral("covariance")] = covar;
    }
    const auto list = [&](const char* name, const std::function<QString(int)>& of) {
        Column values, errors;
        for (int k = 1; k <= m.peaks; ++k) {
            const VariableValue& v = out.variables[of(k)];
            values.push_back(v.number);
            errors.push_back(v.error);
        }
        std::optional<Column> serr;
        if (std::any_of(errors.begin(), errors.end(), [](double e) { return std::isfinite(e); }))
            serr = std::move(errors);
        out.datasets[QLatin1String(name)] =
            std::make_shared<Dataset1D>(std::move(values), std::move(serr));
    };
    list("positions", [&](int k) { return m.position(k); });
    list("heights", [&](int k) { return m.height(k); });
    list("widths", [&](int k) { return m.width(k); });
    list("areas", areaName);
    return out;
}

// a line for each peak, the baseline, R^2 and chi^2
QString peakSummary(const Document& doc, const QString& name) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    const Analysis* a = doc.analysis(name);
    if (!evaluator || !a)
        return {};
    const PeakModel m = peakModel(a->settings);
    const auto values = [&](const QStringList& outputs) {
        QStringList texts;
        for (const QString& output : outputs)
            if (const auto v = doc.variableValue(datapath::joined(name, output)); v && v->ok)
                texts << QStringLiteral("%1 = %2").arg(
                    evaluator->nameMarkup(output),
                    variableText(*v, Variable::Kind::Number, a->formats.value(output)));
        return texts.join(QStringLiteral(", "));
    };
    QStringList lines;
    for (int k = 1; k <= m.peaks; ++k) {
        QStringList own{m.position(k), m.height(k)};
        if (!m.oneWidth)
            own << m.width(k) << m.mix(k);
        own.removeAll(QString());
        lines << values(own);
    }
    if (m.oneWidth) {
        QStringList shared{m.width(1), m.mix(1)};
        shared.removeAll(QString());
        lines << values(shared);
    }
    if (m.baseline > 0)
        lines << values(m.names().last(m.baseline));
    lines << fitStatisticLines(doc, name, m.names());
    lines.removeAll(QString());
    return lines.join(QStringLiteral("\\\\"));
}

using Field = ExpressionEvaluator::PluginField;
Field fitField(const char* type, const char* name, const QString& descr, QVariant def,
               const QStringList& items = {}) {
    Field f;
    f.type = QLatin1String(type);
    f.name = QLatin1String(name);
    f.descr = descr;
    f.defaultValue = std::move(def);
    if (!items.isEmpty())
        f.options = {{QStringLiteral("items"), items}, {QStringLiteral("editable"), false}};
    return f;
}

// the settings both kinds of fits have
std::vector<Field> commonFitFields() {
    const QString automatic = QStringLiteral("Auto");
    return {
        fitField("FieldFloatOrAuto", "min", QStringLiteral("Fit from"), automatic),
        fitField("FieldFloatOrAuto", "max", QStringLiteral("Fit to"), automatic),
        fitField("FieldFloat", "defErr", QStringLiteral("Error if the data have none"), 0.05),
        fitField("FieldCombo", "defErrType", QStringLiteral("This error is"), QStringLiteral("absolute"),
                 {QStringLiteral("absolute"), QStringLiteral("fractional")}),
        fitField("FieldCombo", "scaleErrors", QStringLiteral("Errors from the scatter"),
                 QStringLiteral("auto"),
                 {QStringLiteral("auto"), QStringLiteral("yes"), QStringLiteral("no")}),
        fitField("FieldCombo", "fitter", QStringLiteral("Fitter"), QStringLiteral("auto"),
                 {QStringLiteral("auto"), QStringLiteral("lm"), QStringLiteral("iminuit")}),
        fitField("FieldHidden", "start", QStringLiteral("Start"), QVariantMap{}),
        fitField("FieldHidden", "fixed", QStringLiteral("Fixed"), QVariantList{}),
        fitField("FieldHidden", "lower", QStringLiteral("Lowest"), QVariantMap{}),
        fitField("FieldHidden", "upper", QStringLiteral("Highest"), QVariantMap{}),
    };
}

AnalysisKind peaksKind() {
    AnalysisKind k;
    k.name = kPeaksKind;
    k.description =
        QStringLiteral("Several peaks fitted at once, on a baseline: where each is, how high, how "
                       "wide (at half its height) and its area, also where they overlap");
    k.manual = true;
    k.fields = {
        fitField("FieldData", "x", QStringLiteral("x data"), QString()),
        fitField("FieldData", "y", QStringLiteral("y data"), QString()),
        fitField("FieldInt", "peaks", QStringLiteral("Peaks (0: find how many)"), 0),
        fitField("FieldCombo", "shape", QStringLiteral("Shape"), QStringLiteral("gaussian"),
                 {QStringLiteral("gaussian"), QStringLiteral("lorentzian"),
                  QStringLiteral("pseudo-voigt")}),
        fitField("FieldBool", "onewidth", QStringLiteral("One width for all"), false),
        fitField("FieldCombo", "baseline", QStringLiteral("Baseline"), QStringLiteral("constant"),
                 {QStringLiteral("none"), QStringLiteral("constant"), QStringLiteral("line")}),
        fitField("FieldCombo", "kind", QStringLiteral("The peaks are"), QStringLiteral("maxima"),
                 {QStringLiteral("maxima"), QStringLiteral("minima")}),
    };
    k.fields[2].options = {{QStringLiteral("minval"), 0}, {QStringLiteral("maxval"), kMostPeaks}};
    for (Field& f : commonFitFields())
        k.fields.push_back(std::move(f));
    k.outputs = peakOutputs;
    k.run = runPeaks;
    k.summary = peakSummary;
    k.complete = completePeaks;
    k.parameters = [](const QVariantMap& settings) {
        try {
            return peakModel(settings).names();
        } catch (const Error&) {
            return QStringList();
        }
    };
    return k;
}

void registerFitKind() {
    AnalysisKind k;
    k.name = kFitKind;
    k.description = QStringLiteral("The parameters with which a function is closest to data");
    k.manual = true;
    k.fields = {
        fitField("FieldData", "x", QStringLiteral("x data"), QString()),
        fitField("FieldData", "y", QStringLiteral("y data"), QString()),
        fitField("FieldFunction", "model", QStringLiteral("Function"), QStringLiteral("a + b*x")),
        fitField("FieldText", "variable", QStringLiteral("Its variable"), QStringLiteral("x")),
    };
    for (Field& f : commonFitFields())
        k.fields.push_back(std::move(f));
    k.outputs = fitOutputs;
    k.run = runFit;
    k.summary = fitSummary;
    k.complete = completeFit;
    k.ownNames = [](const QVariantMap& settings) {
        return settings.value(QStringLiteral("start")).toMap().keys()
               << text(settings, "variable");
    };
    registerAnalysisKind(std::move(k));
    registerAnalysisKind(peaksKind());
}

} // namespace

std::vector<double> modelBand(const Document& doc, const QString& function,
                              const std::vector<double>& x, double sigma, bool prediction) {
    const Function* f = functionNamed(doc, function);
    if (!f || f->from.isEmpty() || function.contains(QLatin1Char('(')))
        return {};
    const Analysis* a = doc.analysis(f->from);
    const auto result = doc.analysisResult(f->from);
    if (!a || (a->kind != kFitKind && a->kind != kPeaksKind) || !result || !result->ok ||
        !result->extra.contains(QStringLiteral("free")))
        return {};
    const QStringList free = textList(result->extra.value(QStringLiteral("free")));
    Vec params;
    QVariantList items;
    pySequence(result->extra.value(QStringLiteral("covariance")), &items);
    if (items.size() != free.size() * free.size())
        return {};
    std::vector<bool> vary;
    QStringList names;
    for (const auto& [name, value] : f->params) { // (sorted)
        const auto it = result->variables.find(name);
        if (it == result->variables.end())
            return {}; // (the settings have changed since)
        names << name;
        params.push_back(it->second.number);
        vary.push_back(free.contains(name));
    }
    // (it may have only some of the parameters)
    Vec covar;
    for (const QString& i : std::as_const(names))
        for (const QString& j : std::as_const(names))
            if (free.contains(i) && free.contains(j))
                covar.push_back(items[free.indexOf(i) * free.size() + free.indexOf(j)].toDouble());
    const QString variable = f->over.first();
    const FitFunction func = [&](const Vec& p, const Vec& at) -> Vec {
        std::vector<std::pair<QString, double>> constants;
        for (qsizetype i = 0; i < names.size(); ++i)
            constants.emplace_back(names[i], p[size_t(i)]);
        QStringList log;
        try {
            return expressionEvaluator()->evaluateFunction(doc, function, variable, at, log, constants);
        } catch (const Error&) {
            return Vec(at.size(), std::numeric_limits<double>::quiet_NaN());
        }
    };
    const int dof = result->extra.value(QStringLiteral("dof")).toInt();
    return bandOf(func, params, vary, {}, {}, covar,
                  prediction ? result->extra.value(QStringLiteral("variance")).toDouble() : 0,
                  dof > 0 ? studentFactor(sigma, dof) : sigma, x);
}

QString convertFit(Document& doc, const QString& path) {
    const Widget* w = doc.resolveWidget(doc.root(), path);
    if (w->typeName() != QLatin1String("fit"))
        throw Error(QStringLiteral("'%1' is not a fit widget").arg(path));
    const SettingsGroup& s = w->settings();
    const bool varX = settingString(s, QStringLiteral("variable"), QStringLiteral("x")) !=
                      QLatin1String("y");
    const QString scope = effectiveDataScope(*w);
    QStringList log;
    FitData d;
    FitInput in;
    std::optional<std::array<double, 2>> range;
    {
        const ExpressionWidgetScope there(*w);
        in = fitInput(doc, *w, [&](const QString& axis) { return plottedRange(doc, *w, axis); });
        if (in.range) {
            range = in.range();
            in.range = [&] { return *range; };
        }
        d = fitData(doc, in, log);
    }
    QVariantMap settings;
    const auto data = [&](const char* name) {
        const QVariant v = s.setting(QLatin1String(name))->value();
        return v.typeId() == QMetaType::QString ? expressionAtTopLevel(doc, v.toString(), scope, {}) : pyRepr(v);
    };
    settings[QStringLiteral("x")] = data(varX ? "xData" : "yData");
    settings[QStringLiteral("y")] = data(varX ? "yData" : "xData");
    settings[QStringLiteral("variable")] = in.variable;
    settings[QStringLiteral("model")] =
        expressionAtTopLevel(doc, in.function, scope, QStringList{in.variable} + in.values.keys());
    if (range) {
        const double lo = std::min((*range)[0], (*range)[1]), hi = std::max((*range)[0], (*range)[1]);
        in.min = in.min ? std::max(*in.min, lo) : lo;
        in.max = in.max ? std::min(*in.max, hi) : hi;
        in.range = {};
    }
    if (in.min)
        settings[QStringLiteral("min")] = *in.min;
    if (in.max)
        settings[QStringLiteral("max")] = *in.max;
    settings[QStringLiteral("defErr")] = in.defErr;
    settings[QStringLiteral("defErrType")] =
        in.fractional ? QStringLiteral("fractional") : QStringLiteral("absolute");
    // (the widget's band is made from the scatter)
    settings[QStringLiteral("scaleErrors")] = QStringLiteral("yes");
    settings[QStringLiteral("fitter")] = settingString(s, QStringLiteral("fitter"), QStringLiteral("auto"));
    settings[QStringLiteral("start")] = in.values;
    settings[QStringLiteral("lower")] = in.lower;
    settings[QStringLiteral("upper")] = in.upper;
    QVariantList fixed;
    for (const QString& n : std::as_const(in.fixed))
        fixed << n;
    settings[QStringLiteral("fixed")] = fixed;

    const QString widget = w->path(), widgetName = w->name();
    const QString name = uniquePartName(
        doc, partNameProblem(widgetName).isEmpty() ? widgetName : QStringLiteral("fit"));
    // what the function plot has too, as it is here (also by a style sheet)
    struct Set {
        QString path;
        QVariant value;
        SettingState state;
    };
    std::vector<Set> same;
    s.forEachSetting([&](Setting* st) {
        if (!st->spec().isBackwardCompat())
            same.push_back({st->relativePath(), st->value(), st->state()});
    });
    const Widget* parent = w->parent();
    int index = 0;
    while (parent->children()[size_t(index)].get() != w)
        ++index;
    const QString parentPath = parent->path();
    const auto labels = widgetChoices(*w, {QStringLiteral("label")});
    const auto label = labels.find(settingString(s, QStringLiteral("outLabel")));
    const QString labelPath = label != labels.end() ? label->second->path() : QString();

    doc.applyBatch(QStringLiteral("convert to analysis"), [&] {
        CommandInterface ci(doc);
        ci.AddOperation(name, kFitKind, settings);
        // the results it has now, not those of another fit
        Document::AnalysisRun run = doc.runAnalysis(name);
        const Analysis* a = doc.analysis(name);
        const FitData present = fitData(doc, fitInput(doc, a->settings), log);
        run.result = std::make_shared<AnalysisResult>(
            fitResult(in, present, {}, {}, a->settings));
        doc.applyOperation(analysisResultOperation(doc, name, run));

        doc.applyOperation(std::make_unique<OperationWidgetDelete>(widget));
        doc.applyOperation(std::make_unique<OperationWidgetAdd>(
            parentPath, QStringLiteral("function"), widgetName, false, index));
        const Widget* made = doc.resolveWidget(doc.root(), widget);
        const QString base = made->path() + QLatin1Char('/');
        for (const Set& one : same) {
            const Setting* now = made->settings().findSetting(one.path);
            if (!now || one.path == QLatin1String("function"))
                continue;
            if (one.state.reference || one.state.expression)
                doc.applyOperation(OperationSettingSet::state(base + one.path, one.state));
            else if (now->value() != one.value)
                doc.applyOperation(OperationSettingSet::value(base + one.path, one.value));
        }
        const QString model = partReference(datapath::joined(name, QStringLiteral("model")));
        doc.applyOperation(OperationSettingSet::value(base + QStringLiteral("function"), model));
        if (!labelPath.isEmpty())
            doc.applyOperation(OperationSettingSet::value(
                labelPath + QStringLiteral("/label"),
                QStringLiteral("%{{ SUMMARY(%1) }}%").arg(partReference(name))));
    });
    return name;
}

void registerWidgetActions() {
    registerWidgetActionOperation(
        QStringLiteral("fit"), QStringLiteral("fit"),
        [](const Document& doc, const QString& path, QStringList& log) {
            return fitOperation(doc, path, log);
        });
    // (Feusz, plan §7.6, D27)
    registerWidgetAction(QStringLiteral("fit"), QStringLiteral("convert"),
                         [](Document& doc, const QString& path, QStringList& log) {
                             log << convertFit(doc, path);
                         });
    registerFitKind();
}

} // namespace feusz::render
