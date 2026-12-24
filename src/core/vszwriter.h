// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Writing documents as Veusz-compatible command scripts (.vsz / .fsz).
//
// The output is the same as Veusz' Document.saveToFile(): a header,
// SetCompatLevel(), the data commands, then the widget tree as
// Add/To/Set/SetToReference commands (Veusz Widget.getSaveText()).

#include <QString>
#include <QStringList>

namespace feusz {

class Document;
class SettingsGroup;
class Widget;

// (Feusz) Who is to read what is written. For Veusz (.vsz, .vszh5, .vst),
// what Veusz cannot read (Feusz' own settings and widget types) is written
// as comment lines starting with kFeuszCommentPrefix ("#feusz: "): Veusz
// skips them, Feusz restores them (restoreFeuszStatements()).
enum class Dialect { Feusz, Veusz };

// The dialect of a file name: Veusz for .vsz, .vszh5 and .vst
Dialect dialectOfFile(const QString& filename);

// Veusz Settings.saveText(): commands restoring non-default settings of
// `group`, with setting paths prefixed by `rootname`.
QString settingsSaveText(const SettingsGroup& group, const QString& rootname = {},
                         bool saveAll = false, Dialect dialect = Dialect::Feusz);

// Veusz Widget.getSaveText(): settings of `widget` followed by its
// children (Add ... autoadd=False, To(name), ..., To('..')).
QString widgetSaveText(const Widget& widget, bool saveAll = false,
                       Dialect dialect = Dialect::Feusz);

// (Feusz) What Veusz cannot read in the document: the paths of widgets of
// Feusz' own types, of Feusz' own settings changed from their defaults and
// of settings with a value of Feusz' own ("stacked-relative",
// "auto:<palette>"), and imports with Feusz' own arguments. A Veusz-format
// save keeps them only for Feusz, as comments, with the nearest value, or
// the data of the import, for Veusz.
QStringList feuszOnlyFeatures(const Document& doc);

// The data part of a saved document: datasets, preserved statements,
// dataset tags and custom definitions (Veusz saveToFile order).
// Linked files are written relative to `saveDir`, the directory of the
// saved file, if given. With `LinkedData::Embedded`, the datasets read
// from files are written as their values instead (Veusz returnCopy()),
// so the text needs no file (plan §7.5: a plot copied to Word).
enum class LinkedData { Linked, Embedded };
QString dataSaveText(const Document& doc, const QString& saveDir = {},
                     LinkedData linked = LinkedData::Linked, Dialect dialect = Dialect::Feusz);

// (Feusz, plan §7.6) The commands making the document's variables. For
// Veusz, constants of their values now (named "a_b" for "a/b"), and the
// commands themselves as comments for Feusz; `after` is what is written
// after the datasets and custom definitions (Veusz' part).
QString partsSaveText(const Document& doc, Dialect dialect, bool after);

// Veusz Evaluate.saveCustomDefinitions(): AddCustom() commands for the
// custom definitions (imports, definitions, colors, colormaps; Feusz'
// palettes, as comments for Veusz)
QString customsSaveText(const Document& doc, Dialect dialect = Dialect::Feusz);
// Veusz Evaluate.saveCustomFile(): a file of the custom definitions (.vsz,
// so for Veusz)
QString customsFileText(const Document& doc);

// Veusz exportStyleSheet(): every setting of the document's stylesheet
// (Set('StyleSheet/...') commands), and a file of them (.vst)
QString styleSheetSaveText(const Document& doc, Dialect dialect = Dialect::Feusz);
QString styleSheetFileText(const Document& doc, Dialect dialect = Dialect::Veusz);

// How to save: as the name's extension says, or as given
enum class SaveFormat { ByName, Text, Hdf5 };

// Atomically save a script or an HDF5 document (.fszh5 / .vszh5), in the
// dialect of its name. Throws Error without replacing the original file on
// failure.
void saveDocumentFile(const Document& doc, const QString& filename,
                      SaveFormat format = SaveFormat::ByName);

// Complete document file text.
QString documentSaveText(const Document& doc, const QString& saveDir = {},
                         LinkedData linked = LinkedData::Linked,
                         Dialect dialect = Dialect::Feusz);

} // namespace feusz
