// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Writing documents as Veusz-compatible command scripts (.vsz / .fsz).
//
// The output is the same as Veusz' Document.saveToFile(): a header,
// SetCompatLevel(), the data commands, then the widget tree as
// Add/To/Set/SetToReference commands (Veusz Widget.getSaveText()).

#include <QString>

namespace feusz {

class Document;
class SettingsGroup;
class Widget;

// Veusz Settings.saveText(): commands restoring non-default settings of
// `group`, with setting paths prefixed by `rootname`.
QString settingsSaveText(const SettingsGroup& group, const QString& rootname = {},
                         bool saveAll = false);

// Veusz Widget.getSaveText(): settings of `widget` followed by its
// children (Add ... autoadd=False, To(name), ..., To('..')).
QString widgetSaveText(const Widget& widget, bool saveAll = false);

// The data part of a saved document: datasets, preserved statements,
// dataset tags and custom definitions (Veusz saveToFile order).
// Linked files are written relative to `saveDir`, the directory of the
// saved file, if given. With `LinkedData::Embedded`, the datasets read
// from files are written as their values instead (Veusz returnCopy()),
// so the text needs no file (plan §7.5: a plot copied to Word).
enum class LinkedData { Linked, Embedded };
QString dataSaveText(const Document& doc, const QString& saveDir = {},
                     LinkedData linked = LinkedData::Linked);

// Veusz Evaluate.saveCustomDefinitions(): AddCustom() commands for the
// custom definitions (imports, definitions, colors, colormaps)
QString customsSaveText(const Document& doc);
// Veusz Evaluate.saveCustomFile(): a file of the custom definitions
QString customsFileText(const Document& doc);

// Veusz exportStyleSheet(): every setting of the document's stylesheet
// (Set('StyleSheet/...') commands), and a file of them (.vst)
QString styleSheetSaveText(const Document& doc);
QString styleSheetFileText(const Document& doc);

// Atomically save a script or an HDF5 document (.fszh5 / .vszh5).
// Throws Error without replacing the original file on failure.
void saveDocumentFile(const Document& doc, const QString& filename);

// Complete document file text.
QString documentSaveText(const Document& doc, const QString& saveDir = {},
                         LinkedData linked = LinkedData::Linked);

} // namespace feusz
