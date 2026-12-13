// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/axisticks.h"

#include "core/dates.h"

#include <QMap>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace feusz::render {

namespace {

// major intervals and the minor intervals allowed with each
const QMap<double, std::vector<double>>& linearMinors() {
    static const QMap<double, std::vector<double>> m = {
        {1.0, {0.1, 0.2, 0.5}},
        {2.0, {0.2, 0.5, 1.0}},
        {2.5, {0.5}},
        {5.0, {0.5, 1.0, 2.5}},
    };
    return m;
}

const std::vector<double> kLogIntervals = {1, 3, 6, 9, 12, 15, 19};
constexpr double kMaxExtendFactor = 0.15;

std::vector<double> tickValues(double minval, double maxval, double delta) {
    const long long start = (long long)std::ceil(minval / delta);
    const long long stop = (long long)std::floor(maxval / delta);
    std::vector<double> out;
    for (long long i = start; i <= stop && out.size() < 100000; ++i)
        out.push_back(double(i) * delta);
    return out;
}

int tickNums(double minval, double maxval, double delta) {
    const long long start = (long long)std::ceil(minval / delta);
    const long long stop = (long long)std::floor(maxval / delta);
    return int(std::clamp(stop - start + 1, -1000000LL, 1000000LL));
}

double fracPart(double x) {
    double ip;
    return std::modf(x, &ip);
}

std::vector<double> logMinorTicks(double minval, double maxval) {
    const int alpha = int(std::floor(std::log10(minval)));
    const int beta = int(std::floor(std::log10(maxval)));
    std::vector<double> ticks;
    for (int i = alpha; i <= beta; ++i) {
        const double power = std::pow(10.0, i);
        for (int j = 2; j < 10; ++j) {
            const double v = power * j;
            if ((std::abs(v - minval) / v < 1e-6 || v > minval) &&
                (std::abs(v - maxval) / v < 1e-6 || v < maxval))
                ticks.push_back(v);
        }
    }
    return ticks;
}

} // namespace

AxisTicks::Selection AxisTicks::calcNoTicks(double iv, int logdelta) const {
    double lo = minval, hi = maxval;
    const double delta = iv * std::pow(10.0, logdelta);
    const double maxextend = (hi - lo) * kMaxExtendFactor;
    if (extendmin && std::abs(fracPart(lo / delta)) > 1e-8) {
        const double d = lo - std::floor(lo / delta) * delta;
        if (d <= maxextend)
            lo -= d;
    }
    if (extendmax && std::abs(fracPart(hi / delta)) > 1e-8) {
        const double d = (std::floor(hi / delta) + 1.0) * delta - hi;
        if (d <= maxextend)
            hi += d;
    }
    return {tickNums(lo, hi, delta), iv, logdelta, lo, hi};
}

std::vector<double> AxisTicks::linearMinorTicks(double lo, double hi, double iv, int logstep,
                                                const std::vector<double>& allowed) const {
    Q_UNUSED(iv);
    double best = -1;
    int bestNum = -1;
    int bestDelta = 1000000;
    const double mult = std::pow(10.0, logstep);
    for (double minint : allowed) {
        const int num = tickNums(lo, hi, minint * mult);
        const int d = std::abs(numminorticks - num);
        // prefermore is always true in Veusz
        if (d < bestDelta || (d == bestDelta && num > bestNum)) {
            best = minint;
            bestDelta = d;
            bestNum = num;
        }
    }
    return tickValues(lo, hi, best * mult);
}

void AxisTicks::compute() {
    minval = std::clamp(minval, -1e100, 1e100);
    maxval = std::clamp(maxval, -1e100, 1e100);
    std::vector<double> intervals;
    if (logaxis) {
        intervals = kLogIntervals;
        minval = std::log10(minval);
        maxval = std::log10(maxval);
    } else {
        const QList<double> keys = linearMinors().keys();
        intervals.assign(keys.begin(), keys.end());
    }
    if (std::abs(minval - maxval) < 1e-99) {
        maxval = minval + 1.0;
        if (maxval == minval) {
            minval = 0;
            maxval = 1;
        }
    }

    // Veusz _tickSelector()
    Selection best{};
    if (forceInterval) {
        best = calcNoTicks(forceInterval->first, forceInterval->second);
    } else {
        // Veusz _getBestTickSelection()
        std::vector<Selection> selection;
        const double range = maxval - minval;
        int logstep = int(std::log10(range)) + 1; // int() truncates
        int largest = 0;
        for (int guard = 0; guard < 1000; ++guard) {
            for (double iv : intervals) {
                const Selection s = calcNoTicks(iv, logstep);
                selection.push_back(s);
                largest = std::max(largest, s.no);
            }
            if (largest > numticks * 2)
                break;
            --logstep;
            if (logstep < 0 && logaxis)
                break;
        }

        // Veusz _selectBestTickFromSelection() (prefermore)
        int minabsdelta = 1 << 30, mindelta = 1 << 30;
        best = selection.front();
        for (const Selection& s : selection) {
            const int delta = s.no - numticks;
            const int absdelta = std::abs(delta);
            if (absdelta < minabsdelta) {
                minabsdelta = absdelta;
                mindelta = delta;
                best = s;
            }
            if (absdelta == minabsdelta && delta > mindelta) {
                minabsdelta = absdelta;
                mindelta = delta;
                best = s;
            }
        }
    }
    interval = {best.interval, best.logstep};

    double lo = best.minval, hi = best.maxval;
    const double tickdelta = best.interval * std::pow(10.0, best.logstep);
    tickvals = tickValues(lo, hi, tickdelta);

    if (!logaxis) {
        minorticks = linearMinorTicks(lo, hi, best.interval, best.logstep,
                                      linearMinors().value(best.interval));
    } else {
        if (best.interval == 1.0) {
            minorticks = logMinorTicks(std::pow(10.0, lo), std::pow(10.0, hi));
            if (tickvals.size() < 2) {
                const int low10 = int(std::floor(lo));
                for (double i : {2.0, 5.0, 20.0, 50.0}) {
                    const double n = low10 + std::log10(i);
                    if (n >= lo && n <= hi)
                        tickvals.push_back(n);
                }
            }
        } else {
            minorticks = linearMinorTicks(lo, hi, best.interval, best.logstep, kLogIntervals);
            for (double& v : minorticks)
                v = std::pow(10.0, v);
        }
        lo = std::pow(10.0, lo);
        hi = std::pow(10.0, hi);
        for (double& v : tickvals)
            v = std::pow(10.0, v);
    }
    minval = lo;
    maxval = hi;
    autoformat = QStringLiteral("%Vg");
}

namespace {

struct DateInterval {
    std::array<int, 7> tt; // years, months, days, hours, minutes, seconds, microseconds
    const char* format;
};

// Veusz DateTicks.intervals
const std::vector<DateInterval>& dateIntervals() {
    static const std::vector<DateInterval> v{
        {{200, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{100, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{50, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{20, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{10, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{5, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{2, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{1, 0, 0, 0, 0, 0, 0}, "%VDY"},
        {{0, 6, 0, 0, 0, 0, 0}, "%VDY-%VDm"},
        {{0, 4, 0, 0, 0, 0, 0}, "%VDY-%VDm"},
        {{0, 3, 0, 0, 0, 0, 0}, "%VDY-%VDm"},
        {{0, 2, 0, 0, 0, 0, 0}, "%VDY-%VDm"},
        {{0, 1, 0, 0, 0, 0, 0}, "%VDY-%VDm"},
        {{0, 0, 28, 0, 0, 0, 0}, "%VDY-%VDm-%VDd"},
        {{0, 0, 14, 0, 0, 0, 0}, "%VDY-%VDm-%VDd"},
        {{0, 0, 7, 0, 0, 0, 0}, "%VDY-%VDm-%VDd"},
        {{0, 0, 2, 0, 0, 0, 0}, "%VDY-%VDm-%VDd"},
        {{0, 0, 1, 0, 0, 0, 0}, "%VDY-%VDm-%VDd"},
        {{0, 0, 0, 12, 0, 0, 0}, "%VDY-%VDm-%VDd\\\\%VDH:%VDM"},
        {{0, 0, 0, 6, 0, 0, 0}, "%VDY-%VDm-%VDd\\\\%VDH:%VDM"},
        {{0, 0, 0, 4, 0, 0, 0}, "%VDY-%VDm-%VDd\\\\%VDH:%VDM"},
        {{0, 0, 0, 3, 0, 0, 0}, "%VDY-%VDm-%VDd\\\\%VDH:%VDM"},
        {{0, 0, 0, 2, 0, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 1, 0, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 30, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 15, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 10, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 5, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 2, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 1, 0, 0}, "%VDH:%VDM"},
        {{0, 0, 0, 0, 0, 30, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 15, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 10, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 5, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 2, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 1, 0}, "%VDH:%VDM:%VDS"},
        {{0, 0, 0, 0, 0, 0, 500000}, "%VDH:%VDM:%VDVS"},
        {{0, 0, 0, 0, 0, 0, 200000}, "%VDVS"},
        {{0, 0, 0, 0, 0, 0, 100000}, "%VDVS"},
        {{0, 0, 0, 0, 0, 0, 50000}, "%VDVS"},
        {{0, 0, 0, 0, 0, 0, 10000}, "%VDVS"},
    };
    return v;
}

// Veusz DateTicks.intervals_sec (summed in the same order)
double intervalSeconds(const std::array<int, 7>& t) {
    const auto [yr, mn, dy, hr, mi, s, ms] = t;
    return ms * 1e-6 + s + mi * 60 + hr * 60 * 60 + dy * 24 * 60 * 60 +
           mn * (365 / 12.) * 24 * 60 * 60 +
           double(yr) * 365 * 24 * 60 * 60; // (exact: in int it overflowed past 68 years)
}

struct DateFound {
    double minval, maxval, estimated;
    std::vector<double> ticks;
    QString format;
};

// Veusz DateTicks.bestTickFinder()
std::optional<DateFound> bestTickFinder(double minval, double maxval, int numticks, bool extendmin,
                                        bool extendmax, const std::vector<DateInterval>& intervals) {
    const double delta = maxval - minval;
    std::vector<double> estimated;
    for (const DateInterval& i : intervals)
        estimated.push_back(delta / intervalSeconds(i.tt));
    const auto pos = size_t(std::lower_bound(estimated.begin(), estimated.end(), double(numticks)) -
                            estimated.begin());
    const size_t tick1 = pos == 0 ? 0 : pos - 1;
    const size_t tick2 = std::min(tick1 + 1, estimated.size() - 1);
    const double del1 = std::abs(estimated[tick1] - numticks);
    const double del2 = std::abs(estimated[tick2] - numticks);
    const size_t best = del1 < del2 ? tick1 : tick2;
    const std::array<int, 7> tt = intervals[best].tt;
    std::array<int, 7> neg;
    for (size_t i = 0; i < 7; ++i)
        neg[i] = -tt[i];

    auto mindate = floatToDateParts(minval);
    auto maxdate = floatToDateParts(maxval);
    if (!mindate || !maxdate)
        return std::nullopt;
    const DateParts minround = roundDownToTimeTuple(*mindate, tt);
    const DateParts maxround = roundDownToTimeTuple(*maxdate, tt);
    DateParts mintick = minround;
    if (!(minround == *mindate)) {
        const auto n = addTimeTuple(minround, tt);
        if (!n)
            return std::nullopt;
        mintick = *n;
    }
    DateParts maxtick = maxround;

    const double deltamin = datePartsToFloat(*mindate) - datePartsToFloat(mintick);
    if (extendmin && deltamin != 0. && deltamin < delta * 0.15) {
        mindate = addTimeTuple(minround, neg);
        if (!mindate)
            return std::nullopt;
        mintick = *mindate;
    }
    const double deltamax = datePartsToFloat(*maxdate) - datePartsToFloat(maxtick);
    if (extendmax && deltamax != 0. && deltamax < delta * 0.15) {
        maxdate = addTimeTuple(maxtick, tt);
        if (!maxdate)
            return std::nullopt;
        maxtick = *maxdate;
    }

    DateFound f{datePartsToFloat(*mindate), datePartsToFloat(*maxdate),
                intervalSeconds(tt), {}, QString::fromLatin1(intervals[best].format)};
    DateParts dt = mintick;
    while (dt <= maxtick) {
        f.ticks.push_back(datePartsToFloat(dt));
        const auto n = addTimeTuple(dt, tt);
        if (!n || f.ticks.size() > 100000)
            return std::nullopt;
        dt = *n;
    }
    return f;
}

} // namespace

bool DateTicks::compute() {
    const auto major =
        bestTickFinder(minval, maxval, numticks, extendmin, extendmax, dateIntervals());
    if (!major)
        return false;
    // Veusz filterIntervals(): minor intervals dividing the major one
    std::vector<DateInterval> filtered;
    for (const DateInterval& i : dateIntervals()) {
        const double ratio = major->estimated / intervalSeconds(i.tt);
        if (std::abs(ratio - std::trunc(ratio)) < ratio * .01)
            filtered.push_back(i);
    }
    const auto minor =
        bestTickFinder(major->minval, major->maxval, numminorticks, false, false, filtered);
    if (!minor)
        return false;
    minval = major->minval;
    maxval = major->maxval;
    tickvals = major->ticks;
    minorticks = minor->ticks;
    autoformat = major->format;
    return true;
}

} // namespace feusz::render
