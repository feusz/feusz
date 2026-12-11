// SPDX-License-Identifier: GPL-3.0-or-later
// The icons Feusz shows on its menus and toolbars: Veusz' (veusz/icons,
// copied to src/app/icons with their licence, LICENSE-icons) by the names
// Veusz gives them, e.g. "kde-document-open" or "button_graph".
#pragma once

#include <QIcon>
#include <QString>

namespace feusz::app {

// Veusz utils.getIcon(): the icon called `name`, null if there is none
QIcon icon(const QString& name);

// Feusz' application icon (src/app/appicon/feusz.svg; provisional until the
// final icon is made)
QIcon appIcon();

} // namespace feusz::app
