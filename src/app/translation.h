// SPDX-License-Identifier: GPL-3.0-or-later
// Feusz' interface in other languages (plan §8.1; Veusz
// slotStartApplication(): its translation_file preference, or
// --translation)
#pragma once

#include <QString>
#include <QStringList>

namespace feusz::app {

// The languages Feusz has translations of, built in (codes such as "ja"
// and "de_DE"), sorted
QStringList builtInLanguages();

// The name of a built-in language as its speakers write it ("日本語")
QString languageName(const QString& code);

// Loads `which`: a built-in language's code, or a .qm file, together with
// Qt's own translation of that language (its standard dialogs) when Qt
// has one. Empty: none. Returns an empty string on success, otherwise the
// problem. Only the first translation loaded is used.
QString installTranslation(const QString& which);

// A text of the widget specs (a setting's or group's name or description,
// a widget's description) in the language loaded (spectexts.cpp lists
// them for lupdate, in the context "VeuszSpec")
QString specText(const QString& text);

} // namespace feusz::app
