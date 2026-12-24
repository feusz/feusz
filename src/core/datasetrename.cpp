// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/datasetrename.h"

#include "core/analysis.h"
#include "core/datapath.h"
#include "core/dataset.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/linkedfile.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/spec.h"
#include "core/widget.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace feusz {

namespace {

// Keep strings and comments intact. A dot between names can have spaces
// on either side. The odd elements of splitBits are these separators.
const QRegularExpression& splitRe() {
    static const QRegularExpression re(
        QStringLiteral(R"re(`[^`]*`|'(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*"|#[^\n]*|\s*\.\s*|[+\-*/()\[\],<>=!|%^~&\s:])re"));
    return re;
}

// (Feusz, dataset hierarchy H1) whether `text` spells canonical `name`
// ("/grp/x" spells "grp/x"); (H3) as read in data scope `scope` ("x"
// in "a" is "a/x")
bool sameName(const QString& text, const QString& name, const QString& scope = {}) {
    if (scope.isEmpty() && (text == name || datapath::canonical(text) == name))
        return true;
    const std::optional<QString> r = datapath::resolve(text, scope);
    return r && *r == name;
}

// (Feusz, dataset hierarchy H3) how `name` is written in data scope
// `scope`: relative to it if in it, else from the top level ("/x")
QString scopedName(const QString& name, const QString& scope) {
    return scope.isEmpty() ? name : datapath::reference(name, scope);
}

bool isString(const QVariant& v) {
    return v.typeId() == QMetaType::QString;
}

bool isPart(const QString& s) {
    return s == QLatin1String("data") || s == QLatin1String("serr") || s == QLatin1String("perr") ||
           s == QLatin1String("nerr");
}

// The bits of `expr` as Veusz re.split() gives them: words and, between
// them, the operators and quoted names (odd indices)
QStringList splitBits(const QString& expr) {
    QStringList bits;
    qsizetype at = 0;
    for (auto it = splitRe().globalMatch(expr); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        bits << expr.mid(at, m.capturedStart() - at) << m.captured();
        at = m.capturedEnd();
    }
    bits << expr.mid(at);
    return bits;
}

bool quoted(const QString& bit) {
    return bit.size() >= 2 && bit.startsWith(QLatin1Char('`')) && bit.endsWith(QLatin1Char('`'));
}

// Veusz substituteDatasets(): the dataset a word names, and its part
// ("" for none)
QString wordName(const QString& bit, QString* part) {
    QStringList bitbits = bit.split(QLatin1Char('_'));
    part->clear();
    if (bitbits.size() > 1 && isPart(bitbits.last()))
        *part = bitbits.takeLast();
    return bitbits.join(QLatin1Char('_'));
}

// Veusz evalDatasetExpression(): the whole text a dataset name, or else
// an expression of datasets
bool namesDataset(const Document& doc, const QString& text, const QString& name, bool whole,
                  const QString& scope = {}) {
    if (whole) {
        if (sameName(text, name, scope))
            return true;
        // A literal dataset called "run.x" takes precedence over an expression.
        const auto key = datapath::resolve(text, scope);
        if (key && doc.datasets().count(*key))
            return false;
    }
    return expressionNamesDataset(text, name, scope, &doc);
}

QString renamed(const Document& doc, const QString& text, const QString& from, const QString& to,
                bool whole, bool* ok, const QString& scope = {}) {
    if (whole && sameName(text, from, scope))
        return scopedName(to, scope);
    return renameDatasetInExpression(text, from, to, ok, scope, &doc);
}

bool isDatasetSetting(const QString& cls) {
    return cls == QLatin1String("Dataset") || cls == QLatin1String("DatasetExtended") ||
           cls == QLatin1String("DatasetOrStr") || cls == QLatin1String("Datasets") ||
           cls == QLatin1String("BindingValues");
}

// Each setting that holds dataset names, with the setting whose value it
// uses (itself, or the style sheet's it follows)
void forEachDatasetSetting(const Document& doc,
                           const std::function<void(const Setting&, const Setting&)>& fn) {
    std::function<void(const SettingsGroup&)> group = [&](const SettingsGroup& g) {
        for (const auto& node : g.children()) {
            if (node->isGroup()) {
                group(*static_cast<const SettingsGroup*>(node.get()));
                continue;
            }
            const auto& s = *static_cast<const Setting*>(node.get());
            if (!isDatasetSetting(s.spec().cls) || s.spec().isBackwardCompat() ||
                s.state().reference)
                continue;
            const bool styleSheet = s.path().startsWith(QLatin1String("/StyleSheet/"));
            if (s.state().value) {
                fn(s, s);
            } else if (!styleSheet) {
                // a default: the style sheet's if it is set, else its own
                const Setting* ss = s.stylesheetSetting();
                fn(s, ss && ss->state().value ? *ss : s);
            }
        }
    };
    std::function<void(const Widget&)> widget = [&](const Widget& w) {
        group(w.settings());
        for (const auto& c : w.children())
            widget(*c);
    };
    if (doc.root())
        widget(*doc.root());
}

// Whether setting value `v` (of class `cls`) refers to dataset `name`
bool settingNames(const Document& doc, const QString& cls, const QVariant& v, const QString& name,
                  const QString& scope) {
    if (cls == QLatin1String("Datasets")) {
        QVariantList items;
        if (!pySequence(v, &items))
            return false;
        for (const QVariant& i : items)
            if (sameName(i.toString(), name, scope))
                return true;
        return false;
    }
    if (!isString(v))
        return false;
    // Veusz DatasetOrStr and Dataset getData(): the name only
    if (cls == QLatin1String("DatasetOrStr") || cls == QLatin1String("Dataset"))
        return sameName(v.toString(), name, scope);
    return namesDataset(doc, v.toString(), name, true, scope);
}

// `v` with `from` renamed `to`; `ok` false if it cannot be written
QVariant settingRenamed(const Document& doc, const QString& cls, const QVariant& v, const QString& from,
                        const QString& to, bool* ok, const QString& scope) {
    const QString written = scopedName(to, scope);
    if (cls == QLatin1String("Datasets")) {
        QVariantList items;
        pySequence(v, &items);
        for (QVariant& i : items)
            if (sameName(i.toString(), from, scope))
                i = written;
        if (v.metaType() == QMetaType::fromType<PyTuple>())
            return QVariant::fromValue(PyTuple{items});
        return items;
    }
    if (cls == QLatin1String("DatasetOrStr") || cls == QLatin1String("Dataset"))
        return written;
    return renamed(doc, v.toString(), from, to, true, ok, scope);
}

// (Feusz, dataset hierarchy H3) the data scope setting `s` is read in:
// its widget's
QString settingScope(const Setting& s) {
    return s.widget() ? effectiveDataScope(*s.widget()) : QString();
}

// Whether `name` is a part or an old definition: named in expressions, but
// no dataset
bool isDefinition(const Document& doc, const QString& name) {
    const auto& list = doc.customs(CustomKind::Definition);
    return std::any_of(list.begin(), list.end(),
                       [&](const auto& d) { return definitionName(d.first) == name; });
}
bool isPartName(const Document& doc, const QString& name) {
    return doc.part(name) || isDefinition(doc, name);
}

// The arguments of an old definition's name ("f(x, a=1)")
QStringList definitionArguments(const QString& name) {
    QStringList out;
    if (!name.contains(QLatin1Char('(')))
        return out;
    for (const QString& a : name.section(QLatin1Char('('), 1).section(QLatin1Char(')'), 0, 0)
                                .split(QLatin1Char(','), Qt::SkipEmptyParts))
        out << a.section(QLatin1Char('='), 0, 0).trimmed();
    return out;
}

// Whether old definition `d` uses `name` (a definition, the only names it
// can use)
bool definitionNames(const std::pair<QString, QVariant>& d, const QString& name) {
    return !definitionArguments(d.first).contains(name) &&
           expressionNamesDataset(d.second.toString(), name);
}

// The settings whose texts can name parts: labels ("%{{ a }}%"), the
// functions plotted and those that follow an expression (which can name
// datasets too); fn(setting, its text, whether it is a label)
void forEachPartSetting(const Document& doc,
                        const std::function<void(const Setting&, const QString&, bool)>& fn) {
    const std::function<void(const SettingsGroup&)> group = [&](const SettingsGroup& g) {
        g.forEachSetting([&](const Setting* s) {
            if (s->state().expression)
                return fn(*s, *s->state().expression, false);
            if (s->spec().isBackwardCompat() || !s->state().value || s->state().reference ||
                !isString(*s->state().value))
                return;
            const QString text = s->state().value->toString();
            if (isFunctionSetting(*s))
                fn(*s, text, false);
            else if (text.contains(QLatin1String("%{{")))
                fn(*s, text, true);
        });
    };
    const std::function<void(const Widget&)> widget = [&](const Widget& w) {
        group(w.settings());
        for (const auto& c : w.children())
            widget(*c);
    };
    if (doc.root())
        widget(*doc.root());
}

// Whether the text of a setting forEachPartSetting() gives names `name`
bool partSettingNames(const Document& doc, const Setting& s, const QString& text, bool label,
                      const QString& name) {
    if (s.state().expression)
        return expressionNamesDataset(text, name, {}, &doc);
    if (!label)
        return !functionSettingNames(s).contains(name.section(datapath::kSeparator, 0, 0)) &&
               expressionNamesDataset(text, name, {}, &doc);
    bool found = false;
    changedLabel(text, [&](const QString& expr) {
        found = found || expressionNamesDataset(expr, name, {}, &doc);
        return expr;
    });
    return found;
}

QString partTextRenamed(const Document& doc, const QString& text, bool label, const QString& from,
                        const QString& to, bool* ok) {
    const auto one = [&](const QString& expr) {
        return renameDatasetInExpression(expr, from, to, ok, {}, &doc);
    };
    return label ? changedLabel(text, one) : one(text);
}

// (`own`: the words with another meaning in it)
bool textNames(const Document& doc, const QString& text, TextKind kind, const QStringList& own,
               const QString& name) {
    if (own.contains(name.section(datapath::kSeparator, 0, 0)))
        return false;
    bool found = false;
    const auto one = [&](const QString& expr) {
        found = found || expressionNamesDataset(expr, name, {}, &doc);
        return expr;
    };
    if (kind == TextKind::Data)
        return namesDataset(doc, text, name, true);
    if (kind == TextKind::Label)
        changedLabel(text, one);
    else
        one(text);
    return found;
}

// ... the scope name `name` is read in: a part at the top level can be
// used in every scope that has no such name
QString scopeFor(const Document& doc, const QString& name, const Setting& s) {
    const QString scope = settingScope(s);
    return !scope.isEmpty() && isPartName(doc, name) && !doc.nameTaken(datapath::joined(scope, name))
               ? QString()
               : scope;
}

QString datasetWhere(const QString& name) {
    return QStringLiteral("dataset ") + name;
}

// The places in a derived dataset that refer to `name`: (what, whole
// name allowed) for each expression; the filter's input list separately
struct DerivedTexts {
    std::vector<std::pair<QString, QString>> texts; // (what, expression)
    std::vector<bool> whole;
};

// (`forPart`: also those that cannot name datasets)
DerivedTexts derivedTexts(const Dataset& ds, bool forPart = false) {
    DerivedTexts out;
    auto add = [&](const char* what, const QString& text, bool whole) {
        if (!text.isEmpty()) {
            out.texts.emplace_back(QLatin1String(what), text);
            out.whole.push_back(whole);
        }
    };
    // Veusz DatasetExpression._evaluatePart(): substituteDatasets() only
    if (const auto* e = dynamic_cast<const DatasetExpression*>(&ds)) {
        add("expression", e->parts().data, false);
        add("symmetric error", e->parts().serr, false);
        add("negative error", e->parts().nerr, false);
        add("positive error", e->parts().perr, false);
    } else if (const auto* e2 = dynamic_cast<const Dataset2DExpression*>(&ds)) {
        // Veusz Dataset2DExpression.evalDataset(): evalDatasetExpression()
        add("expression", e2->expr(), true);
    } else if (const auto* xyz = dynamic_cast<const Dataset2DXYZExpression*>(&ds)) {
        // Veusz Dataset2DXYZExpression.evalDataset(): substituteDatasets()
        add("x expression", xyz->exprX(), false);
        add("y expression", xyz->exprY(), false);
        add("z expression", xyz->exprZ(), false);
    } else if (const auto* hb = dynamic_cast<const DatasetHistoBins*>(&ds)) {
        // Veusz DatasetHistoGenerator.getData(): evalDatasetExpression()
        add("histogram input", hb->params()->expr, true);
    } else if (const auto* hv = dynamic_cast<const DatasetHistoValues*>(&ds)) {
        add("histogram input", hv->params()->expr, true);
    } else if (const auto* f = dynamic_cast<const DatasetFiltered*>(&ds)) {
        // Veusz DatasetFilterGenerator.evaluateFilter()
        add("filter expression", f->params()->expr, true);
    } else if (const auto* xy = dynamic_cast<const Dataset2DXYFunc*>(&ds); xy && forPart) {
        add("function", xy->expr(), false);
    }
    return out;
}

// The dataset `ds` with its expressions renamed (nullptr if it has
// none or they cannot be written)
std::shared_ptr<const Dataset>
derivedRenamed(const Document& doc, const Dataset& ds, const QString& from, const QString& to,
               std::map<const void*, std::shared_ptr<const void>>& shared) {
    bool ok = true;
    if (const auto* e = dynamic_cast<const DatasetExpression*>(&ds)) {
        DatasetExpression::Parts p = e->parts();
        for (QString* t : {&p.data, &p.serr, &p.nerr, &p.perr})
            *t = renamed(doc, *t, from, to, false, &ok);
        return ok ? std::make_shared<DatasetExpression>(p, e->parametric()) : nullptr;
    }
    if (const auto* e2 = dynamic_cast<const Dataset2DExpression*>(&ds)) {
        const QString x = renamed(doc, e2->expr(), from, to, true, &ok);
        return ok ? std::make_shared<Dataset2DExpression>(x) : nullptr;
    }
    if (const auto* xyz = dynamic_cast<const Dataset2DXYZExpression*>(&ds)) {
        const QString x = renamed(doc, xyz->exprX(), from, to, false, &ok);
        const QString y = renamed(doc, xyz->exprY(), from, to, false, &ok);
        const QString z = renamed(doc, xyz->exprZ(), from, to, false, &ok);
        return ok ? std::make_shared<Dataset2DXYZExpression>(x, y, z) : nullptr;
    }
    if (const auto* xy = dynamic_cast<const Dataset2DXYFunc*>(&ds)) {
        const QString x = renamed(doc, xy->expr(), from, to, false, &ok);
        return ok ? std::make_shared<Dataset2DXYFunc>(xy->xstep(), xy->ystep(), x) : nullptr;
    }
    // (histograms and filters share their parameters between outputs,
    // which keep sharing the renamed ones)
    auto histo = [&](const std::shared_ptr<const HistogramParams>& old)
        -> std::shared_ptr<const HistogramParams> {
        auto& p = shared[old.get()];
        if (!p) {
            HistogramParams n = *old;
            n.expr = renamed(doc, n.expr, from, to, true, &ok);
            p = std::make_shared<const HistogramParams>(n);
        }
        return std::static_pointer_cast<const HistogramParams>(p);
    };
    if (const auto* hb = dynamic_cast<const DatasetHistoBins*>(&ds)) {
        auto p = histo(hb->params());
        return ok ? std::make_shared<DatasetHistoBins>(p) : nullptr;
    }
    if (const auto* hv = dynamic_cast<const DatasetHistoValues*>(&ds)) {
        auto p = histo(hv->params());
        return ok ? std::make_shared<DatasetHistoValues>(p) : nullptr;
    }
    if (const auto* f = dynamic_cast<const DatasetFiltered*>(&ds)) {
        auto& p = shared[f->params().get()];
        if (!p) {
            FilterParams n = *f->params();
            n.expr = renamed(doc, n.expr, from, to, true, &ok);
            p = std::make_shared<const FilterParams>(n);
        }
        return ok ? std::make_shared<DatasetFiltered>(
                        std::static_pointer_cast<const FilterParams>(p), f->input(), f->dataType())
                  : nullptr;
    }
    return nullptr;
}

bool variantNames(const QVariant& v, const QString& name) {
    QVariantList items;
    if (isString(v))
        return sameName(v.toString(), name);
    if (pySequence(v, &items)) {
        for (const QVariant& i : items)
            if (variantNames(i, name))
                return true;
    }
    if (v.typeId() == QMetaType::QVariantMap)
        for (const QVariant& i : v.toMap())
            if (variantNames(i, name))
                return true;
    return false;
}

// Whether plugin output `p` stands for a plugin that has `name` in its
// fields, but as one of its outputs
bool pluginNames(const DatasetPluginOutput* p, const QString& name) {
    if (!p || p->index() != 0 || !variantNames(p->call().fields, name))
        return false;
    for (const QString& output : p->call().names)
        if (sameName(output, name))
            return false;
    return true;
}

struct Match {
    qsizetype first, last;
    QString part;
};

// Whether word `i` is the name of an argument, "a" in "f(x, a=1)"
bool argumentName(const QStringList& bits, qsizetype i) {
    QStringList after;
    for (++i; i < bits.size() && after.size() < 2; ++i)
        if (!bits[i].trimmed().isEmpty())
            after << bits[i];
    return !after.isEmpty() && after.first() == QLatin1String("=") &&
           (after.size() < 2 || after.last() != QLatin1String("="));
}

// As driver.py::_folder_dataset: the first dataset ends a chain. Any
// subsequent attributes (e.g. .mean()) are not dataset names.
std::vector<Match> expressionMatches(const QStringList& bits, const QString& name,
                                     const QString& scope, const Document* doc) {
    std::vector<Match> found;
    for (qsizetype i = 0; i < bits.size(); ++i) {
        if (quoted(bits[i])) {
            if (sameName(bits[i].mid(1, bits[i].size() - 2), name, scope))
                found.push_back({i, i, {}});
            continue;
        }
        if (i % 2 || bits[i].isEmpty() || (i && bits[i - 1].trimmed() == QLatin1String(".")))
            continue;
        QString prefix = scope;
        for (qsizetype j = i; ; j += 2) {
            QString part;
            const QString candidate = datapath::joined(prefix, wordName(bits[j], &part));
            if (candidate == name) {
                if (argumentName(bits, j))
                    break;
                found.push_back({i, j, part});
                break;
            }
            if (j + 2 >= bits.size() || bits[j + 1].trimmed() != QLatin1String(".") ||
                (doc && doc->nameTaken(candidate) && !doc->analysis(candidate)) || !isIdentifier(bits[j]) ||
                !isIdentifier(bits[j + 2]))
                break;
            prefix = datapath::joined(prefix, bits[j]);
        }
    }
    return found;
}

bool canWriteDotted(const QString& to, const QString& scope, const Document* doc) {
    QString prefix = scope;
    const auto parts = to.split(QLatin1Char('/'));
    for (qsizetype i = 0; i < parts.size(); ++i) {
        QString part;
        if (!isIdentifier(parts[i]) || wordName(parts[i], &part) != parts[i])
            return false;
        prefix = datapath::joined(prefix, parts[i]);
        if (i + 1 < parts.size() && doc && doc->nameTaken(prefix) && !doc->analysis(prefix))
            return false;
    }
    return true;
}

} // namespace

QStringList datasetExpressions(const Dataset& ds) {
    QStringList out;
    for (const auto& [what, text] : derivedTexts(ds, true).texts)
        out << text;
    return out;
}

bool isFunctionSetting(const Setting& setting) {
    static const QSet<QString> names{QStringLiteral("function"), QStringLiteral("fnx"),
                                     QStringLiteral("fny"), QStringLiteral("fnz"),
                                     QStringLiteral("fncolor")};
    return setting.spec().cls == QLatin1String("Str") && names.contains(setting.name());
}

QStringList functionSettingNames(const Setting& setting) {
    QStringList out{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z"),
                    QStringLiteral("t")};
    const Widget* w = setting.widget();
    if (!w)
        return out;
    if (const Setting* v = w->settings().setting(QStringLiteral("variable")))
        out = QStringList{v->value().toString()};
    if (const Setting* v = w->settings().setting(QStringLiteral("values"));
        v && v->spec().cls == QLatin1String("FloatDict"))
        out += v->value().toMap().keys();
    return out;
}

bool expressionNamesDataset(const QString& expr, const QString& name, const QString& scope,
                            const Document* doc) {
    return !expressionMatches(splitBits(expr), name, scope, doc).empty();
}

QString renameDatasetInExpression(const QString& expr, const QString& fromName,
                                  const QString& toName, bool* ok, const QString& scope,
                                  const Document* doc) {
    QStringList bits = splitBits(expr);
    const QString to = scopedName(toName, scope);
    const bool writable = canWriteDotted(to, scope, doc);
    for (const auto& match : expressionMatches(bits, fromName, scope, doc)) {
        const auto first = match.first;
        if (writable && !quoted(bits[first]) &&
            (first != match.last || !match.part.isEmpty() || isIdentifier(to))) {
            bits[first] = QString(to).replace(QLatin1Char('/'), QLatin1Char('.'));
            if (!match.part.isEmpty())
                bits[first] += QLatin1Char('_') + match.part;
        } else if (match.part.isEmpty()) {
            bits[first] = QLatin1Char('`') + to + QLatin1Char('`');
        } else {
            if (ok)
                *ok = false;
            return expr;
        }
        for (qsizetype k = first + 1; k <= match.last; ++k)
            bits[k].clear();
    }
    return bits.join(QString());
}

std::vector<DatasetReference> datasetReferences(const Document& doc, const QString& name,
                                                const QString& newName) {
    std::vector<DatasetReference> out;
    const QString to = newName.isEmpty() ? QStringLiteral("x") : newName;
    forEachDatasetSetting(doc, [&](const Setting& s, const Setting& owner) {
        const QVariant v = owner.value();
        const QString scope = scopeFor(doc, name, s);
        if (!settingNames(doc, s.spec().cls, v, name, scope))
            return;
        DatasetReference r{s.path(), s.name()};
        bool ok = true;
        settingRenamed(doc, s.spec().cls, v, name, to, &ok, scope);
        if (!ok) {
            r.changeable = false;
            r.why = QStringLiteral("the name would need back-quotes, which cannot have a part");
        }
        out.push_back(r);
    });
    for (const auto& [other, entry] : doc.datasets()) {
        const Dataset& ds = *entry.dataset;
        const DerivedTexts t = derivedTexts(ds, isPartName(doc, name));
        for (size_t i = 0; i < t.texts.size(); ++i) {
            if (!namesDataset(doc, t.texts[i].second, name, t.whole[i]))
                continue;
            DatasetReference r{datasetWhere(other), t.texts[i].first};
            bool ok = true;
            renamed(doc, t.texts[i].second, name, to, t.whole[i], &ok);
            if (!ok) {
                r.changeable = false;
                r.why = QStringLiteral("the name would need back-quotes, which cannot have a part");
            }
            out.push_back(r);
        }
        if (const auto* f = dynamic_cast<const DatasetFiltered*>(&ds); f && sameName(f->input(), name))
            out.push_back({datasetWhere(other), QStringLiteral("filter input"), false,
                           QStringLiteral("the filter names its outputs after its inputs")});
        if (const auto* p = dynamic_cast<const DatasetPluginOutput*>(&ds);
            pluginNames(p, name))
            out.push_back({datasetWhere(other), QStringLiteral("plugin ") + p->call().plugin, false,
                           QStringLiteral("plugin fields are not changed")});
    }
    for (const auto& [other, part] : doc.parts()) {
        if (!madeBy(doc, other).isEmpty())
            continue; // (its operation refers to it)
        Part copy = part;
        forEachPartText(copy, [&](const char* what, QString& text, TextKind kind, const QStringList& own) {
            if (textNames(doc, text, kind, own, name))
                out.push_back({partKind(part) + QLatin1Char(' ') + other, QLatin1String(what)});
        });
    }
    if (isDefinition(doc, name))
        for (const auto& d : doc.customs(CustomKind::Definition))
            if (definitionName(d.first) != name && definitionNames(d, name))
                out.push_back({QStringLiteral("definition ") + definitionName(d.first),
                               QStringLiteral("expression")});
    const bool part = isPartName(doc, name);
    forEachPartSetting(doc, [&](const Setting& s, const QString& text, bool label) {
        if ((part || s.state().expression) && partSettingNames(doc, s, text, label, name))
            out.push_back({s.path(), s.name()});
    });
    for (const QString& st : doc.preservedStatements())
        if (st.contains(name)) {
            out.push_back({QStringLiteral("Python statements"), QString(), false,
                           QStringLiteral("statements kept as written are not changed")});
            break;
        }
    return out;
}

std::set<QString> referencedDatasets(const Document& doc, const QString& under) {
    // (datasetReferences() for each dataset, walking the document once)
    std::set<QString> used;
    std::vector<QString> names;
    for (const auto& [name, entry] : doc.datasets())
        names.push_back(name);
    auto check = [&](const std::function<bool(const QString&)>& refersTo) {
        for (const QString& n : names)
            if (!used.count(n) && refersTo(n))
                used.insert(n);
    };
    const QString prefix = under + QLatin1Char('/');
    forEachDatasetSetting(doc, [&](const Setting& s, const Setting& owner) {
        if (!under.isEmpty() && !s.path().startsWith(prefix))
            return;
        const QVariant v = owner.value();
        const QString scope = settingScope(s);
        check([&](const QString& n) { return settingNames(doc, s.spec().cls, v, n, scope); });
    });
    forEachPartSetting(doc, [&](const Setting& s, const QString& text, bool label) {
        if (s.state().expression && (under.isEmpty() || s.path().startsWith(prefix)))
            check([&](const QString& n) { return partSettingNames(doc, s, text, label, n); });
    });
    if (!under.isEmpty())
        return used; // (only the widgets' settings)
    for (const auto& [other, entry] : doc.datasets()) {
        const Dataset& ds = *entry.dataset;
        const DerivedTexts t = derivedTexts(ds);
        for (size_t i = 0; i < t.texts.size(); ++i)
            check([&](const QString& n) { return namesDataset(doc, t.texts[i].second, n, t.whole[i]); });
        if (const auto* f = dynamic_cast<const DatasetFiltered*>(&ds))
            used.insert(f->input());
        if (const auto* p = dynamic_cast<const DatasetPluginOutput*>(&ds))
            check([&](const QString& n) { return pluginNames(p, n); });
    }
    for (const auto& [other, part] : doc.parts()) {
        Part copy = part;
        forEachPartText(copy, [&](const char*, QString& text, TextKind kind, const QStringList& own) {
            check([&](const QString& n) { return textNames(doc, text, kind, own, n); });
        });
    }
    for (const QString& st : doc.preservedStatements())
        check([&](const QString& n) { return st.contains(n); });
    return used;
}

QString datasetRenameCaveat(const Document& doc, const QString& name) {
    auto it = doc.datasets().find(name);
    if (it == doc.datasets().end())
        return {};
    // FilterDatasets() names its outputs prefix + input + suffix
    if (dynamic_cast<const DatasetFiltered*>(it->second.dataset.get()))
        return QStringLiteral("A filtered dataset gets its name from its input again when the "
                              "document is opened.");
    if (it->second.link && !it->second.link->withRename(name, name + QLatin1Char('_')))
        return QStringLiteral("The file it is linked to gives it its old name again when the "
                              "document is opened.");
    return {};
}

namespace {
void renameInDatasets(const Document& doc, const QString& from, const QString& to,
                      OperationDatasetEntriesSet::Entries& entries);
void renameInParts(const Document& doc, const QString& from, const QString& to,
                   OperationPartsSet::New& parts);
void renameInSettings(const Document& doc, const QString& from, const QString& to,
                      OperationMultiple& op);
void renameOutsideParts(const Document& doc, const QString& from, const QString& to,
                        OperationMultiple& op);
void renameInExpressions(const Document& doc, const QString& from, const QString& to,
                         OperationMultiple& op, bool all = false);

// The manual operations of `doc` that are up to date stay so: names alone
// change (`from`, an operation, is `to` then)
void noteInputs(const Document& doc, OperationMultiple& op, const QString& from = {},
                const QString& to = {}) {
    QStringList fresh;
    for (const auto& [name, part] : doc.parts())
        if (const auto* a = std::get_if<Analysis>(&part);
            a && a->manual && a->results && !doc.outOfDate(name))
            fresh << (name == from ? to : name);
    if (!fresh.isEmpty())
        op.add(std::make_unique<OperationInputsNoted>(fresh));
}
} // namespace

std::unique_ptr<Operation> datasetRenameOperation(const Document& doc, const QString& fromName,
                                                  const QString& toName, bool references) {
    // Veusz validateDatasetName(), and (Feusz) the names of folders
    if (const QString why = datapath::nameProblem(toName); !why.isEmpty())
        throw Error(QStringLiteral("'%1' is not a valid dataset name: %2").arg(toName, why));
    const QString from = doc.datasetKey(fromName);
    const QString to = datapath::canonical(toName);
    auto it = doc.datasets().find(from);
    if (from.isEmpty() || it == doc.datasets().end())
        throw Error(QStringLiteral("No dataset '%1'").arg(fromName));
    if (doc.datasets().count(to))
        throw Error(QStringLiteral("A dataset '%1' already exists").arg(to));
    if (const Part* p = doc.part(to))
        throw Error(QStringLiteral("There is a %1 named '%2' already").arg(partKind(*p), to));

    OperationDatasetEntriesSet::Entries entries;
    DatasetEntry moved = it->second;
    // Veusz OperationDatasetRename: the linked file remembers the rename;
    // the datasets read from the same file share it
    if (moved.link) {
        if (auto link = moved.link->withRename(from, to)) {
            for (const auto& [other, entry] : doc.datasets())
                if (other != from && entry.link == moved.link) {
                    DatasetEntry e = entry;
                    e.link = link;
                    entries[other] = e;
                }
            moved.link = link;
        }
    }
    entries[from] = std::nullopt;
    entries[to] = moved;

    auto op = std::make_unique<OperationMultiple>(QStringLiteral("rename dataset"));
    if (references)
        renameInDatasets(doc, from, to, entries);
    op->add(std::make_unique<OperationDatasetEntriesSet>(std::move(entries),
                                                         QStringLiteral("rename dataset")));
    if (references) {
        OperationPartsSet::New parts;
        renameInParts(doc, from, to, parts);
        if (!parts.empty())
            op->add(std::make_unique<OperationPartsSet>(std::move(parts)));
        renameInSettings(doc, from, to, *op);
        renameInExpressions(doc, from, to, *op);
        noteInputs(doc, *op);
    }
    return op;
}

QStringList expressionInputs(const Document& doc, const QString& expr, const QStringList& own) {
    QStringList out;
    if (expr.trimmed().isEmpty())
        return out;
    const auto check = [&](const QString& name) {
        if (!own.contains(name.section(datapath::kSeparator, 0, 0)) && !out.contains(name) &&
            expressionNamesDataset(expr, name, {}, &doc))
            out << name;
    };
    for (const auto& kv : doc.datasets())
        check(kv.first);
    for (const auto& kv : doc.parts())
        check(kv.first);
    for (const auto& d : doc.customs(CustomKind::Definition))
        check(definitionName(d.first));
    out.sort();
    return out;
}

QStringList partInputs(const Document& doc, const QString& name) {
    QStringList out;
    const auto add = [&](const QString& expr, const QStringList& own = {}) {
        for (const QString& n : expressionInputs(doc, expr, own))
            if (!out.contains(n))
                out << n;
        return expr;
    };
    if (const Part* part = doc.part(name)) {
        Part copy = *part;
        forEachPartText(copy, [&](const char*, QString& text, TextKind kind, const QStringList& own) {
            if (kind == TextKind::Label)
                changedLabel(text, [&](const QString& expr) { return add(expr); });
            else if (const QString key = doc.datasetKey(text);
                     kind == TextKind::Data && !key.isEmpty())
                out += out.contains(key) ? QStringList{} : QStringList{key};
            else
                add(text, own);
        });
    } else {
        for (const auto& d : doc.customs(CustomKind::Definition))
            if (definitionName(d.first) == name)
                add(d.second.toString(), definitionArguments(d.first));
    }
    out.sort();
    return out;
}

QStringList definitionUsers(const Document& doc, const QString& name) {
    QStringList out;
    for (const auto& d : doc.customs(CustomKind::Definition))
        if (definitionName(d.first) != name && definitionNames(d, name))
            out << definitionName(d.first);
    return out;
}

std::unique_ptr<Operation> registerFunctionOperation(const Document& doc, const QString& path,
                                                     QString* name) {
    const Setting* s = doc.resolveSetting(nullptr, path);
    if (!s || !isFunctionSetting(*s) || !s->widget())
        throw Error(QStringLiteral("'%1' is not a function plotted").arg(path));
    const QString expr = s->value().toString();
    const SettingsGroup& w = s->widget()->settings();
    const auto text = [&](const char* setting, const char* def) {
        const Setting* v = w.setting(QLatin1String(setting));
        return v ? v->value().toString() : QString::fromLatin1(def);
    };
    Function f;
    f.exprs = {expr};
    const QString type = s->widget()->typeName();
    if (type == QLatin1String("implicit")) {
        f.over = {QStringLiteral("x"), QStringLiteral("y")};
        f.implicit = true;
    } else if (type == QLatin1String("function3d")) {
        const QString mode = text("mode", "x,y,z=fns(t)");
        f.over = mode.section(QLatin1Char('('), 1).section(QLatin1Char(')'), 0, 0)
                     .split(QLatin1Char(','));
    } else {
        f.over = {text("variable", type == QLatin1String("nonorthfunc") ? "a" : "x")};
        if (f.over.first() == QLatin1String("t")) {
            // "cos(t), sin(t)": the commas outside brackets
            f.exprs.clear();
            int depth = 0;
            qsizetype from = 0;
            for (qsizetype i = 0; i <= expr.size(); ++i) {
                const QChar c = i < expr.size() ? expr[i] : QLatin1Char(',');
                depth += QStringLiteral("([{").contains(c) ? 1 : QStringLiteral(")]}").contains(c) ? -1 : 0;
                if (c == QLatin1Char(',') && (depth == 0 || i == expr.size())) {
                    f.exprs << expr.mid(from, i - from).trimmed();
                    from = i + 1;
                }
            }
        }
    }
    if (type == QLatin1String("fit"))
        if (const Setting* v = w.setting(QStringLiteral("values")))
            for (const auto& [n, value] : v->value().toMap().asKeyValueRange())
                f.params[n] = pyRepr(value);
    for (const QString& n : unknownNames(doc, f))
        f.params[n] = QStringLiteral("1");
    checkFunction(f);
    *name = uniquePartName(doc, QStringLiteral("f"));
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("register function"));
    op->add(OperationPartsSet::one(*name, f));
    op->add(OperationSettingSet::value(s->path(), *name));
    return op;
}

QString expressionAtTopLevel(const Document& doc, QString expr, const QString& scope,
                             const QStringList& own) {
    if (scope.isEmpty())
        return expr;
    // (variables and functions are found from every scope)
    QStringList inputs;
    for (const auto& [name, entry] : doc.datasetsByName())
        if (!own.contains(name) && expressionNamesDataset(expr, name, scope, &doc))
            inputs << name;
    const QString between = uniquePartName(doc, QStringLiteral("feusz_moved"));
    for (const QString& name : std::as_const(inputs)) {
        bool ok = true;
        const QString moved = renameDatasetInExpression(expr, name, between, &ok, scope, &doc);
        if (ok && moved != expr)
            expr = renameDatasetInExpression(moved, QLatin1Char('/') + between, name, &ok, {}, &doc);
        if (!ok)
            throw Error(QStringLiteral("'%1' cannot be written outside the widget's data scope")
                            .arg(expr));
    }
    return expr;
}

std::unique_ptr<Operation> partRenameOperation(const Document& doc, const QString& fromName,
                                               const QString& toName, bool references) {
    const Part* part = doc.part(fromName);
    const bool old = !part && isDefinition(doc, fromName);
    if (!part && !old)
        throw Error(QStringLiteral("There is no variable or function '%1'").arg(fromName));
    if (const QString why = partNameProblem(toName); !why.isEmpty())
        throw Error(QStringLiteral("'%1' cannot be used as a name: %2").arg(toName, why));
    const QString from = datapath::canonical(fromName), to = datapath::canonical(toName);
    if (doc.nameTaken(to) || isDefinition(doc, to))
        throw Error(QStringLiteral("The name '%1' is used already").arg(to));
    if (old && to.contains(datapath::kSeparator))
        throw Error(QStringLiteral("A custom definition cannot be in a folder"));

    const QString descr =
        QStringLiteral("rename ") + (part ? partKind(*part) : QStringLiteral("definition"));
    auto op = std::make_unique<OperationMultiple>(descr);
    OperationPartsSet::New parts;
    if (references)
        renameInParts(doc, from, to, parts);
    if (part && std::holds_alternative<Analysis>(*part))
        throw Error(QStringLiteral("An operation is renamed with what it makes"));
    if (const QString made = part ? madeBy(doc, from) : QString(); !made.isEmpty())
        throw Error(QStringLiteral("'%1' is made by operation '%2', and named by it").arg(from, made));
    if (part) {
        parts[to] = parts.count(from) ? parts[from] : std::optional<Part>(*part);
        parts[from] = std::nullopt;
    } else {
        CustomList list = doc.customs(CustomKind::Definition);
        for (auto& d : list) {
            if (references && definitionNames(d, from))
                d.second = renameDatasetInExpression(d.second.toString(), from, to);
            if (definitionName(d.first) == from)
                d.first = to + d.first.mid(d.first.indexOf(from) + from.size());
        }
        op->add(std::make_unique<OperationCustomsSet>(CustomKind::Definition, std::move(list)));
    }
    if (!parts.empty())
        op->add(std::make_unique<OperationPartsSet>(std::move(parts), descr));
    if (!references)
        return op;
    renameOutsideParts(doc, from, to, *op);
    noteInputs(doc, *op);
    return op;
}

void renamePart(Document& doc, const QString& fromName, const QString& toName) {
    const Analysis* a = doc.analysis(fromName);
    if (!a) {
        doc.applyOperation(partRenameOperation(doc, fromName, toName, true));
        return;
    }
    if (const QString why = partNameProblem(toName); !why.isEmpty())
        throw Error(QStringLiteral("'%1' cannot be used as a name: %2").arg(toName, why));
    const QString from = datapath::canonical(fromName), to = datapath::canonical(toName);
    if (doc.nameTaken(to) || isDefinition(doc, to))
        throw Error(QStringLiteral("The name '%1' is used already").arg(to));
    OperationMultiple fresh({});
    noteInputs(doc, fresh, from, to);
    const auto edit = [&] {
        // what refers to it and to what it makes, one name after the other
        for (const QString& name : analysisOutputs(doc, from) + QStringList{from}) {
            const QString now = to + name.mid(from.size());
            auto op = std::make_unique<OperationMultiple>(QStringLiteral("rename operation"));
            OperationPartsSet::New parts;
            renameInParts(doc, name, now, parts);
            if (!parts.empty())
                op->add(std::make_unique<OperationPartsSet>(std::move(parts)));
            renameOutsideParts(doc, name, now, *op);
            if (!op->isEmpty())
                doc.applyOperation(std::move(op));
        }
        OperationPartsSet::New parts;
        parts[to] = *doc.part(from);
        parts[from] = std::nullopt;
        doc.applyOperation(std::make_unique<OperationPartsSet>(std::move(parts)));
        if (auto notes = fresh.takeAll(); !notes.empty())
            doc.applyOperation(std::move(notes.front()));
    };
    if (doc.isBatching())
        edit();
    else
        doc.applyBatch(QStringLiteral("rename operation"), edit);
}

namespace {

// `from` named `to` in the datasets and the settings of the widgets
void renameOutsideParts(const Document& doc, const QString& from, const QString& to,
                        OperationMultiple& op) {
    OperationDatasetEntriesSet::Entries entries;
    renameInDatasets(doc, from, to, entries);
    if (!entries.empty())
        op.add(std::make_unique<OperationDatasetEntriesSet>(std::move(entries),
                                                            QStringLiteral("rename")));
    renameInSettings(doc, from, to, op);
    renameInExpressions(doc, from, to, op, true);
}

// ... in the expressions settings follow; `all`: in those of labels and
// functions too, which can only name parts
void renameInExpressions(const Document& doc, const QString& from, const QString& to,
                         OperationMultiple& op, bool all) {
    forEachPartSetting(doc, [&](const Setting& s, const QString& text, bool label) {
        if ((!all && !s.state().expression) || !partSettingNames(doc, s, text, label, from))
            return;
        bool ok = true;
        const QString now = partTextRenamed(doc, text, label, from, to, &ok);
        if (ok)
            op.add(s.state().expression ? OperationSettingSet::expression(s.path(), now)
                                        : OperationSettingSet::value(s.path(), now));
    });
}

// `from` named `to` in the expressions of the datasets: those changed
void renameInDatasets(const Document& doc, const QString& from, const QString& to,
                      OperationDatasetEntriesSet::Entries& entries) {
    std::map<const void*, std::shared_ptr<const void>> shared;
    for (const auto& [other, entry] : doc.datasets()) {
        const DerivedTexts t = derivedTexts(*entry.dataset, isPartName(doc, from));
        bool names = false;
        for (size_t i = 0; i < t.texts.size(); ++i)
            names = names || namesDataset(doc, t.texts[i].second, from, t.whole[i]);
        if (!names)
            continue;
        if (auto ds = derivedRenamed(doc, *entry.dataset, from, to, shared)) {
            const QString key = other == from ? to : other;
            DatasetEntry e = entries.count(key) && entries[key] ? *entries[key] : entry;
            e.dataset = ds;
            entries[key] = e;
        }
    }
}

// ... of the parts
void renameInParts(const Document& doc, const QString& from, const QString& to,
                   OperationPartsSet::New& parts) {
    for (const auto& [other, part] : doc.parts()) {
        if (!madeBy(doc, other).isEmpty())
            continue; // (it follows its operation)
        Part now = part;
        forEachPartText(now, [&](const char*, QString& text, TextKind kind, const QStringList& own) {
            if (!textNames(doc, text, kind, own, from))
                return;
            if (own.contains(to.section(datapath::kSeparator, 0, 0)))
                throw Error(QStringLiteral("Function '%1' uses it, and has a variable '%2' of its own")
                                .arg(other, to.section(datapath::kSeparator, 0, 0)));
            bool ok = true;
            const QString n =
                kind == TextKind::Data
                    ? renamed(doc, text, from, to, true, &ok)
                    : partTextRenamed(doc, text, kind == TextKind::Label, from, to, &ok);
            if (ok)
                text = n;
        });
        if (auto* a = std::get_if<Analysis>(&now)) {
            const auto kind = analysisKind(a->kind);
            if (const auto& was = std::get<Analysis>(part).settings;
                kind && kind->inputRenamed && was != a->settings)
                kind->inputRenamed(was, a->settings, from, to);
            const QString use = QStringLiteral("d/");
            if (a->inputs.contains(use + from))
                a->inputs[use + to] = a->inputs.take(use + from);
        }
        if (!(now == part))
            parts[other] = now;
    }
}

// ... and in the settings that read datasets
void renameInSettings(const Document& doc, const QString& from, const QString& to,
                      OperationMultiple& op) {
    std::map<QString, QVariant> values; // by the path of the setting changed
    forEachDatasetSetting(doc, [&](const Setting& s, const Setting& owner) {
        const QVariant v = owner.value();
        const QString scope = scopeFor(doc, from, s);
        if (values.count(owner.path()) || !settingNames(doc, s.spec().cls, v, from, scope))
            return;
        bool ok = true;
        const QVariant n = settingRenamed(doc, s.spec().cls, v, from, to, &ok, scope);
        if (ok)
            values[owner.path()] = n;
    });
    for (auto& [path, v] : values)
        op.add(OperationSettingSet::value(path, v));
}

} // namespace

namespace {

// Why `folder` cannot be a folder, or empty ("" is the root)
QString folderProblem(const QString& folder) {
    if (folder.trimmed().isEmpty() || folder.trimmed() == QString(datapath::kSeparator))
        return {};
    return datapath::nameProblem(folder);
}

// `renames` checked: names not taken (but by datasets renamed before
// them), no two the same
void checkRenames(const Document& doc, const DatasetRenames& renames) {
    std::set<QString> to, from;
    for (const auto& [a, b] : renames) {
        if (!to.insert(b).second)
            throw Error(QStringLiteral("Two datasets would be named '%1'").arg(b));
        from.insert(a);
    }
    for (const auto& [a, b] : renames)
        if (doc.datasets().count(b) && !from.count(b))
            throw Error(QStringLiteral("A dataset '%1' already exists").arg(b));
}

} // namespace

DatasetRenames folderRenames(const Document& doc, const QString& fromFolder,
                             const QString& toFolder) {
    const QString from = datapath::canonical(fromFolder);
    if (const QString why = folderProblem(toFolder); !why.isEmpty())
        throw Error(QStringLiteral("'%1' is not a valid folder: %2").arg(toFolder, why));
    const QString to = datapath::canonical(toFolder);
    if (from.isEmpty())
        throw Error(QStringLiteral("The root is not a folder to move"));
    if (to == from || datapath::isWithin(to, from))
        throw Error(QStringLiteral("Folder '%1' cannot be moved into itself").arg(from));
    DatasetRenames out;
    for (const auto& [name, entry] : doc.datasets())
        if (datapath::isWithin(name, from))
            out.emplace_back(name, datapath::joined(to, name.mid(from.size() + 1)));
    if (out.empty())
        throw Error(QStringLiteral("No folder '%1'").arg(fromFolder));
    checkRenames(doc, out);
    return out;
}

DatasetRenames moveRenames(const Document& doc, const QStringList& names, const QString& folder) {
    if (const QString why = folderProblem(folder); !why.isEmpty())
        throw Error(QStringLiteral("'%1' is not a valid folder: %2").arg(folder, why));
    const QString to = datapath::canonical(folder);
    DatasetRenames out;
    for (const QString& n : names) {
        const QString key = doc.datasetKey(n);
        if (key.isEmpty())
            throw Error(QStringLiteral("No dataset '%1'").arg(n));
        const QString moved = datapath::joined(to, datapath::leafOf(key));
        if (moved != key)
            out.emplace_back(key, moved);
    }
    checkRenames(doc, out);
    return out;
}

std::map<QString, QString> dataScopeRenames(const Document& doc, const DatasetRenames& folders) {
    std::map<QString, QString> out;
    if (folders.empty() || !doc.root())
        return out;
    // where a folder goes ("" the top level stays)
    auto moved = [&](const QString& f) {
        for (const auto& [from, to] : folders)
            if (f == from || datapath::isWithin(f, from))
                return datapath::joined(to, f.mid(from.size() + 1));
        return f;
    };
    // top down: each widget's scope before and after (its parent's as
    // changed), and its own value rewritten only if it no longer reads so
    std::function<void(const Widget&, const QString&, const QString&)> walk =
        [&](const Widget& w, const QString& oldParent, const QString& newParent) {
            QString oldScope = oldParent, newScope = newParent;
            if (const Setting* s = w.settings().setting(QStringLiteral("dataScope"))) {
                const QString v = s->value().toString().trimmed();
                const bool noParent = oldParent == kNoDataScope;
                if (!v.isEmpty() && !noParent) {
                    const std::optional<QString> r = datapath::resolveFolder(v, oldParent);
                    if (!r) {
                        oldScope = newScope = QString(kNoDataScope);
                    } else {
                        oldScope = *r;
                        newScope = moved(*r);
                        const std::optional<QString> now =
                            newParent == kNoDataScope ? std::nullopt
                                                      : datapath::resolveFolder(v, newParent);
                        if (!now || *now != newScope) {
                            const bool absolute = v.startsWith(datapath::kSeparator);
                            const bool inside = newParent != kNoDataScope &&
                                                datapath::isWithin(newScope, newParent);
                            out[s->path()] = absolute || !inside
                                                 ? QString(datapath::kSeparator) + newScope
                                                 : datapath::reference(newScope, newParent);
                        }
                    }
                } else if (!v.isEmpty()) {
                    oldScope = newScope = QString(kNoDataScope);
                }
            }
            for (const auto& c : w.children())
                walk(*c, oldScope, newScope);
        };
    walk(*doc.root(), QString(), QString());
    return out;
}

namespace {

// The data scopes `scopes` (by setting) set. Names in the widgets that
// would then read otherwise, "../x" above a folder moved to another
// depth, are written so that they name the same datasets.
void applyScopeRenames(Document& doc, const std::map<QString, QString>& scopes,
                       const DatasetRenames& renames) {
    if (scopes.empty())
        return;
    std::map<QString, QString> before;
    forEachDatasetSetting(doc, [&](const Setting& s, const Setting& owner) {
        if (&s == &owner)
            before[s.path()] = settingScope(s);
    });
    for (const auto& [path, v] : scopes)
        doc.applyOperation(OperationSettingSet::value(path, v));

    const std::map<QString, QString> moved(renames.begin(), renames.end());
    std::map<QString, QVariant> values;
    forEachDatasetSetting(doc, [&](const Setting& s, const Setting& owner) {
        const auto was = before.find(s.path());
        const QString now = settingScope(s);
        if (&s != &owner || was == before.end() || was->second == now || now == kNoDataScope ||
            was->second == kNoDataScope)
            return;
        const QString& cls = s.spec().cls;
        QVariant v = owner.value();
        for (const auto& [name, entry] : doc.datasets()) {
            if (!settingNames(doc, cls, v, name, was->second))
                continue;
            // whether each place that names it names it still
            const auto to = moved.find(name);
            const QString& target = to == moved.end() ? name : to->second;
            const QString other = QStringLiteral("/feusz_other");
            bool ok = true;
            if (settingNames(doc, cls, v, target, now) &&
                pyEqual(settingRenamed(doc, cls, v, name, other, &ok, was->second),
                        settingRenamed(doc, cls, v, target, other, &ok, now)))
                continue;
            // (one out of the scope gets its name from the top level)
            ok = true;
            const QVariant n = settingRenamed(doc, cls, v, name, name, &ok, was->second);
            if (ok && !pyEqual(n, v))
                values[s.path()] = v = n;
        }
    });
    for (const auto& [path, v] : values)
        doc.applyOperation(OperationSettingSet::value(path, v));
}

} // namespace

void applyRenames(Document& doc, const DatasetRenames& renames, bool references,
                  const QString& descr, const DatasetRenames& folders) {
    if (renames.empty())
        return;
    // (one after the other: each finds the references as the last left
    // them; a dataset renamed to a name another leaves goes after it)
    DatasetRenames todo = renames, ordered;
    while (!todo.empty()) {
        const size_t before = todo.size();
        for (auto it = todo.begin(); it != todo.end();) {
            const bool waits = std::any_of(todo.begin(), todo.end(), [&](const auto& r) {
                return &r != &*it && r.first == it->second;
            });
            if (waits) {
                ++it;
                continue;
            }
            ordered.push_back(*it);
            it = todo.erase(it);
        }
        if (todo.size() == before)
            throw Error(QStringLiteral("The datasets cannot be renamed in turn"));
    }
    doc.applyBatch(descr, [&] {
        // ((the scopes first: their widgets' names then read in the new
        // folders, and are left as they are))
        if (references)
            applyScopeRenames(doc, dataScopeRenames(doc, folders), renames);
        for (const auto& [from, to] : ordered)
            doc.applyOperation(datasetRenameOperation(doc, from, to, references));
    });
}

} // namespace feusz
