// SPDX-License-Identifier: GPL-3.0-or-later
// The icons Feusz shows on its menus and toolbars: Veusz' (veusz/icons,
// copied to src/app/icons with their licence, LICENSE-icons) by the names
// Veusz gives them, e.g. "kde-document-open" or "button_graph"; and Feusz'
// own, "feusz-...", lines of one colour that follow the colour scheme.
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

namespace feusz::app {

// Veusz utils.getIcon(): the icon called `name`, null if there is none
QIcon icon(const QString& name);
// One of Feusz' own in `color` instead of the text's, for a button filled
// with another colour
QIcon icon(const QString& name, const QColor& color);

// The colour of what is chosen and of a mode's main command: the
// palette's highlight, made to stand out from the window's colour; Feusz'
// blue if that is a grey, which looks like something that cannot be used
QColor accentColor();

// Feusz' application icon (src/app/appicon/feusz.svg; provisional until the
// final icon is made)
QIcon appIcon();

} // namespace feusz::app
