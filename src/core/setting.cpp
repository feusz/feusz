// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/setting.h"

#include "core/parts.h"

#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/pyrepr.h"
#include "core/widget.h"

#include <QSet>
#include <QRegularExpression>

#include <cmath>
#include <functional>
#include <limits>
#include <optional>

namespace feusz {

// --------------------------------------------------------------------------
// SettingNode

Widget* SettingNode::widget() const { return m_owner; }

QString SettingNode::relativePath() const {
    QStringList parts{name()};
    for (const SettingsGroup* g = m_parent; g && g->parentGroup(); g = g->parentGroup())
        parts.prepend(g->name());
    return parts.join(QLatin1Char('/'));
}

QString SettingNode::path() const {
    const QString wpath = m_owner ? m_owner->path() : QStringLiteral("/");
    return wpath == QLatin1String("/") ? wpath + relativePath()
                                       : wpath + QLatin1Char('/') + relativePath();
}

// --------------------------------------------------------------------------
// Value validation (Veusz Setting.normalize)

namespace {

// (Feusz, Veusz #208, #91) an ISO date in an axis' manual, extra or
// suppressed ticks or break points, as the date's value; Veusz takes
// numbers only
std::optional<double> listDate(const SettingSpec& sp, const QVariant& item) {
    if (sp.name != QLatin1String("manualTicks") && sp.name != QLatin1String("breakPoints") &&
        sp.name != QLatin1String("extraTicks") && sp.name != QLatin1String("suppressTicks"))
        return std::nullopt;
    if (item.metaType().id() != QMetaType::QString)
        return std::nullopt;
    const QString text = item.toString().trimmed();
    if (!isDateTime(text))
        return std::nullopt;
    const double d = dateStringToDate(text);
    return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
}

// Veusz distre_expr / dispre_expr (setting.py), PCRE extended syntax.
const char* const kDistanceExpr = R"(^
 [ ]*
 (\.?[0-9]+|[0-9]+\.[0-9]*)
 [ ]*
 (cm|pt|mm|inch|in|"|%||
  (?P<slash>/) )
 (?(slash)[ ]*
  (\.?[0-9]+|[0-9]+\.[0-9]*))
 [ ]*
$)";

const char* const kDisplacementExpr = R"(^
 [ ]*
 ([+-]?(?:\.?[0-9]+|[0-9]+\.[0-9]*))
 [ ]*
 (cm|pt|mm|inch|in|"|%||
  (?P<slash>/) )
 (?(slash)[ ]*
  (\.?[0-9]+|[0-9]+\.[0-9]*))
 [ ]*
$)";

const QRegularExpression& distanceRe() {
    static const QRegularExpression re(QString::fromLatin1(kDistanceExpr),
                                       QRegularExpression::ExtendedPatternSyntaxOption);
    return re;
}

const QRegularExpression& displacementRe() {
    static const QRegularExpression re(QString::fromLatin1(kDisplacementExpr),
                                       QRegularExpression::ExtendedPatternSyntaxOption);
    return re;
}

bool isPyInt(const QVariant& v) {
    switch (v.metaType().id()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Long:
    case QMetaType::ULong:
        return true;
    default:
        return false;
    }
}

bool isPyBool(const QVariant& v) { return v.metaType().id() == QMetaType::Bool; }

bool isPyFloat(const QVariant& v) {
    return v.metaType().id() == QMetaType::Double || v.metaType().id() == QMetaType::Float;
}

bool isPyStr(const QVariant& v) { return v.metaType().id() == QMetaType::QString; }

[[noreturn]] void invalid(const SettingSpec& spec, const QVariant& v, const QString& why = {}) {
    QString msg = QStringLiteral("Invalid value %1 for setting '%2' (%3)")
                      .arg(pyRepr(v), spec.name, spec.cls);
    if (!why.isEmpty())
        msg += QStringLiteral(": ") + why;
    throw Error(msg);
}

// Veusz _finiteRangeFloat(): float(val), finite and within range.
double finiteFloat(const SettingSpec& spec, const QVariant& v, bool useSpecRange = true) {
    const double f = v.toDouble();
    if (!std::isfinite(f))
        invalid(spec, v, QStringLiteral("Finite values only allowed"));
    const double lo = useSpecRange && spec.minval.isValid() ? spec.minval.toDouble() : -1e300;
    const double hi = useSpecRange && spec.maxval.isValid() ? spec.maxval.toDouble() : 1e300;
    if (f < lo || f > hi)
        invalid(spec, v, QStringLiteral("Out of range allowed"));
    return f;
}

QVariant stringTuple(const SettingSpec& spec, const QVariant& v) {
    if (isPyStr(v))
        return QVariant::fromValue(PyTuple{{v}});
    QVariantList items;
    if (!pySequence(v, &items))
        invalid(spec, v);
    for (const QVariant& i : items)
        if (!isPyStr(i))
            invalid(spec, v);
    return QVariant::fromValue(PyTuple{items});
}

bool isChoiceClass(const QString& cls) {
    static const QStringList choiceClasses = {
        QStringLiteral("Choice"),        QStringLiteral("LineStyle"),
        QStringLiteral("FillStyle"),     QStringLiteral("Marker"),
        QStringLiteral("Arrow"),         QStringLiteral("ErrorStyle"),
        QStringLiteral("AlignHorz"),     QStringLiteral("AlignVert"),
        QStringLiteral("AlignHorzWManual"), QStringLiteral("AlignVertWManual"),
        QStringLiteral("ChoiceSwitch"),  QStringLiteral("FillStyleExtended"),
        QStringLiteral("RotateInterval")};
    return choiceClasses.contains(cls);
}

bool isStrClass(const QString& cls) {
    static const QStringList strClasses = {
        QStringLiteral("Str"),        QStringLiteral("Notes"),
        QStringLiteral("Filename"),   QStringLiteral("ImageFilename"),
        QStringLiteral("SVGFilename"), QStringLiteral("FontFamily"),
        QStringLiteral("FontStyle"),  QStringLiteral("Colormap"),
        QStringLiteral("Axis"),       QStringLiteral("WidgetChoice"),
        QStringLiteral("WidgetPath"), QStringLiteral("Dataset"),
        QStringLiteral("DatasetOrStr"),
        // (Feusz, dataset hierarchy H3)
        QStringLiteral("DataScope"),
        // (Feusz, colour design §1, §2)
        QStringLiteral("Palette"),    QStringLiteral("BindingValues")};
    return strClasses.contains(cls);
}

// Python float(x) for the values Veusz scripts pass: numbers, bools and
// numeric strings.
std::optional<double> pyFloat(const QVariant& v) {
    if (isPyInt(v) || isPyFloat(v) || isPyBool(v))
        return v.toDouble();
    if (isPyStr(v)) {
        QString s = v.toString().trimmed().toLower();
        s.remove(QLatin1Char('_'));
        if (s == QLatin1String("nan") || s == QLatin1String("+nan") || s == QLatin1String("-nan"))
            return std::numeric_limits<double>::quiet_NaN();
        if (s == QLatin1String("inf") || s == QLatin1String("+inf") ||
            s == QLatin1String("infinity") || s == QLatin1String("+infinity"))
            return std::numeric_limits<double>::infinity();
        if (s == QLatin1String("-inf") || s == QLatin1String("-infinity"))
            return -std::numeric_limits<double>::infinity();
        bool ok = false;
        const double d = s.toDouble(&ok);
        if (ok)
            return d;
    }
    return std::nullopt;
}

bool pyContains(const QVariantList& list, const QVariant& v) {
    for (const QVariant& i : list)
        if (pyEqual(i, v))
            return true;
    return false;
}

const QVariantList& choicesOfClass(const QString& cls) {
    // LineStyle._linestyles and utils.extfillstyles, taken from the spec
    static const auto table = [] {
        QHash<QString, QVariantList> t;
        const auto spec = Spec::veusz();
        std::function<void(const SpecNode&)> walk = [&](const SpecNode& n) {
            for (const SpecNode& c : n.children) {
                if (c.isGroup)
                    walk(c);
                else if (!c.setting.choices.isEmpty() && !t.contains(c.setting.cls))
                    t.insert(c.setting.cls, c.setting.choices);
            }
        };
        for (const QString& name : spec->widgetTypeNames())
            walk(spec->widgetType(name)->settings);
        return t;
    }();
    static const QVariantList empty;
    auto it = table.constFind(cls);
    return it == table.constEnd() ? empty : it.value();
}

bool isDistanceText(const QVariant& v) {
    return isPyStr(v) && distanceRe().match(v.toString()).hasMatch();
}

} // namespace

const QVariantList& settingClassChoices(const QString& cls) { return choicesOfClass(cls); }

bool isDistance(const QString& text) { return distanceRe().match(text).hasMatch(); }

// Mirrors the normalize() methods of the Veusz setting classes
// (veusz/setting/setting.py); classes without one accept any value.
QVariant Setting::normalize(const QVariant& v) const {
    const SettingSpec& sp = *m_spec;
    const QString& cls = sp.cls;

    if (cls == QLatin1String("Bool") || cls == QLatin1String("BoolSwitch")) {
        if (isPyBool(v) || isPyInt(v)) // type(val) in (bool, int)
            return v.toBool();
        invalid(sp, v);
    }
    if (cls == QLatin1String("Int")) {
        if (!(isPyInt(v) || isPyBool(v))) // isinstance(val, int)
            invalid(sp, v);
        const qlonglong i = v.toLongLong();
        const qlonglong lo = sp.minval.isValid() ? sp.minval.toLongLong() : -1000000;
        const qlonglong hi = sp.maxval.isValid() ? sp.maxval.toLongLong() : 1000000;
        if (i < lo || i > hi)
            invalid(sp, v, QStringLiteral("Out of range allowed"));
        return isPyBool(v) ? QVariant(v.toBool()) : QVariant(i);
    }
    if (cls == QLatin1String("Float") || cls == QLatin1String("FloatSlider")) {
        if (!(isPyInt(v) || isPyFloat(v) || isPyBool(v)))
            invalid(sp, v);
        return finiteFloat(sp, v);
    }
    if (cls == QLatin1String("FloatOrAuto") || cls == QLatin1String("AxisBound")) {
        if (isPyInt(v) || isPyFloat(v)) // type(val) in (int, float): no bool
            return finiteFloat(sp, v);
        if (isPyStr(v) && v.toString().trimmed().toLower() == QLatin1String("auto"))
            return QStringLiteral("Auto");
        // (Feusz) an axis bound given as an ISO date is the date's value,
        // as Veusz' property editor reads it; Veusz' Set() refuses it
        // (Veusz #40)
        if (cls == QLatin1String("AxisBound") && isPyStr(v) && isDateTime(v.toString().trimmed()))
            if (const double d = dateStringToDate(v.toString().trimmed()); std::isfinite(d))
                return d;
        invalid(sp, v);
    }
    if (cls == QLatin1String("IntOrAuto")) {
        if (isPyInt(v) || isPyBool(v)) {
            // (no limits in Veusz: only those given)
            const qlonglong i = v.toLongLong();
            if ((sp.minval.isValid() && i < sp.minval.toLongLong()) ||
                (sp.maxval.isValid() && i > sp.maxval.toLongLong()))
                invalid(sp, v, QStringLiteral("Out of range allowed"));
            return v;
        }
        if (isPyStr(v) && v.toString().trimmed().toLower() == QLatin1String("auto"))
            return QStringLiteral("Auto");
        invalid(sp, v);
    }
    if (cls == QLatin1String("FloatChoice")) {
        if (!(isPyInt(v) || isPyFloat(v) || isPyBool(v)))
            invalid(sp, v);
        return finiteFloat(sp, v, /*useSpecRange=*/false);
    }
    if (cls == QLatin1String("Distance") || cls == QLatin1String("DistancePt") ||
        cls == QLatin1String("DistancePhysical")) {
        if (isDistanceText(v))
            return v.toString();
        invalid(sp, v);
    }
    if (cls == QLatin1String("DistanceOrAuto")) {
        if (isPyStr(v) && (v.toString() == QLatin1String("Auto") || isDistanceText(v)))
            return v.toString();
        invalid(sp, v);
    }
    if (cls == QLatin1String("Displacement") || cls == QLatin1String("DisplacementPt")) {
        if (isPyStr(v) && displacementRe().match(v.toString()).hasMatch())
            return v.toString();
        invalid(sp, v);
    }
    if (cls == QLatin1String("RotateInterval")) {
        // backward compatibility: False -> '0', True -> '90'
        QVariant val = v;
        if (isPyBool(v))
            val = v.toBool() ? QStringLiteral("90") : QStringLiteral("0");
        if (pyContains(sp.choices, val))
            return val;
        invalid(sp, v, QStringLiteral("not one of the allowed choices"));
    }
    if (isChoiceClass(cls)) {
        if (pyContains(sp.choices, v)) // Python `val in vallist`
            return v;
        invalid(sp, v, QStringLiteral("not one of the allowed choices"));
    }
    if (cls == QLatin1String("Filename") || cls == QLatin1String("ImageFilename") ||
        cls == QLatin1String("SVGFilename")) {
        if (!isPyStr(v))
            invalid(sp, v);
        // Veusz converts backslashes on Windows only; Feusz always does,
        // so documents behave the same on every platform.
        return v.toString().replace(QLatin1Char('\\'), QLatin1Char('/'));
    }
    if (isStrClass(cls)) {
        if (isPyStr(v))
            return v;
        invalid(sp, v);
    }
    if (cls == QLatin1String("Datasets") || cls == QLatin1String("Strings") ||
        cls == QLatin1String("BindingTargets"))
        return stringTuple(sp, v);
    if (cls == QLatin1String("FloatList")) {
        QVariantList items;
        if (!pySequence(v, &items))
            invalid(sp, v);
        QVariantList out;
        for (const QVariant& i : items) {
            if (const std::optional<double> d = listDate(sp, i)) {
                out << *d;
                continue;
            }
            if (!(isPyInt(i) || isPyFloat(i))) // type(i) in (float, int)
                invalid(sp, v);
            out << i.toDouble();
        }
        return out;
    }
    if (cls == QLatin1String("FloatDict")) {
        if (v.metaType().id() != QMetaType::QVariantMap)
            invalid(sp, v);
        const QVariantMap m = v.toMap();
        for (const QVariant& i : m)
            if (!(isPyInt(i) || isPyFloat(i)))
                invalid(sp, v);
        return m;
    }
    if (cls == QLatin1String("DatasetExtended")) {
        if (isPyStr(v))
            return v;
        if (sp.dimensions == 1) {
            if (isPyInt(v) || isPyFloat(v) || isPyBool(v))
                return QVariantList{v}; // [val], type kept
            QVariantList items;
            if (pySequence(v, &items)) {
                QVariantList out;
                bool ok = true;
                for (const QVariant& i : items) {
                    const std::optional<double> f = pyFloat(i);
                    if (!f) {
                        ok = false;
                        break;
                    }
                    out << *f;
                }
                if (ok)
                    return out;
            }
        }
        invalid(sp, v);
    }
    if (cls == QLatin1String("LineSet")) {
        // [(style, width, color, hide), ...]
        QVariantList lines;
        if (!pySequence(v, &lines))
            invalid(sp, v);
        const QVariantList styles = choicesOfClass(QStringLiteral("LineStyle"));
        for (const QVariant& line : lines) {
            QVariantList f;
            if (!pySequence(line, &f) || f.size() != 4)
                invalid(sp, v);
            if (!isPyStr(f[2]) || !isDistanceText(f[1]) || !pyContains(styles, f[0]) ||
                !(isPyInt(f[3]) || isPyBool(f[3])))
                invalid(sp, v);
        }
        return v;
    }
    if (cls == QLatin1String("FillSet")) {
        // [(style, color, hide[, 7 hatching options]), ...]
        QVariantList fills;
        if (!pySequence(v, &fills))
            invalid(sp, v);
        const QVariantList styles = choicesOfClass(QStringLiteral("FillStyleExtended"));
        for (const QVariant& fill : fills) {
            QVariantList f;
            if (!pySequence(fill, &f) || f.size() < 3)
                invalid(sp, v);
            if (!isPyStr(f[1]) || !pyContains(styles, f[0]) ||
                !(isPyInt(f[2]) || isPyBool(f[2])) || (f.size() != 3 && f.size() != 10))
                invalid(sp, v);
        }
        return v;
    }
    // ChoiceOrMore, Color, AutoRange and other classes accept any value
    // in Veusz (validated at drawing time).
    return v;
}

// --------------------------------------------------------------------------
// UI text conversion

namespace {

QStringList splitList(const QString& text) {
    static const QRegularExpression sep(QStringLiteral("[\\t\\n, ]+"));
    return text.trimmed().split(sep, Qt::SkipEmptyParts);
}

double parseFloat(const SettingSpec& sp, const QString& text) {
    bool ok = false;
    const double f = text.trimmed().toDouble(&ok);
    if (!ok)
        throw Error(QStringLiteral("'%1' is not a number (setting '%2')").arg(text, sp.name));
    return f;
}

QString joinFloats(const QVariantList& items) {
    QStringList parts;
    for (const QVariant& i : items)
        parts << uiFloatToString(i.toDouble());
    return parts.join(QStringLiteral(", "));
}

// Veusz Float.fromUIText(): a number, else (Veusz safeEvalHelper()) the
// text evaluated in the document's context, e.g. a constant defined
// there (Veusz #731, #767: Feusz took numbers only)
double uiFloat(const Setting& setting, const SettingSpec& sp, const QString& text) {
    try {
        return parseFloat(sp, text);
    } catch (const Error&) {
        ExpressionEvaluator* ev = expressionEvaluator();
        const Widget* w = setting.widget();
        const Document* doc = w ? w->document() : nullptr;
        if (!ev || !doc || text.trimmed().isEmpty())
            throw;
        QStringList log;
        Column out;
        try {
            out = ev->evaluateFunction(*doc, text.trimmed(), QStringLiteral("_feusz_unused"),
                                       Column{0.0}, log);
        } catch (const Error&) {
            throw Error(QStringLiteral("'%1' is not a number (setting '%2')").arg(text, sp.name));
        }
        if (out.size() != 1 || !std::isfinite(out[0]))
            throw Error(QStringLiteral("'%1' is not a number (setting '%2')").arg(text, sp.name));
        return out[0];
    }
}

} // namespace

QString Setting::toUIText() const {
    const QVariant v = value();
    const QString& cls = m_spec->cls;
    if (v.metaType().id() == QMetaType::Bool)
        return v.toBool() ? QStringLiteral("True") : QStringLiteral("False");
    if (v.metaType().id() == QMetaType::Double)
        return uiFloatToString(v.toDouble());
    if (v.metaType().id() == QMetaType::QString)
        return v.toString();
    QVariantList items;
    if (pySequence(v, &items)) {
        if (cls == QLatin1String("FloatList") || cls == QLatin1String("DatasetExtended"))
            return joinFloats(items);
        QStringList parts;
        for (const QVariant& i : items)
            parts << i.toString();
        return parts.join(QStringLiteral(", "));
    }
    if (!v.isValid())
        return {};
    if (cls == QLatin1String("FloatDict") && v.metaType().id() == QMetaType::QVariantMap) {
        // Veusz FloatDict.toUIText(): a line "name = value" for each,
        // sorted by name
        const QVariantMap m = v.toMap();
        QStringList lines;
        for (auto it = m.cbegin(); it != m.cend(); ++it)
            lines << it.key() + QStringLiteral(" = ") + uiFloatToString(it.value().toDouble());
        return lines.join(QLatin1Char('\n'));
    }
    if (v.metaType().id() == QMetaType::QVariantMap)
        return pyRepr(v);
    return v.toString();
}

QVariant Setting::fromUIText(const QString& text) const {
    const SettingSpec& sp = *m_spec;
    const QString& cls = sp.cls;
    if (cls == QLatin1String("Bool") || cls == QLatin1String("BoolSwitch")) {
        const QString t = text.trimmed().toLower();
        if (t == QLatin1String("true") || t == QLatin1String("1") || t == QLatin1String("t") ||
            t == QLatin1String("y") || t == QLatin1String("yes"))
            return true;
        if (t == QLatin1String("false") || t == QLatin1String("0") || t == QLatin1String("f") ||
            t == QLatin1String("n") || t == QLatin1String("no"))
            return false;
        throw Error(QStringLiteral("'%1' is not a boolean (setting '%2')").arg(text, sp.name));
    }
    if (cls == QLatin1String("Int") || cls == QLatin1String("IntOrAuto")) {
        if (cls == QLatin1String("IntOrAuto") &&
            text.trimmed().toLower() == QLatin1String("auto"))
            return QStringLiteral("Auto");
        bool ok = false;
        const qlonglong i = text.trimmed().toLongLong(&ok);
        if (!ok)
            throw Error(QStringLiteral("'%1' is not an integer (setting '%2')").arg(text, sp.name));
        return normalize(i);
    }
    if (cls == QLatin1String("Float") || cls == QLatin1String("FloatSlider") ||
        cls == QLatin1String("FloatChoice"))
        return normalize(uiFloat(*this, sp, text));
    if (cls == QLatin1String("FloatOrAuto") || cls == QLatin1String("AxisBound")) {
        if (text.trimmed().toLower() == QLatin1String("auto"))
            return QStringLiteral("Auto");
        if (cls == QLatin1String("AxisBound") && isDateTime(text.trimmed()))
            return normalize(text.trimmed());
        return normalize(uiFloat(*this, sp, text));
    }
    if (cls == QLatin1String("FloatList")) {
        QVariantList out;
        for (const QString& p : splitList(text)) {
            if (const std::optional<double> d = listDate(sp, p.trimmed()))
                out << *d;
            else
                out << parseFloat(sp, p);
        }
        return normalize(out);
    }
    if (cls == QLatin1String("Datasets") || cls == QLatin1String("Strings") ||
        cls == QLatin1String("BindingTargets")) {
        QVariantList out;
        for (const QString& p : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
            out << p.trimmed();
        return normalize(QVariant::fromValue(PyTuple{out}));
    }
    if (cls == QLatin1String("DatasetExtended")) {
        // Veusz setting.py DatasetExtended.fromUIText(): a list of numbers
        // (one number too, so typed positions stay draggable), otherwise
        // a dataset name or expression
        if (sp.dimensions > 1)
            return normalize(text.trimmed());
        QVariantList nums;
        for (const QString& p : splitList(text)) {
            bool ok = false;
            const double f = p.toDouble(&ok);
            if (!ok)
                return normalize(text.trimmed());
            nums << f;
        }
        return normalize(nums);
    }
    if (cls == QLatin1String("FloatDict")) {
        // Veusz FloatDict.fromUIText(): lines of "name = value", blank
        // lines skipped
        QVariantMap out;
        for (const QString& line : text.split(QLatin1Char('\n'))) {
            if (line.trimmed().isEmpty())
                continue;
            const QStringList p = line.trimmed().split(QLatin1Char('='));
            if (p.size() != 2)
                invalid(sp, text);
            out.insert(p[0].trimmed(), parseFloat(sp, p[1]));
        }
        return normalize(out);
    }
    return normalize(text);
}

// --------------------------------------------------------------------------
// Setting

Setting::Setting(const SettingSpec* spec, SettingsGroup* parent, Widget* owner)
    : SettingNode(parent, owner), m_spec(spec) {
    // Veusz newDefault() at a compatibility level also resets the value.
    if ((spec->initialValue || !spec->initialRef.isEmpty()) && !compatOverride()) {
        if (spec->initialValue)
            m_state.value = *spec->initialValue;
        else
            m_state.reference = spec->initialRef;
    }
}

void Setting::setValue(const QVariant& v) {
    SettingState s;
    s.value = normalize(v);
    m_state = std::move(s);
}

void Setting::setReference(const QString& path) {
    if (path.isEmpty())
        throw Error(QStringLiteral("Empty reference for setting '%1'").arg(name()));
    SettingState s;
    s.reference = path;
    m_state = std::move(s);
}

bool Setting::takesExpression() const {
    static const QSet<QString> classes{
        QStringLiteral("Int"),          QStringLiteral("Float"),
        QStringLiteral("FloatSlider"),  QStringLiteral("FloatChoice"),
        QStringLiteral("FloatOrAuto"),  QStringLiteral("AxisBound"),
        QStringLiteral("Distance"),     QStringLiteral("DistancePt"),
        QStringLiteral("DistanceOrAuto"), QStringLiteral("DistancePhysical"),
        QStringLiteral("DisplacementPt"), QStringLiteral("Color"),
        QStringLiteral("Displacement"), QStringLiteral("IntOrAuto"),
        QStringLiteral("Bool"),         QStringLiteral("BoolSwitch"),
        QStringLiteral("ChoiceOrMore"), QStringLiteral("FontFamily"),
        QStringLiteral("Colormap"),     QStringLiteral("Palette"),
        QStringLiteral("FloatList")};
    // (not texts: a label shows values by itself, and may begin with "=")
    return (classes.contains(m_spec->cls) || isChoiceClass(m_spec->cls)) && !m_spec->readonly &&
           !m_spec->isBackwardCompat() && widget();
}

void Setting::setExpression(const QString& expr) {
    if (!takesExpression())
        throw Error(QStringLiteral("Setting '%1' cannot follow an expression: only numbers, "
                                   "distances, colours, switches, choices and lists of numbers can")
                        .arg(name()));
    if (expr.trimmed().isEmpty())
        throw Error(QStringLiteral("Empty expression for setting '%1'").arg(name()));
    SettingState s;
    s.expression = expr.trimmed();
    m_state = std::move(s);
}

// The value for the text an expression gives. Throws feusz::Error.
QVariant Setting::expressionText(const QString& text) const {
    const QString& cls = m_spec->cls;
    if (cls == QLatin1String("Bool") || cls == QLatin1String("BoolSwitch"))
        return fromUIText(text);
    bool number = false;
    const double d = text.toDouble(&number);
    if (number && cls == QLatin1String("Color"))
        throw Error(QStringLiteral("'%1' is a number, not a colour").arg(*m_state.expression));
    if (!isChoiceClass(cls))
        return normalize(text);
    // (a choice may be a number, or the text of one: 45.0 for "45")
    QVariantList tries{text};
    if (number)
        tries << QVariant(d) << uiFloatToString(d);
    for (const QVariant& t : tries)
        if (pyContains(m_spec->choices, t))
            return normalize(t);
    QStringList choices;
    for (const QVariant& c : m_spec->choices.first(std::min<qsizetype>(m_spec->choices.size(), 12)))
        choices << c.toString();
    if (m_spec->choices.size() > choices.size())
        choices << QStringLiteral("...");
    throw Error(QStringLiteral("'%1' is not one of the choices: %2")
                    .arg(text.left(40), choices.join(QStringLiteral(", "))));
}

QVariant Setting::expressionValue(QString* problem) const {
    const Document* doc = widget() ? widget()->document() : nullptr;
    if (!doc)
        return {};
    const QString& cls = m_spec->cls;
    const bool list = cls == QLatin1String("FloatList");
    const bool texts = isChoiceClass(cls) || cls == QLatin1String("Color") ||
                       cls == QLatin1String("ChoiceOrMore") || cls == QLatin1String("FontFamily") ||
                       cls == QLatin1String("Colormap") || cls == QLatin1String("Palette");
    auto value = doc->expressionValue(*m_state.expression, list    ? ExpressionWant::List
                                                           : texts ? ExpressionWant::Text
                                                                   : ExpressionWant::Number);
    if (!value->ok) {
        *problem = value->problem();
        // ("'2cm' if wide else '1cm'", "'Auto' if n > 3 else 5")
        if (list || texts)
            return {};
        value = doc->expressionValue(*m_state.expression, ExpressionWant::Text);
        if (!value->ok)
            return {};
        try {
            const QVariant v = expressionText(value->text);
            problem->clear();
            return v;
        } catch (const Error&) {
            return {};
        }
    }
    try {
        if (list) {
            // (each is a tick or a line to draw)
            constexpr qsizetype kMost = 10000;
            if (value->items.size() > kMost)
                throw Error(QStringLiteral("'%1' gives %2 values: %3 at most")
                                .arg(*m_state.expression)
                                .arg(value->items.size())
                                .arg(kMost));
            // (a text variable: as typed, "1, 2, 5")
            if (bool ok = false; value->items.size() == 1 && (value->items[0].toDouble(&ok), !ok))
                return fromUIText(value->items[0]);
            QVariantList out;
            for (const QString& i : value->items) {
                bool ok = false;
                const double d = i.toDouble(&ok);
                if (ok && !std::isfinite(d))
                    continue; // (a gap in a dataset)
                out << (ok ? QVariant(d) : QVariant(i));
            }
            return normalize(out);
        }
        // ("red", "2cm")
        if (texts || !value->text.isEmpty())
            return expressionText(value->text);
        if (!std::isfinite(value->number))
            throw Error(QStringLiteral("'%1' is not a number").arg(*m_state.expression));
        if (cls == QLatin1String("Bool") || cls == QLatin1String("BoolSwitch"))
            return value->number != 0;
        if (cls.startsWith(QLatin1String("Int"))) {
            if (std::abs(value->number) > 2e9)
                throw Error(QStringLiteral("'%1' is too large").arg(*m_state.expression));
            return normalize(qlonglong(std::llround(value->number)));
        }
        // (a distance: in points)
        if (cls.startsWith(QLatin1String("Dis")))
            return normalize(uiFloatToString(value->number) + QStringLiteral("pt"));
        return normalize(value->number);
    } catch (const Error& e) {
        *problem = e.message();
        return {};
    }
}

QString Setting::expressionProblem() const {
    QString why;
    if (m_state.expression)
        expressionValue(&why);
    return why;
}

QString Setting::editText() const {
    return m_state.expression ? QStringLiteral("= ") + *m_state.expression : toUIText();
}

void Setting::resetToDefault() { m_state = {}; }

QString Setting::stylesheetPath() const {
    if (m_spec->hidden || m_spec->isBackwardCompat() || !widget())
        return {};
    return QStringLiteral("/StyleSheet/%1/%2").arg(widget()->typeName(), relativePath());
}

const Setting* Setting::stylesheetSetting() const {
    const QString sspath = stylesheetPath();
    if (sspath.isEmpty() || !widget()->document())
        return nullptr;
    const Setting* ss = widget()->document()->findSetting(sspath);
    return ss == this ? nullptr : ss;
}

DefaultSpec Setting::effectiveDefault() const {
    if (const DefaultSpec* c = compatOverride())
        return *c;
    return {m_spec->defaultValue, m_spec->defaultRef};
}

const DefaultSpec* Setting::compatOverride() const {
    const Widget* w = widget();
    const Document* doc = w ? w->document() : nullptr;
    const int level = doc ? doc->compatLevel() : 0;
    if (level <= 0)
        return nullptr;
    // Veusz applies addSettingsCompatLevel() to widgets and to the
    // stylesheet copies of each widget type's settings.
    QString type = w->typeName();
    QString rel = relativePath();
    if (w->isRoot() && rel.startsWith(QLatin1String("StyleSheet/"))) {
        const QStringList parts = rel.split(QLatin1Char('/'));
        if (parts.size() < 3)
            return nullptr;
        type = parts[1];
        rel = parts.mid(2).join(QLatin1Char('/'));
    }
    const WidgetTypeSpec* t = doc->spec().widgetType(type);
    return t ? t->compatDefault(rel, level) : nullptr;
}

namespace {

// Veusz Reference.resolve() (veusz/setting/reference.py). The walk starts
// at the group containing `from` (or the root widget for absolute paths);
// ".." moves to the parent node, names look up child widgets before
// settings when at a widget. Returns nullptr if the path does not end at
// a setting.
const Setting* walkReference(const Setting* from, const QString& ref) {
    const Widget* widget = nullptr;
    const SettingsGroup* group = from->parentGroup();
    const Setting* setting = nullptr;
    QStringList parts = ref.split(QLatin1Char('/'));
    if (!parts.isEmpty() && parts.front().isEmpty()) {
        widget = from->widget();
        if (!widget)
            return nullptr;
        while (widget->parent())
            widget = widget->parent();
        group = nullptr;
        parts.removeFirst();
    }
    for (const QString& p : parts) {
        if (p.isEmpty())
            continue;
        if (p == QLatin1String("..")) {
            if (setting) {
                group = setting->parentGroup();
                setting = nullptr;
            } else if (group) {
                if (group->parentGroup()) {
                    group = group->parentGroup();
                } else if (group->widget()) {
                    widget = group->widget();
                    group = nullptr;
                }
            } else if (widget && widget->parent()) {
                widget = widget->parent();
            }
            continue;
        }
        if (setting)
            return nullptr; // a setting has no children
        SettingNode* node = nullptr;
        if (widget) {
            if (const Widget* c = widget->child(p)) {
                widget = c;
                continue;
            }
            node = widget->settings().child(p);
        } else if (group) {
            node = group->child(p);
        }
        if (!node)
            return nullptr;
        widget = nullptr;
        if (node->isGroup()) {
            group = static_cast<SettingsGroup*>(node);
        } else {
            group = nullptr;
            setting = static_cast<Setting*>(node);
        }
    }
    return setting;
}

constexpr int kMaxReferenceDepth = 32;

} // namespace

const Setting* Setting::followReference(const QString& ref) const {
    return walkReference(this, ref);
}

Setting* Setting::forwardTarget() const {
    if (!m_spec->isBackwardCompat())
        return nullptr;
    return const_cast<Setting*>(walkReference(this, m_spec->forward));
}

QVariant Setting::translateForward(const QVariant& v) const {
    if (m_spec->translate.isEmpty())
        return v;
    for (const auto& [from, to] : m_spec->translate)
        if (pyEqual(from, v))
            return to;
    throw Error(QStringLiteral("Invalid value %1 for setting '%2'").arg(pyRepr(v), name()));
}

QVariant Setting::value() const { return resolve(0); }

bool Setting::isDefault() const {
    // Veusz Setting.isDefault(); after linkToStylesheet() the default of
    // a linked setting is the stylesheet Reference(Multiple).
    if (const Setting* fwd = forwardTarget())
        return fwd->isDefault();
    if (m_state.expression)
        return false;
    if (!m_state.value && !m_state.reference)
        return true;
    const DefaultSpec def = effectiveDefault();
    if (stylesheetSetting()) {
        // default is a reference: only an identical single reference matches
        const bool multiple = def.ref.startsWith(QLatin1String(".."));
        return m_state.reference && !multiple && *m_state.reference == stylesheetPath();
    }
    if (!def.ref.isEmpty())
        return m_state.reference && *m_state.reference == def.ref;
    return m_state.value && pyEqual(*m_state.value, def.value);
}

QVariant Setting::resolve(int depth) const {
    if (depth > kMaxReferenceDepth)
        throw Error(QStringLiteral("Reference loop at setting %1").arg(path()));

    if (const Setting* fwd = forwardTarget())
        return fwd->resolve(depth + 1);
    if (m_state.value)
        return *m_state.value;
    if (m_state.reference) {
        const Setting* target = walkReference(this, *m_state.reference);
        if (!target)
            throw Error(QStringLiteral("Cannot resolve reference '%1' of setting %2")
                            .arg(*m_state.reference, path()));
        return target->resolve(depth + 1);
    }

    if (m_state.expression) {
        QString why;
        if (const QVariant v = expressionValue(&why); v.isValid())
            return v;
        // (said where evaluations are; not an old value, but the default)
        EvaluationProblems::add(QStringLiteral("Setting '%1': %2").arg(path(), why));
    }

    const DefaultSpec def = effectiveDefault();
    if (const Setting* ss = stylesheetSetting()) {
        // Veusz links a relative default reference together with the
        // stylesheet as ReferenceMultiple([stylesheet, ref]): the right-
        // most target wins if it is not at its own default.
        if (def.ref.startsWith(QLatin1String(".."))) {
            const Setting* t = walkReference(this, def.ref);
            if (t && t != this && !t->isDefault())
                return t->resolve(depth + 1);
        }
        return ss->resolve(depth + 1);
    }
    if (!def.ref.isEmpty()) {
        const Setting* target = walkReference(this, def.ref);
        if (!target || target == this)
            throw Error(QStringLiteral("Cannot resolve default reference '%1' of setting %2")
                            .arg(def.ref, path()));
        return target->resolve(depth + 1);
    }
    // Veusz stores the default through normalize() (e.g. int -> float)
    try {
        return normalize(def.value);
    } catch (const Error&) {
        return def.value;
    }
}

// --------------------------------------------------------------------------
// SettingsGroup

SettingsGroup::SettingsGroup(const SpecNode* spec, SettingsGroup* parent, Widget* owner)
    : SettingNode(parent, owner), m_spec(spec) {
    m_children.reserve(spec->children.size());
    for (const SpecNode& c : spec->children) {
        if (c.isGroup)
            m_children.push_back(std::make_unique<SettingsGroup>(&c, this, owner));
        else
            m_children.push_back(std::make_unique<Setting>(&c.setting, this, owner));
    }
}

SettingNode* SettingsGroup::child(const QString& name) const {
    for (const auto& c : m_children)
        if (c->name() == name)
            return c.get();
    return nullptr;
}

Setting* SettingsGroup::setting(const QString& name) const {
    SettingNode* n = child(name);
    return (n && !n->isGroup()) ? static_cast<Setting*>(n) : nullptr;
}

SettingsGroup* SettingsGroup::group(const QString& name) const {
    SettingNode* n = child(name);
    return (n && n->isGroup()) ? static_cast<SettingsGroup*>(n) : nullptr;
}

Setting* SettingsGroup::findSetting(const QString& relpath) const {
    const QStringList parts = relpath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return nullptr;
    const SettingsGroup* g = this;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        g = g->group(parts[i]);
        if (!g)
            return nullptr;
    }
    return g->setting(parts.back());
}

} // namespace feusz
