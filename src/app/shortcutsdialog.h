// SPDX-License-Identifier: GPL-3.0-or-later
// Changing the keyboard shortcuts of the main window's commands (plan
// §8.2; Veusz has none): each command of the menus with its shortcut,
// changed, cleared or reset to the default. The choices are kept in the
// preferences ("shortcuts": "<action name>=<keys>", only those changed).
#pragma once

#include <QDialog>
#include <QKeySequence>

#include <map>

class QAction;
class QKeySequenceEdit;
class QLabel;
class QMenuBar;
class QTreeWidget;
class QTreeWidgetItem;

namespace feusz::app {

class ShortcutsDialog : public QDialog {
    Q_OBJECT

public:
    explicit ShortcutsDialog(QMenuBar* menus, QWidget* parent = nullptr);
    void accept() override;

    // The shortcuts in the preferences applied to the actions below
    // `window` (named ones), others getting their defaults back; the
    // defaults are noted the first time
    static void applyShortcuts(QWidget* window);
    // an action's default shortcut
    static QKeySequence defaultShortcut(const QAction* action);

private:
    void fill(QMenuBar* menus);
    void choose(QTreeWidgetItem* item);
    void setKeys(const QKeySequence& keys);
    void showConflicts();

    QTreeWidget* m_tree;
    QKeySequenceEdit* m_edit;
    QLabel* m_conflict;
    std::map<QTreeWidgetItem*, QAction*> m_actions;
};

} // namespace feusz::app
