// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/pyrepr.h"

#include <QStringList>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>

namespace feusz {

QString pyReprFloat(double v) {
    if (std::isnan(v))
        return QStringLiteral("nan");
    if (std::isinf(v))
        return v > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");

    // Shortest round-trip digits, in scientific form "d.ddde+XX".
    char buf[64];
    auto res = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::scientific);
    std::string sci(buf, res.ptr);

    std::string sign;
    if (!sci.empty() && sci[0] == '-') {
        sign = "-";
        sci.erase(0, 1);
    }
    const auto epos = sci.find('e');
    std::string mant = sci.substr(0, epos);
    const int exp10 = std::stoi(sci.substr(epos + 1));
    std::string digits;
    for (char c : mant)
        if (c != '.')
            digits += c;
    // strip trailing zeros of the digit string (keep at least one)
    while (digits.size() > 1 && digits.back() == '0')
        digits.pop_back();

    std::string out;
    // CPython float_repr_style 'short': fixed if -4 <= exp < 16
    if (exp10 >= -4 && exp10 < 16) {
        const int ndig = static_cast<int>(digits.size());
        const int point = exp10 + 1; // position of decimal point in digits
        if (point <= 0) {
            out = "0." + std::string(static_cast<size_t>(-point), '0') + digits;
        } else if (point >= ndig) {
            out = digits + std::string(static_cast<size_t>(point - ndig), '0') + ".0";
        } else {
            out = digits.substr(0, static_cast<size_t>(point)) + "." +
                  digits.substr(static_cast<size_t>(point));
        }
    } else {
        out = digits.substr(0, 1);
        if (digits.size() > 1)
            out += "." + digits.substr(1);
        char ebuf[16];
        std::snprintf(ebuf, sizeof(ebuf), "e%c%02d", exp10 < 0 ? '-' : '+', std::abs(exp10));
        out += ebuf;
    }
    return QString::fromStdString(sign + out);
}

QString uiFloatToString(double f, int maxdp) {
    if (std::isnan(f))
        return QStringLiteral("nan");
    if (std::isinf(f))
        return f < 0 ? QStringLiteral("-inf") : QStringLiteral("inf");
    const double a = std::fabs(f);
    if ((a >= 1e-4 && a <= 1e5) || f == 0.0) {
        QString s = QString::asprintf("%.*g", maxdp, f);
        if (s.contains(QLatin1Char('.'))) {
            while (s.endsWith(QLatin1Char('0')))
                s.chop(1);
            if (s.endsWith(QLatin1Char('.')))
                s.chop(1);
        }
        return s;
    }
    const QString s = QString::asprintf("%.*e", maxdp, f);
    const qsizetype e = s.indexOf(QLatin1Char('e'));
    QString mant = s.left(e);
    const int expon = s.mid(e + 1).toInt();
    while (mant.endsWith(QLatin1Char('0')))
        mant.chop(1);
    if (mant.endsWith(QLatin1Char('.')))
        mant.chop(1);
    return QStringLiteral("%1e%2").arg(mant).arg(expon);
}

namespace {

bool isPrintable(char32_t cp) {
    // Approximation of CPython's str.isprintable(): everything except
    // "Other" (Cc, Cf, Cs, Co, Cn) and "Separator" (Zl, Zp, Zs) categories,
    // with the ASCII space being printable.
    if (cp == U' ')
        return true;
    switch (QChar::category(cp)) {
    case QChar::Other_Control:
    case QChar::Other_Format:
    case QChar::Other_Surrogate:
    case QChar::Other_PrivateUse:
    case QChar::Other_NotAssigned:
    case QChar::Separator_Space:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph:
        return false;
    default:
        return true;
    }
}

} // namespace

QString pyReprString(const QString& s) {
    const bool hasSingle = s.contains(QLatin1Char('\''));
    const bool hasDouble = s.contains(QLatin1Char('"'));
    const QChar quote = (hasSingle && !hasDouble) ? QLatin1Char('"') : QLatin1Char('\'');

    QString out;
    out.reserve(s.size() + 2);
    out += quote;
    const QList<uint> cps = s.toUcs4();
    for (uint ucp : cps) {
        const char32_t cp = static_cast<char32_t>(ucp);
        if (cp == quote.unicode() || cp == U'\\') {
            out += QLatin1Char('\\');
            out += QChar(static_cast<ushort>(cp));
        } else if (cp == U'\t') {
            out += QStringLiteral("\\t");
        } else if (cp == U'\n') {
            out += QStringLiteral("\\n");
        } else if (cp == U'\r') {
            out += QStringLiteral("\\r");
        } else if (cp < 0x20 || cp == 0x7f) {
            out += QStringLiteral("\\x%1").arg(static_cast<uint>(cp), 2, 16, QLatin1Char('0'));
        } else if (cp < 0x7f) {
            out += QChar(static_cast<ushort>(cp));
        } else if (!isPrintable(cp)) {
            if (cp <= 0xff)
                out += QStringLiteral("\\x%1").arg(static_cast<uint>(cp), 2, 16, QLatin1Char('0'));
            else if (cp <= 0xffff)
                out += QStringLiteral("\\u%1").arg(static_cast<uint>(cp), 4, 16, QLatin1Char('0'));
            else
                out += QStringLiteral("\\U%1").arg(static_cast<uint>(cp), 8, 16, QLatin1Char('0'));
        } else {
            out += QString::fromUcs4(&cp, 1);
        }
    }
    out += quote;
    return out;
}

namespace {

bool pyIsNumber(const QVariant& v) {
    switch (v.metaType().id()) {
    case QMetaType::Bool:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Long:
    case QMetaType::ULong:
    case QMetaType::Double:
    case QMetaType::Float:
        return true;
    default:
        return false;
    }
}

bool pyListEqual(const QVariantList& a, const QVariantList& b) {
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i)
        if (!pyEqual(a[i], b[i]))
            return false;
    return true;
}

} // namespace

bool pyEqual(const QVariant& a, const QVariant& b) {
    if (!a.isValid() || !b.isValid()) // None
        return !a.isValid() && !b.isValid();
    if (pyIsNumber(a) && pyIsNumber(b))
        return a.toDouble() == b.toDouble(); // NaN != NaN, as in Python
    if (a.metaType() != b.metaType())
        return false;
    if (a.metaType() == QMetaType::fromType<PyTuple>())
        return pyListEqual(a.value<PyTuple>().items, b.value<PyTuple>().items);
    if (a.metaType() == QMetaType::fromType<PySet>()) {
        const QVariantList ia = a.value<PySet>().items, ib = b.value<PySet>().items;
        auto in = [](const QVariant& x, const QVariantList& l) {
            return std::any_of(l.begin(), l.end(),
                               [&](const QVariant& y) { return pyEqual(x, y); });
        };
        return std::all_of(ia.begin(), ia.end(), [&](const QVariant& x) { return in(x, ib); }) &&
               std::all_of(ib.begin(), ib.end(), [&](const QVariant& x) { return in(x, ia); });
    }
    switch (a.metaType().id()) {
    case QMetaType::QVariantList:
        return pyListEqual(a.toList(), b.toList());
    case QMetaType::QVariantMap: {
        const QVariantMap ma = a.toMap(), mb = b.toMap();
        if (ma.keys() != mb.keys())
            return false;
        for (auto it = ma.constBegin(); it != ma.constEnd(); ++it)
            if (!pyEqual(it.value(), mb.value(it.key())))
                return false;
        return true;
    }
    case QMetaType::QString:
        return a.toString() == b.toString();
    default:
        return a == b;
    }
}

bool pySequence(const QVariant& v, QVariantList* items) {
    if (v.metaType() == QMetaType::fromType<PyTuple>()) {
        if (items)
            *items = v.value<PyTuple>().items;
        return true;
    }
    if (v.metaType() == QMetaType::fromType<PySet>()) {
        if (items)
            *items = v.value<PySet>().items;
        return true;
    }
    if (v.metaType().id() == QMetaType::QVariantList || v.metaType().id() == QMetaType::QStringList) {
        if (items)
            *items = v.toList();
        return true;
    }
    return false;
}

QString pyRepr(const QVariant& v) {
    if (!v.isValid() || v.isNull()) {
        // a null QString is still a str in our model
        if (v.metaType().id() == QMetaType::QString)
            return QStringLiteral("''");
        return QStringLiteral("None");
    }
    if (v.metaType() == QMetaType::fromType<PyTuple>()) {
        const QVariantList items = v.value<PyTuple>().items;
        QStringList parts;
        for (const QVariant& i : items)
            parts << pyRepr(i);
        if (parts.size() == 1)
            return QStringLiteral("(%1,)").arg(parts.front());
        return QStringLiteral("(%1)").arg(parts.join(QStringLiteral(", ")));
    }
    if (v.metaType() == QMetaType::fromType<PySet>()) {
        // rrepr(): "set([...])" with the items sorted (strings or numbers)
        QVariantList items = v.value<PySet>().items;
        std::sort(items.begin(), items.end(), [](const QVariant& a, const QVariant& b) {
            if (a.metaType().id() == QMetaType::QString && b.metaType().id() == QMetaType::QString)
                return a.toString() < b.toString();
            return a.toDouble() < b.toDouble();
        });
        QStringList parts;
        for (const QVariant& i : items)
            parts << pyRepr(i);
        return QStringLiteral("set([%1])").arg(parts.join(QStringLiteral(", ")));
    }
    switch (v.metaType().id()) {
    case QMetaType::Bool:
        return v.toBool() ? QStringLiteral("True") : QStringLiteral("False");
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Long:
    case QMetaType::ULong:
        return QString::number(v.toLongLong());
    case QMetaType::Double:
    case QMetaType::Float:
        return pyReprFloat(v.toDouble());
    case QMetaType::QString:
        return pyReprString(v.toString());
    case QMetaType::QStringList:
    case QMetaType::QVariantList: {
        QStringList parts;
        for (const QVariant& i : v.toList())
            parts << pyRepr(i);
        return QStringLiteral("[%1]").arg(parts.join(QStringLiteral(", ")));
    }
    case QMetaType::QVariantMap: {
        const QVariantMap m = v.toMap(); // QMap: keys already sorted
        QStringList parts;
        for (auto it = m.begin(); it != m.end(); ++it)
            parts << QStringLiteral("%1: %2").arg(pyReprString(it.key()), pyRepr(it.value()));
        return QStringLiteral("{%1}").arg(parts.join(QStringLiteral(", ")));
    }
    default:
        return pyReprString(v.toString());
    }
}

} // namespace feusz
