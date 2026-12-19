// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The Data dock: datasets of the document with their dimensions, type,
// size and tags (cf. Veusz' data navigator).

#include <QStringList>
#include <QWidget>

class QLineEdit;
class QMenu;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace feusz {
class Dataset;
class Document;
} // namespace feusz

namespace feusz::app {

using feusz::Document;

class DataBrowser : public QWidget {
    Q_OBJECT

public:
    // `checkable`: each dataset has a check box (Veusz DatasetBrowser
    // checkable=True, used to choose datasets in dialogs)
    explicit DataBrowser(Document* doc, QWidget* parent = nullptr, bool checkable = false);

    QTreeWidget* view() const { return m_view; }
    // the rows that are datasets (not the groups), in order; a dataset
    // with several tags is in each of their groups
    QList<QTreeWidgetItem*> datasetItems() const;
    // Veusz DatasetBrowser grpnames: "none", "filename", "type", "size" or
    // "tags" (kept in the preference navtree_grouping)
    QString grouping() const { return m_grouping; }
    void setGrouping(const QString& grouping);
    // Veusz datasetContextMenu() Copy and Paste: the selected datasets'
    // values on the clipboard (as text too), and those there added
    void copySelected();
    void paste();
    // Veusz changeFilter(): only datasets whose name, type, file or tags
    // contain `text`
    void setFilterText(const QString& text);
    // Veusz' type of a dataset, e.g. "1D", "Expression" or "2D f(x,y)"
    static QString typeName(const Dataset& ds);
    // the names of the selected datasets, sorted
    QStringList selectedNames() const;
    void select(const QStringList& names);
    // Veusz checkedDatasets() / setCheckedDatasets(): sorted names of the
    // checked datasets that exist; checks kept while the list is rebuilt
    QStringList checkedNames() const;
    void setCheckedNames(const QStringList& names);
    // Veusz showContextMenu(): the menu for the selected datasets (the
    // caller owns it; null if none is selected)
    QMenu* createContextMenu();
    // Veusz getMenuUseAs(): the dataset settings in the document that
    // dataset `name` could be used in (their paths, the style sheet's left
    // out)
    QStringList useAsPaths(const QString& name) const;
    // the selected datasets deleted (Delete); if anything uses them, asks
    // first (dataset_editor.md §7.4)
    void deleteSelected();
    // Feusz (dataset_editor.md E9, E11): dataset `from` renamed `to`.
    // If anything refers to `from`, asks whether to change it too; tells
    // (message()) how many references to `to` now find the dataset.
    // Returns whether it was renamed.
    bool renameDataset(const QString& from, const QString& to);
    // the selected dataset's name edited in its row (F2)
    void editName();

signals:
    void errorMessage(const QString& message);
    // something to tell the user in passing (the status bar)
    void message(const QString& message);
    // The selected datasets changed (not emitted while the list is
    // rebuilt after a change to the document, unless the selection did)
    void selectedChanged(const QStringList& names);
    // Veusz _edit() and _edit_data(): dataset `name` to make again in the
    // dialog that made it, or to edit in the data editor
    void editRequested(const QString& name);
    void editDataRequested(const QString& name);
    // Veusz filenameContextMenu() _reload(): the datasets linked to these
    // files to read again
    void reloadRequested(const QStringList& filenames);
    // Feusz (dataset_editor.md §8.3): Paste with a table as text on the
    // clipboard (not datasets), to paste as new datasets
    void pasteTextRequested();

private:
    void rebuild();

    void emitSelected();

    Document* m_doc;
    QTreeWidget* m_view;
    class NameColumnFit* m_nameFit = nullptr; // (Veusz #430)
    QPushButton* m_groupButton;
    QLineEdit* m_filter;
    QString m_grouping;
    // Veusz filenameContextMenu(): for the files selected
    void fileMenu(QMenu* menu, const QStringList& files);
    QStringList m_selected; // as last emitted
    bool m_checkable;
    QStringList m_checked;
};

} // namespace feusz::app
