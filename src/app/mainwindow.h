// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "documentsession.h"
#include "pageview.h"
#include "plugindialog.h"
#include "render/export.h"

#include <QMainWindow>
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QPointer>
#include <QSize>
#include <QUrl>

#include <array>
#include <memory>
#include <vector>

class QAction;
class QFileSystemWatcher;
class QFrame;
class QLabel;
class QMenu;
class QMimeData;
class QScrollArea;
class QStackedWidget;
class QToolButton;
class QToolBar;
class QTimer;
class QTreeView;

class QPagedPaintDevice;

namespace feusz::ole {
class EditChannel;
}

namespace feusz {
class CommandInterface;
class Document;
class Widget;
} // namespace feusz

namespace feusz::app {

class CommandSearch;
class ConsoleWindow;
class DataBrowser;
class DataEditor;
class AnalysisPane;
class FunctionsPane;
class PartsPane;
struct InsertGroup;
class VariablesPane;
class FormattingTabs;
class NameColumnFit;
class PropertyEditor;
class TutorialDock;
class WidgetTreeModel;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Open a document file, replacing the current document. Returns
    // false (after telling the user) if it could not be loaded.
    bool openFile(const QString& filename, bool interactive = true);
    // Write the document to `filename` (text or HDF5). Returns success.
    bool saveFile(const QString& filename);
    QString fileName() const { return m_filename; }
    // Veusz Document.isBlank(): the window has no document of its own yet
    // (unchanged, never saved or opened, and no embedded plot), so a
    // document opened may take its place
    bool isBlank() const;
    // (Feusz) the window showing the document `filename`, if any
    static MainWindow* showing(const QString& filename);
    // (Feusz) View > Windows > Reset layout
    void resetLayout();
    // (for Feusz' OLE server: feusz --ole-edit <name> --ole-key <key>)
    // Edits the plot whose server listens at `name`: its document replaces
    // this one, and Save puts the document back into it (with its first
    // page as drawn here) until the plot's document closes it or another
    // document is opened. Returns false (after telling the user) if it
    // could not.
    bool editOlePlot(const QString& name, const QString& key);
    // whether Save puts the document into an embedded plot
    bool editsOlePlot() const { return m_oleLink; }
    // Veusz dirname: where the open and save dialogs start (the folder last
    // used, or with the preference dirname_usecwd the working directory)
    QString dialogDirectory() const { return m_dirname; }
    // Veusz Evaluate.updateSecurityFromPath(): whether `filename` is in
    // one of the trusted folders (the preference secure_dirs)
    static bool isTrustedLocation(const QString& filename);
    // (Feusz) the same, or with the contents of a document that the user
    // saved here (one that was trusted) or allowed (the preference
    // trusted_documents); an image's folder does not count
    static bool isTrustedFile(const QString& filename);
    // Veusz --unsafe-mode (setting.transient_settings['unsafe_mode']):
    // every document opened is trusted, its Python run without asking
    static void setUnsafeMode(bool on);
    static bool unsafeMode();
    // Veusz checkUnsafe() isbadloc: whether folder `dir` may not be made
    // trusted (none, the home folder, or in Downloads or the temporary
    // folder)
    static bool isUnsuitableTrustLocation(const QString& dir);
    // Veusz slotFileTrust() once confirmed: the document trusted, so its
    // expressions may use any Python, and drawn again
    void trustDocument();
    // Veusz _getVeuszDropFiles(): the documents among dropped files
    static QStringList droppedDocuments(const QMimeData* mime);
    // Veusz PlotWindow.contextMenuEvent(): the page view's menu (zoom,
    // pages, drawing again, full screen, antialiasing); the caller owns it
    // (plan §8.2: as PowerPoint's for a shape) with `edit`, first the
    // commands for the widgets selected: cutting, copying, pasting,
    // duplicating and deleting them, their order and arrangement
    QMenu* createPageMenu(bool edit = false);
    // Veusz toolbar_size: the toolbars' icons `size` pixels square
    void setToolbarIconSize(int size);
    // the document's undo limits from the preferences
    void applyUndoLimits();
    // Veusz closeEvent(): the window's geometry and toolbars kept for next
    // time (done on closing)
    void saveWindowState();
    // Veusz doVersionCheck(): a newer release looked for in the background
    // (at most once a day, unless turned off); if there is one, the status
    // bar says so and Help offers it. `url`: where to ask, if not the
    // project's releases.
    void startUpdateCheck(const QUrl& url = QUrl());
    void newVersionFound(const QString& version);
    // Veusz printPages(): pages (counted from 0) printed onto `device`,
    // hidden ones left out; empty on success, else the problem
    QString printPages(QPagedPaintDevice& device, const std::vector<int>& pages);
    Document* document() const { return m_session ? &m_session->document() : nullptr; }
    // path of the widget selected in the tree ("" for none)
    QString selectedWidgetPath() const;
    // Veusz selwidgets: the widgets selected in the tree, the current one
    // first, then the others in document order
    std::vector<Widget*> selectedWidgets() const;
    // Veusz selectWidget(): `mode` "new", "add" or "toggle"
    void selectWidget(const QString& path, const QString& mode);
    // Veusz updateSelectMenu(): Edit > Select's choices for the selection
    void updateSelectMenu(QMenu* menu);
    // select the widgets (below `root`, "" for all) of type `type` and/or
    // named `name` ("" for any), added to the selection
    void selectTypeAndName(const QString& type, const QString& name, const QString& root);
    // Plan §7.1: Save writes only .fsz and .fszh5 files in place; for other files
    // (Veusz' .vsz and .vszh5) it asks, suggesting the corresponding Feusz name.
    static bool savesInPlace(const QString& filename);
    static QString suggestedSaveName(const QString& filename);
    // Exports the page shown to `filename` (format by extension); returns
    // an empty string on success, otherwise the problem.
    QString exportPage(const QString& filename);

    // Veusz slotDataImport(): the import dialog (not modal; one at a time)
    void showImportDialog();
    // Veusz slotDataEdit(): the dataset editor, showing `dataset` if
    // given. Feusz shows it in the Data mode (dataset_editor.md E1).
    void showDataEditor(const QString& dataset = {});
    // Feusz (dataset_editor.md E1-E3, E10): the Plot mode (the page, with
    // the Editing, Properties and Formatting panes) or the Data mode (the
    // dataset editor's table); the Data pane (with where the selected
    // datasets are used, and buttons to add them) and the history are in
    // both. Ctrl+E goes from the Plot mode to the last other one and back.
    bool dataMode() const { return m_mode == Mode::Data; }
    void setDataMode(bool toData) { setMode(toData ? Mode::Data : Mode::Plot); }
    // (plan §7.6) What the middle of the window shows: the page, or an
    // editor of one kind of the document's parts
    enum class Mode { Plot, Data, Variables, Functions, Analysis };
    static constexpr int kModes = 5;
    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    VariablesPane* variablesPane() const;
    FunctionsPane* functionsPane() const;
    AnalysisPane* analysisPane() const;
    // (plan §7.6) function `name` plotted, or its equation written, in the
    // graph chosen, or in a new one
    void plotFunction(const QString& name);
    void showEquation(const QString& name);
    // ... or what operation `name` gives
    void showSummary(const QString& name);
    // ... or variable `name`
    void showValue(const QString& name);
    // (knowledge.md §3.1) the graph these go into: a path, "+" for a new page,
    // or empty for the graph chosen in the Plot mode (else the first on the
    // page shown)
    void setTarget(const QString& path);
    // the graph a widget `type` would go into now (empty: a new one)
    QString targetGraph(const QString& type) const;
    // datasets `y` plotted against `x` (empty: the rows' numbers) in graph
    // `graph` (empty: on a new page), one undo step; 2D ones as images
    void plotDatasets(const QString& x, const QStringList& y, const QString& graph);
    // the dialog asking for these, starting with the datasets chosen
    void showPlotDataDialog();
    // the manual operations to be calculated again, and that done, each
    // after those it uses
    QStringList outOfDateOperations() const;
    void calculateAll();
    // (knowledge.md §3.1) the commands, widgets and data found by name
    CommandSearch* findCommand();
    // the console shown, to type in, or hidden
    void showConsole(bool on);
    // a new fit of the data of the plot chosen, in the Analysis mode
    void fitSelected();
    // a new operation (core/analysis.h), shown there
    void addOperation(const QString& kind, const QVariantMap& settings = {});
    // dataset or part `name` shown in the mode that edits it
    void showPart(const QString& name);
    // Feusz (dataset_editor.md §4): "Show data" for the selected widgets'
    // datasets, added to `menu` if they use any
    void addShowData(QMenu* menu);
    DataEditor* dataEditor() const;
    // Veusz slotDataCreate() and recreateDataset(): the dataset creation
    // dialog (one at a time), re-editing `dataset` if given
    void showDataCreateDialog(const QString& dataset = {});
    // Veusz slotDataCreate2D(): the 2D dataset creation dialog
    void showDataCreate2DDialog(const QString& dataset = {});
    // Veusz recreate_register: `dataset` shown in the dialog that made it
    void recreateDataset(const QString& dataset);
    // Veusz slotDataHistogram(): the histogram dialog
    void showHistogramDialog(const QString& dataset = {});
    // Veusz slotDataFilter(): the filter dialog
    void showFilterDialog(const QString& dataset = {});
    // Veusz handlePlugin(): the dialog of dataset plugin `plugin`,
    // showing how `dataset` was made if given
    void showPluginDialog(const QString& plugin, const QString& dataset = {},
                          PluginDialog::Kind kind = PluginDialog::Kind::Dataset);
    void fillPluginMenu(QMenu* menu, PluginDialog::Kind kind);
    // Veusz slotDataReload(): reload linked datasets, showing the result
    void showReloadDialog();
    // Veusz slotHelpTutorial(): the tutorial, in this window if it has no
    // document yet, else in a new one; returns its dock
    TutorialDock* showTutorial();
    // Veusz askTutorial() on the first start: the tutorial offered, once
    // (the ask_tutorial preference); returns whether it was offered
    bool offerTutorial();

signals:
    // the paths of the widgets selected in the tree (the current first)
    void selectionChanged(const QStringList& paths);
    // Veusz dialogShown: a dialog of the window (the import dialog) shown
    void dialogShown(QDialog* dialog);

protected:
    void closeEvent(QCloseEvent* event) override;
    // Veusz dragEnterEvent() / dropEvent(): documents dropped are opened
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void setDocument(std::unique_ptr<Document> doc);
    // the document's session closed: what is bound to it deleted, and
    // capture sessions (which outlive the dialog starting them) stopped
    void closeSession();
    void createDocks();
    void createActions();
    // Veusz makeDefaultDoc(): a page holding a "graph", "polar",
    // "ternary" or "graph3d" (in a 3D scene)
    void newDocument(const QString& mode = QStringLiteral("graph"));
    void openDialog();
    void exportDialog();
    bool save();
    bool saveAs();
    // Ask to save unsaved changes; false if the user cancelled.
    bool maybeSave();
    void updateTitle();
    void insertWidget(const QString& type);
    void deleteSelected();
    void renameSelected();
    // Veusz TreeEditDock slotWidgetCopy(), slotWidgetPaste(),
    // slotWidgetMove(), slotWidgetHide() and slotWidgetShow()
    void copySelected();

public:
    // Veusz edit.copy_as_image: the page shown copied to the clipboard as
    // SVG, PNG and BMP; empty on success, else the problem
    QString copyPageAsImage();
    // the options pictures are put on the clipboard with (the export dialog's)
    render::ExportOptions clipboardImageOptions() const;

private:
    void pasteWidgets();
    // (plan §8.2: PowerPoint's Bring to Front and Send to Back) the
    // selected widgets made the first or last of their parents' children,
    // drawn on top of or below the others (keeping their own order)
    void reorderSelected(bool front);
    void moveSelected(int direction);
    void setSelectedHidden(bool hidden);
    // Veusz getClipboardWidgetMime(): the clipboard as widget mime text
    // (images only by type unless `convertImages`), or empty
    QString clipboardWidgetText(bool convertImages) const;
    void selectPath(const QString& path);
    // Veusz slotViewPreviousPage(), slotViewNextPage(): the page `step`
    // pages from the one shown
    void showPage(int step);
    // the paths of the document's pages, and the index of the one shown
    QStringList pagePaths() const;
    int shownPage() const;
    void onSelectionChanged();
    // (Feusz) Properties and Formatting as tabs of one place: Properties
    // shown for a widget with no formatting (a binding), Formatting again
    // for the next one with some, unless the user chose a tab meanwhile
    void followFormatting();
    void updateActions();
    // Veusz slotFileReload(): the document read again from its file
    void reloadFile();
    // Veusz printDialog()
    void printDialog();
    void showError(const QString& msg);
    void about();

    // Nearest widget, from the selection upwards, that accepts `type`.
    Widget* insertionParent(const QString& type) const;
    Widget* selectedWidget() const;

    // the document, and the views, docks and dialogs bound to it
    std::unique_ptr<DocumentSession> m_session;
    QPointer<WidgetTreeModel> m_treeModel;
    QPointer<QTreeView> m_tree;
    QPointer<PropertyEditor> m_properties;
    QPointer<FormattingTabs> m_formatting; // (Veusz FormatDock)
    QPointer<DataBrowser> m_data;
    ConsoleWindow* m_console = nullptr; // (builds with Python; kept across documents)
    QPointer<PageView> m_pageView;
    QPointer<QScrollArea> m_pageScroll; // holds the page view
    QPointer<QStackedWidget> m_modes;   // the page or the dataset editor
    QPointer<DataEditor> m_dataEditor;
    QPointer<VariablesPane> m_variables;
    QPointer<FunctionsPane> m_functions;
    QPointer<AnalysisPane> m_analysis;
    Mode m_mode = Mode::Plot;
    QWidget* modeWidget(Mode mode) const; // (its page of m_modes)
    void connectPane(PartsPane* pane);
    // the graph chosen that can hold a widget `type`, or a new one on the page
    // shown (made by `ci`)
    QString graphFor(const QString& type, CommandInterface& ci);
    // a widget added there, chosen and shown in the Plot mode; one undo step
    using ShownSettings = QList<std::pair<QString, QVariant>>;
    void addShown(const QString& type, const ShownSettings& settings, const QString& descr) {
        addAllShown(type, {settings}, descr);
    }
    // several in one step, all of a type
    void addAllShown(const QString& type, const QList<ShownSettings>& each,
                     const QString& descr);
    bool m_formattingLeft = false; // (followFormatting()) Properties shown for it
    bool m_raisingTab = false;
    QStringList m_plotShown; // the Plot mode's panes and toolbars shown when it was left
    QHash<QString, QSize> m_plotDockSizes; // (their sizes then)
    NameColumnFit* m_treeNameFit = nullptr; // (Veusz #430)
    // (Feusz, Veusz #119) the document's file watched for changes made
    // elsewhere, and as it was when last read or written here
    QFileSystemWatcher* m_fileWatcher = nullptr;
    QString m_watchedFile;
    QDateTime m_fileStamp;
    qint64 m_fileStampSize = -1;
    QToolButton* m_changedOnDisk = nullptr;
    // the page with what is under it (its page of m_modes)
    QWidget* m_pagePane = nullptr;
    QWidget* createPageFooter();
    std::array<QToolButton*, 2> m_pageButtons{};
    // (knowledge.md §3.1) where the user has been: Back and Forward. In the Plot
    // mode the widget last chosen counts, not each on the way
    struct Place {
        Mode mode = Mode::Plot;
        QStringList what; // the widget, part or datasets shown
        bool operator==(const Place&) const = default;
    };
    std::vector<Place> m_places;
    int m_place = -1;
    bool m_going = false;
    QAction *m_back = nullptr, *m_forward = nullptr;
    PartsPane* partsPane() const; // (of the mode; null: none)
    void notePlace();
    void goPlace(int by);
    // what a mode wants beside the editor: called as it is left and entered
    void leaveMode(Mode mode);
    void enterMode(Mode mode);
    Mode m_lastEditor = Mode::Data; // (Ctrl+E)
    std::array<bool, kModes> m_dataShown{}; // the Data pane, by mode
    bool m_dataMoved = false, m_dataTabbed = false; // (to the left, in the Data mode)
    Qt::DockWidgetArea m_dataArea = Qt::RightDockWidgetArea;
    int m_dataWidth = 0;
    QAction *m_consoleAction = nullptr, *m_runFile = nullptr, *m_runAgain = nullptr;
    QLabel* m_consoleBadge = nullptr;
    QToolButton* m_runningButton = nullptr;
    QTimer* m_runningTimer = nullptr;
    QPointer<QWidget> m_beforeConsole; // (it had the focus)
    void watchFile(bool restamp);
    void fileChangedOnDisk(const QString& path);
    QByteArray m_defaultLayout; // (the docks and toolbars as first made)
    std::array<QAction*, kModes> m_modeActions{}; // by Mode
    QToolButton* m_zoomLabel = nullptr;
    QLabel* m_axisValuesLabel = nullptr;
    // Feusz (dataset_editor.md §6.3): the selected cells' sum, ... in the Data mode
    QLabel* m_summaryLabel = nullptr;
    QLabel* m_pageLabel = nullptr;
    // Veusz pickerlabel: the point the data picker read, shown in Pick mode
    QLabel* m_pickerLabel = nullptr;
    void showPicked(const QString& text);
    QList<QAction*> m_zoomActions;
    // --- the bars (mainwindow_bars.cpp) ---
    void createToolbars();
    // the toolbar filled for the mode; with the commands' names if there is
    // room; its actions enabled as they can be used
    void fillBar();
    void fitBar();
    void updateBar();
    void styleBars();
    QAction* insertActionOf(const QString& type) const;
    QAction* insertMenuAction(const InsertGroup& group);
    // the status tip of `a` with the key of `command`, as it is now
    void tellKeys(QAction* a, QAction* command);
    void addSceneViews(QMenu* menu);
    QToolBar* m_bar = nullptr;
    QToolBar* m_modeBar = nullptr;
    std::array<QList<QAction*>, kModes> m_barActions;
    QString m_mainStyle; // (of the button of a mode's main command)
    bool m_styling = false;
    QFrame* m_clickModes = nullptr; // (what a click on the page does)
    QAction* m_rangeTool = nullptr; // (of those for the axes, the one used last)
    QAction *m_barUndo = nullptr, *m_barRedo = nullptr, *m_barXY = nullptr, *m_plotData = nullptr,
            *m_showValue = nullptr, *m_plotFunction = nullptr, *m_showEquation = nullptr,
            *m_fitFunction = nullptr, *m_calculate = nullptr, *m_calculateAll = nullptr,
            *m_plotCurve = nullptr, *m_plotPeaks = nullptr, *m_showResults = nullptr;
    // where what a mode gives is put (setTarget())
    QString m_target;
    QToolButton* m_targetButton = nullptr;
    QString targetType() const; // (of what the mode shows)
    QStringList graphPaths(const QString& type) const;
    void fillTargets(QMenu* menu);
    QVariantMap fitSettings(const QVariantMap& more) const;
    // the mark on the Analysis mode and the status bar's button
    QLabel* m_staleBadge = nullptr;
    QToolButton* m_staleButton = nullptr;
    QTimer* m_staleTimer = nullptr;
    void updateStale();
    QString m_selectedPath;
    QStringList m_selectedPaths; // all selected (kept across model resets)
    QString m_filename;
    // the embedded plot being edited (editOlePlot), and what it is in
    ole::EditChannel* m_oleLink = nullptr;
    QString m_oleHost;
    bool saveOlePlot();
    void closeOleLink();
    void oleLinkClosed();
    // Veusz MainWindow.dirname: where the open and save dialogs start
    QString m_dirname;
    void setDialogDirectory(const QString& dir);
    // what the document's file held when it was read or written here, as
    // the preference trusted_documents names it, and whether saving it
    // here recorded that
    QString m_fileContents;
    bool m_savedAsTrusted = false;

    QAction* m_undo = nullptr;
    QAction* m_fileReload = nullptr;
    // Veusz file.trust and securitylabel: shown while untrusted
    QAction* m_fileTrust = nullptr;
    QToolButton* m_securityLabel = nullptr;
    void updateSecurity();
    void askTrustDocument();
    // Veusz checkUnsafe(): may the Python program `filename` run? (maybe
    // adding its folder to the trusted ones, except for an image)
    bool askRunPython(const QString& filename, const QString& why, bool fromImage);
    // (kept for the page views of later documents)
    PageView::ClickMode m_clickMode = PageView::ClickMode::Select;
    QAction* m_redo = nullptr;
    QAction* m_delete = nullptr;
    QAction* m_rename = nullptr;
    QAction* m_cut = nullptr;
    QAction* m_copy = nullptr;
    QAction* m_paste = nullptr;
    QAction* m_duplicate = nullptr;
    QAction* m_toFront = nullptr;
    QAction* m_toBack = nullptr;
    QAction* m_moveUp = nullptr;
    QAction* m_moveDown = nullptr;
    QAction* m_show = nullptr;
    QAction* m_hide = nullptr;
    QAction* m_prevPage = nullptr;
    QAction* m_nextPage = nullptr;
    QList<QAction*> m_insertActions;
};

} // namespace feusz::app
