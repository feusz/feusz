// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/curves.h"

#include "core/error.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace feusz {

namespace {

using Field = ExpressionEvaluator::PluginField;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr int kMostPoints = 1001; // in a window

// The points of the data that have both values, in the order they are used
struct Curve {
    Column x, y;
    std::optional<Column> error; // of y
    std::vector<size_t> at;      // where they are in the data
    size_t size = 0;             // of the data
    bool dates = false;
    bool rising = true, falling = true; // (both: x is the same everywhere)

    size_t count() const { return x.size(); }
};

QString text(const QVariantMap& settings, const char* key) {
    return settings.value(QLatin1String(key)).toString().trimmed();
}

// A number, or nothing for "Auto"
std::optional<double> number(const QVariantMap& settings, const char* key, const char* what) {
    const QString t = text(settings, key);
    if (t.isEmpty() || t.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        return std::nullopt;
    bool ok = false;
    const double v = settings.value(QLatin1String(key)).toDouble(&ok);
    if (!ok || !std::isfinite(v))
        throw Error(QStringLiteral("%1 '%2' is not a number").arg(QLatin1String(what), t));
    return v;
}

bool hasDates(const Document& doc, const QVariantMap& settings) {
    const auto ds = doc.dataset(text(settings, "x"));
    return ds && ds->dataType() == QLatin1String("date");
}

std::shared_ptr<const Dataset1D> column(const Document& doc, const QString& expr) {
    QStringList log;
    const auto ds = evaluateDataset1D(doc, expr, log);
    if (const QString why = doc.inputProblem(expr); !why.isEmpty())
        throw Error(why);
    if (!ds)
        throw Error(log.isEmpty() ? QStringLiteral("'%1' gives no numbers").arg(expr)
                                  : log.join(QStringLiteral("; ")));
    return ds;
}

Curve curveOf(const Document& doc, const QVariantMap& settings) {
    if (text(settings, "y").isEmpty())
        throw Error(QStringLiteral("no data is chosen"));
    const auto y = column(doc, text(settings, "y"));
    // (without x as plots do: the number of the point)
    const auto x = text(settings, "x").isEmpty() ? nullptr : column(doc, text(settings, "x"));
    Curve c;
    c.size = y->data().size();
    c.dates = hasDates(doc, settings);
    if (x && x->data().size() != c.size)
        throw Error(QStringLiteral("x has %1 values and y has %2").arg(x->data().size()).arg(c.size));
    const auto xOf = [&](size_t i) { return x ? x->data()[i] : double(i + 1); };
    for (size_t i = 0; i < c.size; ++i)
        if (std::isfinite(xOf(i)) && std::isfinite(y->data()[i]))
            c.at.push_back(i);
    if (settings.value(QStringLiteral("sort")).toBool())
        std::stable_sort(c.at.begin(), c.at.end(), [&](size_t a, size_t b) { return xOf(a) < xOf(b); });
    const bool sides = y->perr() && y->nerr();
    if (y->serr() || sides)
        c.error.emplace();
    for (const size_t i : c.at) {
        c.x.push_back(xOf(i));
        c.y.push_back(y->data()[i]);
        if (c.error) {
            const double e = y->serr() ? (*y->serr())[i]
                                     : std::hypot((*y->perr())[i], (*y->nerr())[i]) / std::sqrt(2.);
            c.error->push_back(std::isfinite(e) ? e : 0.);
        }
    }
    for (size_t i = 1; i < c.count(); ++i) {
        c.rising = c.rising && c.x[i] >= c.x[i - 1];
        c.falling = c.falling && c.x[i] <= c.x[i - 1];
    }
    return c;
}

// x is to go one way: what is beside a point in the data is beside it in x
void needsOrder(const Curve& c) {
    if (!c.rising && !c.falling)
        throw Error(QStringLiteral("x goes back and forth: turn on \"Sort by x first\""));
}

std::shared_ptr<const Dataset> xDataset(const Curve& c, Column values) {
    if (c.dates)
        return std::make_shared<DatasetDateTime>(std::move(values));
    return std::make_shared<Dataset1D>(std::move(values));
}

// --------------------------------------------------------------------------
// Smooth and Derivative: a polynomial through the points about each point,
// by least squares (Savitzky and Golay, for any spacing)

// How much each of the points `x` counts in the derivative `order` at `x0`
// of the polynomial of `degree` through them; empty if they do not fix it
Column polynomialWeights(const double* x, size_t n, double x0, int degree, int order) {
    double scale = 0;
    for (size_t i = 0; i < n; ++i)
        scale = std::max(scale, std::abs(x[i] - x0));
    if (!(scale > 0))
        return degree == 0 && order == 0 ? Column(n, 1. / double(n)) : Column{};
    const size_t m = size_t(degree) + 1;
    // powers of x made orthogonal: q r = powers
    std::vector<Column> q(m, Column(n));
    std::vector<Column> r(m, Column(m, 0.));
    for (size_t k = 0; k < m; ++k) {
        double before = 0;
        for (size_t i = 0; i < n; ++i) {
            q[k][i] = std::pow((x[i] - x0) / scale, double(k));
            before += q[k][i] * q[k][i];
        }
        for (int twice = 0; twice < 2; ++twice) // (rounding)
            for (size_t j = 0; j < k; ++j) {
                const double d = std::inner_product(q[j].begin(), q[j].end(), q[k].begin(), 0.);
                r[j][k] += d;
                for (size_t i = 0; i < n; ++i)
                    q[k][i] -= d * q[j][i];
            }
        const double left =
            std::sqrt(std::inner_product(q[k].begin(), q[k].end(), q[k].begin(), 0.));
        if (!(left > 1e-9 * std::sqrt(before)))
            return {};
        r[k][k] = left;
        for (double& v : q[k])
            v /= left;
    }
    // the coefficient `order` is z.(q y), where z r = the unit vector
    Column z(m, 0.);
    for (size_t k = size_t(order); k < m; ++k) {
        double v = k == size_t(order) ? 1. : 0.;
        for (size_t j = size_t(order); j < k; ++j)
            v -= z[j] * r[j][k];
        z[k] = v / r[k][k];
    }
    double factor = 1;
    for (int i = 1; i <= order; ++i)
        factor *= i / scale;
    Column out(n, 0.);
    for (size_t k = size_t(order); k < m; ++k)
        for (size_t i = 0; i < n; ++i)
            out[i] += factor * z[k] * q[k][i];
    return out;
}

AnalysisResult polynomials(const Document& doc, const QVariantMap& settings, int order) {
    const Curve c = curveOf(doc, settings);
    needsOrder(c);
    const int points = settings.value(QStringLiteral("points")).toInt();
    const int degree = settings.value(QStringLiteral("degree")).toInt();
    if (points < 1 || points > kMostPoints || points % 2 == 0)
        throw Error(QStringLiteral("the points of the window are an odd number up to %1").arg(kMostPoints));
    if (degree < order || degree > 9)
        throw Error(QStringLiteral("the degree of the polynomial is from %1 to 9").arg(order));
    if (degree >= points)
        throw Error(QStringLiteral("a polynomial of degree %1 needs %2 points or more")
                        .arg(degree)
                        .arg(degree + 1));
    if (c.count() < size_t(points))
        throw Error(QStringLiteral("there are %1 points: too few for a window of %2")
                        .arg(c.count())
                        .arg(points));
    Column x(c.size, kNaN), y(c.size, kNaN);
    std::optional<Column> error;
    if (c.error)
        error.emplace(c.size, kNaN);
    size_t none = 0;
    Column weights;
    for (size_t i = 0; i < c.count(); ++i) {
        if (i % 256 == 0 && cancelRequested())
            throw Error(QStringLiteral("cancelled"));
        // (at the ends the window stays within the data)
        const size_t half = size_t(points / 2);
        const size_t first = std::min(i > half ? i - half : 0, c.count() - size_t(points));
        x[c.at[i]] = c.x[i];
        weights = polynomialWeights(&c.x[first], size_t(points), c.x[i], degree, order);
        if (weights.empty()) {
            ++none;
            continue;
        }
        double value = 0, squares = 0;
        for (size_t j = 0; j < weights.size(); ++j) {
            value += weights[j] * c.y[first + j];
            if (error)
                squares += std::pow(weights[j] * (*c.error)[first + j], 2);
        }
        y[c.at[i]] = value;
        if (error)
            (*error)[c.at[i]] = std::sqrt(squares);
    }
    if (none == c.count())
        throw Error(QStringLiteral("too many points have the same x"));
    AnalysisResult out;
    out.datasets[QStringLiteral("x")] = xDataset(c, std::move(x));
    out.datasets[QStringLiteral("y")] = std::make_shared<Dataset1D>(std::move(y), std::move(error));
    out.ok = true;
    return out;
}

// --------------------------------------------------------------------------
// Integral: of the straight lines between the points

AnalysisResult integral(const Document& doc, const QVariantMap& settings) {
    Curve c = curveOf(doc, settings);
    const auto from = number(settings, "min", "the start");
    const auto to = number(settings, "max", "the end");
    const bool ends = text(settings, "baseline") == QLatin1String("ends");
    const bool loop = !c.rising && !c.falling;
    if (loop && (from || to || ends))
        throw Error(QStringLiteral("x goes back and forth: turn on \"Sort by x first\", or integrate "
                                   "all of it without a baseline"));
    if (c.falling && !c.rising) { // (from the lowest x to the highest)
        std::reverse(c.x.begin(), c.x.end());
        std::reverse(c.y.begin(), c.y.end());
        if (c.error)
            std::reverse(c.error->begin(), c.error->end());
    }
    const size_t n = c.count();
    if (n < 2)
        throw Error(QStringLiteral("there are too few points"));
    // the range, within the data
    const double low = loop ? c.x.front() : from.value_or(c.x.front());
    const double high = loop ? c.x.back() : to.value_or(c.x.back());
    if (!loop && !(low < high))
        throw Error(QStringLiteral("the range is empty"));
    if (!loop && (low < c.x.front() || high > c.x.back()))
        throw Error(QStringLiteral("the range goes beyond the data, which are from %1 to %2")
                        .arg(c.x.front())
                        .arg(c.x.back()));
    // value at x between the points i and i+1: how much each counts
    const auto part = [&](size_t i, double x) {
        const double d = c.x[i + 1] - c.x[i];
        return d == 0 ? 0. : std::clamp((x - c.x[i]) / d, 0., 1.);
    };
    size_t first = 0, last = n - 2; // the first and last piece
    if (!loop) {
        while (first < last && c.x[first + 1] <= low)
            ++first;
        while (last > first && c.x[last] >= high)
            --last;
    }
    // the baseline, through the values at the ends of the range
    const double lowPart = loop ? 0. : part(first, low), highPart = loop ? 1. : part(last, high);
    const auto valueAt = [&](size_t i, double p) { return c.y[i] + p * (c.y[i + 1] - c.y[i]); };
    const double lowY = valueAt(first, lowPart), highY = valueAt(last, highPart);

    // the sum so far is of w[i] y[i], its variance of (w[i] error[i])^2
    Column w(n, 0.), x, y;
    std::optional<Column> error;
    if (c.error)
        error.emplace();
    double sum = 0, squares = 0;
    const auto square = [&](size_t i, double more = 0) {
        return std::pow((w[i] + more) * (*c.error)[i], 2);
    };
    const auto put = [&](double at) {
        double value = sum, variance = squares;
        if (ends) {
            // less the line's integral from low to here
            const double t = at - low, h = t * t / 2 / (high - low);
            value -= lowY * (t - h) + highY * h;
            if (error) {
                const std::pair<size_t, double> parts[] = {{first, -(t - h) * (1 - lowPart)},
                                                          {first + 1, -(t - h) * lowPart},
                                                          {last, -h * (1 - highPart)},
                                                          {last + 1, -h * highPart}};
                std::map<size_t, double> more; // (they can be the same points)
                for (const auto& [i, v] : parts)
                    more[i] += v;
                for (const auto& [i, v] : more)
                    variance += square(i, v) - square(i);
            }
        }
        x.push_back(at);
        y.push_back(value);
        if (error)
            error->push_back(std::sqrt(std::max(variance, 0.)));
    };
    put(low);
    for (size_t i = first; i <= last; ++i) {
        const double a = i == first ? lowPart : 0., b = i == last ? highPart : 1.;
        const double d = c.x[i + 1] - c.x[i];
        // the integral of the line's share of each of its two points
        const double right = d * (b * b - a * a) / 2, left = d * (b - a) - right;
        if (error)
            squares -= square(i) + square(i + 1);
        w[i] += left;
        w[i + 1] += right;
        sum += left * c.y[i] + right * c.y[i + 1];
        if (error)
            squares += square(i) + square(i + 1);
        put(i == last ? high : c.x[i + 1]);
    }
    AnalysisResult out;
    VariableValue area;
    area.ok = true;
    area.number = y.back();
    if (error)
        area.error = error->back();
    out.variables[QStringLiteral("area")] = area;
    out.datasets[QStringLiteral("x")] = xDataset(c, std::move(x));
    out.datasets[QStringLiteral("y")] = std::make_shared<Dataset1D>(std::move(y), std::move(error));
    out.ok = true;
    return out;
}

// --------------------------------------------------------------------------
// Peaks: as scipy.signal.find_peaks(), with x in its own units

AnalysisResult peaks(const Document& doc, const QVariantMap& settings) {
    const Curve c = curveOf(doc, settings);
    needsOrder(c);
    const size_t n = c.count();
    if (n < 3)
        throw Error(QStringLiteral("there are too few points"));
    const double sign = text(settings, "kind") == QLatin1String("minima") ? -1. : 1.;
    Column y = c.y;
    for (double& v : y)
        v *= sign;
    const auto [lowest, highest] = std::minmax_element(y.begin(), y.end());
    const double least =
        number(settings, "prominence", "the prominence").value_or(0.1 * (*highest - *lowest));
    const auto limit = number(settings, "height", "the height");
    const double apart = number(settings, "distance", "the distance").value_or(0.);

    std::vector<CurvePeak> out = curvePeaks(
        c.x, y, least, limit ? std::optional(sign * *limit) : std::nullopt, apart);
    const int most = settings.value(QStringLiteral("most")).toInt();
    if (most > 0 && out.size() > size_t(most)) {
        std::stable_sort(out.begin(), out.end(),
                         [](const CurvePeak& a, const CurvePeak& b) {
                             return a.prominence > b.prominence;
                         });
        out.resize(size_t(most));
        std::sort(out.begin(), out.end(),
                  [](const CurvePeak& a, const CurvePeak& b) { return a.i < b.i; });
    }
    Column px, py, prominence, width;
    for (CurvePeak p : out) {
        if (settings.value(QStringLiteral("refine")).toBool()) {
            // the top of the parabola through it and its neighbours
            const double u = c.x[p.i - 1] - p.x, v = c.x[p.i + 1] - p.x;
            const double du = y[p.i - 1] - p.y, dv = y[p.i + 1] - p.y;
            const double bend = (du / u - dv / v) / (u - v), slope = du / u - bend * u;
            if (std::isfinite(bend) && std::isfinite(slope) && bend < 0) {
                const double top = -slope / (2 * bend);
                if (top >= std::min(u, v) && top <= std::max(u, v)) {
                    p.y += slope * top / 2;
                    p.x += top;
                }
            }
        }
        px.push_back(p.x);
        py.push_back(sign * p.y);
        prominence.push_back(p.prominence);
        width.push_back(p.width);
    }
    AnalysisResult result;
    VariableValue count;
    count.ok = true;
    count.number = double(px.size());
    result.variables[QStringLiteral("n")] = count;
    result.datasets[QStringLiteral("x")] = xDataset(c, std::move(px));
    result.datasets[QStringLiteral("y")] = std::make_shared<Dataset1D>(std::move(py));
    result.datasets[QStringLiteral("prominence")] = std::make_shared<Dataset1D>(std::move(prominence));
    result.datasets[QStringLiteral("width")] = std::make_shared<Dataset1D>(std::move(width));
    result.ok = true;
    return result;
}

Field field(const char* type, const char* name, const char* descr, QVariant def,
            QVariantMap options = {}) {
    Field f;
    f.type = QLatin1String(type);
    f.name = QLatin1String(name);
    f.descr = QString::fromUtf8(descr);
    f.defaultValue = std::move(def);
    f.options = std::move(options);
    return f;
}

QVariantMap range(int least, int most) {
    return {{QStringLiteral("minval"), least}, {QStringLiteral("maxval"), most}};
}

QVariantMap items(const QStringList& i) {
    return {{QStringLiteral("items"), i}, {QStringLiteral("editable"), false}};
}

AnalysisKind kindOf(const char* name, const char* description, AnalysisKind::Picture picture,
                    std::vector<Field> own, const QStringList& variables, const QStringList& datasets) {
    AnalysisKind k;
    k.name = QLatin1String(name);
    k.description = QString::fromUtf8(description);
    k.picture = picture;
    k.fields = {field("FieldData", "x", "x data", QString()),
                field("FieldData", "y", "y data", QString()),
                field("FieldBool", "sort", "Sort by x first", false)};
    k.fields.insert(k.fields.end(), own.begin(), own.end());
    k.outputs = [variables, datasets](const Document& doc, const QVariantMap& settings) {
        std::vector<AnalysisOutput> out;
        for (const QString& v : variables)
            out.push_back({v});
        for (const QString& d : datasets) {
            AnalysisOutput o{d, AnalysisOutput::What::Dataset};
            if (d == QLatin1String("x") && hasDates(doc, settings))
                o.datasetKind = QStringLiteral("date");
            out.push_back(std::move(o));
        }
        return out;
    };
    return k;
}

} // namespace

std::vector<CurvePeak> curvePeaks(const std::vector<double>& x, const std::vector<double>& y,
                                  double least, std::optional<double> limit, double apart) {
    const size_t n = std::min(x.size(), y.size());
    std::vector<CurvePeak> found;
    for (size_t i = 1; i + 1 < n; ++i) {
        if (!(y[i] > y[i - 1]))
            continue;
        size_t end = i; // (a flat top: its middle)
        while (end + 1 < n && y[end + 1] == y[i])
            ++end;
        if (end + 1 < n && y[end + 1] < y[i] && !(limit && y[i] < *limit)) {
            CurvePeak p;
            p.i = (i + end) / 2;
            p.x = x[p.i];
            p.y = y[p.i];
            found.push_back(p);
        }
        i = end;
    }
    if (apart > 0) {
        // the higher first: those too near to one are left out
        std::vector<size_t> order(found.size());
        std::iota(order.begin(), order.end(), size_t(0));
        std::stable_sort(order.begin(), order.end(),
                         [&](size_t a, size_t b) { return found[a].y > found[b].y; });
        std::vector<char> gone(found.size(), 0);
        for (const size_t k : order) {
            if (gone[k])
                continue;
            for (size_t j = k; j-- > 0 && std::abs(found[j].x - found[k].x) < apart;)
                gone[j] = 1;
            for (size_t j = k + 1; j < found.size() && std::abs(found[j].x - found[k].x) < apart; ++j)
                gone[j] = 1;
        }
        std::vector<CurvePeak> kept;
        for (size_t k = 0; k < found.size(); ++k)
            if (!gone[k])
                kept.push_back(found[k]);
        found = std::move(kept);
    }
    // how far it stands out of what is about it, up to a higher one
    std::vector<CurvePeak> out;
    for (CurvePeak p : found) {
        size_t left = p.i, right = p.i;
        for (size_t j = p.i + 1; j-- > 0 && y[j] <= p.y;)
            if (y[j] < y[left])
                left = j;
        for (size_t j = p.i; j < n && y[j] <= p.y; ++j)
            if (y[j] < y[right])
                right = j;
        p.prominence = p.y - std::max(y[left], y[right]);
        if (p.prominence < least)
            continue;
        // its width at half of that
        const double half = p.y - p.prominence / 2;
        size_t a = p.i, b = p.i;
        while (a > left && y[a] > half)
            --a;
        while (b < right && y[b] > half)
            ++b;
        const auto crossing = [&](size_t below, size_t above) {
            return y[below] < half ? x[below] + (half - y[below]) / (y[above] - y[below]) *
                                                    (x[above] - x[below])
                                   : x[below];
        };
        p.width = std::abs(crossing(b, b - 1) - crossing(a, a + 1));
        out.push_back(p);
    }
    return out;
}

std::vector<AnalysisKind> curveKinds() {
    const QString automatic = QStringLiteral("Auto");
    const QStringList xy{QStringLiteral("x"), QStringLiteral("y")};
    std::vector<AnalysisKind> out;

    AnalysisKind smooth = kindOf(
        "Smooth", "A curve without its noise: a polynomial through the points about each point",
        AnalysisKind::Picture::LineOverData,
        {field("FieldInt", "points", "Window (odd points)", 5, range(1, kMostPoints)),
         field("FieldInt", "degree", "Degree (0: mean)", 2, range(0, 9))},
        {}, xy);
    smooth.run = [](const Document& doc, const QVariantMap& s) { return polynomials(doc, s, 0); };
    out.push_back(std::move(smooth));

    AnalysisKind derivative = kindOf(
        "Derivative", "The slope of a curve at each point, or how it changes",
        AnalysisKind::Picture::Line,
        {field("FieldInt", "order", "Order", 1, range(1, 4)),
         field("FieldInt", "points", "Window (odd points)", 3,
               range(3, kMostPoints)),
         field("FieldInt", "degree", "Degree", 2, range(1, 9))},
        {}, xy);
    derivative.run = [](const Document& doc, const QVariantMap& s) {
        const int order = s.value(QStringLiteral("order")).toInt();
        if (order < 1 || order > 4)
            throw Error(QStringLiteral("the order is from 1 to 4"));
        return polynomials(doc, s, order);
    };
    out.push_back(std::move(derivative));

    AnalysisKind area = kindOf(
        "Integral", "The area under a curve, and its growth along x", AnalysisKind::Picture::Line,
        {field("FieldFloatOrAuto", "min", "From", automatic),
         field("FieldFloatOrAuto", "max", "To", automatic),
         field("FieldCombo", "baseline", "Baseline", QStringLiteral("zero"),
               items({QStringLiteral("zero"), QStringLiteral("ends")}))},
        {QStringLiteral("area")}, xy);
    area.run = integral;
    out.push_back(std::move(area));

    AnalysisKind tops = kindOf(
        "Peaks", "The peaks of a curve: where they are, how high and how wide. Their prominence is "
        "how far they stand out of what is about them (Auto: at least a tenth of the range of y)",
        AnalysisKind::Picture::PointsOverData,
        {field("FieldCombo", "kind", "Find", QStringLiteral("maxima"),
               items({QStringLiteral("maxima"), QStringLiteral("minima")})),
         field("FieldFloatOrAuto", "prominence", "Least prominence", automatic),
         field("FieldFloatOrAuto", "height", "Least height", automatic),
         field("FieldFloatOrAuto", "distance", "Least distance in x", automatic),
         field("FieldInt", "most", "At most (0: all)", 0, range(0, 100000)),
         field("FieldBool", "refine", "Refine by a parabola", true)},
        {QStringLiteral("n")}, xy + QStringList{QStringLiteral("prominence"), QStringLiteral("width")});
    tops.run = peaks;
    out.push_back(std::move(tops));
    return out;
}

} // namespace feusz
