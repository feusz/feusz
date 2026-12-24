// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QString>

#include <utility>
#include <vector>

namespace feusz::app {

// Veusz settingdb colors: the user interface's colours, each the default
// unless chosen in the preferences (color_<name>, a colour's name; empty
// for the default): page (the paper), error and command (the console),
// cntrlline and cntrlcorner (the controls of the widget selected)
QColor uiColor(const QString& name);
QColor defaultUiColor(const QString& name);

// (Feusz) the colour of an error's text in the windows, on a dark scheme
// too
QColor errorTextColor();
// (Feusz) whether the application's colours are a dark scheme: its window
// colour darker than its text
bool darkScheme();
// the names, in Veusz' order
const std::vector<QString>& uiColorNames();

// Veusz color_schemes (the preference color_scheme): the name kept and
// the text shown
const std::vector<std::pair<QString, QString>>& colorSchemes();
// Veusz VeuszApp.startup(): the scheme in the preferences applied to the
// application (again when changed: back to the style and palette it
// started with first)
void applyColorScheme();

} // namespace feusz::app
