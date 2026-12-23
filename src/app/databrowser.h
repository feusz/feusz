// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The Data dock: datasets of the document with their dimensions, type,
// size and tags (cf. Veusz' data navigator).

#include <QSet>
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
    // "tags", and (Feusz, dataset hierarchy H2) "folder": the folders of
    // the datasets' names as a tree (kept in the preference
    // navtree_grouping)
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
    // (Feusz, dataset hierarchy H2) the paths of the selected folders,
    // sorted (the Folder grouping)
    QStringList selectedFolders() const;
    // (Feusz, dataset hierarchy H2) datasets `names` and folders `folders`
    // moved into folder `folder` ("" the top level), the references
    // following, one undo step. Says why if they cannot be; returns
    // whether they were.
    bool moveToFolder(const QStringList& names, const QStringList& folders,
                      const QString& folder);
    // (Feusz, dataset hierarchy H2) folder `from` renamed (moved) `to`,
    // its datasets with it, the references following, one undo step
    bool renameFolder(const QString& from, const QString& to);
    void select(const QStringList& names);
    // (Feusz, dataset hierarchy H4) the widgets selected in the tree (the
    // current first): the folder of the first's data scope is marked
    void setSelectedWidgets(const QStringList& paths);
    // that folder ("" the top level)
    QString selectedScope() const { return m_scope; }
    // the data scope of the selected widgets set to `folder`, one undo
    // step; whether it was
    bool useAsDataScope(const QString& folder);
    // (Feusz, dataset hierarchy H5) datasets `names` written to the HDF5
    // file `filename`, their folders as groups; whether they were (else
    // errorMessage())
    bool exportHdf5(const QStringList& names, const QString& filename);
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
    void editDataRequested(const QStringList& names);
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
    QSet<QString> m_collapsed; // (the folders closed)
    QStringList m_widgets;     // (the widgets selected in the tree)
    QString m_scope;           // (the data scope of the first)
    void markScope();
    void askExportHdf5(const QStringList& names, const QString& base);
    // (Feusz, dataset hierarchy H2) a folder asked for (the top level "/")
    QString askFolder(const QString& title, bool* ok);
    bool m_checkable;
    QStringList m_checked;
};

} // namespace feusz::app
