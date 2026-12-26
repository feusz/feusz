// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/preferences.h"

#include "core/error.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <limits>
#include <cmath>
#include <map>
#include <optional>
#include <vector>

namespace feusz {

namespace {

constexpr char kFormat[] = "feusz-preferences";
constexpr int kVersion = 1;

struct Key {
    const char* name;
    QMetaType::Type type; // Bool, Int, QString or QStringList
    QVariant def;
    int maxItems = 0;             // lists
    int minimum = 0, maximum = 0; // integers, if not both 0
};

// the keys Feusz knows (names as Veusz' settingdb where they match)
const std::vector<Key>& keys() {
    static const std::vector<Key> k = {
        {"main_recentfiles", QMetaType::QStringList, QStringList(), 10},
        // the files last saved or loaded in the custom definitions and
        // default styles dialogs (their Recent buttons)
        {"customdialog_recent", QMetaType::QStringList, QStringList(), 10},
        {"stylesheetdialog_recent", QMetaType::QStringList, QStringList(), 10},
        // folders whose documents are trusted (Veusz secure_dirs)
        {"secure_dirs", QMetaType::QStringList, QStringList(), 100},
        // documents the user saved or allowed (Feusz), by their contents
        // (MainWindow::trustFile()), the latest first
        {"trusted_documents", QMetaType::QStringList, QStringList(), 500},
        // files loaded into new documents, and their color theme
        {"stylesheet_default", QMetaType::QString, QString()},
        {"custom_default", QMetaType::QString, QString()},
        {"colortheme_default", QMetaType::QString, QStringLiteral("default-latest")},
        // the data picker (Veusz picker_*: its spin box takes 1 to 20)
        {"picker_to_console", QMetaType::Bool, true},
        // (Feusz, knowledge.md §3.1) what is done in the window told in the
        // console as commands
        {"console_tells", QMetaType::Bool, false},
        {"picker_to_clipboard", QMetaType::Bool, false},
        {"picker_sig_figs", QMetaType::Int, 5, 0, 1, 20},
        // where the open and save dialogs start (Veusz dirname, the last
        // folder used, and dirname_usecwd: the working directory instead)
        {"dirname", QMetaType::QString, QString()},
        {"dirname_usecwd", QMetaType::Bool, false},
        // the page view
        {"plot_antialias", QMetaType::Bool, true},
        // how often the page is drawn again after a change, in ms (Veusz
        // PlotWindow.updateintervals: 0 never, -1 at once)
        {"plot_updatepolicy", QMetaType::Int, -1, 0, -1, 10000},
        // the interface's language (Veusz translation_file: a .qm file;
        // here also the code of a language Feusz has built in, such as
        // "ja"), read when Feusz starts
        {"translation_file", QMetaType::QString, QString()},
        // the user interface's colours (Veusz color_scheme, and color_*
        // there a pair of whether the default and the colour; here the
        // colour's name, empty for the default)
        {"color_scheme", QMetaType::QString, QStringLiteral("default")},
        // keyboard shortcuts changed (Feusz): "<action name>=<keys>"
        {"shortcuts", QMetaType::QStringList, QStringList(), 1000},
        {"color_page", QMetaType::QString, QString()},
        {"color_error", QMetaType::QString, QString()},
        {"color_command", QMetaType::QString, QString()},
        {"color_cntrlline", QMetaType::QString, QString()},
        {"color_cntrlcorner", QMetaType::QString, QString()},
        // the undo history (Feusz): how many steps it keeps, and how much
        // memory (MiB) the old datasets it holds may take
        {"undo_steps", QMetaType::Int, 1000, 0, 10, 100000},
        {"undo_memory_mb", QMetaType::Int, 256, 0, 16, 65536},
        // snapping to a grid on the page (Feusz), and its spacing in mm
        {"snap_grid", QMetaType::Bool, false},
        {"snap_grid_mm", QMetaType::Int, 5, 0, 1, 100},
        // the main window: its toolbars' icon size (Veusz' choice of 8 to
        // 64), its size and place, and its docked windows and toolbars
        // (as Qt saves them, in base64)
        {"toolbar_size", QMetaType::Int, 24, 0, 8, 64},
        // (Feusz) the preview of a function: x and y to one scale, a circle
        // round
        {"function_preview_equal", QMetaType::Bool, true},
        {"geometry_mainwindow", QMetaType::QString, QString()},
        {"geometry_mainwindowstate", QMetaType::QString, QString()},
        // looking for a newer release (Veusz vercheck_*: the last day
        // asked, as an ISO date, and the latest version then)
        {"vercheck_disabled", QMetaType::Bool, false},
        {"vercheck_last_done", QMetaType::QString, QString()},
        {"vercheck_latest", QMetaType::QString, QString()},
        // whether the tutorial has been offered (Veusz ask_tutorial)
        {"ask_tutorial", QMetaType::Bool, false},
        // how the data navigator groups datasets (Veusz navtree_grouping:
        // none, filename, type, size or tags; Feusz' folder, the default,
        // dataset hierarchy H2)
        {"navtree_grouping", QMetaType::QString, QStringLiteral("folder")},
        // (Feusz, dataset hierarchy H2) the data editor's sheets: one for
        // each "folder" or each "tag"
        {"dataeditor_sheets", QMetaType::QString, QStringLiteral("folder")},
        // the export dialog (Veusz export_*, its DPI box takes 10 to 10000)
        {"export_format", QMetaType::QString, QStringLiteral("pdf")},
        {"export_page", QMetaType::QString, QStringLiteral("single")},
        {"export_multipage", QMetaType::Bool, true},
        {"export_overwrite", QMetaType::Bool, false},
        // (Feusz, plan §7.4) PNG files exported with the document in them
        {"export_embed_document", QMetaType::Bool, false},
        // (Feusz, Veusz #113) the formats also written with the one chosen
        {"export_also", QMetaType::QString, QString()},
        {"export_antialias", QMetaType::Bool, true},
        {"export_quality", QMetaType::Int, 85, 0, 0, 100},
        {"export_DPI", QMetaType::Int, 100, 0, 10, 10000},
        {"export_background", QMetaType::QString, QStringLiteral("#ffffff00")},
        {"export_template_single", QMetaType::QString, QStringLiteral("%DOCNAME%")},
        {"export_template_multi", QMetaType::QString, QStringLiteral("%DOCNAME%_%PAGE00%")},
        // where it starts: "doc" (the document's), "cwd" or "prev"
        // (dirname_export, the last used)
        {"dirname_export_location", QMetaType::QString, QStringLiteral("doc")},
        {"dirname_export", QMetaType::QString, QString()},
        // the import dialog (Veusz import_lasttab and import_filterbrowse:
        // its last tab and the Browse dialog's last filter; Feusz also
        // keeps the folder last browsed, which Veusz forgets on quitting)
        {"import_lasttab", QMetaType::Int, 0, 0, 0, 100},
        {"import_filterbrowse", QMetaType::QString, QString()},
        // the import plugin last chosen (Veusz import_plugin)
        {"import_plugin", QMetaType::QString, QString()},
        {"dirname_import", QMetaType::QString, QString()},
    };
    return k;
}

// Veusz' History* widgets: what a dialog's boxes held last, keyed
// "<dialog>_<box>_History<kind>" as Veusz names them (Feusz' box names
// may have a dot: "<tab>.<box>"); a combo box's history keeps 50 entries
const Key* historyKey(const QString& name) {
    static const QRegularExpression re(QStringLiteral(
        "^[A-Za-z0-9]+_[A-Za-z0-9.]+_History(Combo|Check|SpinBox|ValueCombo)$"));
    const QRegularExpressionMatch m = re.match(name);
    if (!m.hasMatch() || name.size() > 200)
        return nullptr;
    // (one key for all of a kind: only its type, default and limits are used)
    static const Key combo{nullptr, QMetaType::QStringList, QStringList(), 50};
    static const Key check{nullptr, QMetaType::Bool, false};
    static const Key spinBox{nullptr, QMetaType::Int, 0};
    static const Key valueCombo{nullptr, QMetaType::QString, QString()};
    const QString kind = m.captured(1);
    return kind == QLatin1String("Combo")     ? &combo
           : kind == QLatin1String("Check")   ? &check
           : kind == QLatin1String("SpinBox") ? &spinBox
                                              : &valueCombo;
}

const Key* findKey(const QString& name) {
    for (const Key& k : keys())
        if (name == QLatin1String(k.name))
            return &k;
    return historyKey(name);
}

// `v` as the key's type, or nullopt if it is not of it
std::optional<QVariant> checked(const Key& k, const QVariant& v) {
    switch (k.type) {
    case QMetaType::Bool:
        if (v.metaType().id() == QMetaType::Bool)
            return v;
        break;
    case QMetaType::Int:
        // (JSON numbers are doubles, which have every int exactly)
        if (v.metaType().id() == QMetaType::Int || v.metaType().id() == QMetaType::LongLong ||
            v.metaType().id() == QMetaType::Double) {
            const double d = v.toDouble();
            if (!(d >= std::numeric_limits<int>::min() && d <= std::numeric_limits<int>::max()) ||
                d != std::trunc(d))
                break;
            const int i = int(d);
            if ((k.minimum == 0 && k.maximum == 0) || (i >= k.minimum && i <= k.maximum))
                return QVariant(i);
        }
        break;
    case QMetaType::QString:
        if (v.metaType().id() == QMetaType::QString)
            return v;
        break;
    case QMetaType::QStringList: {
        QStringList out;
        if (v.metaType().id() == QMetaType::QStringList) {
            out = v.toStringList();
        } else if (v.metaType().id() == QMetaType::QVariantList) {
            for (const QVariant& i : v.toList()) {
                if (i.metaType().id() != QMetaType::QString)
                    return std::nullopt;
                out << i.toString();
            }
        } else {
            return std::nullopt;
        }
        out.removeDuplicates();
        if (k.maxItems > 0 && out.size() > k.maxItems)
            out = out.mid(0, k.maxItems);
        return QVariant(out);
    }
    default:
        break;
    }
    return std::nullopt;
}

} // namespace

Preferences::Preferences(QString filename) : m_filename(std::move(filename)) {
    load();
}

Preferences& Preferences::instance() {
    static Preferences prefs(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
            .filePath(QStringLiteral("preferences.json")));
    return prefs;
}

void Preferences::load() {
    m_values.clear();
    QFile f(m_filename);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument json = QJsonDocument::fromJson(f.readAll());
    const QJsonObject top = json.object();
    // (another format or a later version: nothing taken from it)
    if (top.value(QLatin1String("format")).toString() != QLatin1String(kFormat) ||
        top.value(QLatin1String("version")).toInt() != kVersion)
        return;
    const QVariantMap values = top.value(QLatin1String("values")).toObject().toVariantMap();
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (const Key* k = findKey(it.key()))
            if (const auto v = checked(*k, it.value()))
                m_values.insert(it.key(), *v);
}

void Preferences::save() {
    m_saveError.clear();
    QJsonObject top;
    top.insert(QLatin1String("format"), QLatin1String(kFormat));
    top.insert(QLatin1String("version"), kVersion);
    top.insert(QLatin1String("values"), QJsonObject::fromVariantMap(m_values));
    QDir().mkpath(QFileInfo(m_filename).absolutePath());
    QSaveFile f(m_filename);
    if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(top).toJson()) < 0 || !f.commit())
        m_saveError = f.errorString();
}

QVariant Preferences::value(const QString& key) const {
    const Key* k = findKey(key);
    if (!k)
        throw Error(QStringLiteral("Unknown preference '%1'").arg(key));
    return m_values.value(key, k->def);
}

void Preferences::setValue(const QString& key, const QVariant& value) {
    const Key* k = findKey(key);
    if (!k)
        throw Error(QStringLiteral("Unknown preference '%1'").arg(key));
    const auto v = checked(*k, value);
    if (!v)
        throw Error(QStringLiteral("Wrong type or value for preference '%1'").arg(key));
    m_values.insert(key, *v);
    save();
}

void Preferences::setValues(const QVariantMap& values) {
    QVariantMap checkedValues;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        const Key* k = findKey(it.key());
        if (!k)
            throw Error(QStringLiteral("Unknown preference '%1'").arg(it.key()));
        const auto v = checked(*k, it.value());
        if (!v)
            throw Error(QStringLiteral("Wrong type or value for preference '%1'").arg(it.key()));
        checkedValues.insert(it.key(), *v);
    }
    m_values.insert(checkedValues);
    save();
}

void Preferences::reset(const QString& key) {
    if (!findKey(key))
        throw Error(QStringLiteral("Unknown preference '%1'").arg(key));
    m_values.remove(key);
    save();
}

void Preferences::resetAll() {
    m_values.clear();
    save();
}

void Preferences::addRecentFile(const QString& filename) {
    QStringList recent = recentFiles();
    const QString path = QDir::cleanPath(QFileInfo(filename).absoluteFilePath());
    recent.removeAll(path);
    recent.prepend(path);
    setValue(QStringLiteral("main_recentfiles"), recent);
}

void Preferences::removeRecentFile(const QString& filename) {
    QStringList recent = recentFiles();
    recent.removeAll(QDir::cleanPath(QFileInfo(filename).absoluteFilePath()));
    setValue(QStringLiteral("main_recentfiles"), recent);
}

QStringList Preferences::recentFiles() const {
    return value(QStringLiteral("main_recentfiles")).toStringList();
}

} // namespace feusz
