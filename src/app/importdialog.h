// SPDX-License-Identifier: GPL-3.0-or-later
// The data import dialog (Veusz dialogs/importdialog.py ImportDialog): a
// file, its encoding and a preview, a tab for each way of reading it
// (Veusz dataimport/dialog_*.py), and what all imports share: linking,
// a prefix and suffix for the dataset names, and tags. Imports are made
// with the command interface, as undoable operations.
#pragma once

#include <QDialog>
#include <QStringList>

#include <memory>

class QCheckBox;
class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QLabel;
class QPushButton;
class QTabWidget;

namespace feusz {
class CommandInterface;
class Dataset;
class Document;
} // namespace feusz

namespace feusz::app {

class DialogHistory;

// Veusz Dataset.description(): "1D (length 5)", "Text (length 3)", ...
QString datasetDescription(const Dataset& ds);

// Veusz ImportTab: one way of importing a file
class ImportTab : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;

    // What all imports share (Veusz doImport() arguments)
    struct Args {
        QString filename;
        bool linked = true;
        QString encoding;
        QString prefix, suffix; // ($FILENAME replaced)
    };

    // the file extensions (lower case, with the dot) it reads
    virtual QStringList fileTypes() const = 0;
    // Veusz filefilter: the name of its files in the Browse dialog
    // (none: not listed)
    virtual QString fileFilter() const { return {}; }
    // Veusz useFiletype(): chosen for a file of extension `ext`
    virtual void useFileType(const QString& ext) { Q_UNUSED(ext); }
    virtual void reset() = 0;
    // Veusz doPreview(): shows the file; whether it may be imported
    virtual bool preview(const QString& filename, const QString& encoding) = 0;
    // Veusz doImport(): imports, returning the lines to show (throws
    // feusz::Error)
    virtual QStringList import(CommandInterface& ci, const Args& args) = 0;
    // shows the result (Veusz: in the tab's preview)
    virtual void showResult(const QStringList& lines) = 0;
    // shows an import's error (Veusz: a message box, or in the preview)
    virtual void showError(const QString& message);

signals:
    // an option the preview depends on changed
    void previewChanged();

protected:
    // "name: description" for each dataset, in the order given
    static QStringList descriptions(const Document& doc, const QStringList& names);
    // Veusz retnDatasetInfo(): the datasets read, sorted, and whether
    // they were linked
    static QStringList datasetInfo(const Document& doc, QStringList names, const Args& args);
};

class ImportDialog : public QDialog {
    Q_OBJECT

public:
    explicit ImportDialog(Document* doc, QWidget* parent = nullptr);
    ~ImportDialog() override;

    // the file imported (the first, if several)
    QString fileName() const;
    void setFileName(const QString& name);
    // (Feusz, dataset hierarchy H2) the files imported: one, or several
    // in quotes ("a.csv" "b.csv"), each read the same way
    QStringList fileNames() const;
    void setFileNames(const QStringList& names);
    // (Feusz, dataset hierarchy H2) the folder the datasets go to, with
    // $BASENAME, $FILENAME and $DIRNAME standing for each file's
    // ($BASENAME by default; empty: the top level)
    QString folder() const;
    void setFolder(const QString& folder);
    // the folder datasets from `file` go to ("" the top level), or empty
    // with `problem` set if it is not a valid folder
    QString folderFor(const QString& file, QString* problem = nullptr) const;
    // Veusz guessImportTab(): the tab reading files of this extension
    void guessTab();
    QTabWidget* tabs() const { return m_tabs; }
    QPushButton* importButton() const { return m_import; }
    // what the last import showed
    QStringList lastResult() const { return m_result; }

public slots:
    void doImport();
    void reset();

protected:
    // (Feusz) a file dropped on the dialog is the one imported
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    QString batchFolderProblem(const QStringList& files) const;
    void updatePreview();
    // where the datasets go, and whether they can be imported
    void updateTarget();
    // Veusz slotTabChanged(): file names completed with the tab's types
    void updateCompleter();
    void browse();
    // Veusz slotClipButtonClicked(): the file "{clipboard}"
    void useClipboard();
    bool readsClipboard() const;
    // Veusz getPrefixSuffix(): $FILENAME (and, Feusz, $BASENAME and
    // $DIRNAME) of `file`
    QString substituted(const QString& text, const QString& file) const;
    // (Feusz) the document's folders offered in the Folder box
    void updateFolders();

    std::unique_ptr<CommandInterface> m_ci;
    bool m_previewed = false; // the tab could read the file
    QComboBox* m_file;
    QComboBox* m_encoding;
    QTabWidget* m_tabs;
    QCheckBox* m_linked;
    QComboBox* m_prefix;
    QComboBox* m_suffix;
    QComboBox* m_tags;
    QComboBox* m_folder;
    QLabel* m_fileCount;
    QLabel* m_target;
    QPushButton* m_import;
    QStringList m_result;
    DialogHistory* m_history = nullptr;
};

} // namespace feusz::app
