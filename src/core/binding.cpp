// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/binding.h"

#include "core/dataset.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QCoreApplication>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace feusz::binding {

namespace {

QString tr(const char* text) {
    return QCoreApplication::translate("Binding", text);
}

QString settingText(const Widget& w, const QString& name) {
    const Setting* s = w.settings().setting(name);
    return s ? s->value().toString() : QString();
}

QStringList stringItems(const QVariant& v) {
    QVariantList items;
    QStringList out;
    if (pySequence(v, &items))
        for (const QVariant& i : items)
            out << i.toString();
    return out;
}

bool mayHoldBinding(const Widget& w) {
    const QString t = w.typeName();
    return t == QLatin1String("page") || t == QLatin1String("graph") ||
           t == QLatin1String("grid");
}

bool isAncestor(const Widget* a, const Widget* w) {
    for (; w; w = w->parent())
        if (w == a)
            return true;
    return false;
}

// The values each target gets (nullopt: keeps its own)
std::vector<std::optional<QString>> wanted(const Document& doc, const Widget& b, size_t count) {
    const QStringList vals = values(doc, b);
    const bool cycle = settingText(b, QStringLiteral("onShort")) == QLatin1String("cycle");
    std::vector<std::optional<QString>> out(count);
    for (size_t i = 0; i < count; ++i)
        if (i < size_t(vals.size()))
            out[i] = vals[qsizetype(i)];
        else if (cycle && !vals.isEmpty())
            out[i] = vals[qsizetype(i % size_t(vals.size()))];
    return out;
}

} // namespace

bool isBinding(const Widget& w) {
    return w.typeName() == kType;
}

std::vector<const Widget*> bindings(const Document& doc) {
    std::vector<const Widget*> out;
    std::function<void(const Widget&)> walk = [&](const Widget& w) {
        if (isBinding(w))
            out.push_back(&w);
        for (const auto& c : w.children())
            walk(*c);
    };
    walk(*doc.root());
    return out;
}

QStringList targetPaths(const Widget& b) {
    const Setting* s = b.settings().setting(QStringLiteral("targets"));
    return s ? stringItems(s->value()) : QStringList();
}

std::vector<Setting*> targets(const Document& doc, const Widget& b) {
    std::vector<Setting*> out;
    for (const QString& p : targetPaths(b)) {
        Setting* s = nullptr;
        try {
            s = doc.resolveSetting(&b, p.trimmed());
        } catch (const Error&) {
        }
        out.push_back(s);
    }
    return out;
}

namespace {

// The items of a list "a, b, 'c, d'": split at the commas outside quotes
// and brackets; `split` is set if there was such a comma
QStringList topLevelItems(const QString& text, bool* split) {
    QStringList out;
    QString cur;
    int depth = 0;
    QChar quote;
    *split = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (!quote.isNull()) {
            cur += c;
            if (c == QLatin1Char('\\') && i + 1 < text.size()) {
                cur += text[++i]; // (a quote after it is one of the text)
                continue;
            }
            if (c == quote)
                quote = QChar();
            continue;
        }
        if (c == QLatin1Char('\'') || c == QLatin1Char('"'))
            quote = c;
        else if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{'))
            ++depth;
        else if ((c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) &&
                 depth > 0)
            --depth;
        else if (c == QLatin1Char(',') && depth == 0) {
            *split = true;
            out << cur.trimmed();
            cur.clear();
            continue;
        }
        cur += c;
    }
    out << cur.trimmed();
    return out;
}

// A text in quotes, 'red' or "red": the text inside, where a quote or a
// backslash may have a backslash before it (any other backslash is one)
std::optional<QString> quoted(const QString& t) {
    if (t.size() < 2 || (t.front() != QLatin1Char('\'') && t.front() != QLatin1Char('"')))
        return std::nullopt;
    QString out;
    for (qsizetype i = 1; i < t.size(); ++i) {
        if (t[i] == t.front())
            return i + 1 == t.size() ? std::optional<QString>(out) : std::nullopt;
        if (t[i] == QLatin1Char('\\') && i + 1 < t.size() &&
            (t[i + 1] == QLatin1Char('\\') || t[i + 1] == QLatin1Char('\'') ||
             t[i + 1] == QLatin1Char('"')))
            ++i;
        out += t[i];
    }
    return std::nullopt;
}

QStringList datasetValues(const Dataset& d, bool* ok) {
    QStringList out;
    *ok = true;
    if (const auto* t = dynamic_cast<const DatasetText*>(&d))
        out = t->data();
    else if (const auto* dt = dynamic_cast<const DatasetDateTime*>(&d))
        for (double v : dt->data())
            out << dateFloatToString(v);
    else if (const auto* d1 = dynamic_cast<const Dataset1D*>(&d))
        for (double v : d1->data())
            out << uiFloatToString(v);
    else
        *ok = false;
    return out;
}

} // namespace

ValuesReading readValues(const Document& doc, const Widget& b) {
    // (one field, as X data: a dataset's name, a list, one number or text,
    // or an expression)
    ValuesReading r;
    const Setting* vs = b.settings().setting(QStringLiteral("values"));
    const QString text = vs ? vs->value().toString().trimmed() : QString();
    if (text.isEmpty()) {
        r.problem = tr("No values given");
        return r;
    }
    const SettingWidgetScope scope(vs);
    // a dataset's name
    if (doc.scopedDataset(text)) {
        r.kind = ValuesKind::Dataset;
        const auto d = doc.scopedEvaluated(text);
        bool ok = false;
        if (d)
            r.values = datasetValues(*d, &ok);
        if (!d)
            r.problem = tr("The values of dataset '%1' cannot be computed").arg(text);
        else if (!ok)
            r.problem = tr("Dataset '%1' is not one-dimensional").arg(text);
        return r;
    }
    // a list (quoted items texts as they are)
    bool split = false;
    const QStringList items = topLevelItems(text, &split);
    if (split) {
        r.kind = ValuesKind::List;
        for (const QString& i : items)
            if (!i.isEmpty())
                r.values << quoted(i).value_or(i);
        return r;
    }
    if (const auto q = quoted(text)) {
        r.kind = ValuesKind::Text;
        r.values << *q;
        return r;
    }
    bool number = false;
    text.toDouble(&number);
    if (number || isIdentifier(text)) {
        // (a name that is no dataset: a text, such as a colour)
        r.kind = number ? ValuesKind::Number : ValuesKind::Text;
        r.values << text;
        return r;
    }
    // an expression: numbers, else texts; a text if it is none
    if (ExpressionEvaluator* ev = expressionEvaluator()) {
        QStringList log;
        if (const auto d1 = evaluateDataset1D(doc, text, log)) {
            r.kind = ValuesKind::Expression;
            for (double v : d1->data())
                r.values << uiFloatToString(v);
            return r;
        }
        try {
            r.values = ev->evaluateTexts(doc, text);
            r.kind = ValuesKind::Expression;
            if (r.values.isEmpty())
                r.problem = tr("The expression gives no values");
            return r;
        } catch (const Error& e) {
            // (not an expression: a text, unless it looks like one)
            if (text.contains(QLatin1Char('(')) || text.contains(QLatin1Char('['))) {
                r.kind = ValuesKind::Expression;
                r.problem = tr("The expression cannot be evaluated: %1").arg(e.message());
                return r;
            }
        }
    } else if (text.contains(QLatin1Char('(')) || text.contains(QLatin1Char('['))) {
        r.kind = ValuesKind::Expression;
        r.problem = tr("Expressions need Python");
        return r;
    }
    r.kind = ValuesKind::Text;
    r.values << text;
    return r;
}

QString describe(const ValuesReading& r) {
    switch (r.kind) {
    case ValuesKind::None:
        return {};
    case ValuesKind::Dataset:
        return QCoreApplication::translate("Binding", "dataset: %n value(s)", nullptr, int(r.values.size()));
    case ValuesKind::List:
        return QCoreApplication::translate("Binding", "list: %n value(s)", nullptr, int(r.values.size()));
    case ValuesKind::Number:
        return tr("a number");
    case ValuesKind::Text:
        return tr("a text");
    case ValuesKind::Expression:
        return QCoreApplication::translate("Binding", "expression: %n value(s)", nullptr, int(r.values.size()));
    }
    return {};
}

QStringList values(const Document& doc, const Widget& b, QString* problem) {
    ValuesReading r = readValues(doc, b);
    if (problem && !r.problem.isEmpty())
        *problem = r.problem;
    return r.problem.isEmpty() ? r.values : QStringList();
}

const Widget* bindingOf(const Document& doc, const Setting& setting) {
    // (as sync(): not one of its own settings, nor by one in a loop)
    for (const Widget* b : bindings(doc))
        if (b != setting.widget())
            for (const Setting* s : targets(doc, *b))
                if (s == &setting && !inLoops(doc).count(b))
                    return b;
    return nullptr;
}

QString pathFrom(const Widget& parent, const Setting& to) {
    const Widget* target = to.widget();
    QString up = QStringLiteral("../");
    const Widget* a = &parent;
    while (a && !isAncestor(a, target)) {
        up += QStringLiteral("../");
        a = a->parent();
    }
    if (!a)
        return to.path();
    QStringList down;
    for (const Widget* w = target; w && w != a; w = w->parent())
        down.prepend(w->name());
    down << to.relativePath();
    return up + down.join(QLatin1Char('/'));
}

Widget* placeFor(const Document& doc, const std::vector<const Setting*>& settings) {
    if (settings.empty())
        return nullptr;
    const Widget* common = settings.front()->widget();
    for (const Setting* s : settings)
        while (common && !isAncestor(common, s->widget()))
            common = common->parent();
    for (const Widget* w = common; w; w = w->parent())
        if (mayHoldBinding(*w))
            return const_cast<Widget*>(w);
    // (across pages: in the first one's page)
    for (const Widget* w = settings.front()->widget(); w; w = w->parent())
        if (w->typeName() == QLatin1String("page"))
            return const_cast<Widget*>(w);
    (void)doc;
    return nullptr;
}

QVariant convertedValue(const Setting& target, const QString& text) {
    if (target.spec().cls == QLatin1String("Bool") ||
        target.spec().cls == QLatin1String("BoolSwitch")) {
        bool ok = false;
        const double v = text.trimmed().toDouble(&ok);
        if (ok)
            return target.normalize(v != 0);
    }
    return target.fromUIText(text);
}

std::set<const Widget*> inLoops(const Document& doc) {
    // (b depends on the bindings that set b's own settings)
    const std::vector<const Widget*> all = bindings(doc);
    std::map<const Widget*, std::set<const Widget*>> setters;
    for (const Widget* b : all)
        for (const Setting* s : targets(doc, *b))
            if (s && isBinding(*s->widget()) && s->widget() != b)
                setters[s->widget()].insert(b);
    std::set<const Widget*> out;
    for (const Widget* b : all) {
        // b in a loop: b reached from itself
        std::set<const Widget*> seen;
        std::vector<const Widget*> todo(setters[b].begin(), setters[b].end());
        while (!todo.empty()) {
            const Widget* w = todo.back();
            todo.pop_back();
            if (w == b) {
                out.insert(b);
                break;
            }
            if (seen.insert(w).second)
                for (const Widget* s : setters[w])
                    todo.push_back(s);
        }
    }
    return out;
}

QStringList problems(const Document& doc, const Widget& b) {
    QStringList out;
    if (inLoops(doc).count(&b))
        out << tr("It sets, through other bindings, the settings it takes its values from: "
                  "it sets nothing");
    QString why;
    const QStringList vals = values(doc, b, &why);
    if (!why.isEmpty())
        out << why;
    const QStringList paths = targetPaths(b);
    const std::vector<Setting*> tg = targets(doc, b);
    // the settings earlier bindings set
    std::set<const Setting*> earlier;
    for (const Widget* o : bindings(doc)) {
        if (o == &b)
            break;
        for (const Setting* s : targets(doc, *o))
            earlier.insert(s);
    }
    const auto want = wanted(doc, b, tg.size());
    for (size_t i = 0; i < tg.size(); ++i) {
        const QString p = paths[qsizetype(i)];
        if (!tg[i]) {
            out << tr("Target %1 (%2) is not found").arg(i + 1).arg(p);
            continue;
        }
        if (tg[i]->widget() == &b) {
            out << tr("Target %1 (%2) is a setting of this binding").arg(i + 1).arg(p);
            continue;
        }
        if (earlier.count(tg[i])) {
            out << tr("Target %1 (%2) is set by another binding").arg(i + 1).arg(p);
            continue;
        }
        if (want[i]) {
            try {
                convertedValue(*tg[i], *want[i]);
            } catch (const Error& e) {
                out << tr("Target %1 (%2) cannot take '%3': %4")
                           .arg(i + 1)
                           .arg(p, *want[i], e.message());
            }
        }
    }
    if (why.isEmpty() && size_t(vals.size()) < tg.size() &&
        settingText(b, QStringLiteral("onShort")) != QLatin1String("cycle"))
        out << tr("%1 values for %2 targets: the others keep their own")
                   .arg(vals.size())
                   .arg(tg.size());
    return out;
}

std::unique_ptr<Operation> sync(Document& doc) {
    const std::vector<const Widget*> all = bindings(doc);
    if (all.empty())
        return nullptr;
    const std::set<const Widget*> loops = inLoops(doc);
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("bind settings"));
    // (a binding of another's settings: settled in a few rounds; a loop
    // stops after as many as there are bindings)
    for (size_t round = 0; round <= all.size(); ++round) {
        bool changed = false;
        std::set<const Setting*> claimed;
        for (const Widget* b : all) {
            if (loops.count(b))
                continue;
            const std::vector<Setting*> tg = targets(doc, *b);
            const auto want = wanted(doc, *b, tg.size());
            for (size_t i = 0; i < tg.size(); ++i) {
                Setting* s = tg[i];
                if (!s || s->widget() == b || !claimed.insert(s).second || !want[i])
                    continue;
                QVariant v;
                try {
                    v = convertedValue(*s, *want[i]);
                } catch (const Error&) {
                    continue;
                }
                if (!s->state().reference && s->state().value && pyEqual(*s->state().value, v))
                    continue;
                auto set = OperationSettingSet::value(s->path(), v);
                try {
                    set->apply(doc);
                } catch (const Error&) {
                    continue;
                }
                op->addApplied(std::move(set));
                changed = true;
            }
        }
        if (!changed)
            break;
    }
    if (op->isEmpty())
        return nullptr;
    return op;
}

} // namespace feusz::binding
