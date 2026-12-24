// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/parts.h"

#include "core/datapath.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/numberformat.h"
#include "core/pyrepr.h"

#include <QLocale>
#include <QRegularExpression>

#include <cmath>

namespace feusz {

QString variableKindName(Variable::Kind kind) {
    switch (kind) {
    case Variable::Kind::Text:
        return QStringLiteral("text");
    case Variable::Kind::Date:
        return QStringLiteral("date");
    case Variable::Kind::Number:
        break;
    }
    return QStringLiteral("number");
}

Variable::Kind variableKind(const QString& name) {
    for (const auto k : {Variable::Kind::Number, Variable::Kind::Text, Variable::Kind::Date})
        if (variableKindName(k) == name)
            return k;
    throw Error(QStringLiteral("'%1' is not a kind of variable (number, text or date)").arg(name));
}

QString partKind(const Part&) { return QStringLiteral("variable"); }

QString definitionName(const QString& name) {
    return name.section(QLatin1Char('('), 0, 0).trimmed();
}

bool plainNumber(const QString& text, double* value) {
    static const QRegularExpression re(
        QStringLiteral(R"(^[+-]?([0-9]+\.?[0-9]*|\.[0-9]+)([eE][+-]?[0-9]+)?$)"));
    const QString t = text.trimmed();
    if (!re.match(t).hasMatch())
        return false;
    bool ok = false;
    const double v = QLocale::c().toDouble(t, &ok);
    if (ok && value)
        *value = v;
    return ok;
}

QString replacedInLabel(const QString& text,
                        const std::function<QString(const QString&, const QString&)>& fn) {
    static const QRegularExpression re(QStringLiteral(R"(%\{\{(.+?)\}\}%)"));
    QString out;
    qsizetype at = 0;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        out += text.mid(at, m.capturedStart() - at) + fn(m.captured(0), m.captured(1));
        at = m.capturedEnd();
    }
    return out + text.mid(at);
}

QString changedLabel(const QString& text, const std::function<QString(const QString&)>& fn) {
    return replacedInLabel(text, [&](const QString&, const QString& expr) {
        return QStringLiteral("%{{%1}}%").arg(fn(expr));
    });
}

void forEachPartText(Part& part,
                     const std::function<void(const char*, QString&, TextKind)>& fn) {
    auto& v = std::get<Variable>(part);
    fn("value", v.value,
       v.kind == Variable::Kind::Text ? TextKind::Label : TextKind::Expression);
    fn("error", v.error, TextKind::Expression);
}

QString partSaveText(const QString& name, const Part& part) {
    const auto& v = std::get<Variable>(part);
    QString text = QStringLiteral("SetVariable(%1, %2").arg(pyReprString(name), pyReprString(v.value));
    const auto add = [&](const char* arg, const QString& value) {
        text += QStringLiteral(", %1=%2").arg(QLatin1String(arg), pyReprString(value));
    };
    if (!v.error.isEmpty())
        add("error", v.error);
    if (v.kind != Variable::Kind::Number)
        add("kind", variableKindName(v.kind));
    if (!v.format.isEmpty())
        add("format", v.format);
    return text + QStringLiteral(")\n");
}

namespace {

// `text` with its expressions replaced by what they give, as in a label
QString expanded(const Document& doc, const QString& text, QStringList& log) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    return replacedInLabel(text, [&](const QString& whole, const QString& expr) {
        const QString shown = evaluator ? evaluator->evaluateText(doc, expr) : whole;
        if (shown.startsWith(QLatin1String("* Evaluation")))
            log << QStringLiteral("%1: %2").arg(whole, shown);
        return shown;
    });
}

} // namespace

VariableValue computeVariable(const Document& doc, const Variable& v) {
    VariableValue out;
    if (v.kind == Variable::Kind::Text) {
        out.text = expanded(doc, v.value, out.log);
        out.ok = out.log.isEmpty();
        return out;
    }
    if (v.value.trimmed().isEmpty()) {
        out.log << QStringLiteral("no value is given");
        return out;
    }
    if (v.kind == Variable::Kind::Date && isDateTime(v.value.trimmed())) {
        out.number = dateStringToDate(v.value.trimmed());
        out.ok = std::isfinite(out.number);
        if (!out.ok)
            out.log << QStringLiteral("'%1' is not a date").arg(v.value);
        return out;
    }
    const bool noError = v.error.trimmed().isEmpty() || v.kind == Variable::Kind::Date;
    if (plainNumber(v.value, &out.number) && (noError || plainNumber(v.error, &out.error))) {
        out.error = std::abs(out.error);
        out.ok = true;
        return out;
    }
    out.number = out.error = std::numeric_limits<double>::quiet_NaN();
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        out.log << QStringLiteral("this build of Feusz has no Python to evaluate '%1'").arg(v.value);
        return out;
    }
    try {
        const ExpressionEvaluator::Scalar r =
            evaluator->evaluateScalar(doc, v.value, noError ? QString() : v.error, out.log);
        out.number = r.value;
        if (v.kind == Variable::Kind::Number)
            out.error = std::abs(r.error);
        out.ok = true;
    } catch (const Error& e) {
        out.log << e.message();
    }
    return out;
}

namespace {

// How many digits after the point (or, negative, before it) show `error`:
// two significant ones up to 0.35, and one above, as the Particle Data Group rounds
int errorDecimals(double error) {
    int exponent = int(std::floor(std::log10(error)));
    const double leading = error / std::pow(10., exponent);
    if (leading < 3.55)
        return 1 - exponent;
    return -exponent;
}

QString fixed(double v, int decimals, QChar decimalPoint) {
    if (decimals < 0) {
        const double unit = std::pow(10., -decimals);
        v = std::round(v / unit) * unit;
        decimals = 0;
    }
    return formatNumber(v, QStringLiteral("%.%1f").arg(std::min(decimals, 17)), decimalPoint);
}

} // namespace

QString variableText(const VariableValue& value, Variable::Kind kind, const QString& format,
                     QChar decimalPoint) {
    if (kind == Variable::Kind::Text)
        return value.text;
    if (kind == Variable::Kind::Date) {
        if (!format.isEmpty())
            return formatNumber(value.number, format, decimalPoint);
        QString s = dateFloatToString(value.number);
        if (s.endsWith(QLatin1String("T00:00:00")))
            s.chop(9);
        return s;
    }
    const QString pm = QStringLiteral(" \u00b1 ");
    const double v = value.number, e = value.error;
    const bool hasError = std::isfinite(e) && e > 0;
    if (!format.isEmpty())
        return formatNumber(v, format, decimalPoint) +
               (hasError ? pm + formatNumber(e, format, decimalPoint) : QString());
    if (!hasError || !std::isfinite(v))
        return formatNumber(v, QStringLiteral("%.6Vg"), decimalPoint);
    // (the power of ten of the larger one, outside 1e-3 to 1e5)
    const int power = int(std::floor(std::log10(std::max(std::abs(v), e))));
    if (power >= 5 || power < -3) {
        const double scale = std::pow(10., power);
        const int decimals = std::max(errorDecimals(e / scale), 0);
        return QStringLiteral("(%1%2%3)\u00d710^{%4}")
            .arg(fixed(v / scale, decimals, decimalPoint), pm,
                 fixed(e / scale, decimals, decimalPoint),
                 formatNumber(power, QStringLiteral("%.0f"), decimalPoint));
    }
    const int decimals = errorDecimals(e);
    return fixed(v, decimals, decimalPoint) + pm + fixed(e, decimals, decimalPoint);
}

QString partNameProblem(const QString& name) {
    if (const QString why = datapath::nameProblem(name); !why.isEmpty())
        return why;
    static const QStringList reserved = QStringLiteral(
        "False None True and as assert async await break class continue def del elif else except "
        "finally for from global if import in is lambda nonlocal not or pass raise return try "
        "while with yield").split(QLatin1Char(' '));
    for (const QString& part : datapath::canonical(name).split(datapath::kSeparator)) {
        if (!isIdentifier(part))
            return QStringLiteral("'%1' is not made of letters, digits and \"_\", starting with a "
                                  "letter").arg(part);
        if (part.startsWith(QLatin1Char('_')))
            return QStringLiteral("names starting with \"_\" are reserved");
        if (reserved.contains(part))
            return QStringLiteral("'%1' is a word of Python").arg(part);
        for (const char* suffix : {"_data", "_serr", "_perr", "_nerr"})
            if (part.endsWith(QLatin1String(suffix)))
                return QStringLiteral("\"%1\" at the end names a column").arg(QLatin1String(suffix));
    }
    return {};
}

QString uniquePartName(const Document& doc, const QString& stem) {
    QString name = stem;
    for (int i = 2; doc.nameTaken(name); ++i)
        name = stem + QString::number(i);
    return name;
}

} // namespace feusz
