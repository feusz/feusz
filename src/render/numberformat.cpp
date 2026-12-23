// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/numberformat.h"

#include "core/dates.h"

#include "core/pyrepr.h"

#include <QRegularExpression>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>

namespace feusz::render {

namespace {

const QString kFormatError = QStringLiteral("FormatError");
const QChar kMinus(0x2212);

// printf with a validated format (flags, width, precision and one of
// eEfFgG); nullopt if it fails
std::optional<QString> cFormat(const QString& args, char type, double v) {
    static const QRegularExpression valid(QStringLiteral(R"(^[-#0 +]*[0-9]{0,3}(\.[0-9]{0,3})?$)"));
    if (!valid.match(args).hasMatch())
        return std::nullopt;
    const QByteArray fmt = '%' + args.toLatin1() + type;
    char buf[512];
    const int n = std::snprintf(buf, sizeof buf, fmt.constData(), v);
    if (n < 0 || n >= int(sizeof buf))
        return std::nullopt;
    QString s = QString::fromLatin1(buf, n);
    // Python spells these "inf" and "nan" (C libraries differ)
    if (!std::isfinite(v)) {
        static const QRegularExpression infRe(QStringLiteral("(?i)infinity|inf"));
        static const QRegularExpression nanRe(QStringLiteral(R"((?i)-?nan(\([^)]*\))?)"));
        s.replace(infRe,
                  QLatin1String(std::isupper(type) ? "INF" : "inf"));
        s.replace(nanRe,
                  QLatin1String(std::isupper(type) ? "NAN" : "nan"));
    }
    return s;
}

// Veusz sciToHuman(): "1.5e+03" -> "1.5×10^{3}"
QString sciToHuman(const QString& val, bool cleanup) {
    const qsizetype e = val.indexOf(QLatin1Char('e'));
    if (e < 0)
        return val;
    QString leader = val.left(e);
    const int exponent = val.mid(e + 1).toInt();
    if (cleanup && leader.contains(QLatin1Char('.'))) {
        while (leader.endsWith(QLatin1Char('0')))
            leader.chop(1);
        if (leader.endsWith(QLatin1Char('.')))
            leader.chop(1);
    }
    if (leader == QLatin1String("1") && cleanup)
        leader.clear();
    else
        leader += QChar(0x00d7);
    // (not arg(): "%110" would be read as placeholder %11)
    return leader + QStringLiteral("10^{") + QString::number(exponent) + QLatin1Char('}');
}

QString pyStr(double v) { return pyReprFloat(v); }

QString formatSciNotation(double num, const QString& args, QChar dp) {
    if (!std::isfinite(num))
        return pyStr(num);
    const auto text = cFormat(args.isEmpty() ? QStringLiteral(".10") : args, 'e', num);
    if (!text)
        return kFormatError;
    QString out = sciToHuman(*text, args.isEmpty());
    out.replace(QLatin1Char('.'), dp);
    return out;
}

QString formatGeneral(double num, const QString& args, QChar dp) {
    QString out;
    if (!args.isEmpty()) {
        const auto t = cFormat(args, 'g', num);
        out = t ? *t : kFormatError;
        if (out.contains(QLatin1Char('e')))
            out = sciToHuman(out, false);
    } else {
        const double a = std::abs(num);
        if (a >= 1e4 || (a < 1e-2 && a > 1e-110))
            out = formatSciNotation(num, args, dp);
        else
            out = cFormat(QStringLiteral(".10"), 'g', num).value_or(kFormatError);
    }
    out.replace(QLatin1Char('.'), dp);
    return out;
}

QString formatEngineering(double num, const QString& args, QChar dp) {
    static const char* const suffixes[] = {"y", "z", "a", "f", "p", "n", "\xce\xbc", "m", "",
                                           "k", "M", "G", "T", "P", "E", "Z", "Y"};
    QString suffix;
    double val = num;
    if (num != 0 && std::isfinite(num)) {
        double logindex = std::log10(std::abs(num)) / 3.0;
        if (logindex < 0 && (std::trunc(logindex) - logindex) > 1e-6)
            logindex -= 1;
        logindex = std::min(std::max(logindex, -8.0), 17.0 - 9.0);
        const int idx = int(logindex); // truncates, as Python int()
        suffix = QString::fromUtf8(suffixes[idx + 8]);
        val = num / std::pow(10.0, idx * 3);
    }
    const auto t = cFormat(args, 'g', val);
    if (!t)
        return kFormatError;
    QString out = *t + suffix;
    out.replace(QLatin1Char('.'), dp);
    return out;
}

// (Feusz, Veusz #306) `text` with the digits before its decimal point
// grouped in threes by `sep`
QString groupThousands(const QString& text, QChar sep) {
    qsizetype i = 0;
    while (i < text.size() && !text.at(i).isDigit())
        ++i;
    qsizetype j = i;
    while (j < text.size() && text.at(j).isDigit())
        ++j;
    QString out = text;
    for (qsizetype k = j - 3; k > i; k -= 3)
        out.insert(k, sep);
    return out;
}

// Veusz localeFormat() for one C format of a float; (Feusz) the flag '
// groups thousands, as POSIX printf
QString standardFormat(double num, QString args, QChar type, QChar dp) {
    const bool grouped = args.contains(QLatin1Char('\''));
    args.remove(QLatin1Char('\''));
    const char t = char(type.toLatin1());
    QString out;
    switch (t) {
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G': {
        const auto s = cFormat(args, t, num);
        if (!s)
            return kFormatError;
        out = *s;
        break;
    }
    case 'd':
    case 'i':
    case 'u': {
        // Python formats the integer part of a float
        if (!std::isfinite(num))
            return kFormatError;
        const auto s = cFormat(args + QStringLiteral(".0"), 'f', std::trunc(num));
        if (!s || args.contains(QLatin1Char('.')))
            return kFormatError;
        out = *s;
        break;
    }
    case 'r':
    case 's':
        if (!args.isEmpty())
            return kFormatError;
        out = pyStr(num);
        break;
    default: // o, x, X, c and others need integers in Python
        return kFormatError;
    }
    out.replace(QLatin1Char('-'), kMinus);
    if (QStringLiteral("eEfFgG").contains(type))
        out.replace(QLatin1Char('.'), dp);
    if (grouped && t != 'r' && t != 's')
        out = groupThousands(out, dp == QLatin1Char(',') ? QLatin1Char('.') : QLatin1Char(','));
    return out;
}

} // namespace

QString formatNumber(double num, const QString& format, QChar dp) {
    static const QRegularExpression re(QStringLiteral(R"(%([-0-9.+# ']*)(VDVS|VD.|V.|[A-Za-z%]))"));
    QString rest = format;
    QString out;
    while (!rest.isEmpty()) {
        const QRegularExpressionMatch m = re.match(rest);
        if (!m.hasMatch()) {
            out += rest;
            break;
        }
        const QString farg = m.captured(1);
        const QString ftype = m.captured(2);
        QString item;
        if (ftype.startsWith(QLatin1Char('V'))) {
            if (ftype == QLatin1String("Ve"))
                item = formatSciNotation(num, farg, dp);
            else if (ftype == QLatin1String("Vg"))
                item = formatGeneral(num, farg, dp);
            else if (ftype == QLatin1String("VE"))
                item = formatEngineering(num, farg, dp);
            else if (ftype.startsWith(QLatin1String("VD"))) {
                // dates (Veusz floatToDateTime(), then strftime)
                const auto d = floatToDateParts(num);
                if (!d)
                    item = kFormatError;
                else if (ftype == QLatin1String("VDVS"))
                    item = standardFormat(d->second + d->microsecond * 1e-6, QString(),
                                          QLatin1Char('g'), QLatin1Char('.'));
                else
                    item = strftime(*d, QLatin1Char('%') + ftype.mid(2));
            } else
                item = kFormatError;
            item.replace(QLatin1Char('-'), kMinus);
        } else if (ftype == QLatin1String("%")) {
            item = QStringLiteral("%");
        } else {
            item = standardFormat(num, farg, ftype.at(0), dp);
        }
        out += rest.left(m.capturedStart()) + item;
        rest = rest.mid(m.capturedEnd());
    }
    return out;
}

} // namespace feusz::render
