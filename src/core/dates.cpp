// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/dates.h"

#include <QDate>
#include <QLocale>
#include <QRegularExpression>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>

namespace feusz {

namespace {

// Veusz date_re
const QRegularExpression& dateRe() {
    static const QRegularExpression re(QStringLiteral(
        R"(^([0-9]{4}-[0-9]{1,2}-[0-9]{1,2})?[ ,A-Za-z]?([0-9]{1,2}:[0-9]{1,2}:[0-9]{1,2}(\.[0-9]+)?)?$)"));
    return re;
}

const QDate& offsetDate() {
    static const QDate d(2009, 1, 1);
    return d;
}

constexpr std::int64_t kUsPerDay = 86400LL * 1000000LL;

// A naive Python datetime, validated as datetime.datetime() does.
struct DateTime {
    QDate date;
    int hour = 0, minute = 0, second = 0, microsecond = 0;

    static std::optional<DateTime> make(int y, int mo, int d, int h, int mi, int s, int us) {
        if (y < 1 || y > 9999 || !QDate::isValid(y, mo, d) || h < 0 || h > 23 || mi < 0 ||
            mi > 59 || s < 0 || s > 59 || us < 0 || us > 999999)
            return std::nullopt;
        return DateTime{QDate(y, mo, d), h, mi, s, us};
    }

    // (dt - offsetdate) as days*86400 + seconds + microseconds*1e-6
    double toVeusz() const {
        const std::int64_t days = offsetDate().daysTo(date);
        const std::int64_t secs = hour * 3600 + minute * 60 + second;
        return double(days * 86400 + secs) + double(microsecond) * 1e-6;
    }
};

std::optional<DateTime> isoStringToDate(const QString& text) {
    const QRegularExpressionMatch m = dateRe().match(text);
    if (!m.hasMatch())
        return std::nullopt;
    const QString dategrp = m.captured(1), timegrp = m.captured(2);
    if (dategrp.isEmpty() && timegrp.isEmpty())
        return std::nullopt;
    int y = 2009, mo = 1, d = 1, h = 0, mi = 0, s = 0, us = 0;
    if (!dategrp.isEmpty()) {
        const QStringList p = dategrp.split(QLatin1Char('-'));
        y = p[0].toInt();
        mo = p[1].toInt();
        d = p[2].toInt();
    }
    if (!timegrp.isEmpty()) {
        const QStringList p = timegrp.split(QLatin1Char(':'));
        h = p[0].toInt();
        mi = p[1].toInt();
        double sec = 0;
        const double frac = std::modf(p[2].toDouble(), &sec);
        s = int(sec);
        us = int(frac * 1e6); // int() truncates
    }
    return DateTime::make(y, mo, d, h, mi, s, us);
}

// Python time.strptime() in the C locale for %x (%m/%d/%y) and %X
// (%H:%M:%S), as used by Veusz' fallback formats.
std::optional<DateTime> strptimeC(const QString& text) {
    static const QString x = QStringLiteral(R"((1[0-2]|0[1-9]|[1-9])/(3[01]|[12]\d|0[1-9]|[1-9]| [1-9])/(\d\d))");
    static const QString X = QStringLiteral(R"((2[0-3]|[0-1]\d|\d):([0-5]\d|\d):(6[0-1]|[0-5]\d|\d))");
    struct Fmt {
        QRegularExpression re;
        int date, time; // capture group offsets, -1 if absent
    };
    static const Fmt fmts[] = {
        {QRegularExpression(QStringLiteral("^%1\\s+%2$").arg(X, x)), 4, 1},
        {QRegularExpression(QStringLiteral("^%1\\s+%2$").arg(x, X)), 1, 4},
        {QRegularExpression(QStringLiteral("^%1$").arg(x)), 1, -1},
        {QRegularExpression(QStringLiteral("^%1$").arg(X)), -1, 1},
    };
    for (const Fmt& f : fmts) {
        const QRegularExpressionMatch m = f.re.match(text);
        if (!m.hasMatch())
            continue;
        int y = 1900, mo = 1, d = 1, h = 0, mi = 0, s = 0;
        if (f.date >= 0) {
            mo = m.captured(f.date).toInt();
            d = m.captured(f.date + 1).trimmed().toInt();
            const int yy = m.captured(f.date + 2).toInt();
            y = yy <= 68 ? 2000 + yy : 1900 + yy;
        }
        if (f.time >= 0) {
            h = m.captured(f.time).toInt();
            mi = m.captured(f.time + 1).toInt();
            s = m.captured(f.time + 2).toInt();
        }
        if (auto dt = DateTime::make(y, mo, d, h, mi, s, 0))
            return dt;
    }
    return std::nullopt;
}

// Python round(): halves to even
std::int64_t roundHalfEven(double v) {
    const double r = std::nearbyint(v); // default rounding mode is to-nearest-even
    return std::int64_t(r);
}

} // namespace

std::optional<double> makeDate(int year, int month, int day, int hour, int minute, int second,
                               int microsecond) {
    const auto dt = DateTime::make(year, month, day, hour, minute, second, microsecond);
    return dt ? std::optional<double>(dt->toVeusz()) : std::nullopt;
}

QRegularExpression dateFormatToRegex(const QString& format) {
    struct Map {
        const char* search;
        QChar placeholder; // private use characters, as in Veusz
        const char* regex;
    };
    static const Map maps[] = {
        {"YYYY", QChar(0xe001), "(?P<YYYY>[0-9]{4})"},
        {"YY", QChar(0xe002), "(?P<YY>[0-9]{2})"},
        {"MM", QChar(0xe003), "(?P<MM>[0-9]{2})"},
        {"M", QChar(0xe004), "(?P<MM>[0-9]{1,2})"},
        {"DD", QChar(0xe005), "(?P<DD>[0-9]{2})"},
        {"D", QChar(0xe006), "(?P<DD>[0-9]{1,2})"},
        {"hh", QChar(0xe007), "(?P<hh>[0-9]{2})"},
        {"h", QChar(0xe008), "(?P<hh>[0-9]{1,2})"},
        {"mm", QChar(0xe009), "(?P<mm>[0-9]{2})"},
        {"m", QChar(0xe00a), "(?P<mm>[0-9]{1,2})"},
        {"ss", QChar(0xe00b), R"((?P<ss>[0-9]{2}(\.[0-9]*)?))"},
        {"s", QChar(0xe00c), R"((?P<ss>[0-9]{1,2}(\.[0-9]*)?))"},
    };
    auto replaceFirst = [](QString& s, const QString& from, const QString& to) {
        const qsizetype i = s.indexOf(from);
        if (i >= 0)
            s.replace(i, from.size(), to);
    };
    // Python re.escape() (3.7+)
    static const QString special = QStringLiteral("()[]{}?*+-|^$\\.&~# \t\n\r\v\f");
    QString out;
    for (const QString& part : format.split(QLatin1Char('|'))) {
        QString p;
        for (QChar c : part) {
            if (special.contains(c))
                p += QLatin1Char('\\');
            p += c;
        }
        // (Feusz) "ss.sss": seconds with their fraction, which "ss"
        // matches already; Veusz makes a second "ss" group of it, an
        // invalid expression (Veusz #659)
        p.replace(QRegularExpression(QStringLiteral(R"(ss\\\.s+)")), QStringLiteral("ss"));
        for (const Map& m : maps)
            replaceFirst(p, QLatin1String(m.search), QString(m.placeholder));
        for (const Map& m : maps)
            replaceFirst(p, QString(m.placeholder), QLatin1String(m.regex));
        out += QStringLiteral("(?:%1)?").arg(p);
    }
    return QRegularExpression(QStringLiteral(R"(^\s*%1\s*$)").arg(out),
                              QRegularExpression::UseUnicodePropertiesOption);
}

std::optional<double> dateFromFormatMatch(const QRegularExpressionMatch& m) {
    if (!m.hasMatch())
        return std::nullopt;
    auto has = [&](const char* g) { return m.hasCaptured(QLatin1String(g)); };
    auto num = [&](const char* g) { return m.captured(QLatin1String(g)).toInt(); };
    if (!has("YYYY") && !has("YY") && !has("MM") && !has("DD") && !has("hh") && !has("mm") &&
        !has("ss"))
        return std::nullopt;
    int year = 2009, month = 1, day = 1, hour = 0, minute = 0, sec = 0, usec = 0;
    if (has("YYYY"))
        year = num("YYYY");
    if (has("YY")) {
        const int y = num("YY");
        year = y >= 70 ? 1900 + y : 2000 + y;
    }
    if (has("MM"))
        month = num("MM");
    if (has("DD"))
        day = num("DD");
    if (has("hh"))
        hour = num("hh");
    if (has("mm"))
        minute = num("mm");
    if (has("ss")) {
        bool ok = false;
        const double s = QLocale::c().toDouble(m.captured(QLatin1String("ss")), &ok);
        sec = int(s);
        usec = int(1e6 * (s - sec));
    }
    return makeDate(year, month, day, hour, minute, sec, usec);
}

bool isDateTime(const QString& text) {
    const QRegularExpressionMatch m = dateRe().match(text);
    return m.hasMatch() && (m.capturedLength(1) > 0 || m.capturedLength(2) > 0);
}

double dateStringToDate(const QString& text) {
    std::optional<DateTime> dt = isoStringToDate(text);
    if (!dt)
        dt = strptimeC(text);
    return dt ? dt->toVeusz() : std::numeric_limits<double>::quiet_NaN();
}

bool DateParts::operator<=(const DateParts& o) const {
    return std::tie(year, month, day, hour, minute, second, microsecond) <=
           std::tie(o.year, o.month, o.day, o.hour, o.minute, o.second, o.microsecond);
}

namespace {

// a date and the microseconds into its day
DateParts fromDayAndUs(const QDate& date, std::int64_t us) {
    DateParts p;
    p.year = date.year();
    p.month = date.month();
    p.day = date.day();
    p.microsecond = int(us % 1000000);
    const std::int64_t secs = us / 1000000;
    p.hour = int(secs / 3600);
    p.minute = int(secs / 60 % 60);
    p.second = int(secs % 60);
    return p;
}

std::int64_t usOfDay(const DateParts& p) {
    return (std::int64_t(p.hour) * 3600 + p.minute * 60 + p.second) * 1000000 + p.microsecond;
}

// datetime + timedelta(microseconds=us); nullopt out of range
std::optional<DateParts> addUs(const DateParts& p, std::int64_t us) {
    std::int64_t total = usOfDay(p) + us;
    std::int64_t days = total / kUsPerDay;
    total %= kUsPerDay;
    if (total < 0) {
        total += kUsPerDay;
        --days;
    }
    const QDate d = QDate(p.year, p.month, p.day).addDays(days);
    if (!d.isValid() || d.year() < 1 || d.year() > 9999)
        return std::nullopt;
    return fromDayAndUs(d, total);
}

const DateParts kOverflow{8000, 1, 1, 0, 0, 0, 0};

} // namespace

std::optional<DateParts> floatToDateParts(double f) {
    if (!std::isfinite(f))
        return std::nullopt;
    // days = int(f/86400); frac, sec = modf(rest); timedelta(days, sec, frac*1e6)
    const double daysF = std::trunc(f / 24 / 60 / 60);
    // (far beyond the years 1 to 9999, before the microseconds overflow)
    if (std::fabs(daysF) > 10000000)
        return kOverflow;
    const std::int64_t days = std::int64_t(daysF);
    double sec = 0;
    const double frac = std::modf(f - double(days) * 24 * 60 * 60, &sec);
    const std::int64_t total =
        days * kUsPerDay + std::int64_t(sec) * 1000000 + roundHalfEven(frac * 1e6);
    const auto p = addUs(DateParts{}, total);
    return p ? *p : kOverflow;
}

double datePartsToFloat(const DateParts& p) {
    // delta = dt - offsetdate; days*86400 + (seconds + microseconds*1e-6)
    const std::int64_t days = offsetDate().daysTo(QDate(p.year, p.month, p.day));
    const std::int64_t secs = std::int64_t(p.hour) * 3600 + p.minute * 60 + p.second;
    return double(days * 24 * 60 * 60) + (double(secs) + p.microsecond * 1e-6);
}

std::optional<DateParts> addTimeTuple(const DateParts& date, const std::array<int, 7>& tt) {
    auto r = addUs(date, ((std::int64_t(tt[2]) * 24 + tt[3]) * 3600 + std::int64_t(tt[4]) * 60 +
                          tt[5]) * 1000000 +
                             tt[6]);
    if (!r)
        return std::nullopt;
    auto valid = [](const DateParts& p) {
        return p.year >= 1 && p.year <= 9999 && QDate(p.year, p.month, p.day).isValid();
    };
    r->year += tt[0];
    if (!valid(*r))
        return std::nullopt;
    for (int i = 0; i < std::abs(tt[1]); ++i) {
        r->month += tt[1] > 0 ? 1 : -1;
        if (r->month == 13) {
            r->month = 1;
            ++r->year;
        } else if (r->month == 0) {
            r->month = 12;
            --r->year;
        }
        if (!valid(*r))
            return std::nullopt;
    }
    return r;
}

DateParts roundDownToTimeTuple(const DateParts& date, const std::array<int, 7>& tt) {
    std::array<int, 7> t{date.year,   date.month,  date.day,        date.hour,
                         date.minute, date.second, date.microsecond};
    int i = 6;
    while (i >= 0 && tt[size_t(i)] == 0) {
        t[size_t(i)] = (i == 1 || i == 2) ? 1 : 0;
        --i;
    }
    auto floorDiv = [](int a, int b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); };
    if (i >= 0) {
        const auto u = size_t(i);
        if (i == 1 || i == 2)
            t[u] = floorDiv(t[u] - 1, tt[u]) * tt[u] + 1;
        else
            t[u] = floorDiv(t[u], tt[u]) * tt[u];
    }
    return {t[0], t[1], t[2], t[3], t[4], t[5], t[6]};
}

QString strftime(const DateParts& p, const QString& format) {
    static const char* const days[] = {"Monday", "Tuesday",  "Wednesday", "Thursday",
                                       "Friday", "Saturday", "Sunday"};
    static const char* const months[] = {"January", "February", "March",     "April",
                                         "May",     "June",     "July",      "August",
                                         "September", "October", "November", "December"};
    const QDate date(p.year, p.month, p.day);
    auto num = [](int v, int width) { return QStringLiteral("%1").arg(v, width, 10, QLatin1Char('0')); };
    QString out;
    for (qsizetype i = 0; i < format.size(); ++i) {
        const QChar c = format.at(i);
        if (c != QLatin1Char('%') || i + 1 >= format.size()) {
            out += c;
            continue;
        }
        const char d = format.at(++i).toLatin1();
        const int dow = date.dayOfWeek(); // 1 = Monday, 0 = no such day
        const int hour12 = p.hour % 12 == 0 ? 12 : p.hour % 12;
        switch (d) {
        case 'a': out += QLatin1String(dow ? days[dow - 1] : "").left(3); break;
        case 'A': out += QLatin1String(dow ? days[dow - 1] : ""); break;
        case 'b':
        case 'h': out += QLatin1String(months[p.month - 1]).left(3); break;
        case 'B': out += QLatin1String(months[p.month - 1]); break;
        case 'c':
            out += strftime(p, QStringLiteral("%a %b %e %H:%M:%S %Y"));
            break;
        case 'C': out += num(p.year / 100, 2); break;
        case 'd': out += num(p.day, 2); break;
        case 'D': out += strftime(p, QStringLiteral("%m/%d/%y")); break;
        case 'e': out += QStringLiteral("%1").arg(p.day, 2); break;
        case 'f': out += num(p.microsecond, 6); break;
        case 'F': out += strftime(p, QStringLiteral("%Y-%m-%d")); break;
        case 'H': out += num(p.hour, 2); break;
        case 'I': out += num(hour12, 2); break;
        case 'j': out += num(date.dayOfYear(), 3); break;
        case 'k': out += QStringLiteral("%1").arg(p.hour, 2); break;
        case 'l': out += QStringLiteral("%1").arg(hour12, 2); break;
        case 'm': out += num(p.month, 2); break;
        case 'M': out += num(p.minute, 2); break;
        case 'n': out += QLatin1Char('\n'); break;
        case 'p': out += p.hour < 12 ? QLatin1String("AM") : QLatin1String("PM"); break;
        case 'R': out += strftime(p, QStringLiteral("%H:%M")); break;
        case 'S': out += num(p.second, 2); break;
        case 't': out += QLatin1Char('\t'); break;
        case 'T':
        case 'X': out += strftime(p, QStringLiteral("%H:%M:%S")); break;
        case 'u': out += QString::number(dow); break;
        case 'w': out += QString::number(dow % 7); break;
        case 'x': out += strftime(p, QStringLiteral("%m/%d/%y")); break;
        case 'y': out += num(p.year % 100, 2); break;
        case 'Y': out += QString::number(p.year); break;
        case 'z':
        case 'Z': break; // naive: no time zone
        case '%': out += QLatin1Char('%'); break;
        default:
            out += QLatin1Char('%');
            out += format.at(i);
        }
    }
    return out;
}

QString dateFloatToString(double f) {
    if (std::isnan(f))
        return QStringLiteral("nan");
    if (std::isinf(f))
        return f > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");
    const DateParts p = *floatToDateParts(f);
    QString out = QStringLiteral("%1-%2-%3T%4:%5:%6")
                      .arg(p.year, 4, 10, QLatin1Char('0'))
                      .arg(p.month, 2, 10, QLatin1Char('0'))
                      .arg(p.day, 2, 10, QLatin1Char('0'))
                      .arg(p.hour, 2, 10, QLatin1Char('0'))
                      .arg(p.minute, 2, 10, QLatin1Char('0'))
                      .arg(p.second, 2, 10, QLatin1Char('0'));
    if (p.microsecond)
        out += QStringLiteral(".%1").arg(p.microsecond, 6, 10, QLatin1Char('0'));
    return out;
}

} // namespace feusz
