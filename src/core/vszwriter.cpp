// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/vszwriter.h"

#include "core/analysis.h"
#include "core/datapath.h"
#include "core/datasetedit.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/linkedfile.h"
#include "core/pyrepr.h"
#include "core/readhdf5.h"
#include "core/setting.h"
#include "core/vszreader.h"
#include "core/widget.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace feusz {

namespace {

// Veusz Setting.saveText() (veusz/setting/setting.py).
QString settingSaveTextImpl(const Setting& s, const QString& rootname, bool saveAll);

// Lines that only Feusz may read, as comments for Veusz
QString commentedForVeusz(const QString& text) {
    const QLatin1StringView prefix(kFeuszCommentPrefix);
    QString out;
    out.reserve(text.size() + 16);
    for (const QStringView line : QStringView(text).split(QLatin1Char('\n'))) {
        if (line.isEmpty())
            continue;
        if (!line.startsWith(prefix))
            out += prefix;
        out += line;
        out += QLatin1Char('\n');
    }
    return out;
}

// A value with its colours "auto:<palette>" as "auto" (in lists too)
QVariant withoutElementPalettes(const QVariant& v, bool& changed) {
    if (v.typeId() == QMetaType::QString) {
        if (v.toString().startsWith(QLatin1String("auto:"), Qt::CaseInsensitive)) {
            changed = true;
            return QStringLiteral("auto");
        }
        return v;
    }
    QVariantList items;
    if (!pySequence(v, &items))
        return v;
    bool any = false;
    for (QVariant& i : items)
        i = withoutElementPalettes(i, any);
    if (!any)
        return v;
    changed = true;
    if (v.canConvert<PyTuple>() && v.userType() == qMetaTypeId<PyTuple>())
        return QVariant::fromValue(PyTuple{items});
    return items;
}

// (Feusz, plan §7.6) How Veusz can name part `key`
QString nameForVeusz(const QString& key) {
    return QString(key).replace(datapath::kSeparator, QLatin1Char('_'));
}

// The parts expression `expr` names, but those named in `own`
QStringList partsIn(const Document& doc, const QString& expr, const QStringList& own = {}) {
    QStringList out;
    if (!expr.trimmed().isEmpty())
        for (const auto& [name, part] : doc.parts())
            if (!own.contains(name) && expressionNamesDataset(expr, name, {}, &doc))
                out << name;
    return out;
}

// `expr` as Veusz can read it: the parts by the names they have there
QString expressionForVeusz(const Document& doc, QString expr, const QStringList& own = {}) {
    for (const QString& name : partsIn(doc, expr, own))
        if (name.contains(datapath::kSeparator))
            expr = renameDatasetInExpression(expr, name, nameForVeusz(name), nullptr, {}, &doc);
    return expr;
}

// Whether `expr` names a function of the document
bool namesFunction(const Document& doc, const QString& expr, const QStringList& own = {}) {
    const QStringList names = partsIn(doc, expr, own);
    return std::any_of(names.begin(), names.end(),
                       [&](const QString& n) { return doc.function(n) != nullptr; });
}

// The texts of a setting that name parts, as Veusz can read them: a label
// with their values now, a function with the names they have there, and the
// functions in it written out
std::optional<QVariant> partsForVeusz(const Setting& s, const QVariant& value) {
    const Document* doc = s.widget() ? s.widget()->document() : nullptr;
    if (!doc || doc->parts().empty() || value.metaType().id() != QMetaType::QString)
        return std::nullopt;
    const QString text = value.toString();
    QString out;
    if (isFunctionSetting(s)) {
        const QStringList own = functionSettingNames(s);
        out = text;
        if (namesFunction(*doc, text, own) && expressionEvaluator()) {
            try {
                const ExpressionWidgetScope scope(*s.widget());
                out = expressionEvaluator()->expandedForVeusz(*doc, text, own);
            } catch (const Error&) {
                // (Veusz draws nothing; the function is reported)
            }
        } else {
            out = expressionForVeusz(*doc, text, own);
        }
    } else if (s.spec().cls == QLatin1String("DatasetExtended")) {
        out = doc->scopedDataset(text) ? text : expressionForVeusz(*doc, text);
    } else {
        const ExpressionWidgetScope scope(*s.widget());
        out = replacedInLabel(text, [&](const QString& whole, const QString& expr) {
            ExpressionEvaluator* evaluator = expressionEvaluator();
            return evaluator && !partsIn(*doc, expr).isEmpty() ? evaluator->evaluateText(*doc, expr)
                                                               : whole;
        });
    }
    return out == text ? std::nullopt : std::optional<QVariant>(out);
}

// What Veusz reads instead of the value of `s`, if that has something only
// Feusz knows; invalid: the default. nullopt: Veusz knows the value.
std::optional<QVariant> valueForVeusz(const Setting& s) {
    if (s.state().expression)
        return s.value(); // (as it is now)
    if (s.state().reference || !s.state().value)
        return std::nullopt;
    const SettingSpec& sp = s.spec();
    const QVariant& value = *s.state().value;
    if (sp.feuszChoices.contains(value.toString())) {
        // the choice nearest to it
        QString near = value.toString();
        if (near == QLatin1String("stacked-relative"))
            near = QStringLiteral("stacked");
        else if (near.startsWith(QLatin1String("outside-")))
            near = near.mid(8);
        const bool known = !sp.feuszChoices.contains(near) && sp.choices.contains(near);
        return known ? QVariant(near) : QVariant();
    }
    // ((Feusz, colour design §1) an element's own palette, "auto:<name>",
    // alone or in a bar's fills or lines)
    if (sp.cls == QLatin1String("Color") || sp.cls == QLatin1String("FillSet") ||
        sp.cls == QLatin1String("LineSet")) {
        bool changed = false;
        const QVariant out = withoutElementPalettes(value, changed);
        if (changed)
            return out;
    }
    return partsForVeusz(s, value);
}

// Whether a dataset's expressions name a part Veusz has by another name, or
// a function, which it can call in other ways than Veusz
bool namesPartPath(const Document& doc, const Dataset& ds) {
    for (const QString& expr : datasetExpressions(ds))
        for (const QString& name : partsIn(doc, expr))
            if (name.contains(datapath::kSeparator) || doc.function(name))
                return true;
    return false;
}

// A number for Python
QString pythonNumber(double v) {
    return std::isfinite(v) ? pyRepr(v)
                            : std::isnan(v) ? QStringLiteral("nan")
                                            : v > 0 ? QStringLiteral("inf") : QStringLiteral("-inf");
}

// The Feusz-only arguments a command kept as text (an import whose file
// was missing) has
QStringList feuszArgumentsIn(const QString& statement) {
    QStringList out;
    if (!statement.startsWith(QLatin1String("ImportFile")) ||
        statement.startsWith(QLatin1String("ImportFilePlugin")))
        return out;
    try {
        for (const ScriptStatement& st : parseCommandScript(statement))
            for (const ScriptArg& a : st.args)
                if (LinkedFile::feuszArguments().contains(a.keyword))
                    out << a.keyword;
    } catch (const ScriptSyntaxError&) {
    }
    return out;
}

QString settingSaveText(const Setting& s, const QString& rootname, bool saveAll,
                        Dialect dialect) {
    QString text = settingSaveTextImpl(s, rootname, saveAll);
    if (dialect == Dialect::Veusz && s.spec().feuszOnly && !text.isEmpty())
        text = commentedForVeusz(text);
    // (a value for Veusz, then its own for Feusz)
    else if (dialect == Dialect::Veusz && !text.isEmpty())
        if (const std::optional<QVariant> forVeusz = valueForVeusz(s)) {
            text = commentedForVeusz(text);
            if (forVeusz->isValid())
                text.prepend(QStringLiteral("Set('%1', %2)\n")
                                 .arg(rootname + s.spec().name, pyRepr(*forVeusz)));
        }
    return text;
}

QString settingSaveTextImpl(const Setting& s, const QString& rootname, bool saveAll) {
    const SettingSpec& sp = s.spec();
    // SettingBackwardCompat.saveText() returns '' and readonly settings
    // are never written.
    if (sp.isBackwardCompat() || sp.readonly)
        return {};
    // (Feusz' own settings at their defaults never: Veusz could not read
    // them)
    if ((!saveAll || sp.feuszOnly) && s.isDefault())
        return {};

    const QString path = rootname + sp.name;
    const SettingState& st = s.state();
    if (st.reference)
        return QStringLiteral("SetToReference('%1', %2)\n").arg(path, pyReprString(*st.reference));
    if (st.expression)
        return QStringLiteral("SetToExpression('%1', %2)\n").arg(path, pyReprString(*st.expression));
    if (st.value)
        return QStringLiteral("Set('%1', %2)\n").arg(path, pyRepr(*st.value));

    // saveAll of a setting in its default state: write the default link
    const DefaultSpec def = s.effectiveDefault();
    if (s.stylesheetSetting()) {
        if (def.ref.startsWith(QLatin1String(".."))) {
            QVariantList paths{s.stylesheetPath(), def.ref};
            return QStringLiteral("SetToReference('%1', %2)\n").arg(path, pyRepr(paths));
        }
        return QStringLiteral("SetToReference('%1', %2)\n")
            .arg(path, pyReprString(s.stylesheetPath()));
    }
    if (!def.ref.isEmpty())
        return QStringLiteral("SetToReference('%1', %2)\n").arg(path, pyReprString(def.ref));
    // (Veusz holds the default normalised: a Float default of 10 is 10.0)
    QVariant value = def.value;
    if (sp.cls == QLatin1String("Float") || sp.cls == QLatin1String("FloatSlider")) {
        try {
            value = s.normalize(value);
        } catch (const Error&) {
        }
    }
    return QStringLiteral("Set('%1', %2)\n").arg(path, pyRepr(value));
}

} // namespace

Dialect dialectOfFile(const QString& filename) {
    const QString ext = QFileInfo(filename).suffix().toLower();
    return ext == QLatin1String("vsz") || ext == QLatin1String("vszh5") ||
                   ext == QLatin1String("vst")
               ? Dialect::Veusz
               : Dialect::Feusz;
}

QString settingsSaveText(const SettingsGroup& group, const QString& rootname, bool saveAll,
                         Dialect dialect) {
    QString text;
    for (const auto& node : group.children()) {
        if (node->isGroup())
            text += settingsSaveText(*static_cast<const SettingsGroup*>(node.get()),
                                     rootname + node->name() + QLatin1Char('/'), saveAll,
                                     dialect);
        else
            text += settingSaveText(*static_cast<const Setting*>(node.get()), rootname, saveAll,
                                    dialect);
    }
    return text;
}

QString widgetSaveText(const Widget& widget, bool saveAll, Dialect dialect) {
    QString text = settingsSaveText(widget.settings(), {}, saveAll, dialect);
    for (const auto& c : widget.children()) {
        const QString name = pyReprString(c->name());
        QString child = QStringLiteral("Add('%1', name=%2, autoadd=False)\n").arg(c->typeName(), name);
        const QString ctext = widgetSaveText(*c, saveAll, dialect);
        if (!ctext.isEmpty())
            child += QStringLiteral("To(%1)\n%2To('..')\n").arg(name, ctext);
        // (a widget of Feusz' own type: all of it, for Feusz only)
        if (dialect == Dialect::Veusz && c->type().feuszOnly)
            child = commentedForVeusz(child);
        text += child;
    }
    return text;
}

QStringList feuszOnlyFeatures(const Document& doc) {
    QStringList out;
    std::function<void(const SettingsGroup&)> settings = [&](const SettingsGroup& g) {
        for (const auto& node : g.children()) {
            if (node->isGroup())
                settings(*static_cast<const SettingsGroup*>(node.get()));
            else if (const auto* s = static_cast<const Setting*>(node.get());
                     !s->isDefault() && !s->spec().readonly && !s->spec().isBackwardCompat() &&
                     (s->spec().feuszOnly || valueForVeusz(*s)))
                out << s->path();
        }
    };
    std::function<void(const Widget&)> widget = [&](const Widget& w) {
        if (w.type().feuszOnly) {
            out << w.path();
            return;
        }
        settings(w.settings());
        for (const auto& c : w.children())
            widget(*c);
    };
    widget(*doc.root());
    // (a number alone is a constant of Veusz)
    for (const auto& [name, part] : doc.parts())
        if (const auto* v = std::get_if<Variable>(&part);
            madeBy(doc, name).isEmpty() && (!v || !plainNumber(v->value) || !v->error.isEmpty() || !v->format.isEmpty()))
            out << partKind(part) + QLatin1Char(' ') + name;
    std::set<const LinkedFile*> links;
    for (const auto& [name, entry] : doc.datasets())
        if (entry.link && links.insert(entry.link.get()).second)
            for (const QString& a : entry.link->feuszArgumentsUsed())
                out << QStringLiteral("%1 %2 '%3'").arg(entry.link->command(), a,
                                                        entry.link->filename());
    for (const QString& stmt : doc.preservedStatements())
        for (const QString& a : feuszArgumentsIn(stmt))
            out << QStringLiteral("%1 %2").arg(stmt.section(QLatin1Char('('), 0, 0), a);
    return out;
}

static QString documentHeader(const Document& doc) {
    QString text;
    // Veusz Document._writeFileHeader(); the version comment is informative.
    text += QStringLiteral("# Feusz saved document (version %1, Veusz %2 compatible)\n")
                .arg(QCoreApplication::applicationVersion().isEmpty()
                         ? QStringLiteral("dev")
                         : QCoreApplication::applicationVersion(),
                     doc.spec().veuszVersion());
    text += QStringLiteral("# Saved at %1\n\n")
                .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    text += QStringLiteral("SetCompatLevel(%1)\n").arg(doc.compatLevel());
    return text;
}

QString partsSaveText(const Document& doc, Dialect dialect, bool after) {
    QString text;
    if (after != (dialect == Dialect::Veusz))
        return text;
    for (const auto& [name, part] : doc.parts()) {
        if (std::holds_alternative<Analysis>(part))
            continue; // (operationsSaveText())
        const auto* f = std::get_if<Function>(&part);
        const QString there = nameForVeusz(name);
        if (after && f && f->exprs.size() == 1 && expressionEvaluator()) {
            // (its parameters with the values they have of their own)
            try {
                const QString body = expressionEvaluator()->expandedForVeusz(
                    doc, QStringLiteral("`%1`(%2)").arg(name, f->over.join(QStringLiteral(", "))),
                    f->over);
                text += QStringLiteral("AddCustom('definition', %1, %2)\n")
                            .arg(pyReprString(QStringLiteral("%1(%2)").arg(
                                     there, f->over.join(QStringLiteral(", ")))),
                                 pyReprString(body));
                if (there != name)
                    text += commentedForVeusz(
                        QStringLiteral("RemoveCustom(%1)\n")
                            .arg(pyReprString(QStringLiteral("%1(%2)").arg(
                                there, f->over.join(QStringLiteral(", "))))));
            } catch (const Error&) {
            }
        } else if (after && !f) {
            const auto v = doc.variableValue(name);
            if (v && v->ok)
                text += QStringLiteral("AddCustom('constant', %1, %2)\n")
                            .arg(pyReprString(there),
                                 pyReprString(std::get<Variable>(part).kind == Variable::Kind::Text
                                                  ? pyReprString(v->text)
                                                  : pythonNumber(v->number)));
            // (the command takes the place of a definition of its name)
            if (there != name && v && v->ok)
                text += commentedForVeusz(
                    QStringLiteral("RemoveCustom(%1)\n").arg(pyReprString(there)));
        }
        if (!madeBy(doc, name).isEmpty())
            continue;
        const QString command = partSaveText(name, part);
        text += after ? commentedForVeusz(command) : command;
    }
    return text;
}

namespace {

// Whether dataset `ds`, made by an operation, is written with its values:
// Veusz knows no operations, and a manual one's are those of its last run
bool outputValuesSaved(const Document& doc, const DatasetAnalysisOutput& ds, Dialect dialect) {
    const Analysis* a = doc.analysis(ds.analysis());
    return a && (dialect == Dialect::Veusz || (a->manual && a->results));
}

// The operations, after the datasets and the functions they use
QString operationsSaveText(const Document& doc, Dialect dialect) {
    QString text;
    for (const auto& [name, part] : doc.parts()) {
        const auto* a = std::get_if<Analysis>(&part);
        if (!a)
            continue;
        QString command = partSaveText(name, part);
        if (dialect == Dialect::Veusz && !(a->manual && a->results))
            // (it takes the place of the values written for Veusz)
            command.insert(command.size() - 2, QStringLiteral(", results={}"));
        text += dialect == Dialect::Veusz ? commentedForVeusz(command) : command;
    }
    return text;
}

} // namespace

QString documentSaveText(const Document& doc, const QString& saveDir, LinkedData linked,
                         Dialect dialect) {
    QString text = documentHeader(doc);
    text += dataSaveText(doc, saveDir, linked, dialect);
    text += widgetSaveText(*doc.root(), false, dialect);
    return text;
}

// Tags form HDF5 path components. For a tag that cannot be a component,
// keep the affected datasets and TagDatasets call together in the script.
static bool scriptTag(const QString& tag) {
    return tag.isEmpty() || tag == QLatin1String(".") || tag.contains(QLatin1Char('/')) ||
           tag.contains(QChar::Null);
}

static QString dataScript(const Document& doc, const QString& saveDir, LinkedData linked,
                          Vszh5Document* h5, bool nativeND, Dialect dialect) {
    // Veusz Document.saveToFile(): linked files, then datasets sorted by
    // name, dataset tags, then custom definitions.
    QString text = partsSaveText(doc, dialect, false);
    std::set<const LinkedFile*> savedLinks;
    const bool embedded = linked == LinkedData::Embedded;
    for (const auto& [name, entry] : doc.datasets())
        if (entry.link && !embedded && savedLinks.insert(entry.link.get()).second) {
            const QString import = entry.link->saveText(saveDir);
            if (dialect != Dialect::Veusz || entry.link->feuszArgumentsUsed().isEmpty()) {
                text += import;
                continue;
            }
            // (Feusz' own arguments, which Veusz refuses: the values for
            // Veusz, then the link for Feusz, which replaces them. In the
            // script also for HDF5, whose data would replace the link.)
            for (const auto& [linkedName, linkedEntry] : doc.datasets())
                if (linkedEntry.link == entry.link)
                    if (const auto values = datasetCopy(doc, linkedName))
                        text += values->saveText(linkedName);
            text += commentedForVeusz(import);
        }
    for (const auto& [name, entry] : doc.datasets())
        if (entry.link && embedded) {
            if (const auto values = datasetCopy(doc, name))
                text += values->saveText(name);
        } else if (!entry.link) {
            const auto* derived = dynamic_cast<const DerivedDataset*>(entry.dataset.get());
            // Veusz writes nD arrays but its HDF5 loader only knows 1d,
            // 2d, date and text. ImportStringND works in its script.
            if (const auto* made = dynamic_cast<const DatasetAnalysisOutput*>(derived)) {
                if (outputValuesSaved(doc, *made, dialect))
                    if (const auto values = datasetCopy(doc, name))
                        text += values->saveText(name);
            } else if (derived) {
                const QString command = derived->saveTextIn(doc, name);
                // (one naming a part Veusz has by another name: its values)
                const bool lost = dialect == Dialect::Veusz && namesPartPath(doc, *derived);
                if (lost)
                    if (const auto values = datasetCopy(doc, name))
                        text += values->saveText(name);
                text += lost ? commentedForVeusz(command) : command;
            }
            else if (h5 && !dynamic_cast<const DatasetRange*>(entry.dataset.get()) &&
                     (nativeND || !dynamic_cast<const DatasetND*>(entry.dataset.get())) &&
                     name != QLatin1String(".") &&
                     std::none_of(entry.tags.begin(), entry.tags.end(), scriptTag))
                h5->datasets[name] = entry.dataset;
            else
                text += entry.dataset->saveText(name);
        }

    // Statements Feusz does not model are kept verbatim in their
    // original order; custom definitions go last as in Veusz.
    auto isCustom = [](const QString& s) {
        return s.startsWith(QLatin1String("AddCustom")) ||
               s.startsWith(QLatin1String("RemoveCustom"));
    };
    auto emitStatement = [&text](const QString& stmt) {
        text += stmt;
        if (!stmt.endsWith(QLatin1Char('\n')))
            text += QLatin1Char('\n');
    };
    for (const QString& stmt : doc.preservedStatements())
        if (!isCustom(stmt)) {
            if (dialect == Dialect::Veusz && !feuszArgumentsIn(stmt).isEmpty())
                emitStatement(commentedForVeusz(stmt));
            else
                emitStatement(stmt);
        }

    // Veusz saveDatasetTags()
    std::map<QString, QVariantList> bytag;
    for (const auto& [name, entry] : doc.datasets())
        for (const QString& t : entry.tags)
            if (h5 && !scriptTag(t))
                h5->tags[t] << name;
            else
                bytag[t] << name;
    for (const auto& [tag, names] : bytag)
        text += QStringLiteral("TagDatasets(%1, %2)\n").arg(pyReprString(tag), pyRepr(names));

    for (const QString& stmt : doc.preservedStatements())
        if (isCustom(stmt))
            emitStatement(stmt);

    text += customsSaveText(doc, dialect);
    text += partsSaveText(doc, dialect, true);
    text += operationsSaveText(doc, dialect);
    return text;
}

QString dataSaveText(const Document& doc, const QString& saveDir, LinkedData linked,
                     Dialect dialect) {
    return dataScript(doc, saveDir, linked, nullptr, false, dialect);
}

void saveDocumentFile(const Document& doc, const QString& filename, SaveFormat format) {
    const QFileInfo info(filename);
    const QString ext = info.suffix().toLower();
    QSaveFile file(filename);
    auto failed = [&] {
        return Error(QStringLiteral("Cannot save '%1': %2").arg(filename, file.errorString()));
    };
    if (!file.open(QIODevice::WriteOnly))
        throw failed();
    const Dialect dialect = dialectOfFile(filename);
    if (format == SaveFormat::Hdf5 ||
        (format == SaveFormat::ByName &&
         (ext == QLatin1String("fszh5") || ext == QLatin1String("vszh5")))) {
        Vszh5Document h5;
        h5.veuszVersion = doc.spec().veuszVersion();
        h5.script = documentHeader(doc);
        h5.script += dataScript(doc, info.absolutePath(), LinkedData::Linked, &h5,
                                dialect == Dialect::Feusz, dialect);
        h5.script += widgetSaveText(*doc.root(), false, dialect);
        writeVszh5Document(h5, file);
    } else {
        const QByteArray bytes =
            documentSaveText(doc, info.absolutePath(), LinkedData::Linked, dialect).toUtf8();
        if (file.write(bytes) != bytes.size())
            throw failed();
    }
    if (!file.commit())
        throw failed();
}

QString customsSaveText(const Document& doc, Dialect dialect) {
    // Veusz Evaluate.saveCustomDefinitions()
    using Kind = Document::CustomKind;
    const std::pair<Kind, const char*> kinds[] = {{Kind::Import, "import"},
                                                  {Kind::Definition, "definition"},
                                                  {Kind::Color, "color"},
                                                  {Kind::Colormap, "colormap"},
                                                  {Kind::Palette, "palette"}};
    QString text;
    for (const auto& [kind, ctype] : kinds)
        for (const auto& [name, value] : doc.customs(kind)) {
            const QString line = QStringLiteral("AddCustom(%1, %2, %3)\n")
                                     .arg(pyReprString(QString::fromLatin1(ctype)),
                                          pyReprString(name), pyRepr(value));
            // (Feusz' palettes: comments for Veusz, which reads the
            // colormap of the same name)
            text += kind == Kind::Palette && dialect == Dialect::Veusz ? commentedForVeusz(line)
                                                                       : line;
        }
    return text;
}

QString styleSheetSaveText(const Document& doc, Dialect dialect) {
    // Veusz exportStyleSheet(): stylesheet.saveText(True, rootname='')
    for (const auto& node : doc.root()->settings().children())
        if (node->isGroup() && node->name() == QLatin1String("StyleSheet"))
            return settingsSaveText(*static_cast<const SettingsGroup*>(node.get()),
                                    QStringLiteral("StyleSheet/"), true, dialect);
    return {};
}

QString styleSheetFileText(const Document& doc, Dialect dialect) {
    // Veusz Document.exportStyleSheet()
    return QStringLiteral("# Feusz exported stylesheet (version %1)\n# Saved at %2\n\n")
               .arg(QCoreApplication::applicationVersion().isEmpty()
                        ? QStringLiteral("dev")
                        : QCoreApplication::applicationVersion(),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)) +
           styleSheetSaveText(doc, dialect);
}

QString customsFileText(const Document& doc) {
    // Veusz Evaluate.saveCustomFile() and Document._writeFileHeader()
    return QStringLiteral("# Feusz custom definitions (version %1)\n# Saved at %2\n\n")
               .arg(QCoreApplication::applicationVersion().isEmpty()
                        ? QStringLiteral("dev")
                        : QCoreApplication::applicationVersion(),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)) +
           customsSaveText(doc, Dialect::Veusz);
}

} // namespace feusz
