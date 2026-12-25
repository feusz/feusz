// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/parts.h"

#include "core/analysis.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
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

QString partKind(const Part& part) {
    return std::holds_alternative<Function>(part)   ? QStringLiteral("function")
           : std::holds_alternative<Analysis>(part) ? QStringLiteral("operation")
                                                    : QStringLiteral("variable");
}

namespace {

// The words of an expression that can be names, in order: not attributes,
// the names of keyword arguments, or within strings
QStringList expressionWords(const QString& expr) {
    static const QRegularExpression re(QStringLiteral(
        R"re('(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*"|`[^`]*`|\.\s*[A-Za-z_]\w*|(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?|([A-Za-z_]\w*)(?!\w)(?!\s*=(?!=)))re"));
    QStringList out;
    for (auto it = re.globalMatch(expr); it.hasNext();)
        if (const QString w = it.next().captured(1); !w.isEmpty() && !out.contains(w))
            out << w;
    return out;
}

bool pythonWord(const QString& word) {
    static const QStringList reserved = QStringLiteral(
        "False None True and as assert async await break class continue def del elif else except "
        "finally for from global if import in is lambda nonlocal not or pass raise return try "
        "while with yield").split(QLatin1Char(' '));
    return reserved.contains(word);
}

} // namespace

QStringList parameterOrder(const Function& f) {
    QStringList out;
    for (const QString& e : f.exprs)
        for (const QString& w : expressionWords(e))
            if (f.params.count(w) && !out.contains(w))
                out << w;
    for (const auto& [name, value] : f.params)
        if (!out.contains(name))
            out << name;
    return out;
}

QStringList unknownNames(const Document& doc, const Function& f) {
    QStringList out;
    ExpressionEvaluator* evaluator = expressionEvaluator();
    for (const QString& e : f.exprs)
        for (const QString& w : expressionWords(e)) {
            if (out.contains(w) || f.over.contains(w) || f.params.count(w) || pythonWord(w) ||
                !partNameProblem(w).isEmpty())
                continue;
            if (doc.nameTaken(w) || (evaluator && evaluator->knowsName(doc, w)))
                continue;
            // (a folder: "fit1.a")
            const auto within = [&](const auto& names) {
                const auto it = names.lower_bound(w + datapath::kSeparator);
                return it != names.end() && it->first.startsWith(w + datapath::kSeparator);
            };
            if (!within(doc.datasetsByName()) && !within(doc.parts()))
                out << w;
        }
    return out;
}

void checkFunction(const Function& f) {
    if (f.over.isEmpty())
        throw Error(QStringLiteral("A function needs a variable that runs, such as x"));
    QStringList names = f.over;
    for (const auto& [name, value] : f.params)
        names << name;
    for (const QString& n : std::as_const(names)) {
        if (const QString why = partNameProblem(n); !why.isEmpty() || n.contains(datapath::kSeparator))
            throw Error(QStringLiteral("'%1' cannot be a variable or parameter: %2")
                            .arg(n, why.isEmpty() ? QStringLiteral("it is a path") : why));
        if (names.count(n) > 1)
            throw Error(QStringLiteral("'%1' is there twice").arg(n));
    }
    if (f.exprs.isEmpty() || f.exprs.size() > 3)
        throw Error(QStringLiteral("A function has one expression, or two or three for the "
                                   "coordinates of its points"));
    if (f.exprs.size() > 1 && f.over.size() > 2)
        throw Error(QStringLiteral("The points of a function run over one or two variables"));
    if (f.implicit && (f.exprs.size() != 1 || f.over.size() != 2))
        throw Error(QStringLiteral("F(x, y) = 0 needs one expression of two variables"));
    for (const auto& [var, range] : f.domain)
        if (!f.over.contains(var))
            throw Error(QStringLiteral("'%1' has a domain, but does not run").arg(var));
}

const Function* functionNamed(const Document& doc, const QString& expr) {
    static const QRegularExpression re(
        QStringLiteral(R"(^\s*(?:`([^`]+)`|([A-Za-z_][\w.]*))\s*(\(.*\))?\s*$)"),
        QRegularExpression::DotMatchesEverythingOption);
    const auto m = re.match(expr);
    if (!m.hasMatch() || doc.parts().empty())
        return nullptr;
    // ("line(x) + (1)" is not a call)
    if (const QString call = m.captured(3); !call.isEmpty()) {
        int depth = 0;
        for (qsizetype i = 0; i < call.size(); ++i) {
            depth += call[i] == QLatin1Char('(') ? 1 : call[i] == QLatin1Char(')') ? -1 : 0;
            if (depth == 0 && i + 1 < call.size())
                return nullptr;
        }
    }
    const QString name = m.captured(1).isEmpty()
                             ? m.captured(2).replace(QLatin1Char('.'), datapath::kSeparator)
                             : m.captured(1);
    const QString key = doc.partKey(name);
    const Part* p = key.isEmpty() ? nullptr : doc.part(key);
    return p ? std::get_if<Function>(p) : nullptr;
}

DomainRange functionDomain(const Document& doc, const Function& f, const QString& var) {
    DomainRange out;
    const auto it = f.domain.find(var);
    if (it == f.domain.end())
        return out;
    const auto value = [&](const QString& text) -> std::optional<double> {
        if (text.trimmed().isEmpty())
            return std::nullopt;
        Variable v;
        v.value = text;
        const DataScopeGuard top{QString()};
        const VariableValue r = computeVariable(doc, v);
        if (!r.ok || !std::isfinite(r.number))
            throw Error(QStringLiteral("The domain of %1: %2")
                            .arg(var, r.ok ? QStringLiteral("not a number") : r.problem()));
        return r.number;
    };
    out.min = value(it->second.min);
    out.max = value(it->second.max);
    return out;
}

std::optional<Part> definitionPart(const QString& name, const QString& value) {
    if (value.trimmed().isEmpty())
        return std::nullopt;
    if (isIdentifier(name)) {
        Variable v;
        v.value = value;
        return partNameProblem(name).isEmpty() ? std::optional<Part>(v) : std::nullopt;
    }
    static const QRegularExpression re(
        QStringLiteral(R"(^\s*([A-Za-z_]\w*)\s*\(\s*([A-Za-z_]\w*(?:[\s,]+[A-Za-z_]\w*)*)\s*\)\s*$)"));
    const auto m = re.match(name);
    if (!m.hasMatch() || !partNameProblem(m.captured(1)).isEmpty())
        return std::nullopt;
    Function f;
    f.over = m.captured(2).split(QRegularExpression(QStringLiteral("[\\s,]+")), Qt::SkipEmptyParts);
    f.exprs = {value};
    try {
        checkFunction(f);
    } catch (const Error&) {
        return std::nullopt;
    }
    return Part(f);
}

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

void forEachPartText(
    Part& part,
    const std::function<void(const char*, QString&, TextKind, const QStringList& own)>& fn) {
    if (auto* f = std::get_if<Function>(&part)) {
        QStringList own = f->over;
        for (const auto& [name, value] : f->params)
            own << name;
        for (QString& e : f->exprs)
            fn("expression", e, TextKind::Expression, own);
        for (auto& [name, value] : f->params)
            fn("parameter", value, TextKind::Expression, {});
        for (auto& [name, range] : f->domain) {
            fn("domain", range.min, TextKind::Expression, {});
            fn("domain", range.max, TextKind::Expression, {});
        }
        return;
    }
    if (auto* a = std::get_if<Analysis>(&part)) {
        const auto kind = analysisKind(a->kind);
        if (!kind)
            return;
        for (const auto& field : kind->fields) {
            QVariant& value = a->settings[field.name];
            // (those of a plugin that name its outputs refer to nothing)
            if (namesOutput(field))
                continue;
            const auto each = [&](TextKind text, const QStringList& own = {}) {
                QVariantList items;
                if (value.typeId() != QMetaType::QString && pySequence(value, &items)) {
                    for (QVariant& i : items) {
                        QString s = i.toString();
                        fn(field.name.toUtf8().constData(), s, text, own);
                        i = s;
                    }
                    if (value.toList() != items)
                        value = items;
                } else if (QString s = value.toString(); !s.isEmpty()) {
                    fn(field.name.toUtf8().constData(), s, text, own);
                    if (s != value.toString())
                        value = s;
                }
            };
            if (field.type == QLatin1String("FieldData") ||
                field.type == QLatin1String("FieldDataset") ||
                field.type == QLatin1String("FieldDatasetMulti"))
                each(TextKind::Data);
            else if (field.type == QLatin1String("FieldFunction"))
                each(TextKind::Expression, kind->ownNames ? kind->ownNames(a->settings) : QStringList{});
        }
        return;
    }
    auto& v = std::get<Variable>(part);
    fn("value", v.value, v.kind == Variable::Kind::Text ? TextKind::Label : TextKind::Expression,
       {});
    fn("error", v.error, TextKind::Expression, {});
}

namespace {

// The text of an expression as an argument: a number as one
QString numberOrText(const QString& text) {
    const QString t = text.trimmed();
    double v = 0;
    // (no other spelling when it is read again)
    return plainNumber(t, &v) && pyRepr(v) == t ? t : pyReprString(text);
}

QString functionSaveText(const QString& name, const Function& f) {
    QString text = QStringLiteral("SetFunction(%1, ").arg(pyReprString(name));
    QStringList items;
    for (const QString& e : f.exprs)
        items << pyReprString(e);
    text += items.size() == 1 ? items.first()
                              : QStringLiteral("[%1]").arg(items.join(QStringLiteral(", ")));
    items.clear();
    for (const QString& v : f.over)
        items << pyReprString(v);
    text += QStringLiteral(", over=[%1]").arg(items.join(QStringLiteral(", ")));
    items.clear();
    for (const QString& p : parameterOrder(f))
        items << pyReprString(p) + QStringLiteral(": ") + numberOrText(f.params.at(p));
    if (!items.isEmpty())
        text += QStringLiteral(", params={%1}").arg(items.join(QStringLiteral(", ")));
    items.clear();
    const auto end = [](const QString& v) {
        return v.trimmed().isEmpty() ? QStringLiteral("None") : numberOrText(v);
    };
    for (const auto& [var, r] : f.domain)
        items << QStringLiteral("%1: [%2, %3]").arg(pyReprString(var), end(r.min), end(r.max));
    if (!items.isEmpty())
        text += QStringLiteral(", domain={%1}").arg(items.join(QStringLiteral(", ")));
    if (f.implicit)
        text += QStringLiteral(", implicit=True");
    if (!f.format.isEmpty())
        text += QStringLiteral(", format=%1").arg(pyReprString(f.format));
    return text + QStringLiteral(")\n");
}

} // namespace

QString partSaveText(const QString& name, const Part& part) {
    if (const auto* f = std::get_if<Function>(&part))
        return functionSaveText(name, *f);
    if (const auto* a = std::get_if<Analysis>(&part)) {
        QString text = QStringLiteral("AddOperation(%1, %2, %3, update=%4")
                           .arg(pyReprString(name), pyReprString(a->kind), pyRepr(a->settings),
                                a->manual ? QStringLiteral("'manual'") : QStringLiteral("'auto'"));
        QVariantMap formats;
        for (const auto& [output, format] : a->formats.asKeyValueRange())
            if (!format.isEmpty())
                formats[output] = format;
        if (!formats.isEmpty())
            text += QStringLiteral(", formats=") + pyRepr(formats);
        if (a->manual && a->results)
            text += QStringLiteral(", results=%1, inputs=%2")
                        .arg(resultsSaveText(*a->results), pyRepr(a->inputs));
        return text + QStringLiteral(")\n");
    }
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
        if (v.kind == Variable::Kind::Number) {
            out.error = std::abs(r.error);
            out.shares = r.shares;
        }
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

QString variableNumberText(const VariableValue& value, Variable::Kind kind,
                           const QString& format) {
    VariableValue v = value;
    if (kind == Variable::Kind::Number && format.isEmpty() && std::isfinite(v.error) &&
        v.error > 0 && std::isfinite(v.number)) {
        QString text = variableText(v, kind, format);
        const QString pm = QStringLiteral(" \u00b1 ");
        const qsizetype at = text.indexOf(pm);
        if (!text.startsWith(QLatin1Char('(')))
            return text.left(at);
        return text.mid(1, at - 1) + text.mid(text.indexOf(QLatin1Char(')')) + 1);
    }
    v.error = std::numeric_limits<double>::quiet_NaN();
    return variableText(v, kind, format);
}

QString partNameProblem(const QString& name) {
    if (const QString why = datapath::nameProblem(name); !why.isEmpty())
        return why;
    for (const QString& part : datapath::canonical(name).split(datapath::kSeparator)) {
        if (!isIdentifier(part))
            return QStringLiteral("'%1' is not made of letters, digits and \"_\", starting with a "
                                  "letter").arg(part);
        if (part.startsWith(QLatin1Char('_')))
            return QStringLiteral("names starting with \"_\" are reserved");
        if (pythonWord(part))
            return QStringLiteral("'%1' is a word of Python").arg(part);
        for (const char* suffix : {"_data", "_serr", "_perr", "_nerr"})
            if (part.endsWith(QLatin1String(suffix)))
                return QStringLiteral("\"%1\" at the end names a column").arg(QLatin1String(suffix));
    }
    return {};
}

QString partReference(const QString& name) {
    return QString(name).replace(datapath::kSeparator, QLatin1Char('.'));
}

std::optional<FunctionPlot> functionPlot(const QString& name, const Function& f) {
    const QString ref = partReference(name);
    QStringList over = f.over;
    over.sort();
    const qsizetype n = f.exprs.size();
    const auto set = [](const char* setting, const QString& value) {
        return std::pair<QString, QVariant>(QLatin1String(setting), value);
    };
    if (f.implicit)
        return FunctionPlot{QStringLiteral("implicit"), {set("function", ref)}};
    if (over.size() == 1 && n < 3) {
        FunctionPlot out{QStringLiteral("function"), {set("function", ref)}};
        if (n == 2)
            out.settings << set("variable", QStringLiteral("t"));
        else if (over.first() == QLatin1String("y"))
            out.settings << set("variable", QStringLiteral("y"));
        return out;
    }
    if (n == 3)
        return FunctionPlot{QStringLiteral("function3d"),
                            {set("mode", over.size() == 1 ? QStringLiteral("x,y,z=fns(t)")
                                                          : QStringLiteral("x,y,z=fns(u,v)")),
                             set("fnx", ref)}};
    if (n == 1 && over.size() == 2) {
        const QString vars = over.join(QString());
        const QString value = vars == QLatin1String("yz")   ? QStringLiteral("x")
                              : vars == QLatin1String("xz") ? QStringLiteral("y")
                                                            : QStringLiteral("z");
        const QString mode = value == QLatin1String("x")   ? QStringLiteral("x=fn(y,z)")
                             : value == QLatin1String("y") ? QStringLiteral("y=fn(x,z)")
                                                           : QStringLiteral("z=fn(x,y)");
        return FunctionPlot{QStringLiteral("function3d"),
                            {set("mode", mode), {QStringLiteral("fn") + value, ref}}};
    }
    return std::nullopt;
}

std::map<QString, std::optional<Part>> definitionsToParts(const Document& doc, const QString& name,
                                                          const Part& part) {
    std::map<QString, std::optional<Part>> out;
    out.emplace(name, part);
    if (doc.part(name))
        return out;
    QStringList todo = definitionUsers(doc, name);
    while (!todo.isEmpty()) {
        const QString user = todo.takeFirst();
        if (out.count(user))
            continue;
        std::optional<Part> made;
        for (const auto& [n, value] : doc.customs(CustomKind::Definition))
            if (definitionName(n) == user)
                made = definitionPart(n, value.toString());
        if (!made)
            throw Error(QStringLiteral("\u201c%1\u201d in Custom definitions uses it, and can only "
                                       "use other definitions there")
                            .arg(user));
        out.emplace(user, std::move(made));
        todo += definitionUsers(doc, user);
    }
    return out;
}

QString uniquePartName(const Document& doc, const QString& stem) {
    QString name = stem;
    for (int i = 2; doc.nameTaken(name); ++i)
        name = stem + QString::number(i);
    return name;
}

} // namespace feusz
