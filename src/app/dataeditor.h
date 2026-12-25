// SPDX-License-Identifier: GPL-3.0-or-later
// The dataset editor (Veusz dialogs/dataeditdialog.py): the values of
// the datasets selected in a data browser as a table to edit, and a
// panel saying where they are used, with buttons to duplicate and add
// datasets. Veusz shows it as a dialog with its own list of datasets;
// Feusz shows it in the main window's Data mode (docs/plan/
// dataset_editor.md E1-E3), the table in the middle, the Data pane
// choosing the datasets and the panel under it.
#pragma once

#include <QPointer>
#include <QSet>
#include <QWidget>

#include <functional>
#include <map>
#include <memory>
#include <vector>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;
class QTabBar;
class QTableWidget;
class QTableView;

namespace feusz {
class Document;
class Operation;
} // namespace feusz

namespace feusz::app {

class DataBrowser;
class DataTableModel;

// Feusz (dataset_editor.md §6.1): the table's header in two levels: a
// column's dataset (above, across its columns) and what it is of it
// (below), and under the dataset's name its type (as the Data pane gives
// it: "1D", "Text", "Expression", ...)
enum DataHeaderRole { DatasetHeaderRole = Qt::UserRole + 10, ColumnHeaderRole, DatasetTypeRole };

class DataEditor : public QWidget {
    Q_OBJECT

public:
    // `browser` chooses the datasets shown
    DataEditor(Document* doc, DataBrowser* browser, QWidget* parent = nullptr);
    ~DataEditor() override;

    // Veusz recreate_register: datasets a dialog can show again as they
    // were made (expressions, ranges, ...)
    static bool canRecreate(const Document& doc, const QString& name);

    // Veusz selectDataset()
    void selectDatasets(const QStringList& names);

    DataBrowser* browser() const { return m_browser; }
    QTableView* table() const { return m_table; }
    // Feusz (dataset_editor.md §4): where the datasets selected in the
    // Data pane are used,
    // one item per widget setting or derived dataset; a click on a
    // widget's asks for it in the Plot mode (widgetRequested)
    QListWidget* usages() const { return m_usages; }
    // Feusz (dataset_editor.md §6.2): the current cell's value with all
    // its digits, or the expression of a column made by one
    QLineEdit* formulaBar() const { return m_formula; }
    // Feusz (dataset_editor.md §6.3): the sum, mean, minimum, maximum and
    // count of the selected cells (empty for one cell or none)
    QString selectionSummary() const;
    // the find and replace bar (Ctrl+F, Ctrl+H), shown with `replace`
    void showFind(bool replace = false);
    // the next cell containing `text` (ignoring case) after the current
    // one, made current; false if there is none
    bool findNext(const QString& text);
    // `text` replaced in every cell, one undo step; how many changed
    int replaceAll(const QString& text, const QString& with);
    // only the rows with a cell containing `text` shown (the data stay)
    void setRowFilter(const QString& text);
    // Feusz (dataset_editor.md E7): the sheets under the table, the Data
    // pane's selection first, then one for each tag showing the datasets
    // with it
    QTabBar* sheets() const { return m_sheets; }
    // Feusz (dataset_editor.md E8): the rows of all the datasets shown
    // sorted by the current cell's column, one undo step; only when they
    // have one length and can all be edited (else says why)
    bool sortRows(bool descending);
    // Feusz (dataset_editor.md §6.1): the datasets shown in this order (a
    // header dragged moves its dataset's columns); only how they are
    // shown, not saved
    QStringList shownDatasets() const { return m_names; }
    // Feusz (dataset_editor.md §8.3): the clipboard's table as a draft of
    // new datasets in place of the table, its guessed names, types and
    // error columns to change, then made datasets (Create, one undo step)
    // or dropped (Cancel). False if the clipboard has no table.
    bool pasteAsNew();
    // Feusz (dataset_editor.md §6.2): the "+" at the right: dataset
    // `name` made of `value`, "=EXPR" for an expression dataset (Veusz
    // SetDataExpression(..., linked=True)), else the number or text
    // repeated down the longest dataset shown; shown with the others.
    // False, saying why, if it cannot be made.
    bool newColumn(const QString& name, const QString& value);
    // Feusz: the tag of the sheet shown, empty for the Selection sheet.
    // Datasets made from the editor (the "+") get it.
    QString sheetTag() const;
    // (Feusz, dataset hierarchy H2) the sheets: one for each folder with
    // datasets (true, the default) or for each tag (the preference
    // dataeditor_sheets)
    bool sheetsByFolder() const { return m_sheetsByFolder; }
    void setSheetsByFolder(bool byFolder);
    // the folder of the sheet shown (sheets by folder), else empty.
    // Datasets made from the editor (the "+") are made in it.
    QString sheetFolder() const;
    // Feusz: the "+" after the last column: its menu, of new datasets of a
    // type, of a value or an expression, and of operations
    QMenu* newMenu() const { return m_newMenu; }
    // Feusz: a new dataset of `kind` (0 numbers, 1 text, 2 date/times) as
    // long as the longest dataset shown, named "new dataset" (1, 2, ...),
    // tagged as the sheet is (sheetTag()) and shown with the others; its
    // name then edited in the header. Returns its name.
    QString addDataset(int kind);
    // Feusz: dataset `from` renamed `to` from the header (as the Data pane
    // renames, asking about the places that use it), still shown
    bool renameDataset(const QString& from, const QString& to);
    // Feusz: the name of dataset `name` edited in the header
    void editDatasetName(const QString& name);
    // Feusz: 1D dataset `name` converted to `kind` (0 numbers, 1 text,
    // 2 date/times; datasetedit::withKind()), one undo step. False,
    // saying why, if it cannot be.
    bool setDatasetType(const QString& name, int kind);
    // Feusz: what the "+" menu offers as operations (the main window's
    // Create…, Filter…, Data > Operations, ...), filled when first shown.
    // Datasets they make while their dialog is open are shown here, with
    // the sheet's tag.
    void setOperations(std::function<void(QMenu*)> fill) { m_fillOps = std::move(fill); }
    // Feusz: (called by an operation of that menu) `dialog` is where it
    // makes its datasets: those made while it is the active window, until
    // it closes, are shown here (a dialog already open is not found
    // otherwise)
    void watchOperation(QWidget* dialog);
    // (the draft, while shown)
    QWidget* pasteDraft() const { return m_draft; }
    // the panel of where the selected datasets are used, with the
    // buttons (laid out below the table until put under the Data pane)
    QWidget* panel() const { return m_panel; }

signals:
    // the Import… button (Veusz slotDatasetImport)
    void importRequested();
    // the Create… button (Veusz slotDatasetCreate)
    void createRequested();
    // something to tell the user in passing (the status bar)
    void message(const QString& message);
    // selectionSummary() changed
    void summaryChanged(const QString& summary);
    // (§4) a usage clicked: widget `path` to show in the Plot mode
    void widgetRequested(const QString& path);
    // (Feusz) the editor to be shown (the Data mode): a dataset made new
    void editorRequested();

private:
    // the Data pane's selection shown (on its sheet)
    void datasetsSelected(const QStringList& names);
    void showDatasets(const QStringList& names);
    void updateSheets();
    void fillDraft();
    void createFromDraft();
    void closeDraft();
    void sheetChosen(int index);
    void updateButtons();
    void updateUsages();
    void columnMoved(int logical, int oldVisual, int newVisual);
    void usageClicked(QListWidgetItem* item);
    void duplicateDatasets();
    void newDataset(int kind);
    // the datasets just made shown with those shown (on the Selection
    // sheet; a tag's sheet shows them as they have its tag)
    void showAdded(const QStringList& names);
    // the header's band double-clicked: the name (line 0) or type edited
    void editBand(int logical, int line);
    void headerMenu(const QPoint& pos);
    QMenu* typeMenu(const QString& name, QWidget* parent);
    // datasets made by an operation chosen from the "+"
    void operationChosen();
    void beginAdoption();
    void stopAdopting();
    void documentChangedWhileAdopting();
    // the datasets made since those in m_before (added to it)
    QStringList newSince();
    // datasets made by the operation tagged as its sheet (in the last undo
    // step if `join`: it made them), or shown
    void adopt(const QStringList& names, bool join);
    // the name being edited in the header renamed, as leaving it does
    void finishNameEdit();
    // Veusz slotCopy(), and Feusz (dataset_editor.md E12): the selected
    // cells as text and as an HTML table, with the columns' names first
    // if `names`
    void copyCells(bool names = false);
    // Feusz (dataset_editor.md §8.1): "copy as", with the names
    enum class CopyFormat { Csv, Markdown, Latex };
    void copyCellsAs(CopyFormat format);
    QList<QStringList> selectedCells(bool names) const;
    // Feusz (dataset_editor.md E5): the clipboard's table pasted at the
    // current cell, adding rows as needed; one value fills the selection.
    // One undo step.
    void pasteCells();
    // Veusz slotDeleteRow(), slotInsertRow(), for the selected rows
    void deleteRow();
    void insertRow();
    QList<int> selectedRows() const;
    // Feusz (dataset_editor.md §6.2): editing the selected cells, each an
    // undo step
    std::map<int, std::vector<int>> selectedColumns() const;
    void editCells(const QString& description, const std::function<int(DataTableModel&)>& edit);
    void fillSelection(const QString& text);
    void clearCells();
    void fillDown();
    void fillSeries();
    void fillBlanks();
    void extendSelection(int toRow);
    void updateFormula();
    void commitFormula();
    void applyRowFilter();
    void replaceOne();
    void apply(std::unique_ptr<Operation> op);

    Document* m_doc;
    DataBrowser* m_browser;
    QTableView* m_table;
    QListWidget* m_usages;
    QLabel* m_begin; // (shown while there are no datasets)
    QLineEdit* m_formula;
    QLineEdit* m_rowFilter;
    QWidget* m_findBar;
    QLineEdit *m_findText, *m_replaceText;
    QWidget* m_replaceRow;
    bool m_lowFirst = false; // 2D grids shown lowest y first
    QTabBar* m_sheets;
    bool m_sheetsByFolder = true;
    // the paste draft (§8.3)
    QWidget* m_draft;
    QCheckBox* m_draftHeader;
    QTableWidget* m_draftColumns;
    QLabel* m_draftError;
    QList<QStringList> m_pasteRows;
    QWidget* m_linkBanner; // (E6)
    QLabel* m_linkText;
    QWidget* m_newBar; // (the "+")
    QLineEdit *m_newName, *m_newValue;
    QWidget* m_panel;
    QPushButton* m_duplicate;
    QStringList m_names; // shown in the table
    QMenu* m_newMenu;
    QMenu* m_opsMenu;
    std::function<void(QMenu*)> m_fillOps;
    // (operations from the "+": the datasets, undo steps and windows
    // there were as the menu opened, and its sheet's tag; those of the
    // operation chosen; the dialog whose datasets are shown)
    QSet<QString> m_menuBefore;
    qsizetype m_menuSteps = 0;
    QList<QWidget*> m_menuWindows;
    QString m_menuTag;
    bool m_menuShown = false;
    QSet<QString> m_before;
    qsizetype m_stepsBefore = 0;
    QString m_adoptTag;
    bool m_adopting = false;
    QPointer<QWidget> m_opDialog;
};

} // namespace feusz::app
