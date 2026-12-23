// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/fit.h"

#include "core/commandinterface.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/controls.h"
#include "render/numberformat.h"
#include "render/plotters.h"
#include "render/renderer.h"
#include "render/style.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <limits>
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
                  double stopdeltalambda, int maxiters, double lambda) {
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
            done = chi2 - newChi2 < stopdeltalambda;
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

// Veusz Fit.actionFit() up to the fitting: the parameters and the data
// to fit (masked by `range`, the axis' plotted range, if fitRange), with
// the function of the parameters. Throws feusz::Error.
FitData fitData(const Document& doc, const Widget& w,
                const std::function<std::array<double, 2>(const QString& axis)>& range,
                QStringList& log) {
    const SettingsGroup& s = w.settings();
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        throw Error(QStringLiteral("Fitting needs Python, which this build of Feusz lacks"));
    const QString function = settingString(s, QStringLiteral("function"));

    // populate the input parameters
    const QVariantMap values = s.setting(QStringLiteral("values"))->value().toMap();
    const QStringList names = values.keys(); // (sorted)
    Vec params;
    for (const QString& n : names)
        params.push_back(values.value(n).toDouble());

    const QString variable = settingString(s, QStringLiteral("variable"), QStringLiteral("x"));
    const bool varX = variable == QLatin1String("x");
    bool unknown = false;
    const auto xdata =
        plotData(doc, s.setting(varX ? QStringLiteral("xData") : QStringLiteral("yData")), unknown);
    const auto ydata =
        plotData(doc, s.setting(varX ? QStringLiteral("yData") : QStringLiteral("xData")), unknown);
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
        const double err = settingNumber(s, QStringLiteral("defErr"), 0.05);
        if (settingString(s, QStringLiteral("defErrType"), QStringLiteral("absolute")) ==
            QLatin1String("absolute")) {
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
    if (settingBool(s, QStringLiteral("fitRange"))) {
        const auto drange =
            range(settingString(s, varX ? QStringLiteral("xAxis") : QStringLiteral("yAxis")));
        mask(xvals, [&](double v) { return v >= std::min(drange[0], drange[1]) &&
                                            v <= std::max(drange[0], drange[1]); });
        log << QStringLiteral("Fitting %1 from %2 to %3").arg(variable, g(drange[0]), g(drange[1]));
    }
    const auto fitMin = floatOrAuto(s, QStringLiteral("fitMin"));
    const auto fitMax = floatOrAuto(s, QStringLiteral("fitMax"));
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
    if (const Setting* fixed = s.setting(QStringLiteral("fixed"))) {
        const QVariant v = fixed->value();
        const QVariantList items =
            v.typeId() == qMetaTypeId<PyTuple>() ? v.value<PyTuple>().items : v.toList();
        for (const QVariant& item : items) {
            const qsizetype i = names.indexOf(item.toString());
            if (i < 0)
                throw Error(QStringLiteral("No parameter '%1' to fix").arg(item.toString()));
            vary[size_t(i)] = false;
        }
    }
    for (const auto& [setting, bound] : {std::pair{QStringLiteral("lowerBounds"), &lower},
                                         std::pair{QStringLiteral("upperBounds"), &upper}})
        if (const Setting* b = s.setting(setting))
            for (const auto& [name, value] : b->value().toMap().asKeyValueRange()) {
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
    return FitData{names,    params,   xvals, yvals, yserr, evalfunc,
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
    ExpressionEvaluator* evaluator = expressionEvaluator();
    const FitData d =
        fitData(doc, *w, [&](const QString& axis) { return plottedRange(doc, *w, axis); }, log);
    const QStringList& names = d.names;
    const Vec& params = d.params;
    const Vec &xvals = d.x, &yvals = d.y, &yserr = d.err;
    const FitFunction& evalfunc = d.func;
    const QString& function = d.function;
    const bool varX = d.variable == QLatin1String("x");

    // Veusz: iminuit if installed, else its own fitter; (Feusz) the
    // fitter setting chooses
    const QString fitter = settingString(s, QStringLiteral("fitter"), QStringLiteral("auto"));
    const size_t n = params.size();
    std::optional<ExpressionEvaluator::MinuitResult> minuit;
    if (fitter != QLatin1String("lm")) {
        Vec inve2;
        for (double e : yserr)
            inve2.push_back(1. / (e * e));
        minuit = evaluator->minuitFit(
            [&](const Vec& p) { return chi2Of(evalfunc(p, xvals), yvals, inve2); }, names, params,
            d.vary, d.lower, d.upper);
        if (!minuit && fitter == QLatin1String("iminuit"))
            throw Error(QStringLiteral("iminuit is not installed. Not fitting."));
    }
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
                  yvals, yserr, log);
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

    QVariantMap vals;
    for (int i = 0; i < names.size(); ++i)
        vals.insert(names[i], r.params[size_t(i)]);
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
        paramvals.insert(names[i], pyReprFloat(r.params[size_t(i)]));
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
                names[i], formatNumber(r.params[size_t(i)], QStringLiteral("%.4Vg"), dp));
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
        *reportOut = std::move(report);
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

FitStatistics fitStatistics(const Document& doc, const QString& path,
                            const std::function<std::array<double, 2>(const QString&)>& range,
                            QStringList* log) {
    const Widget* w = doc.resolveWidget(doc.root(), path);
    const ExpressionWidgetScope scope(*w);
    QStringList ownLog;
    FitData d =
        fitData(doc, *w,
                range ? range
                      : std::function<std::array<double, 2>(const QString&)>(
                            [&](const QString& axis) { return plottedRange(doc, *w, axis); }),
                log ? *log : ownLog);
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

std::vector<double> fitBand(const FitStatistics& st, const std::vector<double>& x, double sigma,
                            bool prediction) {
    std::vector<double> out(x.size(), std::numeric_limits<double>::quiet_NaN());
    const size_t np = size_t(st.varNames.size());
    if (st.covar.size() != np * np || np == 0 || st.nfree <= 0 || !st.func)
        return out;
    // lmfit: prob = erf(sigma / sqrt(2)); scale = t.ppf((prob + 1) / 2, nfree)
    // (here from the probability outside, as `prob` is 1 from 8 sigma on)
    const double scale =
        std::copysign(studentTUpper(std::erfc(std::abs(sigma) / std::sqrt(2.)) / 2, st.nfree), sigma);
    double meanErr2 = 0;
    for (double w : st.weights)
        meanErr2 += 1. / (w * w) / double(st.weights.size());
    const std::vector<Vec> jac = jacobian(st.func, st.values, st.vary, st.lower, st.upper, x);
    for (size_t k = 0; k < x.size(); ++k) {
        double df2 = 0;
        for (size_t i = 0; i < np; ++i)
            for (size_t j = 0; j < np; ++j)
                df2 += jac[i][k] * jac[j][k] * st.covar[i * np + j];
        if (prediction)
            df2 += st.redchi * meanErr2;
        out[k] = scale * std::sqrt(df2);
    }
    return out;
}

void registerWidgetActions() {
    registerWidgetActionOperation(
        QStringLiteral("fit"), QStringLiteral("fit"),
        [](const Document& doc, const QString& path, QStringList& log) {
            return fitOperation(doc, path, log);
        });
}

} // namespace feusz::render
