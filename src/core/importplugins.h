// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' bundled import plugins (veusz/plugins/importplugin.py), read
// natively: QDP, Numpy NPY and NPZ, binary and Gnuplot 2D files.
#pragma once

#include "core/dataset.h"

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <map>
#include <memory>
#include <vector>

namespace feusz {

// Whether Feusz reads files like Veusz' import plugin `name` (its
// ImportPlugin.name, as ImportFilePlugin() gives it).
bool hasImportPlugin(const QString& name);

// Veusz ImportPlugin.doImport() of plugin `name` for `filename` (found
// already), with the plugin's `fields` (missing ones take their defaults).
// Returns the datasets by name. Throws feusz::Error if the file cannot be
// read or is not valid.
using ImportedDatasets = std::map<QString, std::shared_ptr<const Dataset>>;
ImportedDatasets importWithPlugin(const QString& name, const QString& filename,
                                  const QString& encoding, const QVariantMap& fields);

// A field of an import plugin (Veusz plugins/field.py): what a user gives
// it, as its value is passed in `fields`
struct ImportPluginField {
    enum class Kind {
        Text,      // QString
        TextMulti, // PyTuple of QString (Veusz FieldTextMulti)
        Bool,
        Int,
        Float,
        Combo // one of `items` (QString)
    };
    Kind kind = Kind::Text;
    QString name, descr;
    QVariant defaultValue;
    QStringList items;
    int minimum = -9999999, maximum = 9999999; // (Int)
};

// An import plugin as Veusz' import dialog shows it (Veusz ImportPlugin)
struct ImportPluginInfo {
    QString name, author, description;
    QStringList extensions; // file extensions, with the dot
    std::vector<ImportPluginField> fields;
};

// The plugins Feusz reads, as Veusz registers them (importpluginregistry;
// its example plugin is left out)
const std::vector<ImportPluginInfo>& importPlugins();

// Veusz ImportPlugin.getPreview(): text showing `filename` as plugin
// `name` reads it, and whether it may be imported. Numpy arrays are
// shown with Feusz' own formatting, not numpy's.
struct ImportPluginPreview {
    QString text;
    bool ok = false;
};
ImportPluginPreview importPluginPreview(const QString& name, const QString& filename,
                                        const QString& encoding, const QVariantMap& fields);

} // namespace feusz
