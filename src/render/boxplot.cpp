// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/boxplot.h"

#include "render/axis.h"
#include "render/markers.h"
#include "render/plotters.h"
#include "render/style.h"

#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

bool horizontal(const Widget& w) {
    return settingString(w.settings(), QStringLiteral("direction"), QStringLiteral("vertical")) ==
           QLatin1String("horizontal");
}

bool calculate(const Widget& w) {
    return settingBool(w.settings(), QStringLiteral("calculate"), true);
}

// numpy nanmin() and nanmax() (nan if all are)
double nanmin(const Vec& v) {
    double out = kNaN;
    for (double x : v)
        if (std::isfinite(x)) // (Feusz: infinities too)
            out = std::isnan(out) ? x : std::min(out, x);
    return out;
}
double nanmax(const Vec& v) {
    double out = kNaN;
    for (double x : v)
        if (std::isfinite(x)) // (Feusz: infinities too)
            out = std::isnan(out) ? x : std::max(out, x);
    return out;
}

// Python min() and max(): the first unless the second compares smaller
double pymin(double a, double b) {
    return b < a ? b : a;
}
double pymax(double a, double b) {
    return b > a ? b : a;
}

// Veusz percentile(): interpolated between the sorted values
double percentile(const Vec& sorted, double perc) {
    double index = perc * 0.01 * double(sorted.size() - 1);
    double ipart = 0;
    const double frac = std::modf(index, &ipart);
    const size_t i = size_t(ipart);
    const size_t iplus1 = std::min(i + 1, sorted.size() - 1);
    return (1 - frac) * sorted[i] + frac * sorted[iplus1];
}

// Veusz _Stats
struct Stats {
    double median = kNaN, botquart = kNaN, topquart = kNaN, mean = kNaN;
    double botwhisker = kNaN, topwhisker = kNaN;
    Vec outliers;
};

Stats calculateStats(const Vec& data, const QString& whiskermode) {
    Stats s;
    Vec cleaned;
    for (double v : data)
        if (std::isfinite(v))
            cleaned.push_back(v);
    std::sort(cleaned.begin(), cleaned.end());
    if (cleaned.empty())
        return s;
    s.median = percentile(cleaned, 50);
    s.botquart = percentile(cleaned, 25);
    s.topquart = percentile(cleaned, 75);
    s.mean = std::accumulate(cleaned.begin(), cleaned.end(), 0.0) / double(cleaned.size());
    if (whiskermode == QLatin1String("min/max")) {
        s.botwhisker = cleaned.front();
        s.topwhisker = cleaned.back();
    } else if (whiskermode == QLatin1String("1 stddev")) {
        double var = 0;
        for (double v : cleaned)
            var += (v - s.mean) * (v - s.mean);
        const double stddev = std::sqrt(var / double(cleaned.size()));
        s.topwhisker = s.mean + stddev;
        s.botwhisker = s.mean - stddev;
    } else if (whiskermode == QLatin1String("9/91 percentile")) {
        s.topwhisker = percentile(cleaned, 91);
        s.botwhisker = percentile(cleaned, 9);
    } else if (whiskermode == QLatin1String("2/98 percentile")) {
        s.topwhisker = percentile(cleaned, 98);
        s.botwhisker = percentile(cleaned, 2);
    } else { // 1.5IQR
        // Tukey: the whiskers reach the most extreme values within the
        // fences, fences included. (Veusz takes the last value strictly
        // below the top fence, which with tied quartiles (IQR 0) puts the
        // top whisker below the median and every value among the outliers.)
        const double iqr = s.topquart - s.botquart;
        const auto top =
            std::upper_bound(cleaned.begin(), cleaned.end(), s.topquart + 1.5 * iqr) - cleaned.begin();
        s.topwhisker = cleaned[top > 0 ? size_t(top - 1) : 0];
        const auto bot =
            std::lower_bound(cleaned.begin(), cleaned.end(), s.botquart - 1.5 * iqr) - cleaned.begin();
        s.botwhisker = cleaned[std::min(size_t(std::max<std::ptrdiff_t>(bot, 0)), cleaned.size() - 1)];
    }
    for (double v : cleaned)
        if (v < s.botwhisker || v > s.topwhisker)
            s.outliers.push_back(v);
    return s;
}

// A DatasetExtended setting: nullopt if empty or missing
std::optional<Vec> values(const Document& doc, const Widget& w, const QString& name,
                          bool& unknown) {
    const Setting* st = w.settings().setting(name);
    if (settingEmpty(st))
        return std::nullopt;
    const auto d = plotData(doc, st, unknown);
    if (!d)
        return std::nullopt;
    return d->data;
}

const char* const kManual[] = {"whiskermin", "whiskermax", "boxmin", "boxmax", "mean", "median"};

// Veusz BoxPlot.getPosns()
Vec positions(const Document& doc, const Widget& w, bool& unknown) {
    if (const auto p = values(doc, w, QStringLiteral("posn"), unknown))
        return *p;
    size_t n = 0;
    if (calculate(w)) {
        const auto ds = namedDatasets(doc, w, QStringLiteral("values"));
        if (!ds) {
            unknown = true;
            return {};
        }
        n = ds->size();
    } else {
        const auto m = values(doc, w, QStringLiteral("mean"), unknown);
        if (!m)
            return {};
        n = m->size();
    }
    Vec out;
    for (size_t i = 0; i < n; ++i)
        out.push_back(double(i + 1));
    return out;
}

class BoxDrawer {
public:
    BoxDrawer(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
              const QRectF& clip)
        : m_ctx(ctx), m_out(out), m_w(w), m_xa(xa), m_ya(ya), m_clip(clip),
          m_horz(horizontal(w)) {}

    void prepare() {
        const SettingsGroup& s = m_w.settings();
        m_whisker = m_ctx.stroke(group(m_w, QStringLiteral("Whisker")));
        if (m_whisker)
            m_whisker->cap = Cap::Flat;
        m_border = m_ctx.stroke(group(m_w, QStringLiteral("Border")));
        m_markerLine = m_ctx.stroke(group(m_w, QStringLiteral("MarkersLine")));
        m_markerSize = m_ctx.distance(s, QStringLiteral("markerSize"));
    }

    // Veusz BoxPlot.plotBox()
    void plotBox(double boxposn, double width, const Stats& stats) {
        if (!std::isfinite(stats.median))
            return;
        const SettingsGroup& s = m_w.settings();
        Axis& valueAxis = m_horz ? m_xa : m_ya;
        const Vec plt = valueAxis.dataToPlotter(
            {stats.median, stats.botquart, stats.topquart, stats.botwhisker, stats.topwhisker});
        const double medplt = plt[0], botplt = plt[1], topplt = plt[2], botwhisplt = plt[3],
                     topwhisplt = plt[4];

        // the whisker, its ends
        line(boxposn, topwhisplt, boxposn, botwhisplt);
        const double endsize = width / 2;
        line(boxposn - endsize / 2, topwhisplt, boxposn + endsize / 2, topwhisplt);
        line(boxposn - endsize / 2, botwhisplt, boxposn + endsize / 2, botwhisplt);

        // the box's fill, the median across it, its border
        QPainterPath box;
        box.addRect(swapbox(boxposn - width / 2, botplt, boxposn + width / 2, topplt));
        m_ctx.fillPath(m_out, group(m_w, QStringLiteral("Fill")), box);
        line(boxposn - width / 2, medplt, boxposn + width / 2, medplt);
        if (m_border)
            m_out.strokePath(box, *m_border);

        MarkerStyle outliers;
        outliers.size = m_markerSize;
        setMarkerFill(m_ctx, outliers, group(m_w, QStringLiteral("MarkersFill")));
        outliers.stroke = m_markerLine;
        if (!stats.outliers.empty()) {
            const Vec pltvals = valueAxis.dataToPlotter(stats.outliers);
            const Vec other(pltvals.size(), boxposn);
            outliers.name = settingString(s, QStringLiteral("outliersmarker"), QStringLiteral("circle"));
            if (m_horz)
                plotMarkers(m_out, pltvals, other, outliers, m_clip);
            else
                plotMarkers(m_out, other, pltvals, outliers, m_clip);
        }
        // the mean (Veusz plotMarker(): not clipped)
        const double meanplt = valueAxis.dataToPlotter({stats.mean})[0];
        outliers.name = settingString(s, QStringLiteral("meanmarker"), QStringLiteral("linecross"));
        if (m_horz)
            plotMarkers(m_out, {meanplt}, {boxposn}, outliers);
        else
            plotMarkers(m_out, {boxposn}, {meanplt}, outliers);
    }

private:
    // Veusz swapline() with the whisker's pen
    void line(double x1, double y1, double x2, double y2) {
        if (!m_whisker)
            return;
        QPainterPath p;
        if (m_horz) {
            p.moveTo(y1, x1);
            p.lineTo(y2, x2);
        } else {
            p.moveTo(x1, y1);
            p.lineTo(x2, y2);
        }
        m_out.strokePath(p, *m_whisker);
    }
    // Veusz swapbox()
    QRectF swapbox(double x1, double y1, double x2, double y2) const {
        return m_horz ? QRectF(QPointF(y1, x1), QPointF(y2, x2))
                      : QRectF(QPointF(x1, y1), QPointF(x2, y2));
    }

    const Context& m_ctx;
    DisplayList& m_out;
    const Widget& m_w;
    Axis& m_xa;
    Axis& m_ya;
    QRectF m_clip;
    bool m_horz;
    std::optional<Stroke> m_whisker, m_border, m_markerLine;
    double m_markerSize = 3;
};

} // namespace

bool boxPlotRange(const Document& doc, const Widget& w, const QString& dep, bool logAxis,
                  std::array<double, 2>& range) {
    bool unknown = false;
    const bool horz = horizontal(w);
    // (values a log axis cannot show are left out)
    // (copied one by one: GCC 15 warns of a copy that is then erased from)
    const auto shown = [logAxis](const Vec& v) {
        Vec out;
        out.reserve(v.size());
        for (double x : v)
            if (!logAxis || x > 0)
                out.push_back(x);
        return out;
    };
    if ((dep == QLatin1String("sx") && horz) || (dep == QLatin1String("sy") && !horz)) {
        // along the values
        if (calculate(w)) {
            const auto ds = namedDatasets(doc, w, QStringLiteral("values"));
            if (!ds)
                return false;
            for (const PlotData& d : *ds) {
                if (d.data.empty())
                    continue;
                range[0] = pymin(range[0], nanmin(shown(d.data)));
                range[1] = pymax(range[1], nanmax(shown(d.data)));
            }
        } else {
            // Veusz BoxPlot.rangeManual()
            Vec all;
            bool missing = false;
            for (const char* name : kManual) {
                const auto v = values(doc, w, QLatin1String(name), unknown);
                if (!v)
                    missing = true;
                else
                    all.insert(all.end(), v->begin(), v->end());
            }
            if (unknown)
                return false;
            if (!missing) {
                range[0] = pymin(range[0], nanmin(shown(all)));
                range[1] = pymax(range[1], nanmax(shown(all)));
            }
        }
    } else {
        // across the boxes
        const Vec p = shown(positions(doc, w, unknown));
        if (unknown)
            return false;
        if (!p.empty()) {
            const double lo = nanmin(p);
            range[0] = pymin(range[0], logAxis && lo <= 0.5 ? lo : lo - 0.5);
            range[1] = pymax(range[1], nanmax(p) + 0.5);
        }
    }
    return !unknown;
}

bool boxPlotAxisLabels(const Context& ctx, const Widget& w,
                       std::vector<std::pair<double, QString>>& out) {
    const Setting* st = w.settings().setting(QStringLiteral("labels"));
    if (!st || st->value().toString().isEmpty())
        return true;
    const auto labels = datasetOrStrTexts(ctx, st);
    if (!labels)
        return false;
    bool unknown = false;
    const Vec p = positions(ctx.document(), w, unknown);
    if (unknown)
        return false;
    for (size_t i = 0; i < std::min(size_t(labels->size()), p.size()); ++i)
        out.emplace_back(p[i], (*labels)[qsizetype(i)]);
    return true;
}

QString drawBoxPlot(const Context& ctx, DisplayList& out, const Widget& w, Axis& xa, Axis& ya,
                    const QRectF& posn) {
    const Document& doc = ctx.document();
    const SettingsGroup& s = w.settings();
    bool unknown = false;
    const Vec boxes = positions(doc, w, unknown);
    std::vector<PlotData> data;
    std::vector<Vec> manual;
    if (calculate(w)) {
        const auto ds = namedDatasets(doc, w, QStringLiteral("values"));
        if (!ds)
            return QStringLiteral("boxplot (data needs Python)");
        data = *ds;
    } else {
        for (const char* name : kManual) {
            const auto v = values(doc, w, QLatin1String(name), unknown);
            if (!v && !unknown)
                return {};
            if (v)
                manual.push_back(*v);
        }
    }
    if (unknown)
        return QStringLiteral("boxplot (data needs Python)");

    // Veusz GenericPlotter.draw(): clipped to the axes
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    const QRectF clip(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));
    BoxDrawer drawer(ctx, out, w, xa, ya, clip);
    drawer.prepare();

    // the width of the boxes: the least step between those visible
    const bool horz = horizontal(w);
    const Vec plotposns = (horz ? ya : xa).dataToPlotter(boxes);
    Vec inplot;
    for (double p : plotposns)
        if (horz ? (p > posn.top() && p < posn.bottom()) : (p > posn.left() && p < posn.right()))
            inplot.push_back(p);
    double width = 0;
    if (inplot.size() < 2) {
        width = (horz ? posn.height() : posn.width()) * 0.5;
    } else {
        std::sort(inplot.begin(), inplot.end());
        Vec steps;
        for (size_t i = 1; i < inplot.size(); ++i)
            steps.push_back(inplot[i] - inplot[i - 1]);
        width = nanmin(steps);
    }
    width *= settingNumber(s, QStringLiteral("fillfraction"), 0.75);

    QPainterPath c;
    c.addRect(clip);
    out.beginClip(c);
    if (calculate(w)) {
        const QString mode =
            settingString(s, QStringLiteral("whiskermode"), QStringLiteral("1.5IQR"));
        for (size_t i = 0; i < std::min(data.size(), plotposns.size()); ++i)
            drawer.plotBox(plotposns[i], width, calculateStats(data[i].data, mode));
    } else {
        size_t n = plotposns.size();
        for (const Vec& v : manual)
            n = std::min(n, v.size());
        for (size_t i = 0; i < n; ++i) {
            // (as Veusz: the top whisker from whiskermin, the bottom from
            // whiskermax)
            Stats st;
            st.topwhisker = manual[0][i];
            st.botwhisker = manual[1][i];
            st.botquart = manual[2][i];
            st.topquart = manual[3][i];
            st.mean = manual[4][i];
            st.median = manual[5][i];
            drawer.plotBox(plotposns[i], width, st);
        }
    }
    out.endClip();
    return {};
}

} // namespace feusz::render
