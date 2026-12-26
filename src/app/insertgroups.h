// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz) What can be added to the page, from the large to the small: the
// submenus of the Insert menu and the buttons of the Plot mode's bar.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

class QAction;
class QMenu;

namespace feusz::app {

struct InsertGroup {
    struct Part {
        const char* heading; // (nullptr: none)
        QStringList types;   // (empty: a line between two of them)
    };
    const char* name; // of the bar's button (nullptr: in the menu only)
    const char* title;
    const char* tip;
    const char* icon;
    QList<Part> parts;
};

const QList<InsertGroup>& insertGroups();
// (translated: a title, a tip or a heading of theirs)
QString insertText(const char* text);

// A line of `menu` that names what is under it. (QMenu::addSection() gives a
// mere line in some styles, such as Windows')
QAction* addMenuHeading(QMenu* menu, const QString& text);

} // namespace feusz::app
