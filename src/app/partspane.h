// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The common frame of the modes that edit the parts of
// a document beside its datasets (variables, functions, operations): the
// parts with their values on the left, in their folders; the editor of the
// one chosen in the middle; on the right what it gives, what it uses and
// where it is used.
//
// A mode derives from it: what is listed (rows()), the editor (its widgets
// in editorLayout() and previewLayout(), filled by load()), and how a new
// part is made (create()).
#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;
class QVBoxLayout;

namespace feusz {
class Document;
class Operation;
} // namespace feusz

namespace feusz::app {

class PageView;

class PartsPane : public QWidget {
    Q_OBJECT

public:
    PartsPane(Document* doc, QWidget* parent);

    QTreeWidget* list() const { return m_list; }
    // where the part shown is used, and what it uses: a click goes there
    QListWidget* usages() const { return m_usages; }
    QListWidget* inputs() const { return m_inputs; }
    QLineEdit* nameEdit() const { return m_name; }
    // (knowledge.md §3.1) the page beside the editor: page `page`, what is
    // added goes into `target` on it (empty: none). If only another page
    // shows the part, that one.
    void setPage(const QString& page, const QString& target);
    PageView* pageView() const { return m_page; } // (null until it is shown)
    // whether the page is shown, not the preview of the part alone: the
    // preview if there is one, until the page is chosen
    bool showsPage() const;
    void setShowsPage(bool page);
    // the part shown has been added to the page: shown there until another
    // is, unless the preview was chosen
    void showAdded();

    // why the part shown has no value, or the last change was refused
    // (empty: neither)
    QString problem() const;

    // The part shown in the editor (empty: none), chosen in the list
    const QString& current() const { return m_current; }
    bool select(const QString& name);
    QStringList names() const;

    // The buttons of the list
    QString addNew();
    void duplicateCurrent();
    void removeCurrent();
    // the part shown given another name, what refers to it with it
    void renameCurrent(const QString& name);

signals:
    // something to tell the user in passing
    void message(const QString& message);
    // a usage or an input clicked: a widget, a dataset or a part to show
    void widgetRequested(const QString& path);
    void nameRequested(const QString& name);
    // the editor filled with part `name` (again, if it has changed)
    void shown(const QString& name);

protected:
    struct Row {
        QString name;
        QString value;         // its second column
        QString problem = {};  // (shown as an error)
        QString note = {};     // a tooltip
        bool editable = true;  // (else it is made elsewhere)
        QString group = {};    // a heading it is under, not its folder
    };
    virtual QList<Row> rows() const = 0;
    // the editor filled with part `name` (empty: nothing to edit)
    virtual void load(const QString& name) = 0;
    // a new part made in the document; its name
    virtual QString create() = 0;
    // a copy of `name` made, named `copy`
    virtual void copy(const QString& name, const QString& copy) = 0;
    virtual void remove(const QString& name) = 0;
    virtual void rename(const QString& from, const QString& to) = 0;

    Document* document() const { return m_doc; }
    QFormLayout* editorForm() const { return m_form; }
    QVBoxLayout* editorLayout() const { return m_editorLayout; }
    QVBoxLayout* previewLayout() const { return m_previewLayout; }
    // `edit` run; feusz::Error shown under the editor. Whether it worked
    bool attempt(const std::function<void()>& edit);
    void showProblem(const QString& problem);
    // what is said while nothing is chosen: what the mode is for
    void setEmptyText(const QString& text);
    // the buttons under the list, for a mode to add its own
    QMenu* newMenu();
    // (called by the constructor of a mode, once it can answer rows())
    void refresh();
    // fields that put names into expressions: a menu of what there is
    void addInsertButton(QLineEdit* edit);

    // `picture` of the part alone, shown in place of the page if chosen;
    // told when it is, to draw it
    void setPicture(QWidget* picture);
    virtual void pictureShown() {}
    // whether there is one of the part shown
    virtual bool hasPicture() const { return true; }
    // `option` of the picture, beside the choice of it; shown with it
    void setPictureOption(QWidget* option);
    void updatePage();

    void showEvent(QShowEvent* event) override;

private:
    void documentChanged();
    void rebuildList();
    void loadCurrent();
    void updateUses();

    Document* m_doc;
    QTreeWidget* m_list;
    QLineEdit* m_filter;
    QPushButton *m_new, *m_duplicate, *m_remove;
    QWidget* m_editor;
    QLineEdit* m_name;
    QFormLayout* m_form;
    QVBoxLayout *m_editorLayout, *m_previewLayout;
    QLabel *m_problem, *m_empty;
    QPushButton* m_madeBy;
    QListWidget *m_inputs, *m_usages;
    QLabel *m_inputsTitle, *m_usagesTitle, *m_pageTitle;
    QVBoxLayout* m_pageLayout;
    PageView* m_page = nullptr;
    QWidget* m_pictureSwitch;
    QToolButton *m_showPage, *m_showPicture;
    QWidget *m_picture = nullptr, *m_pictureOption = nullptr;
    std::optional<bool> m_pageChosen;
    QString m_added; // (showAdded())
    QString m_pagePath, m_target;
    QStringList m_usedIn; // (paths of widgets)
    QString m_current;
    QString m_refused; // (the last change's)
    bool m_dirty = true;
    bool m_updating = false;
    QStringList m_collapsed;
};

} // namespace feusz::app
