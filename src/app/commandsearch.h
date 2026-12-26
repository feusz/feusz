// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, knowledge.md §3.1) Ctrl+Shift+P: every command of the menus, the
// widgets, the datasets, the variables, the functions and the operations,
// found by typing part of their names. What is typed is never run as Python.
#pragma once

#include <QDialog>
#include <QList>
#include <QString>

#include <functional>

class QAction;
class QLineEdit;
class QListWidget;
class QMenuBar;

namespace feusz::app {

class CommandSearch : public QDialog {
    Q_OBJECT

public:
    struct Entry {
        QString text;   // what is shown and searched
        QString detail; // where it is: "Insert", "widget", ...
        QString keys;   // its shortcut
        QString also;   // searched, not shown (the untranslated name)
        QString why;    // why it cannot be done now (empty: it can)
        std::function<void()> run;
    };

    CommandSearch(QList<Entry> entries, QWidget* parent);

    // the commands of a menu bar, with the menus they are in
    static QList<Entry> commandsOf(QMenuBar* bar);

    // the entries `text` finds, the best first: each of its words is in the
    // entry; those beginning with it, then those with a word that does
    QList<int> found(const QString& text) const;

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void fill();
    void runCurrent();

    QList<Entry> m_entries;
    QLineEdit* m_edit;
    QListWidget* m_list;
};

} // namespace feusz::app
