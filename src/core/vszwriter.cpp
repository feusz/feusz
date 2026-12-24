// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/vszwriter.h"

#include "core/datasetedit.h"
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

// What Veusz reads instead of the value of `s`, if that has something only
// Feusz knows; invalid: the default. nullopt: Veusz knows the value.
std::optional<QVariant> valueForVeusz(const Setting& s) {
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
    return std::nullopt;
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
    QString text;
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
            if (derived)
                text += derived->saveTextIn(doc, name);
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
