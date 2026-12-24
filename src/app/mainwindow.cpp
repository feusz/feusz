// SPDX-License-Identifier: GPL-3.0-or-later
#include "mainwindow.h"

#include "backgroundwork.h"

#include "batch.h"
#include "core/clipboard.h"
#include "core/commandinterface.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/analysis.h"
#include "core/parts.h"
#include "core/linkedfile.h"
#include "core/pngembed.h"
#include "core/preferences.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/readhdf5.h"
#include "core/widget.h"
#include "databrowser.h"
#include "historyview.h"
#include "namecolumnfit.h"
#include "translation.h"
#ifdef FEUSZ_WITH_PYTHON
#include "consolewindow.h"
#endif
#include "aboutdialog.h"
#include "capturedialog.h"
#include "customdialog.h"
#include "palettedialog.h"
#include "datacreate2ddialog.h"
#include "datacreatedialog.h"
#include "dataeditor.h"
#include "exportdialog.h"
#include "fileopen.h"
#include "filterdialog.h"
#include "fullscreenview.h"
#include "histodatadialog.h"
#include "icons.h"
#include "imageclipboard.h"
#include "importdialog.h"
#include "oleclipboard.h"
#include "olelink/editlink.h"
#include "pageview.h"
#include "plugindialog.h"
#include "preferencesdialog.h"
#include "propertyeditor.h"
#include "reloaddialog.h"
#include "render/colormap.h"
#include "render/emfwriter.h"
#include "render/excerpt.h"
#include "render/export.h"
#include "render/fit.h"
#include "render/style.h"
#include "shortcutsdialog.h"
#include "stylesheetdialog.h"
#include "tutorial.h"
#include "uicolors.h"
#include "analysispane.h"
#include "functionspane.h"
#include "variablespane.h"
#include "updatecheck.h"
#include "widgettreemodel.h"
#ifdef FEUSZ_WITH_PYTHON
#include "python/runtime.h"
#endif

#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLocalSocket>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QProgressDialog>
#include <QTimer>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <map>
#include <functional>
#include <tuple>

namespace feusz::app {

namespace {

// (Feusz) the widget tree: scrolling to a row is up and down only. Qt
// also scrolls sideways to the row's indent, which a click does after the
// double-click interval, sliding the tree's top levels out of sight.
class WidgetTreeView : public QTreeView {
public:
    void scrollTo(const QModelIndex& index, ScrollHint hint = EnsureVisible) override {
        const int x = horizontalScrollBar()->value();
        QTreeView::scrollTo(index, hint);
        horizontalScrollBar()->setValue(x);
    }
};

// Insert menu layout, following Veusz' grouping of widget types.
struct InsertGroup {
    const char* title;
    QStringList types;
};

const QList<InsertGroup>& insertGroups() {
    static const QList<InsertGroup> groups = {
        {QT_TRANSLATE_NOOP("MainWindow", "Base widgets"),
         {QStringLiteral("page"), QStringLiteral("graph"), QStringLiteral("grid"),
          QStringLiteral("axis"), QStringLiteral("axis-broken"), QStringLiteral("axis-function"),
          QStringLiteral("binding")}},
        {QT_TRANSLATE_NOOP("MainWindow", "Plotting widgets"),
         {QStringLiteral("xy"), QStringLiteral("function"), QStringLiteral("implicit"),
          QStringLiteral("bar"), QStringLiteral("histo"), QStringLiteral("boxplot"),
          // (fits are operations: InsertFit, plan §7.6, D27)
          QStringLiteral("image"), QStringLiteral("contour"),
          QStringLiteral("vectorfield"), QStringLiteral("covariance"), QStringLiteral("colorbar"),
          QStringLiteral("key")}},
        {QT_TRANSLATE_NOOP("MainWindow", "Non-orthogonal"),
         {QStringLiteral("polar"), QStringLiteral("ternary"), QStringLiteral("nonorthpoint"),
          QStringLiteral("nonorthfunc")}},
        {QT_TRANSLATE_NOOP("MainWindow", "3D"),
         {QStringLiteral("scene3d"), QStringLiteral("graph3d"), QStringLiteral("axis3d"),
          QStringLiteral("point3d"), QStringLiteral("function3d"), QStringLiteral("surface3d"),
          QStringLiteral("volume3d")}},
        {QT_TRANSLATE_NOOP("MainWindow", "Annotation"),
         {QStringLiteral("label"), QStringLiteral("line"), QStringLiteral("rect"),
          QStringLiteral("ellipse"), QStringLiteral("polygon"), QStringLiteral("imagefile"),
          QStringLiteral("svgfile")}},
    };
    return groups;
}

QString joinPath(const QString& parent, const QString& name) {
    return parent == QLatin1String("/") ? parent + name : parent + QLatin1Char('/') + name;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    installDrawing();
    // Veusz: the folder last used, or the working directory
    const Preferences& prefs = Preferences::instance();
    m_dirname = prefs.value(QStringLiteral("dirname_usecwd")).toBool()
                    ? QDir::currentPath()
                    : prefs.value(QStringLiteral("dirname")).toString();
    if (m_dirname.isEmpty())
        m_dirname = QDir::homePath();
    createActions();
    createToolbars();
    setAcceptDrops(true);
    newDocument();
    resize(1200, 800);
    m_defaultLayout = saveState();
    // Veusz restores the window as it was left (geometry_mainwindow*)
    restoreGeometry(QByteArray::fromBase64(
        prefs.value(QStringLiteral("geometry_mainwindow")).toString().toLatin1()));
    restoreState(QByteArray::fromBase64(
        prefs.value(QStringLiteral("geometry_mainwindowstate")).toString().toLatin1()));
}

void MainWindow::startUpdateCheck(const QUrl& url) {
    // Veusz doVersionCheck()
    auto* check = new UpdateCheck(this);
    connect(check, &UpdateCheck::newVersion, this, &MainWindow::newVersionFound);
    connect(check, &UpdateCheck::finished, check, &QObject::deleteLater);
    check->start(QApplication::applicationVersion(),
                 url.isEmpty() ? UpdateCheck::defaultUrl() : url);
}

void MainWindow::newVersionFound(const QString& version) {
    // Veusz slotNewVersion()
    statusBar()->showMessage(tr("Feusz %1 is available for download - see Help menu").arg(version),
                             5000);
    QAction* update = findChild<QAction*>(QStringLiteral("HelpUpdate"));
    update->setText(tr("Download new Feusz %1").arg(version));
    update->setVisible(true);
}

void MainWindow::saveWindowState() {
    // Veusz closeEvent(): the window's size and place, and which docked
    // windows and toolbars are shown where (as in the Plot mode, which
    // the window opens in)
    const Mode was = m_mode;
    setMode(Mode::Plot);
    Preferences& prefs = Preferences::instance();
    prefs.setValue(QStringLiteral("geometry_mainwindow"),
                   QString::fromLatin1(saveGeometry().toBase64()));
    prefs.setValue(QStringLiteral("geometry_mainwindowstate"),
                   QString::fromLatin1(saveState().toBase64()));
    setMode(was);
}

void MainWindow::setToolbarIconSize(int size) {
    for (QToolBar* t : findChildren<QToolBar*>(Qt::FindDirectChildrenOnly))
        t->setIconSize(QSize(size, size));
}

void MainWindow::createToolbars() {
    auto named = [this](const char* name) {
        QAction* a = findChild<QAction*>(QLatin1String(name));
        Q_ASSERT_X(a, "MainWindow::createToolbars", name);
        return a;
    };
    // the icons of Veusz' actions (in its menus too)
    const std::pair<const char*, const char*> icons[] = {
        {"FileNew.graph", "kde-document-new-graph"},
        {"FileNew.graph3d", "kde-document-new-graph3d"},
        {"FileNew.polar", "kde-document-new-polar"},
        {"FileNew.ternary", "kde-document-new-ternary"},
        {"FileOpen", "kde-document-open"},
        {"FileSave", "kde-document-save"},
        {"FileSaveAs", "kde-document-save-as"},
        {"FilePrint", "kde-document-print"},
        {"FileExport", "kde-document-export"},
        {"FileClose", "kde-window-close"},
        {"FileQuit", "kde-application-exit"},
        {"EditUndo", "kde-edit-undo"},
        {"EditRedo", "kde-edit-redo"},
        {"EditCut", "veusz-edit-cut"},
        {"EditCopy", "kde-edit-copy"},
        {"EditCopyAsImage", "kde-edit-copy"},
        {"EditPaste", "kde-edit-paste"},
        {"EditMoveup", "kde-go-up"},
        {"EditMovedown", "kde-go-down"},
        {"EditDelete", "kde-edit-delete"},
        {"EditRename", "kde-edit-rename"},
        {"EditPrefs", "veusz-edit-prefs"},
        {"EditCustom", "veusz-edit-custom"},
        {"EditStylesheet", "settings_stylesheet"},
        {"ViewPrevPage", "kde-go-previous"},
        {"ViewNextPage", "kde-go-next"},
        {"ViewSelect", "kde-mouse-pointer"},
        {"ViewPick", "veusz-pick-data"},
        {"ViewGraphZoom", "veusz-zoom-graph"},
        {"ViewGraphZoomOut", "veusz-zoom-graph-out"},
        {"ViewGraphRecenter", "veusz-zoom-graph-recenter"},
        {"ViewGraphReset", "veusz-zoom-reset"},
        {"ViewFullScreen", "veusz-view-fullscreen"},
        {"DataImport", "kde-vzdata-import"},
        {"DataEdit", "kde-edit-veuszedit"},
        {"DataCreate", "kde-dataset-new-veuszedit"},
        {"DataCreate2D", "kde-dataset2d-new-veuszedit"},
        {"DataCapture", "veusz-capture-data"},
        {"DataFilter", "kde-filter"},
        {"DataHistogram", "button_bar"},
        {"DataReload", "kde-view-refresh"},
    };
    for (const auto& [name, iconName] : icons)
        named(name)->setIcon(icon(QLatin1String(iconName)));
    const char* zoomIcons[] = {"kde-zoom-in",
                               "kde-zoom-out",
                               "kde-zoom-1-veuszedit",
                               "kde-zoom-width-veuszedit",
                               "kde-zoom-height-veuszedit",
                               "kde-zoom-page-veuszedit"};
    for (qsizetype i = 0; i < m_zoomActions.size(); ++i)
        m_zoomActions[i]->setIcon(icon(QLatin1String(zoomIcons[i])));

    // Veusz makeMenuGroupSaved(): a button running the action last chosen
    // from its menu (kept in menugrp_<name>)
    auto savedGroup = [this](const QString& name, const QString& text, const QString& tip,
                             const QString& iconName, const QList<QAction*>& actions) {
        auto* menu = new QMenu(this);
        menu->addActions(actions);
        auto* group = new QAction(icon(iconName), text, this);
        group->setObjectName(name);
        group->setStatusTip(tip);
        group->setToolTip(tip);
        group->setMenu(menu);
        const QString key = QStringLiteral("menugrp_") + name;
        auto current = std::make_shared<QAction*>(actions.front());
        for (QAction* a : actions)
            if (a->objectName() == Preferences::instance().value(key).toString())
                *current = a;
        for (QAction* a : actions)
            connect(a, &QAction::triggered, group, [group, a, current, key] {
                *current = a;
                Preferences::instance().setValue(key, a->objectName());
                if (!a->icon().isNull())
                    group->setIcon(a->icon());
            });
        connect(group, &QAction::triggered, this, [current] { (*current)->trigger(); });
        return group;
    };
    for (qsizetype i = 0; i < m_zoomActions.size(); ++i)
        m_zoomActions[i]->setObjectName(QStringLiteral("ViewZoom%1").arg(i));

    auto makeToolbar = [this](const QString& title, const char* name) {
        QToolBar* t = addToolBar(title);
        t->setObjectName(QLatin1String(name));
        return t;
    };
    // Veusz MainWindow: the main and data toolbars
    QToolBar* mainBar = makeToolbar(tr("Main toolbar"), "MainToolbar");
    QList<QAction*> newActions;
    for (const char* mode : {"graph", "graph3d", "polar", "ternary"})
        newActions << findChild<QAction*>(QStringLiteral("FileNew.") + QLatin1String(mode));
    mainBar->addAction(savedGroup(QStringLiteral("FileNewMenu.group"), tr("New"),
                                  tr("New document"), QStringLiteral("kde-document-new"),
                                  newActions));
    for (const char* n : {"FileOpen", "FileSave", "FilePrint", "FileExport"})
        mainBar->addAction(named(n));
    QToolBar* dataBar = makeToolbar(tr("Data toolbar"), "DataToolbar");
    for (const char* n :
         {"DataImport", "DataEdit", "DataCreate", "DataCapture", "DataFilter", "DataReload"})
        dataBar->addAction(named(n));
    // Veusz PlotWindow: the view toolbar
    QToolBar* viewBar = makeToolbar(tr("View toolbar"), "ViewToolbar");
    for (const char* n :
         {"ViewPrevPage", "ViewNextPage", "ViewFullScreen", "ViewSelect", "ViewPick",
          "ViewGraphZoom", "ViewGraphZoomOut", "ViewGraphRecenter", "ViewGraphReset"})
        viewBar->addAction(named(n));
    viewBar->addAction(savedGroup(QStringLiteral("ViewZoomMenu"), tr("Zoom"),
                                  tr("Zoom functions menu"), QStringLiteral("kde-zoom-veuszedit"),
                                  m_zoomActions));

    // Veusz TreeEditDock: the insert and edit toolbars, on a row of their
    // own
    addToolBarBreak();
    QToolBar* insertBar = makeToolbar(tr("Insert toolbar"), "InsertToolbar");
    auto insertAction = [this](const QString& type) -> QAction* {
        for (QAction* a : m_insertActions)
            if (a->data().toString() == type)
                return a;
        return nullptr;
    };
    auto menuAction = [this, &insertAction](const QString& text, const QString& tip,
                                            const QString& iconName, const QStringList& types) {
        auto* menu = new QMenu(this);
        for (const QString& t : types)
            if (QAction* a = insertAction(t))
                menu->addAction(a);
        auto* a = new QAction(icon(iconName), text, this);
        a->setStatusTip(tip);
        a->setToolTip(tip);
        a->setMenu(menu);
        return a;
    };
    for (const char* type :
         {"page",         "grid",        "graph",   "axismenu",   "axis3d",    "xy",
          "nonorthpoint", "point3d",     "bar",     "histo",      "fit",       "function",
          "nonorthfunc",  "function3d",  "boxplot", "image",      "surface3d", "contour",
          "volume3d",     "vectorfield", "key",     "label",      "colorbar",  "polar",
          "ternary",      "scene3d",     "graph3d", "covariance", "shapemenu"}) {
        const QString t = QLatin1String(type);
        if (t == QLatin1String("axismenu")) {
            // (Veusz: clicked, an axis)
            QAction* axis = insertAction(QStringLiteral("axis"));
            QAction* a =
                menuAction(tr("Axis"), tr("Add an axis to the plot"), QStringLiteral("button_axis"),
                           {QStringLiteral("axis"), QStringLiteral("axis-broken"),
                            QStringLiteral("axis-function")});
            a->setObjectName(QStringLiteral("InsertAxisMenu"));
            connect(a, &QAction::triggered, axis, &QAction::trigger);
            a->setEnabled(axis->isEnabled());
            connect(axis, &QAction::enabledChanged, a, &QAction::setEnabled);
            insertBar->addAction(a);
        } else if (t == QLatin1String("shapemenu")) {
            QAction* a = menuAction(tr("Shape"), tr("Add a shape to the plot"),
                                    QStringLiteral("veusz-shape-menu"),
                                    {QStringLiteral("rect"), QStringLiteral("ellipse"),
                                     QStringLiteral("line"), QStringLiteral("imagefile"),
                                     QStringLiteral("svgfile"), QStringLiteral("polygon")});
            a->setObjectName(QStringLiteral("InsertShapeMenu"));
            insertBar->addAction(a);
            // (Veusz slotShowShapeMenu(): clicked, the menu)
            if (auto* b = qobject_cast<QToolButton*>(insertBar->widgetForAction(a)))
                b->setPopupMode(QToolButton::InstantPopup);
        } else if (t == QLatin1String("fit")) {
            insertBar->addAction(named("InsertFit"));
        } else if (QAction* a = insertAction(t)) {
            insertBar->addAction(a);
        }
    }
    QToolBar* editBar = makeToolbar(tr("Edit toolbar"), "EditToolbar");
    editBar->addActions({m_cut, m_copy, m_paste, m_moveUp, m_moveDown, m_delete, m_rename});

    // Feusz (dataset_editor.md E2): the modes, on a bar at the left
    auto* modeBar = new QToolBar(tr("Modes"), this);
    modeBar->setObjectName(QStringLiteral("ModeToolbar"));
    modeBar->setMovable(false);
    modeBar->setFloatable(false);
    // (icons only, as VS Code's activity bar: the page keeps its width)
    modeBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    addToolBar(Qt::LeftToolBarArea, modeBar);
    auto* modes = new QActionGroup(this);
    const auto addMode = [&](Mode mode, const char* name, const char* iconName,
                             const QString& text, const QString& tip) {
        QAction* a = modeBar->addAction(icon(QLatin1String(iconName)), text);
        a->setObjectName(QLatin1String(name));
        a->setToolTip(tip);
        a->setCheckable(true);
        modes->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode] { setMode(mode); });
        m_modeActions[size_t(mode)] = a;
    };
    addMode(Mode::Plot, "ModePlot", "button_graph", tr("Plot"),
            tr("The page, to plot (Ctrl+E switches)"));
    addMode(Mode::Data, "ModeData", "kde-edit-veuszedit", tr("Data"),
            tr("The datasets' values, to edit (Ctrl+E switches)"));
    addMode(Mode::Variables, "ModeVariables", "feusz-mode-variables", tr("Variables"),
            tr("Single values: constants, results of expressions, texts and dates (%1)")
                .arg(QKeySequence(tr("Alt+3")).toString(QKeySequence::NativeText)));
    addMode(Mode::Functions, "ModeFunctions", "feusz-mode-functions", tr("Functions"),
            tr("Functions, to plot, to use in expressions and to fit (%1)")
                .arg(QKeySequence(tr("Alt+4")).toString(QKeySequence::NativeText)));
    addMode(Mode::Analysis, "ModeAnalysis", "feusz-mode-analysis", tr("Analysis"),
            tr("Fits, statistics and other calculations (%1)")
                .arg(QKeySequence(tr("Alt+5")).toString(QKeySequence::NativeText)));
    m_modeActions[size_t(m_mode)]->setChecked(true);

    setToolbarIconSize(Preferences::instance().value(QStringLiteral("toolbar_size")).toInt());
    // (plan §8.2) the shortcuts chosen
    ShortcutsDialog::applyShortcuts(this);
}

DataEditor* MainWindow::dataEditor() const { return m_dataEditor; }

VariablesPane* MainWindow::variablesPane() const { return m_variables; }

FunctionsPane* MainWindow::functionsPane() const { return m_functions; }

AnalysisPane* MainWindow::analysisPane() const { return m_analysis; }

void MainWindow::closeSession() {
    // Capture sessions can outlive the dialog that started them.
    qDeleteAll(findChildren<CapturingDialog*>());
    // (the tools, then the page and the dataset editor, then the docks:
    // the editor shows what the Data pane chooses, in a panel on a dock.
    // All go while the document is there: deleting one can move the focus
    // to an editor, which commits its text when it is deleted in turn.)
    if (m_session)
        m_session->close();
}

MainWindow::~MainWindow() {
    closeSession();
    // (the console, kept across documents, goes while the document it
    // is bound to is there)
    for (QDockWidget* d : findChildren<QDockWidget*>()) {
        removeDockWidget(d);
        delete d;
    }
}

void MainWindow::createDocks() {
    m_tree = new WidgetTreeView;
    m_treeModel = new WidgetTreeModel(document(), m_tree);
    m_tree->setObjectName(QStringLiteral("WidgetTree"));
    m_tree->setModel(m_treeModel);
    // (Feusz) a shallower indent than Qt's, so that deep rows need less
    // width
    m_tree->setIndentation(std::max(8, m_tree->fontMetrics().height() * 3 / 4));
    // (Feusz, Veusz #430) the names as wide as the user drags them, else
    // as they need; the types have what is left (Veusz: the names stretch
    // and neither can be dragged)
    m_tree->header()->setStretchLastSection(false);
    m_treeNameFit = new NameColumnFit(m_tree);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Veusz WidgetTreeView: widgets dragged to move them, with Ctrl to
    // copy them
    m_tree->setDragEnabled(true);
    m_tree->viewport()->setAcceptDrops(true);
    m_tree->setDropIndicatorShown(true);
    m_tree->setDragDropMode(QAbstractItemView::DragDrop);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    connect(m_treeModel, &WidgetTreeModel::errorMessage, this, &MainWindow::showError);
    // Veusz makeContextMenu()
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu(m_tree);
        // (Veusz: the Select menu first)
        menu.addMenu(findChild<QMenu*>(QStringLiteral("EditSelect")));
        menu.addSeparator();
        menu.addActions({m_cut, m_copy});
        menu.addAction(findChild<QAction*>(QStringLiteral("EditCopyAsImage")));
        menu.addActions({m_paste, m_duplicate, m_moveUp, m_moveDown, m_delete, m_rename});
        menu.addSeparator();
        menu.addActions({m_show, m_hide});
        addShowData(&menu);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
    });
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &MainWindow::onSelectionChanged);
    connect(m_tree->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &MainWindow::onSelectionChanged);
    // Keep the selection across model resets. The selection is tracked
    // by path: model indexes may point at widgets an undo just deleted.
    // (Feusz) the names at least as wide as the deepest row's indent, its
    // icon and a few letters: narrower, Qt draws them over the types; the
    // tree scrolls sideways instead
    const auto fitNames = [this] {
        int depth = 0;
        const std::function<void(const QModelIndex&, int)> walk = [&](const QModelIndex& i,
                                                                      int d) {
            depth = std::max(depth, d);
            for (int r = 0; r < m_treeModel->rowCount(i); ++r)
                walk(m_treeModel->index(r, 0, i), d + 1);
        };
        walk(QModelIndex(), 0);
        const int icon = m_tree->style()->pixelMetric(QStyle::PM_SmallIconSize);
        m_treeNameFit->quietly([&] {
            m_tree->header()->setMinimumSectionSize(
                m_tree->indentation() * depth + icon +
                m_tree->fontMetrics().horizontalAdvance(QStringLiteral("graph")));
        });
    };
    fitNames();
    connect(m_treeModel, &QAbstractItemModel::modelReset, this, [this, fitNames] {
        fitNames();
        m_tree->expandAll();
        m_treeNameFit->fit();
        const QStringList others = m_selectedPaths;
        selectPath(m_selectedPath);
        for (const QString& p : others)
            if (p != m_selectedPath)
                selectWidget(p, QStringLiteral("add"));
    });

    // (the docks themselves are the window's, made once: only what they
    // show is the document's. Deleting them with a document lost their
    // sizes, and crashed Feusz when a window restored maximized still had
    // its saved layout, with pointers to them, waiting to be applied.)
    bool made = false;
    const auto dockFor = [&](const char* name, const QString& title, Qt::DockWidgetArea area,
                             QWidget* contents) {
        auto* dock = findChild<QDockWidget*>(QLatin1String(name), Qt::FindDirectChildrenOnly);
        if (!dock) {
            dock = new QDockWidget(title, this);
            dock->setObjectName(QLatin1String(name));
            addDockWidget(area, dock);
            made = true;
        }
        dock->setWidget(m_session->bind(contents));
        return dock;
    };
    dockFor("EditingDock", tr("Editing"), Qt::LeftDockWidgetArea, m_tree);

    m_properties = new PropertyEditor(document(), PropertyEditor::Mode::Properties);
    dockFor("PropertiesDock", tr("Properties"), Qt::LeftDockWidgetArea, m_properties);

    m_formatting = new FormattingTabs(document());
    made = false;
    QDockWidget* formatDock =
        dockFor("FormattingDock", tr("Formatting"), Qt::LeftDockWidgetArea, m_formatting);
    if (made)
        // (followFormatting(): a tab the user chose stays)
        connect(formatDock, &QDockWidget::visibilityChanged, this, [this] {
            if (!m_raisingTab)
                m_formattingLeft = false;
        });

    // Feusz (dataset_editor.md §4): a dataset setting's "→"
    const auto showData = [this](const QStringList& names) {
        if (names.isEmpty()) {
            statusBar()->showMessage(tr("The setting names no dataset."), 8000);
            return;
        }
        setDataMode(true);
        m_dataEditor->selectDatasets(names);
        m_dataEditor->table()->setFocus();
    };
    connect(m_properties, &PropertyEditor::errorMessage, this, &MainWindow::showError);
    connect(m_properties, &PropertyEditor::showDataRequested, this, showData);
    connect(m_formatting, &FormattingTabs::errorMessage, this, &MainWindow::showError);
    connect(m_formatting, &FormattingTabs::showDataRequested, this, showData);
    // (Feusz) Go to binding
    connect(m_properties, &PropertyEditor::widgetRequested, this,
            [this](const QString& path) { selectWidget(path, QStringLiteral("new")); });
    connect(m_properties, &PropertyEditor::partRequested, this, &MainWindow::showPart);
    connect(m_formatting, &FormattingTabs::widgetRequested, this,
            [this](const QString& path) { selectWidget(path, QStringLiteral("new")); });

    m_data = new DataBrowser(document());
    connect(m_data, &DataBrowser::errorMessage, this, &MainWindow::showError);
    // ((Feusz, dataset hierarchy H4) the selected widgets' data scope)
    connect(this, &MainWindow::selectionChanged, m_data, &DataBrowser::setSelectedWidgets);
    connect(m_data, &DataBrowser::message, this,
            [this](const QString& msg) { statusBar()->showMessage(msg, 8000); });
    connect(m_data, &DataBrowser::editRequested, this, &MainWindow::recreateDataset);
    connect(m_data, &DataBrowser::reloadRequested, this, [this](const QStringList& files) {
        // Veusz ReloadData(filenames=...)
        delete findChild<ReloadDialog*>();
        const QSet<QString> set(files.begin(), files.end());
        auto* d = m_session->make<ReloadDialog>(this, &set);
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->show();
    });
    connect(m_data, &DataBrowser::editDataRequested, this, showData);

    // Feusz (dataset_editor.md E1): the dataset editor, shown in the Data
    // mode; the Data pane chooses its datasets
    m_dataEditor = new DataEditor(document(), m_data);
    connect(m_dataEditor, &DataEditor::importRequested, this, &MainWindow::showImportDialog);
    connect(m_dataEditor, &DataEditor::createRequested, this, [this] { showDataCreateDialog(); });
    connect(m_dataEditor, &DataEditor::editorRequested, this, [this] { setDataMode(true); });
    connect(m_dataEditor, &DataEditor::message, this,
            [this](const QString& msg) { statusBar()->showMessage(msg, 8000); });
    // (Feusz: the editor's "+" offers the Data menu's ways of making
    // datasets)
    // datasets, naming the dialog it opens (it may be open already, so the
    // editor would not find it as a new window)
    m_dataEditor->setOperations([this](QMenu* menu) {
        menu->addAction(tr("&Create…"), this, [this] {
            showDataCreateDialog();
            m_dataEditor->watchOperation(findChild<DataCreateDialog*>());
        });
        menu->addAction(tr("Create &2D…"), this, [this] {
            showDataCreate2DDialog();
            m_dataEditor->watchOperation(findChild<DataCreate2DDialog*>());
        });
        menu->addAction(tr("&Filter…"), this, [this] {
            showFilterDialog();
            m_dataEditor->watchOperation(findChild<FilterDialog*>());
        });
        menu->addAction(tr("&Histogram…"), this, [this] {
            showHistogramDialog();
            m_dataEditor->watchOperation(findChild<HistoDataDialog*>());
        });
        menu->addSeparator();
        QMenu* ops = menu->addMenu(tr("&Operations"));
        connect(ops, &QMenu::aboutToShow, this,
                [this, ops] { fillPluginMenu(ops, PluginDialog::Kind::Dataset); });
        // (after the plugin's own action: its dialog, if it has one, is
        // shown; one that runs at once has made its datasets already)
        connect(ops, &QMenu::triggered, this, [this] {
            auto* d = findChild<PluginDialog*>();
            m_dataEditor->watchOperation(d && d->isVisible() ? d : nullptr);
        });
    });
    // (dataset_editor.md §8.3) a table pasted in the Data pane: drafted
    // in the Data mode
    connect(m_data, &DataBrowser::pasteTextRequested, this, [this] {
        setDataMode(true);
        if (!m_dataEditor->pasteAsNew())
            statusBar()->showMessage(tr("The clipboard has no table to paste."), 8000);
    });
    // (§4) a usage clicked under the Data pane: its widget in the Plot mode
    connect(m_dataEditor, &DataEditor::widgetRequested, this, [this](const QString& path) {
        setDataMode(false);
        selectWidget(path, QStringLiteral("new"));
    });
    connect(m_dataEditor, &DataEditor::summaryChanged, this, [this](const QString& summary) {
        if (!m_summaryLabel)
            return;
        m_summaryLabel->setText(summary);
        m_summaryLabel->setVisible(dataMode() && !summary.isEmpty());
    });
    m_modes->addWidget(m_dataEditor);
    // (plan §7.6) the modes of the document's other parts
    m_variables = new VariablesPane(document());
    m_modes->addWidget(m_variables);
    connect(m_variables, &VariablesPane::customDefinitionsRequested, this,
            [this] { findChild<QAction*>(QStringLiteral("EditCustom"))->trigger(); });
    connectPane(m_variables);
    m_functions = new FunctionsPane(document());
    m_modes->addWidget(m_functions);
    connect(m_functions, &FunctionsPane::customDefinitionsRequested, this,
            [this] { findChild<QAction*>(QStringLiteral("EditCustom"))->trigger(); });
    connect(m_functions, &FunctionsPane::plotRequested, this, &MainWindow::plotFunction);
    connect(m_functions, &FunctionsPane::equationRequested, this, &MainWindow::showEquation);
    connectPane(m_functions);
    m_analysis = new AnalysisPane(document());
    m_modes->addWidget(m_analysis);
    connect(m_analysis, &AnalysisPane::editDatasetRequested, this, &MainWindow::recreateDataset);
    connect(m_analysis, &AnalysisPane::summaryRequested, this, &MainWindow::showSummary);
    connect(m_analysis, &AnalysisPane::plotRequested, this, &MainWindow::plotFunction);
    connectPane(m_analysis);
    // (dataset_editor.md §4) under the Data pane, in both modes: where
    // the selected datasets are used, and the buttons to add datasets
    auto* dataPane = new QWidget;
    dataPane->setObjectName(QStringLiteral("DataPane"));
    auto* dataLayout = new QVBoxLayout(dataPane);
    dataLayout->setContentsMargins(0, 0, 0, 0);
    dataLayout->setSpacing(0);
    dataLayout->addWidget(m_data, 1);
    dataLayout->addWidget(m_dataEditor->panel());
    QDockWidget* dataDock = dockFor("DataDock", tr("Data"), Qt::RightDockWidgetArea, dataPane);

    // the undo history (plan §8.2): hidden at first, by the data
    made = false;
    QDockWidget* historyDock =
        dockFor("HistoryDock", tr("History"), Qt::RightDockWidgetArea, new HistoryView(document()));
    if (made) {
        tabifyDockWidget(dataDock, historyDock);
        historyDock->hide();
    }

#ifdef FEUSZ_WITH_PYTHON
    // Veusz' console window: hidden at first
    if (!m_console) {
        m_console = new ConsoleWindow(document(), this);
        addDockWidget(Qt::BottomDockWidgetArea, m_console);
        m_console->hide();
    } else {
        m_console->setDocument(document());
    }
#endif
}

void MainWindow::createActions() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    // Veusz file.new.*: the document replaced (Veusz opens a new window)
    QMenu* fileNew = file->addMenu(tr("New"));
    fileNew->setObjectName(QStringLiteral("FileNewMenu"));
    const struct {
        const char* mode;
        QString text;
    } kinds[] = {{"graph", tr("&New graph document")},
                 {"graph3d", tr("New 3D document")},
                 {"polar", tr("New polar document")},
                 {"ternary", tr("New ternary document")}};
    for (const auto& kind : kinds) {
        const QString mode = QString::fromLatin1(kind.mode);
        QAction* a = fileNew->addAction(kind.text, this, [this, mode] {
            if (maybeSave())
                newDocument(mode);
        });
        a->setObjectName(QStringLiteral("FileNew.") + mode);
        if (mode == QLatin1String("graph"))
            a->setShortcut(QKeySequence::New);
    }
    file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog)
        ->setObjectName(QStringLiteral("FileOpen"));
    // Veusz file.filerecent (populateRecentFiles()). Filled when shown,
    // without looking for the files: Veusz checks each exists as its
    // window opens, which is slow for files on network drives (plan §3).
    // One that cannot be opened is taken off the list.
    QMenu* recent = file->addMenu(tr("Open &Recent"));
    recent->setObjectName(QStringLiteral("FileRecent"));
    connect(recent, &QMenu::aboutToShow, this, [this, recent] {
        recent->clear();
        const QStringList files = Preferences::instance().recentFiles();
        for (const QString& path : files) {
            QAction* a = recent->addAction(QFileInfo(path).fileName(), this, [this, path] {
                if (!maybeSave())
                    return;
                if (!QFileInfo::exists(path)) {
                    Preferences::instance().removeRecentFile(path);
                    QMessageBox::warning(this, tr("Open document"),
                                         tr("%1 no longer exists").arg(path));
                    return;
                }
                openFile(path);
            });
            a->setStatusTip(tr("Open File %1").arg(path));
            a->setToolTip(path);
            a->setData(path);
        }
        if (files.isEmpty())
            recent->addAction(tr("(none)"))->setEnabled(false);
    });
    // Veusz file.reload
    m_fileReload = file->addAction(tr("Reload…"), this, &MainWindow::reloadFile);
    m_fileReload->setObjectName(QStringLiteral("FileReload"));
    m_fileReload->setStatusTip(tr("Reload document from saved version"));
    file->addSeparator();
    file->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::save)
        ->setObjectName(QStringLiteral("FileSave"));
    file->addAction(tr("Save &As..."), QKeySequence::SaveAs, this, &MainWindow::saveAs)
        ->setObjectName(QStringLiteral("FileSaveAs"));
    // Veusz file.trust: while the document is not trusted
    m_fileTrust = file->addAction(tr("Trust…"), this, &MainWindow::askTrustDocument);
    m_fileTrust->setObjectName(QStringLiteral("FileTrust"));
    m_fileTrust->setStatusTip(tr("Trust document contents"));
    m_fileTrust->setVisible(false);
    file->addSeparator();
    file->addAction(tr("&Export..."), QKeySequence(tr("Ctrl+Shift+E")), this,
                    &MainWindow::exportDialog)
        ->setObjectName(QStringLiteral("FileExport"));
    file->addSeparator();
    // Veusz file.print
    QAction* print =
        file->addAction(tr("&Print…"), QKeySequence::Print, this, &MainWindow::printDialog);
    print->setObjectName(QStringLiteral("FilePrint"));
    print->setStatusTip(tr("Print the document"));
    // Veusz file.close
    QAction* closeWindow =
        file->addAction(tr("Close Window"), QKeySequence(tr("Ctrl+W")), this, &QWidget::close);
    closeWindow->setObjectName(QStringLiteral("FileClose"));
    file->addAction(tr("&Quit"), QKeySequence::Quit, qApp, &QApplication::closeAllWindows)
        ->setObjectName(QStringLiteral("FileQuit"));

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    m_undo = edit->addAction(tr("&Undo"), QKeySequence::Undo, this, [this] { document()->undo(); });
    m_redo = edit->addAction(tr("&Redo"), QKeySequence::Redo, this, [this] { document()->redo(); });
    m_undo->setObjectName(QStringLiteral("EditUndo"));
    m_redo->setObjectName(QStringLiteral("EditRedo"));
    edit->addSeparator();
    // Veusz TreeEditDock's widget actions (its edit toolbar and the
    // tree's context menu)
    m_cut = edit->addAction(tr("Cu&t"), QKeySequence::Cut, this, [this] {
        copySelected();
        deleteSelected();
    });
    m_cut->setStatusTip(tr("Cut the selected widget"));
    m_copy = edit->addAction(tr("&Copy"), QKeySequence::Copy, this, &MainWindow::copySelected);
    m_copy->setStatusTip(tr("Copy the selected widget"));
    // Veusz edit.copy_as_image
    // (PR #842: Ctrl+Shift+C)
    QAction* copyImage = edit->addAction(tr("&Copy as Image"), QKeySequence(tr("Ctrl+Shift+C")),
                                         this, [this] { copyPageAsImage(); });
    copyImage->setStatusTip(tr("Copy the current page as an image (SVG, PNG, bitmap, EMF)"));
    copyImage->setObjectName(QStringLiteral("EditCopyAsImage"));
    m_paste = edit->addAction(tr("&Paste"), QKeySequence::Paste, this, &MainWindow::pasteWidgets);
    m_paste->setStatusTip(tr("Paste widget from the clipboard"));
    // (plan §8.2, as PowerPoint's Ctrl+D) copies beside them, as one step
    m_duplicate = edit->addAction(tr("D&uplicate"), QKeySequence(tr("Ctrl+D")), this, [this] {
        constexpr double offset = 0.25 * 72 / 2.54; // (points: 0.25 cm)
        m_pageView->duplicate(m_selectedPaths, QPointF(offset, offset));
    });
    m_duplicate->setStatusTip(tr("Duplicate the selected widgets, a little down and right"));
    edit->addSeparator();
    m_moveUp = edit->addAction(tr("Move &up"), QKeySequence(tr("Ctrl+Shift+PgUp")), this,
                               [this] { moveSelected(-1); });
    m_moveUp->setStatusTip(tr("Move the selected widget up"));
    m_moveDown = edit->addAction(tr("Move d&own"), QKeySequence(tr("Ctrl+Shift+PgDown")), this,
                                 [this] { moveSelected(1); });
    m_moveDown->setStatusTip(tr("Move the selected widget down"));
    m_toFront = edit->addAction(tr("Bring to &front"), QKeySequence(tr("Ctrl+Shift+]")), this,
                                [this] { reorderSelected(true); });
    m_toFront->setStatusTip(tr("Draw the selected widgets above the others in their parents"));
    m_toBack = edit->addAction(tr("Send to &back"), QKeySequence(tr("Ctrl+Shift+[")), this,
                               [this] { reorderSelected(false); });
    m_toBack->setStatusTip(tr("Draw the selected widgets below the others in their parents"));
    m_delete =
        edit->addAction(tr("&Delete"), QKeySequence::Delete, this, &MainWindow::deleteSelected);
    m_rename = edit->addAction(tr("Re&name..."), QKeySequence(Qt::Key_F2), this,
                               &MainWindow::renameSelected);
    edit->addSeparator();
    m_show = edit->addAction(tr("Show"), QKeySequence(tr("Ctrl+]")), this,
                             [this] { setSelectedHidden(false); });
    m_show->setStatusTip(tr("Show selected widgets"));
    m_hide = edit->addAction(tr("Hide"), QKeySequence(tr("Ctrl+[")), this,
                             [this] { setSelectedHidden(true); });
    m_hide->setStatusTip(tr("Hide selected widgets"));
    // plan §8.2: lining up and spacing the widgets selected on the page
    QMenu* arrange = edit->addMenu(tr("&Arrange"));
    arrange->setObjectName(QStringLiteral("EditArrange"));
    {
        using A = PageView::Arrange;
        const struct {
            A how;
            QString text;
            const char* name;
        } items[] = {{A::Left, tr("Align &left edges"), "AlignLeft"},
                     {A::Center, tr("Align &centres across"), "AlignCenter"},
                     {A::Right, tr("Align &right edges"), "AlignRight"},
                     {A::Top, tr("Align &top edges"), "AlignTop"},
                     {A::Middle, tr("Align &middles down"), "AlignMiddle"},
                     {A::Bottom, tr("Align &bottom edges"), "AlignBottom"},
                     {A::DistributeAcross, tr("Distribute &across"), "DistributeAcross"},
                     {A::DistributeDown, tr("Distribute &down"), "DistributeDown"}};
        for (const auto& item : items) {
            if (item.how == A::Top || item.how == A::DistributeAcross)
                arrange->addSeparator();
            QAction* a = arrange->addAction(item.text, this, [this, how = item.how] {
                if (m_pageView)
                    m_pageView->arrange(m_selectedPaths, how);
            });
            a->setObjectName(QStringLiteral("EditArrange.") + QLatin1String(item.name));
            a->setProperty("distribute",
                           item.how == A::DistributeAcross || item.how == A::DistributeDown);
        }
    }
    connect(arrange, &QMenu::aboutToShow, this, [this, arrange] {
        // (two to line up, three to space)
        const int n = m_pageView ? m_pageView->movableCount(m_selectedPaths) : 0;
        for (QAction* a : arrange->actions())
            a->setEnabled(n >= (a->property("distribute").toBool() ? 3 : 2));
    });
    edit->addSeparator();
    // Veusz edit.select: filled for the selection when shown
    QMenu* select = edit->addMenu(tr("&Select"));
    select->setObjectName(QStringLiteral("EditSelect"));
    connect(select, &QMenu::aboutToShow, this, [this, select] { updateSelectMenu(select); });
    // (named in English: their texts are translated)
    const std::pair<QAction*, const char*> editNames[] = {
        {m_cut, "EditCut"},         {m_copy, "EditCopy"},
        {m_paste, "EditPaste"},     {m_duplicate, "EditDuplicate"},
        {m_moveUp, "EditMoveup"},   {m_moveDown, "EditMovedown"},
        {m_delete, "EditDelete"},   {m_rename, "EditRename"},
        {m_show, "EditShow"},       {m_hide, "EditHide"},
        {m_toFront, "EditToFront"}, {m_toBack, "EditToBack"}};
    for (const auto& [a, name] : editNames)
        a->setObjectName(QLatin1String(name));
    edit->addSeparator();
    // Veusz edit.prefs
    QAction* prefs = edit->addAction(tr("Preferences…"), this, [this] {
        PreferencesDialog d(this);
        if (d.exec() == QDialog::Accepted)
            applyColorScheme(); // (Veusz: on restarting)
        if (m_pageView) {
            m_pageView->setUpdateInterval(
                Preferences::instance().value(QStringLiteral("plot_updatepolicy")).toInt());
            m_pageView->update(); // (antialiased or not)
        }
        setToolbarIconSize(Preferences::instance().value(QStringLiteral("toolbar_size")).toInt());
        applyUndoLimits();
    });
    prefs->setObjectName(QStringLiteral("EditPrefs"));
    // plan §8.2: changing the shortcuts
    edit->addAction(tr("Keyboard shortcuts…"), this,
                    [this] {
                        ShortcutsDialog d(menuBar(), this);
                        if (d.exec() == QDialog::Accepted)
                            ShortcutsDialog::applyShortcuts(this);
                    })
        ->setObjectName(QStringLiteral("EditShortcuts"));
    prefs->setStatusTip(tr("Edit preferences"));
    // Veusz edit.custom
    QAction* custom = edit->addAction(tr("Custom definitions…"), this, [this] {
        auto* d = findChild<CustomDialog*>();
        if (!d) {
            d = m_session->make<CustomDialog>(this);
            d->setAttribute(Qt::WA_DeleteOnClose);
        }
        d->show();
        d->raise();
        d->activateWindow();
    });
    custom->setObjectName(QStringLiteral("EditCustom"));
    // (Feusz, colour design §1.3.4) palettes (named colours and the
    // colour theme: Custom definitions → Colors, as Veusz)
    QAction* palettes = edit->addAction(tr("Palettes…"), this, [this] {
        auto* d = findChild<PaletteDialog*>();
        if (!d) {
            d = m_session->make<PaletteDialog>(this);
            d->setAttribute(Qt::WA_DeleteOnClose);
        }
        d->show();
        d->raise();
        d->activateWindow();
    });
    palettes->setObjectName(QStringLiteral("EditPalettes"));
    palettes->setStatusTip(tr("Edit the document's palettes and named colors"));
    // Veusz edit.stylesheet
    QAction* styles = edit->addAction(tr("Default styles…"), this, [this] {
        auto* d = findChild<StylesheetDialog*>();
        if (!d) {
            d = m_session->make<StylesheetDialog>(this);
            d->setAttribute(Qt::WA_DeleteOnClose);
        }
        d->show();
        d->raise();
        d->activateWindow();
    });
    styles->setObjectName(QStringLiteral("EditStylesheet"));
    styles->setStatusTip(tr("Edit the default styles of the document"));
    custom->setStatusTip(tr("Edit custom functions, constants, colors and colormaps"));
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &MainWindow::updateActions);

    // Veusz PlotWindow's view actions (and shortcuts)
    QMenu* view = menuBar()->addMenu(tr("&View"));
    // (Feusz, plan §7.6: the modes of the bar on the left)
    QMenu* modeMenu = view->addMenu(tr("&Mode"));
    modeMenu->setObjectName(QStringLiteral("ViewMode"));
    const std::tuple<Mode, const char*, QString, QKeySequence> modeEntries[] = {
        {Mode::Plot, "ViewModePlot", tr("&Plot"), QKeySequence(tr("Alt+1"))},
        {Mode::Data, "ViewModeData", tr("&Data"), QKeySequence(tr("Alt+2"))},
        {Mode::Variables, "ViewModeVariables", tr("&Variables"), QKeySequence(tr("Alt+3"))},
        {Mode::Functions, "ViewModeFunctions", tr("&Functions"), QKeySequence(tr("Alt+4"))},
        {Mode::Analysis, "ViewModeAnalysis", tr("&Analysis"), QKeySequence(tr("Alt+5"))},
    };
    for (const auto& entry : modeEntries) {
        const Mode mode = std::get<0>(entry);
        QAction* a = modeMenu->addAction(std::get<2>(entry), std::get<3>(entry), this,
                                      [this, mode] { setMode(mode); });
        a->setObjectName(QLatin1String(std::get<1>(entry)));
    }
    view->addSeparator();
    m_zoomActions = {
        view->addAction(tr("Zoom &In"), QKeySequence(tr("Ctrl++")), this,
                        [this] { m_pageView->zoomIn(); }),
        view->addAction(tr("Zoom &Out"), QKeySequence(tr("Ctrl+-")), this,
                        [this] { m_pageView->zoomOut(); }),
        view->addAction(tr("Zoom 1:1"), QKeySequence(tr("Ctrl+1")), this,
                        [this] { m_pageView->setZoomFactor(1); }),
        view->addAction(tr("Zoom to width"), this,
                        [this] { m_pageView->setFit(PageView::Fit::Width); }),
        view->addAction(tr("Zoom to height"), this,
                        [this] { m_pageView->setFit(PageView::Fit::Height); }),
        view->addAction(tr("Zoom to page"), QKeySequence(tr("Ctrl+0")), this,
                        [this] { m_pageView->setFit(PageView::Fit::Page); }),
    };
    view->addSeparator();
    m_prevPage = view->addAction(tr("&Previous page"), QKeySequence(tr("Ctrl+PgUp")), this,
                                 [this] { showPage(-1); });
    m_nextPage = view->addAction(tr("&Next page"), QKeySequence(tr("Ctrl+PgDown")), this,
                                 [this] { showPage(1); });
    m_prevPage->setObjectName(QStringLiteral("ViewPrevPage"));
    m_nextPage->setObjectName(QStringLiteral("ViewNextPage"));
    view->addSeparator();
    // Veusz view.select, view.pick, view.graphzoom, view.graphzoomout,
    // view.graphrecenter and view.graphreset (slotSelectMode()): what
    // clicking the page does
    auto* modes = new QActionGroup(this);
    const struct {
        PageView::ClickMode mode;
        QString text, tip;
        const char* name;
    } clickModes[] = {{PageView::ClickMode::Select, tr("Select items or scroll"),
                       tr("Select items from the graph or scroll"), "ViewSelect"},
                      {PageView::ClickMode::Pick, tr("Read data points"),
                       tr("Read data points on the graph"), "ViewPick"},
                      {PageView::ClickMode::GraphZoom, tr("Zoom into graph"),
                       tr("Click or draw a rectangle to zoom graph axes"), "ViewGraphZoom"},
                      {PageView::ClickMode::GraphZoomOut, tr("Zoom out of graph"),
                       tr("Click to zoom out of graph axes"), "ViewGraphZoomOut"},
                      {PageView::ClickMode::GraphRecenter, tr("Recenter graph"),
                       tr("Click to recenter graph axes"), "ViewGraphRecenter"},
                      {PageView::ClickMode::GraphReset, tr("Reset axes"),
                       tr("Click to reset graph axes"), "ViewGraphReset"}};
    for (const auto& cm : clickModes) {
        const PageView::ClickMode mode = cm.mode;
        QAction* a = view->addAction(cm.text, this, [this, mode] {
            m_clickMode = mode;
            if (m_pageView)
                m_pageView->setClickMode(mode);
            // Veusz slotPickerEnabled()
            m_pickerLabel->setText(tr("No point selected"));
            m_pickerLabel->setVisible(mode == PageView::ClickMode::Pick);
        });
        a->setCheckable(true);
        a->setChecked(mode == PageView::ClickMode::Select);
        a->setStatusTip(cm.tip);
        a->setObjectName(QLatin1String(cm.name));
        modes->addAction(a);
    }
    view->addSeparator();
    // Veusz View > Windows: the docked windows, shown or hidden
    QMenu* windows = view->addMenu(tr("&Windows"));
    connect(windows, &QMenu::aboutToShow, this, [this, windows] {
        windows->clear();
        for (QDockWidget* d : findChildren<QDockWidget*>())
            windows->addAction(d->toggleViewAction());
        windows->addSeparator();
        for (QToolBar* t : findChildren<QToolBar*>(Qt::FindDirectChildrenOnly))
            windows->addAction(t->toggleViewAction());
        // (Feusz) the panes and toolbars as they were at first (Veusz
        // #654: undocked panes could only be docked again by deleting
        // Veusz' settings)
        windows->addSeparator();
        windows->addAction(tr("&Reset layout"), this, &MainWindow::resetLayout)
            ->setObjectName(QStringLiteral("ViewResetLayout"));
    });
    // Veusz view.fullscreen: the page shown full screen (again: closed)
    QAction* fullScreen =
        view->addAction(tr("Full screen"), QKeySequence(tr("Ctrl+F11")), this, [this] {
            if (auto* f = findChild<FullScreenView*>()) {
                f->close();
                return;
            }
            auto* f = m_session->make<FullScreenView>(m_pageView->pagePath(), this);
            f->showFullScreen();
        });
    fullScreen->setObjectName(QStringLiteral("ViewFullScreen"));
    fullScreen->setStatusTip(tr("View plot full screen"));
    // (Feusz, plan §8.2) a grid on the page that moved widgets snap to
    QAction* grid = view->addAction(tr("Snap to &Grid"), this, [this](bool checked) {
        Preferences::instance().setValue(QStringLiteral("snap_grid"), checked);
        m_pageView->update();
    });
    grid->setObjectName(QStringLiteral("ViewSnapGrid"));
    grid->setCheckable(true);
    grid->setChecked(Preferences::instance().value(QStringLiteral("snap_grid")).toBool());
    grid->setStatusTip(tr("Show a grid on the page, which moved widgets snap to"));
    // Veusz _setPickerFont(): bold and larger
    m_pickerLabel = new QLabel(this);
    m_pickerLabel->setObjectName(QStringLiteral("PickerLabel"));
    QFont pickerFont = m_pickerLabel->font();
    pickerFont.setBold(true);
    pickerFont.setPointSizeF(pickerFont.pointSizeF() * 1.2);
    m_pickerLabel->setFont(pickerFont);
    m_pickerLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusBar()->addPermanentWidget(m_pickerLabel);
    m_pickerLabel->hide();
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("SelectionSummary"));
    m_summaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    statusBar()->addPermanentWidget(m_summaryLabel);
    m_summaryLabel->hide();
    // Veusz axisvalueslabel and pagelabel
    m_axisValuesLabel = new QLabel(tr("No position"), this);
    m_axisValuesLabel->setObjectName(QStringLiteral("AxisValuesLabel"));
    statusBar()->addPermanentWidget(m_axisValuesLabel);
    m_pageLabel = new QLabel(this);
    m_pageLabel->setObjectName(QStringLiteral("PageLabel"));
    statusBar()->addPermanentWidget(m_pageLabel);
    m_zoomLabel = new QLabel(this);
    statusBar()->addPermanentWidget(m_zoomLabel);
    // Veusz securitylabel: clicked to trust the document
    m_securityLabel = new QToolButton(this);
    m_securityLabel->setObjectName(QStringLiteral("SecurityLabel"));
    m_securityLabel->setText(tr("Untrusted mode"));
    m_securityLabel->setToolTip(
        tr("Expressions in this document may only use safe functions. Click to trust it."));
    m_securityLabel->setAutoRaise(true);
    connect(m_securityLabel, &QToolButton::clicked, this, &MainWindow::askTrustDocument);
    statusBar()->addPermanentWidget(m_securityLabel);
    m_securityLabel->hide();
    // (Feusz, Veusz #119) the file changed elsewhere: clicked to read it
    // again
    m_changedOnDisk = new QToolButton(this);
    m_changedOnDisk->setObjectName(QStringLiteral("ChangedOnDisk"));
    m_changedOnDisk->setAutoRaise(true);
    m_changedOnDisk->setToolTip(tr("The document's file was changed by another program. "
                                   "Click to reload it."));
    connect(m_changedOnDisk, &QToolButton::clicked, this, [this] {
        if (!document()->isModified() && QFileInfo::exists(m_filename))
            openFile(m_filename); // (nothing to lose)
        else
            reloadFile();
    });
    statusBar()->addPermanentWidget(m_changedOnDisk);
    m_changedOnDisk->hide();
    m_fileWatcher = new QFileSystemWatcher(this);
    connect(m_fileWatcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (QFileInfo::exists(m_watchedFile))
            fileChangedOnDisk(m_watchedFile);
    });
    connect(m_fileWatcher, &QFileSystemWatcher::fileChanged, this,
            &MainWindow::fileChangedOnDisk);

    QMenu* insert = menuBar()->addMenu(tr("&Insert"));
    for (const InsertGroup& g : insertGroups()) {
        QMenu* sub = insert->addMenu(tr(g.title));
        for (const QString& type : g.types) {
            const WidgetTypeSpec* t = Spec::veusz()->widgetType(type);
            if (!t || !t->allowUserCreation)
                continue;
            QAction* a =
                sub->addAction(tr("Add %1").arg(type), this, [this, type] { insertWidget(type); });
            a->setData(type);
            a->setToolTip(specText(t->description));
            a->setStatusTip(specText(t->description));
            // (Feusz' implicit functions: the function's icon)
            a->setIcon(
                icon(QStringLiteral("button_") +
                     (type == QLatin1String("implicit") ? QStringLiteral("function") : type)));
            m_insertActions << a;
        }
    }
    // Feusz (plan §7.6, D27): a fit is an operation of the Analysis mode,
    // of the data of the plot chosen
    QAction* fitAction = insert->addAction(icon(QStringLiteral("button_fit")), tr("&Fit…"), this,
                                           &MainWindow::fitSelected);
    fitAction->setObjectName(QStringLiteral("InsertFit"));
    fitAction->setToolTip(tr("Fit a function to the data of the plot chosen"));
    fitAction->setStatusTip(fitAction->toolTip());

    // Veusz MainWindow data menu
    QMenu* dataMenu = menuBar()->addMenu(tr("&Data"));
    // Veusz definePlugins(): the dataset plugins in submenus by their menu
    // paths (read when first shown: this starts Python)
    QMenu* opsMenu = dataMenu->addMenu(tr("&Operations"));
    opsMenu->setObjectName(QStringLiteral("DataOps"));
    connect(opsMenu, &QMenu::aboutToShow, this,
            [this, opsMenu] { fillPluginMenu(opsMenu, PluginDialog::Kind::Dataset); });
    QAction* importAction = dataMenu->addAction(tr("&Import…"), QKeySequence(tr("Ctrl+I")), this,
                                                &MainWindow::showImportDialog);
    importAction->setObjectName(QStringLiteral("DataImport"));
    importAction->setStatusTip(tr("Import data into Feusz"));
    // (Feusz E10: Plot and Data modes switched)
    QAction* editAction = dataMenu->addAction(tr("&Editor"), QKeySequence(tr("Ctrl+E")), this,
                                              [this] { setDataMode(!dataMode()); });
    editAction->setObjectName(QStringLiteral("DataEdit"));
    editAction->setStatusTip(tr("Edit and enter new datasets"));
    QAction* createAction =
        dataMenu->addAction(tr("&Create…"), this, [this] { showDataCreateDialog(); });
    createAction->setObjectName(QStringLiteral("DataCreate"));
    createAction->setStatusTip(tr("Create new datasets using ranges, parametrically or as "
                                  "functions of existing datasets"));
    QAction* create2DAction =
        dataMenu->addAction(tr("Create &2D…"), this, [this] { showDataCreate2DDialog(); });
    create2DAction->setObjectName(QStringLiteral("DataCreate2D"));
    create2DAction->setStatusTip(
        tr("Create new 2D datasets from existing datasets, or as a function of x and y"));
    // Veusz data.capture
    QAction* captureAction = dataMenu->addAction(tr("Ca&pture…"), this, [this] {
        if (auto* open = findChild<CaptureDialog*>()) {
            open->raise();
            open->activateWindow();
            return;
        }
        auto* d = m_session->make<CaptureDialog>(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->show();
    });
    captureAction->setObjectName(QStringLiteral("DataCapture"));
    captureAction->setStatusTip(tr("Capture remote data"));
    QAction* filterAction =
        dataMenu->addAction(tr("&Filter…"), this, [this] { showFilterDialog(); });
    filterAction->setObjectName(QStringLiteral("DataFilter"));
    filterAction->setStatusTip(tr("Filter data"));
    QAction* histogramAction =
        dataMenu->addAction(tr("&Histogram…"), this, [this] { showHistogramDialog(); });
    histogramAction->setObjectName(QStringLiteral("DataHistogram"));
    histogramAction->setStatusTip(tr("Histogram data"));
    QAction* reloadAction = dataMenu->addAction(tr("&Reload"), QKeySequence(Qt::Key_F5), this,
                                                [this] { showReloadDialog(); });
    reloadAction->setObjectName(QStringLiteral("DataReload"));
    reloadAction->setStatusTip(tr("Reload linked datasets"));

    // Veusz tools menu: the tools plugins (read when first shown)
    QMenu* toolsMenu = menuBar()->addMenu(tr("&Tools"));
    toolsMenu->setObjectName(QStringLiteral("ToolsMenu"));
    connect(toolsMenu, &QMenu::aboutToShow, this,
            [this, toolsMenu] { fillPluginMenu(toolsMenu, PluginDialog::Kind::Tools); });

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    // Veusz help.home and help.bug (the project's pages)
    QAction* home = help->addAction(tr("Home page"), this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral(FEUSZ_HOMEPAGE_URL)));
    });
    home->setObjectName(QStringLiteral("HelpHome"));
    home->setStatusTip(tr("Go to the Feusz home page on the internet"));
    QAction* bug = help->addAction(tr("Suggestions and bugs"), this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral(FEUSZ_HOMEPAGE_URL "/issues")));
    });
    bug->setObjectName(QStringLiteral("HelpBug"));
    bug->setStatusTip(tr("Report a bug on the internet"));
    // Veusz help.update: shown once a newer release is known
    QAction* update = help->addAction(tr("Download latest version"), this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral(FEUSZ_HOMEPAGE_URL "/releases/latest")));
    });
    update->setObjectName(QStringLiteral("HelpUpdate"));
    update->setStatusTip(tr("Download latest version"));
    update->setVisible(false);
    // Veusz help.tutorial
    QAction* tutorial = help->addAction(tr("Tutorial"), this, [this] { showTutorial(); });
    tutorial->setObjectName(QStringLiteral("HelpTutorial"));
    tutorial->setStatusTip(tr("An interactive Feusz tutorial"));
    help->addSeparator();
    // Veusz help.examples (populateExamplesMenu()): the example documents
    // installed with Feusz, each opened in a window of its own
    QMenu* examples = help->addMenu(tr("&Example documents"));
    examples->setObjectName(QStringLiteral("HelpExamples"));
    const QString exampleDir = exampleDirectory();
    QStringList exampleFiles;
    if (!exampleDir.isEmpty())
        exampleFiles =
            QDir(exampleDir).entryList({QStringLiteral("*.vsz")}, QDir::Files, QDir::Name);
    for (const QString& f : std::as_const(exampleFiles)) {
        const QString name = QFileInfo(f).completeBaseName();
        const QString path = QDir(exampleDir).filePath(f);
        examples->addAction(name, this, [path] { openInWindow(path); })
            ->setStatusTip(tr("Open %1 example document").arg(name));
    }
    examples->setEnabled(!exampleFiles.isEmpty());
    help->addSeparator();
#ifdef FEUSZ_WITH_PYTHON
    help->addAction(tr("&Python Diagnostics"), this, [this] {
        QMessageBox box(QMessageBox::Information, tr("Python Diagnostics"),
                        tr("The Python used by Feusz:"), QMessageBox::Ok, this);
        box.setDetailedText(python::diagnostics());
        box.exec();
    });
#endif
    help->addAction(tr("&About Feusz"), this, &MainWindow::about)
        ->setObjectName(QStringLiteral("HelpAbout"));
}

void MainWindow::applyUndoLimits() {
    // (the preferences: Feusz' undo history)
    const Preferences& prefs = Preferences::instance();
    document()->setUndoLimit(prefs.value(QStringLiteral("undo_steps")).toInt());
    document()->setUndoMemoryLimit(qint64(prefs.value(QStringLiteral("undo_memory_mb")).toInt()) << 20);
}

void MainWindow::setDocument(std::unique_ptr<Document> doc) {
    // (another document is saved into an embedded plot no more)
    closeOleLink();
    closeSession();
    // Keep the old document alive until the console has rebound its runner.
    auto previous = std::exchange(m_session, std::make_unique<DocumentSession>(std::move(doc)));
    applyUndoLimits();
    connect(document(), &Document::trustChanged, this, &MainWindow::updateSecurity);
    updateSecurity();

    m_pageView = new PageView(document());
    connect(m_pageView, &PageView::renderProblem, this,
            [this](const QString& error) { statusBar()->showMessage(error, 10000); });
    m_pageView->setClickMode(m_clickMode);
    m_pageScroll = new QScrollArea(this);
    m_pageScroll->setObjectName(QStringLiteral("PageScroll"));
    m_pageScroll->setFrameShape(QFrame::NoFrame);
    m_pageScroll->setWidgetResizable(true); // (the view's minimum size scrolls)
    m_pageScroll->setWidget(m_pageView);
    // (the window's, made once, as the docks: a new one each time made
    // the window lay the docks out again, to suit its size)
    if (!m_modes) {
        m_modes = new QStackedWidget(this);
        m_modes->setObjectName(QStringLiteral("Modes"));
        setCentralWidget(m_modes);
    }
    m_modes->addWidget(m_pageScroll);
    connect(m_pageView, &PageView::zoomChanged, this, [this](double zoom) {
        m_zoomLabel->setText(zoom > 0 ? tr("Zoom %1%").arg(qRound(zoom * 100)) : QString());
    });
    connect(m_pageView, &PageView::widgetClicked, this,
            [this](const QString& path, Qt::KeyboardModifiers modifiers) {
                // (Veusz PlotWindow: Ctrl toggles, Shift adds)
                if (modifiers & Qt::ControlModifier)
                    selectWidget(path, QStringLiteral("toggle"));
                else if (modifiers & Qt::ShiftModifier)
                    selectWidget(path, QStringLiteral("add"));
                else
                    selectPath(path);
            });
    connect(m_pageView, &PageView::widgetsBanded, this,
            [this](const QStringList& paths, Qt::KeyboardModifiers modifiers) {
                // (as clicks: Shift or Ctrl add them to the selection)
                const bool add = modifiers & (Qt::ShiftModifier | Qt::ControlModifier);
                for (qsizetype i = 0; i < paths.size(); ++i)
                    selectWidget(paths[i],
                                 add || i > 0 ? QStringLiteral("add") : QStringLiteral("new"));
            });
    connect(m_pageView, &PageView::widgetsCreated, this, [this](const QStringList& paths) {
        // (the copies made chosen instead)
        for (qsizetype i = 0; i < paths.size(); ++i)
            selectWidget(paths[i], i > 0 ? QStringLiteral("add") : QStringLiteral("new"));
    });
    connect(m_pageView, &PageView::pointPicked, this, &MainWindow::showPicked);
    connect(m_pageView, &PageView::axisValuesChanged, this, [this](const QString& text) {
        m_axisValuesLabel->setText(text.isEmpty() ? tr("No position") : text);
    });
    // Veusz PlotWindow.contextMenuEvent()
    m_pageView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_pageView, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        // (plan §8.2, as PowerPoint) the widget clicked chosen first, if
        // not yet, and the commands for it offered
        const QString clicked = m_pageView->widgetAtPos(pos);
        if (!clicked.isEmpty() && !m_selectedPaths.contains(clicked))
            selectPath(clicked);
        QMenu* menu = createPageMenu(true);
        menu->exec(m_pageView->mapToGlobal(pos));
        delete menu;
    });
    if (m_pickerLabel)
        m_pickerLabel->setText(tr("No point selected"));
    createDocks();
    // (bound after the docks' contents, so deleted before them)
    m_session->bind(m_pageScroll.data());
    m_session->bind(m_dataEditor.data());
    m_session->bind(m_variables.data());
    m_session->bind(m_functions.data());
    m_session->bind(m_analysis.data());
    setMode(m_mode); // (the new panes as the mode wants them)
    m_tree->expandAll();
    m_treeNameFit->fit();
    connect(document(), &Document::historyChanged, this, &MainWindow::updateActions);
    connect(document(), &Document::changed, this, [this] {
        updateTitle();
        updateActions();
    });
}

void MainWindow::watchFile(bool restamp) {
    if (!m_fileWatcher)
        return;
    if (m_watchedFile != m_filename) {
        if (!m_watchedFile.isEmpty())
            m_fileWatcher->removePath(m_watchedFile);
        m_watchedFile = m_filename;
        restamp = true;
        m_changedOnDisk->hide();
    }
    if (m_watchedFile.isEmpty())
        return;
    // (its folder is watched only while the file is gone)
    if (const QStringList folders = m_fileWatcher->directories(); !folders.isEmpty())
        m_fileWatcher->removePaths(folders);
    // (editors often write a new file in its place: watched again)
    if (!m_fileWatcher->files().contains(m_watchedFile) && QFileInfo::exists(m_watchedFile))
        m_fileWatcher->addPath(m_watchedFile);
    if (restamp) {
        const QFileInfo info(m_watchedFile);
        m_fileStamp = info.lastModified();
        m_fileStampSize = info.exists() ? info.size() : -1;
        m_changedOnDisk->hide();
    }
}

void MainWindow::fileChangedOnDisk(const QString& path) {
    if (path != m_watchedFile)
        return;
    // (a little later: the other program may still be writing)
    QTimer::singleShot(200, this, [this, path] {
        if (path != m_watchedFile)
            return;
        watchFile(false);
        const QFileInfo info(path);
        if (info.exists() && info.lastModified() == m_fileStamp && info.size() == m_fileStampSize) {
            m_changedOnDisk->hide();
            return; // (as written here)
        }
        if (!info.exists())
            m_fileWatcher->addPath(info.absolutePath()); // (it may come back)
        m_changedOnDisk->setText(info.exists() ? tr("%1 changed on disk: reload").arg(info.fileName())
                                               : tr("%1 was deleted").arg(info.fileName()));
        m_changedOnDisk->setEnabled(info.exists());
        m_changedOnDisk->show();
    });
}

void MainWindow::updateTitle() {
    const QString name =
        m_oleLink ? (m_oleHost.isEmpty() ? tr("Embedded plot") : tr("Plot in %1").arg(m_oleHost))
        : m_filename.isEmpty() ? tr("Untitled")
                               : QFileInfo(m_filename).fileName();
    // (Feusz) the file's folder follows its name where the title has no
    // menu of folders, to tell documents of one name apart (Veusz #299)
    QString folder;
#ifndef Q_OS_MACOS
    if (!m_oleLink && !m_filename.isEmpty())
        folder = QDir::toNativeSeparators(QFileInfo(m_filename).absolutePath());
#endif
    setWindowTitle(folder.isEmpty() ? tr("%1[*] - Feusz").arg(name)
                                    : tr("%1 (%2)[*] - Feusz").arg(name, folder));
    // (Feusz) the file's path, for macOS' menu of its folders on the
    // title (Veusz #834)
    setWindowFilePath(m_oleLink ? QString() : m_filename);
    // (not at each change of the document: it looks at the disk)
    if (m_watchedFile != m_filename)
        watchFile(false);
    setWindowModified(document()->isModified());
    // Veusz slotModifiedDoc(): a saved document with changes to lose
    if (m_fileReload)
        m_fileReload->setEnabled(!m_filename.isEmpty() && document()->isModified());
}

QStringList MainWindow::droppedDocuments(const QMimeData* mime) {
    QStringList out;
    if (!mime || !mime->hasUrls())
        return out;
    for (const QUrl& url : mime->urls()) {
        const QString file = url.toLocalFile();
        const QString suffix = QFileInfo(file).suffix().toLower();
        // (Veusz takes .vsz; Feusz opens its own and Veusz' HDF5 ones too)
        if (!file.isEmpty() && (suffix == QLatin1String("vsz") || suffix == QLatin1String("fsz") ||
                                suffix == QLatin1String("vszh5") || suffix == QLatin1String("fszh5")))
            out << file;
    }
    return out;
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (!droppedDocuments(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    // (Veusz opens the others in new windows; Feusz has one document
    // open, so the first is opened, as File > Open would)
    const QStringList files = droppedDocuments(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    if (maybeSave())
        openFile(files.front());
}

namespace {

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
constexpr auto kPathCase = Qt::CaseInsensitive;
#else
constexpr auto kPathCase = Qt::CaseSensitive;
#endif

// the path without links and "..", so that one folder has one name; as it
// is given if there is no such file
QString realPath(const QString& path) {
    const QFileInfo fi(path);
    const QString real = fi.canonicalFilePath();
    return real.isEmpty() ? QDir::cleanPath(fi.absoluteFilePath()) : real;
}

bool isImageFile(const QString& filename) {
    QFile f(filename);
    return f.open(QIODevice::ReadOnly) && isPng(f.read(8));
}

// a file's contents, as the preference trusted_documents names them; empty
// if it cannot be read
QString contentsOf(const QString& filename) {
    QFile f(filename);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !hash.addData(&f))
        return {};
    return QStringLiteral("sha256:%1:%2")
        .arg(f.size())
        .arg(QString::fromLatin1(hash.result().toHex()));
}

QStringList trustedContents() {
    return Preferences::instance().value(QStringLiteral("trusted_documents")).toStringList();
}

// (`instead`: an entry this one replaces)
void trustContents(const QString& contents, const QString& instead = {}) {
    if (contents.isEmpty())
        return;
    QStringList all = trustedContents();
    all.removeAll(instead);
    all.removeAll(contents);
    all.prepend(contents);
    Preferences::instance().setValue(QStringLiteral("trusted_documents"), all);
}

} // namespace

bool MainWindow::isTrustedLocation(const QString& filename) {
    const QString file = realPath(filename);
    const QStringList dirs =
        Preferences::instance().value(QStringLiteral("secure_dirs")).toStringList();
    for (const QString& d : dirs) {
        if (d.isEmpty())
            continue;
        QString dir = realPath(d);
        if (!dir.endsWith(QLatin1Char('/')))
            dir += QLatin1Char('/');
        if (file.startsWith(dir, kPathCase))
            return true;
    }
    return false;
}

bool MainWindow::isTrustedFile(const QString& filename) {
    if (!isImageFile(filename) && isTrustedLocation(filename))
        return true;
    // (the file is read only if there is one of its size)
    const QStringList all = trustedContents();
    const QString size = QStringLiteral("sha256:%1:").arg(QFileInfo(filename).size());
    return std::any_of(all.begin(), all.end(), [&](const QString& c) { return c.startsWith(size); }) &&
           all.contains(contentsOf(filename));
}

namespace {
bool g_unsafeMode = false;
} // namespace

bool MainWindow::isBlank() const {
    return m_session && !document()->isModified() && m_filename.isEmpty() && !m_oleLink;
}

void MainWindow::setUnsafeMode(bool on) {
    g_unsafeMode = on;
}

bool MainWindow::unsafeMode() {
    return g_unsafeMode;
}

bool MainWindow::isUnsuitableTrustLocation(const QString& dir) {
    if (dir.isEmpty())
        return true;
    const QString d = realPath(dir);
    constexpr auto cs = kPathCase;
    // (a whole drive or the root)
    if (QDir(d).isRoot())
        return true;
    // (Veusz: the home folder itself, and anything in Downloads or the
    // temporary folder; also their parents, which would include them)
    const QStringList bad = QStandardPaths::standardLocations(QStandardPaths::DownloadLocation) +
                            QStandardPaths::standardLocations(QStandardPaths::TempLocation);
    for (const QString& b : bad) {
        const QString bc = realPath(b);
        if (d.compare(bc, cs) == 0 || d.startsWith(bc + QLatin1Char('/'), cs) ||
            bc.startsWith(d + QLatin1Char('/'), cs))
            return true;
    }
    return d.compare(realPath(QDir::homePath()), cs) == 0;
}

bool MainWindow::askRunPython(const QString& filename, const QString& why, bool fromImage) {
    // Veusz checkUnsafe(): run once, or trust the folder from now on
    const QString dir = QFileInfo(filename).absolutePath();
    QMessageBox box(
        QMessageBox::Warning, tr("Open document"),
        tr("%1 is a Python program, not only a list of document commands.\n\n%2\n\n"
           "Folder: %3\n\n"
           "Running it gives it the same access to your files and computer as any program "
           "you start. Run it only if you trust where it came from.")
            .arg(QFileInfo(filename).fileName(), why, QDir::toNativeSeparators(dir)),
        QMessageBox::NoButton, this);
    QPushButton* allow = box.addButton(tr("Run"), QMessageBox::AcceptRole);
    QPushButton* addLocation =
        box.addButton(tr("Add to trusted locations"), QMessageBox::AcceptRole);
    // (plan §5.3: a document from an image is not trusted by its folder)
    addLocation->setEnabled(!fromImage && !isUnsuitableTrustLocation(dir));
    QPushButton* skip = box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(skip);
    QApplication::setOverrideCursor(Qt::ArrowCursor);
    box.exec();
    QApplication::restoreOverrideCursor();
    if (box.clickedButton() == addLocation) {
        const auto sure = QMessageBox::warning(
            this, tr("Are you sure?"),
            tr("Are you really sure that you want to add the folder '%1' to the trusted "
               "locations? Any document opened from it, or from a folder in it, will be "
               "trusted.")
                .arg(QDir::toNativeSeparators(dir)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (sure != QMessageBox::Yes)
            return false;
        auto& prefs = Preferences::instance();
        QStringList dirs = prefs.value(QStringLiteral("secure_dirs")).toStringList();
        dirs << dir;
        prefs.setValue(QStringLiteral("secure_dirs"), dirs);
        return true;
    }
    return box.clickedButton() == allow;
}

void MainWindow::updateSecurity() {
#ifdef FEUSZ_WITH_PYTHON
    const bool untrusted = m_session && !document()->isTrusted();
#else
    const bool untrusted = false; // (nothing is run in this build)
#endif
    m_fileTrust->setVisible(untrusted);
    m_securityLabel->setVisible(untrusted);
}

void MainWindow::askTrustDocument() {
    // Veusz slotFileTrust()
    const auto answer = QMessageBox::warning(
        this, tr("Are you sure?"),
        tr("Are you sure that you want to trust the document contents, including any "
           "potentially dangerous code? Only trust documents with a trusted source."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes)
        trustDocument();
}

void MainWindow::trustDocument() {
    document()->setTrusted(true);
    // (also when it is opened again, as it was opened now)
    trustContents(m_fileContents);
    // (Veusz plot.actionForceUpdate())
    if (m_pageView)
        m_pageView->refresh();
}

void MainWindow::openDialog() {
    if (!maybeSave())
        return;
    const QString fn =
        QFileDialog::getOpenFileName(this, tr("Open document"), m_dirname,
                                     // (plan §7.4: PNG files exported with their document)
                                     tr("Feusz and Veusz documents (*.fsz *.fszh5 *.vsz *.vszh5);;"
                                        "PNG images holding a document (*.png);;All files (*)"));
    if (fn.isEmpty())
        return;
    // (Veusz fileOpenDialog(): the dialog's folder, in either mode)
    setDialogDirectory(QFileInfo(fn).absolutePath());
    openFile(fn);
}

void MainWindow::resetLayout() {
    setDataMode(false);
    m_plotDockSizes.clear();
    restoreState(m_defaultLayout);
}

MainWindow* MainWindow::showing(const QString& filename) {
    const QString path = QFileInfo(filename).absoluteFilePath();
    for (QWidget* w : QApplication::topLevelWidgets())
        if (auto* m = qobject_cast<MainWindow*>(w);
            m && !m->m_filename.isEmpty() && m->m_filename.compare(path, kPathCase) == 0)
            return m;
    return nullptr;
}

bool MainWindow::openFile(const QString& filename, bool interactive) {
    // (Feusz) a document open in another window: that window, rather than
    // a second copy to edit (Veusz #838)
    if (MainWindow* other = showing(filename); other && other != this) {
        other->show();
        other->raise();
        other->activateWindow();
        return true;
    }
    // (plan §7.4) a document from an image: a new one, saved elsewhere,
    // not into the image; never trusted by its place (plan §6: its Python
    // is not run without asking)
    const bool fromImage = isImageFile(filename);
    // Veusz updateSecurityFromPath(): documents in trusted folders are
    // trusted, and with Veusz --unsafe-mode any document
    const bool trustedLocation = g_unsafeMode || isTrustedFile(filename);
    const QString contents = trustedLocation ? QString() : contentsOf(filename);
    auto doc = std::make_unique<Document>();
    LoadOptions options;
    options.trusted = trustedLocation;
    LoadResult r = loadDocumentFile(*doc, filename, options);
#ifdef FEUSZ_WITH_PYTHON
    // A Python program can do anything the user can: run it only if the
    // user trusts it (plan §6), or it is in a trusted folder.
    if (!r.ok && r.needsTrustedPython && (interactive || trustedLocation)) {
        if (!trustedLocation && !askRunPython(filename, r.error, fromImage))
            return false;
        if (!trustedLocation)
            trustContents(contents);
        QApplication::setOverrideCursor(Qt::WaitCursor);
        r = loadDocumentFile(*doc, filename, python::loadOptions());
        QApplication::restoreOverrideCursor();
    }
#endif
    if (!r.ok) {
        QString msg = tr("Could not open %1.\n\n%2").arg(QFileInfo(filename).fileName(), r.error);
        if (!interactive)
            return false;
#ifndef FEUSZ_WITH_PYTHON
        if (r.needsTrustedPython)
            msg += tr("\n\nThis build of Feusz cannot run documents that contain Python code.");
#endif
        QMessageBox box(QMessageBox::Warning, tr("Open document"), msg, QMessageBox::Ok, this);
        box.setDetailedText(r.details);
        box.exec();
        return false;
    }
    setDocument(std::move(doc));
    m_filename = QFileInfo(filename).absoluteFilePath();
    m_fileContents = contents;
    m_savedAsTrusted = false;
    // (read again: stamped again)
    if (m_fileWatcher && !m_watchedFile.isEmpty())
        m_fileWatcher->removePath(m_watchedFile);
    m_watchedFile.clear();
    if (fromImage)
        m_filename.clear();
    else
        Preferences::instance().addRecentFile(m_filename);
    // Veusz openFile(): the document's folder, unless the working
    // directory is used
    if (!Preferences::instance().value(QStringLiteral("dirname_usecwd")).toBool())
        setDialogDirectory(QFileInfo(filename).absolutePath());
    updateTitle();
    const auto& pages = document()->root()->children();
    selectPath(pages.empty() ? QStringLiteral("/") : pages.front()->path());
    updateActions();
    if (interactive && !r.warnings.isEmpty())
        QMessageBox::information(
            this, tr("Open document"),
            tr("%1 was opened with the following limitations:\n\n%2")
                .arg(QFileInfo(filename).fileName(), r.warnings.join(QLatin1Char('\n'))));
    return true;
}

namespace {

// Keep the synchronous Save/Close contract, but dispatch socket signals
// and let the user cancel while the host is busy. No second request can
// consume a late acknowledgement after a timeout.
std::optional<ole::EditMessage> hostRequest(QWidget* parent, ole::EditChannel& link,
                                            const ole::EditMessage& request, int timeout) {
    QProgressDialog progress(QObject::tr("Waiting for the document host…"),
                             QObject::tr("Cancel"), 0, 0, parent);
    progress.setAutoClose(false);
    std::optional<ole::EditMessage> reply;
    QObject::connect(&link, &ole::EditChannel::received, &progress,
                     [&](const ole::EditMessage& message) {
                         reply = message;
                         progress.accept();
                     });
    QObject::connect(&link, &ole::EditChannel::closed, &progress, &QDialog::reject);
    QObject::connect(&progress, &QProgressDialog::canceled, &progress, &QDialog::reject);
    QTimer::singleShot(timeout, &progress, &QDialog::reject);
    if (link.send(request) && !reply && link.isOpen())
        progress.exec();
    return reply;
}

} // namespace

bool MainWindow::editOlePlot(const QString& name, const QString& key) {
    // (see olelink/editlink.h)
    const auto fail = [this](const QString& why) {
        QMessageBox::warning(this, tr("Edit embedded plot"),
                             tr("Could not edit the embedded plot.\n\n%1").arg(why));
        return false;
    };
    auto* socket = new QLocalSocket;
    socket->connectToServer(name);
    if (socket->state() == QLocalSocket::ConnectingState) {
        QProgressDialog progress(tr("Connecting to the document host…"), tr("Cancel"), 0, 0, this);
        connect(socket, &QLocalSocket::connected, &progress, &QDialog::accept);
        connect(socket, &QLocalSocket::errorOccurred, &progress, &QDialog::reject);
        connect(&progress, &QProgressDialog::canceled, &progress, &QDialog::reject);
        QTimer::singleShot(10000, &progress, &QDialog::reject);
        progress.exec();
    }
    if (socket->state() != QLocalSocket::ConnectedState) {
        const bool unavailable = socket->error() == QLocalSocket::ServerNotFoundError ||
                                 socket->error() == QLocalSocket::ConnectionRefusedError;
        const QString why = unavailable ? tr("The plot's document may have been closed. "
                                             "Reopen it and try editing the plot again.")
                                        : socket->errorString();
        delete socket;
        return fail(why);
    }
    auto link = std::make_unique<ole::EditChannel>(socket);
    const auto plot = hostRequest(this, *link,
                                  {ole::EditMessage::Hello, key, {}, ole::editLinkVersion, {}},
                                  30000);
    if (!plot || plot->type != ole::EditMessage::Plot)
        return fail(tr("The plot did not answer."));
    // (a plot holds document commands only: the OLE server takes no Python
    // programs, plan §6)
    auto doc = std::make_unique<Document>();
    const LoadResult r = loadCommandScript(*doc, plot->text);
    if (!r.ok)
        return fail(r.error);
    setDocument(std::move(doc));
    m_filename.clear();
    m_oleLink = link.release();
    m_oleLink->setParent(this);
    m_oleHost = plot->note;
    ole::EditChannel* const linked = m_oleLink;
    connect(
        m_oleLink, &ole::EditChannel::closed, this,
        [this, linked] {
            if (linked == m_oleLink)
                oleLinkClosed();
        },
        Qt::QueuedConnection);
    updateTitle();
    const auto& pages = document()->root()->children();
    selectPath(pages.empty() ? QStringLiteral("/") : pages.front()->path());
    updateActions();
    return true;
}

void MainWindow::closeOleLink() {
    if (!m_oleLink)
        return;
    m_oleLink->close();
    m_oleLink->deleteLater();
    m_oleLink = nullptr;
    m_oleHost.clear();
}

void MainWindow::oleLinkClosed() {
    const QString host = m_oleHost.isEmpty() ? tr("its document") : m_oleHost;
    closeOleLink();
    updateTitle();
    QMessageBox::information(
        this, tr("Edit embedded plot"),
        tr("The plot is no longer linked to %1, which has closed it. Saving puts the "
           "document into it no more: to keep changes, save the document to a file.")
            .arg(host));
}

bool MainWindow::saveOlePlot() {
    const QString host = m_oleHost.isEmpty() ? tr("its document") : m_oleHost;
    // the document, and its first page as drawn here (the picture shown in
    // the plot's document: plan option A, 2026-12-08)
    const std::vector<const Widget*> pages = render::pages(*document());
    QByteArray emf;
    if (!pages.empty()) {
        const auto result = render::renderPage(*document(), *pages.front());
        if (!result.error.isEmpty() || (emf = render::writeEmf(result.list)).isEmpty()) {
            QMessageBox::warning(this, tr("Save document"), tr("Could not render the embedded plot."));
            return false;
        }
    }
    const QPointer<ole::EditChannel> link = m_oleLink;
    const auto revision = document()->changeset();
    const auto reply = hostRequest(this, *link,
                                   {ole::EditMessage::Save, documentSaveText(*document()), emf, 0, {}},
                                   60000);
    if (!link || link != m_oleLink || !reply || reply->type != ole::EditMessage::Saved) {
        if (link && link == m_oleLink) {
            closeOleLink();
            updateTitle();
        }
        QMessageBox::warning(this, tr("Save document"),
                             tr("Could not save the plot into %1: the link to it was lost.\n\n"
                                "To keep changes, save the document to a file.")
                                 .arg(host));
        return false;
    }
    if (!reply->value) {
        QMessageBox::warning(this, tr("Save document"),
                             tr("Could not save the plot into %1.\n\n%2").arg(host, reply->note));
        return false;
    }
    if (revision != document()->changeset()) {
        statusBar()->showMessage(tr("New changes remain unsaved."), 4000);
        return false;
    }
    document()->setModified(false);
    updateTitle();
    statusBar()->showMessage(tr("Saved into %1").arg(host), 4000);
    return true;
}

bool MainWindow::saveFile(const QString& filename) {
    try {
        saveDocumentFile(*document(), filename);
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Save document"),
                             tr("Could not save %1:\n%2").arg(filename, e.message()));
        return false;
    }
    document()->setModified(false);
    // (plan §5.3) the user's own work is trusted when it is opened again;
    // what was not trusted does not become so by saving it
    const QString path = QFileInfo(filename).absoluteFilePath();
    const bool record = document()->isTrusted() && !g_unsafeMode;
    const QString contents = contentsOf(path);
    if (record)
        trustContents(contents, m_savedAsTrusted && path == m_filename ? m_fileContents : QString());
    m_fileContents = contents;
    m_savedAsTrusted = record;
    m_filename = path;
    document()->setFileName(m_filename);
    Preferences::instance().addRecentFile(m_filename);
    updateTitle();
    watchFile(true); // (the file as written here)
    // (a Veusz format keeps what only Feusz has as comments, which Veusz
    // skips: say so)
    const QStringList only =
        dialectOfFile(filename) == Dialect::Veusz ? feuszOnlyFeatures(*document()) : QStringList();
    if (only.isEmpty())
        statusBar()->showMessage(tr("Saved %1").arg(QFileInfo(filename).fileName()), 4000);
    else
        statusBar()->showMessage(
            tr("Saved %1. Veusz will ignore what only Feusz has: %2")
                .arg(QFileInfo(filename).fileName(), only.join(QStringLiteral(", "))),
            15000);
    return true;
}

void MainWindow::setDialogDirectory(const QString& dir) {
    // (Veusz keeps it when its window closes)
    m_dirname = dir;
    Preferences::instance().setValue(QStringLiteral("dirname"), dir);
}

bool MainWindow::savesInPlace(const QString& filename) {
    const QString suffix = QFileInfo(filename).suffix().toLower();
    return suffix == QLatin1String("fsz") || suffix == QLatin1String("fszh5");
}

QString MainWindow::suggestedSaveName(const QString& filename) {
    if (filename.isEmpty())
        return tr("untitled.fsz");
    if (savesInPlace(filename))
        return filename;
    const QFileInfo fi(filename);
    const bool h5 = fi.suffix().toLower() == QLatin1String("vszh5");
    return fi.dir().filePath(fi.completeBaseName() +
                             (h5 ? QStringLiteral(".fszh5") : QStringLiteral(".fsz")));
}

bool MainWindow::save() {
    // (an embedded plot being edited: into its document)
    if (m_oleLink)
        return saveOlePlot();
    if (!savesInPlace(m_filename))
        return saveAs();
    return saveFile(m_filename);
}

bool MainWindow::saveAs() {
    QString suggested = suggestedSaveName(m_filename);
    if (m_filename.isEmpty())
        suggested = QDir(m_dirname).filePath(suggested);
    QStringList filters{tr("Feusz document (*.fsz)"), tr("Veusz document (*.vsz)")};
    QStringList extensions{QStringLiteral("fsz"), QStringLiteral("vsz")};
    if (hdf5Supported()) {
        filters << tr("Feusz HDF5 document (*.fszh5)") << tr("Veusz HDF5 document (*.vszh5)");
        extensions << QStringLiteral("fszh5") << QStringLiteral("vszh5");
    }
    const QString initial = QFileInfo(suggested).suffix().toLower();
    QString selected = filters.value(extensions.indexOf(initial), filters.first());
    QString fn = QFileDialog::getSaveFileName(
        this, tr("Save document"), suggested, filters.join(QStringLiteral(";;")), &selected);
    if (fn.isEmpty())
        return false;
    setDialogDirectory(QFileInfo(fn).absolutePath());
    const QString suffix = QFileInfo(fn).suffix().toLower();
    const QString chosen = extensions.value(filters.indexOf(selected), extensions.first());
    // A changed filter can leave the suggested suffix in the filename.
    if (suffix.isEmpty() || (suffix == initial && chosen != initial)) {
        if (!suffix.isEmpty())
            fn.chop(suffix.size() + 1);
        fn += QLatin1Char('.') + chosen;
        // Confirm the actual destination if it differs from the dialog path.
        if (QFileInfo::exists(fn) &&
            QMessageBox::question(this, tr("Save document"),
                                  tr("%1 already exists. Replace it?").arg(fn),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) !=
                QMessageBox::Yes)
            return false;
    } else if (!extensions.contains(suffix)) {
        QMessageBox::warning(this, tr("Save document"),
                             tr("Choose a supported document extension (%1).")
                                 .arg(extensions.join(QStringLiteral(", "))));
        return false;
    }
    return saveFile(fn);
}

bool MainWindow::maybeSave() {
    if (!m_session || !document()->isModified())
        return true;
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved changes"), tr("The document has been modified. Save the changes?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Save)
        return save();
    return answer == QMessageBox::Discard;
}

void MainWindow::showImportDialog() {
    if (auto* open = findChild<ImportDialog*>()) {
        open->raise();
        open->activateWindow();
        emit dialogShown(open);
        return;
    }
    auto* d = m_session->make<ImportDialog>(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
    emit dialogShown(d);
}

bool MainWindow::offerTutorial() {
    Preferences& prefs = Preferences::instance();
    if (prefs.value(QStringLiteral("ask_tutorial")).toBool())
        return false;
    // (not again, whatever the answer)
    prefs.setValue(QStringLiteral("ask_tutorial"), true);
    const auto answer =
        QMessageBox::question(this, tr("Feusz Tutorial"),
                              tr("Feusz includes a tutorial to help get you started.\n"
                                 "Would you like to start the tutorial now?\n"
                                 "If not, you can access it later through the Help menu."),
                              QMessageBox::Yes | QMessageBox::No);
    if (answer == QMessageBox::Yes)
        showTutorial();
    return true;
}

TutorialDock* MainWindow::showTutorial() {
    if (!isBlank()) {
        // (Veusz: a blank window for the tutorial)
        auto* w = new MainWindow;
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->show();
        return w->showTutorial();
    }
    if (auto* open = findChild<TutorialDock*>()) {
        open->raise();
        return open;
    }
    auto* dock = m_session->bind(new TutorialDock(this));
    addDockWidget(Qt::RightDockWidgetArea, dock);
    dock->show();
    return dock;
}

void MainWindow::addShowData(QMenu* menu) {
    // Feusz (dataset_editor.md §4): the datasets the selected widgets use,
    // shown side by side in the Data mode
    std::set<QString> used;
    for (const QString& p : m_selectedPaths)
        used.merge(referencedDatasets(*document(), p));
    if (used.empty())
        return;
    const QStringList names(used.begin(), used.end());
    QAction* a = menu->addAction(tr("Show data"), this, [this, names] {
        setDataMode(true);
        m_dataEditor->selectDatasets(names);
        m_dataEditor->table()->setFocus();
    });
    a->setObjectName(QStringLiteral("ShowData"));
    a->setStatusTip(names.join(QStringLiteral(", ")));
}

void MainWindow::showDataEditor(const QString& dataset) {
    setDataMode(true);
    if (!dataset.isEmpty())
        m_dataEditor->selectDatasets({dataset});
    m_dataEditor->table()->setFocus();
}

QWidget* MainWindow::modeWidget(Mode mode) const {
    switch (mode) {
    case Mode::Data:
        return m_dataEditor;
    case Mode::Variables:
        return m_variables;
    case Mode::Functions:
        return m_functions;
    case Mode::Analysis:
        return m_analysis;
    case Mode::Plot:
        break;
    }
    return m_pageScroll;
}

void MainWindow::connectPane(PartsPane* pane) {
    connect(pane, &PartsPane::message, this,
            [this](const QString& msg) { statusBar()->showMessage(msg, 8000); });
    connect(pane, &PartsPane::widgetRequested, this, [this](const QString& path) {
        setMode(Mode::Plot);
        selectWidget(path, QStringLiteral("new"));
    });
    connect(pane, &PartsPane::nameRequested, this, &MainWindow::showPart);
}

void MainWindow::showPart(const QString& name) {
    if (document()->dataset(name)) {
        setMode(Mode::Data);
        m_dataEditor->selectDatasets({name});
        return;
    }
    if (m_variables->select(name))
        setMode(Mode::Variables);
    else if (m_functions->select(name))
        setMode(Mode::Functions);
    else if (m_analysis->select(name))
        setMode(Mode::Analysis);
}

QString MainWindow::graphFor(const QString& type, CommandInterface& ci) {
    if (const Widget* w = insertionParent(type))
        return w->path();
    const bool flat = type != QLatin1String("function3d");
    const Widget* page = nullptr;
    for (const Widget* w = selectedWidget(); w; w = w->parent())
        if (w->typeName() == QLatin1String("page"))
            page = w;
    if (!page)
        page = document()->findWidget(m_pageView->pagePath());
    if (page && page->typeName() != QLatin1String("page"))
        page = nullptr; // (no page: the document itself)
    // a graph there is on it
    const std::function<const Widget*(const Widget&)> find = [&](const Widget& w) -> const Widget* {
        if (document()->spec().isAllowedParent(type, w.typeName()))
            return &w;
        for (const auto& c : w.children())
            if (const Widget* found = find(*c))
                return found;
        return nullptr;
    };
    if (page)
        if (const Widget* found = find(*page))
            return found->path();
    ci.To(QStringLiteral("/"));
    QString path = page ? page->path() : QLatin1Char('/') + ci.Add(QStringLiteral("page"));
    ci.To(path);
    if (!flat) {
        path = joinPath(path, ci.Add(QStringLiteral("scene3d")));
        ci.To(path);
    }
    return joinPath(path, ci.Add(flat ? QStringLiteral("graph") : QStringLiteral("graph3d")));
}

void MainWindow::plotFunction(const QString& name) {
    const Function* f = document()->function(name);
    const auto plot = f ? functionPlot(name, *f) : std::nullopt;
    if (!plot)
        return;
    addShown(plot->widget, plot->settings, tr("plot function"));
}

void MainWindow::showEquation(const QString& name) {
    addShown(QStringLiteral("label"),
             {{QStringLiteral("label"), QStringLiteral("%{{ EQ(%1) }}%").arg(partReference(name))},
              {QStringLiteral("xPos"), QVariantList{0.05}},
              {QStringLiteral("yPos"), QVariantList{0.9}}},
             tr("show equation"));
}

void MainWindow::fitSelected() {
    QVariantMap settings;
    for (const Widget* w : selectedWidgets()) {
        if (w->typeName() != QLatin1String("xy"))
            continue;
        try {
            const QString scope = effectiveDataScope(*w);
            for (const auto& [from, to] : {std::pair{"xData", "x"}, std::pair{"yData", "y"}}) {
                const Setting* s = w->settings().setting(QLatin1String(from));
                if (s->value().typeId() == QMetaType::QString)
                    settings[QLatin1String(to)] =
                        expressionAtTopLevel(*document(), s->value().toString(), scope);
            }
        } catch (const Error&) {
            settings.clear();
        }
        break;
    }
    if (settings.value(QStringLiteral("y")).toString().isEmpty()) {
        // (the plots' names of data)
        settings.clear();
        for (const char* n : {"x", "y"})
            if (document()->dataset(QLatin1String(n)))
                settings[QLatin1String(n)] = QLatin1String(n);
    }
    addOperation(QStringLiteral("Fit"), settings);
}

void MainWindow::addOperation(const QString& kind, const QVariantMap& settings) {
    if (!m_analysis->addOperation(kind, settings).isEmpty())
        setMode(Mode::Analysis);
}

void MainWindow::showSummary(const QString& name) {
    addShown(QStringLiteral("label"),
             {{QStringLiteral("label"), QStringLiteral("%{{ SUMMARY(%1) }}%").arg(partReference(name))},
              {QStringLiteral("xPos"), QVariantList{0.05}},
              {QStringLiteral("yPos"), QVariantList{0.9}},
              {QStringLiteral("alignVert"), QStringLiteral("top")}},
             tr("show results"));
}

void MainWindow::addShown(const QString& type, const QList<std::pair<QString, QVariant>>& settings,
                          const QString& descr) {
    // (a label can be in a page too: here it belongs to a graph)
    QString made;
    try {
        document()->applyBatch(descr, [&] {
            CommandInterface ci(*document());
            const QString graph =
                graphFor(type == QLatin1String("label") ? QStringLiteral("function") : type, ci);
            ci.To(graph);
            KwArgs args;
            for (const auto& [n, v] : settings)
                args << qMakePair(n, v);
            made = joinPath(graph, ci.Add(type, args));
        });
    } catch (const Error& e) {
        showError(e.message());
        return;
    }
    setMode(Mode::Plot);
    selectWidget(made, QStringLiteral("new"));
}

void MainWindow::setMode(Mode mode) {
    // Feusz (dataset_editor.md E1-E3): the page or an editor in the
    // middle; the Plot mode's panes and toolbars hidden in the other modes
    // (and those shown before back when it is shown again); the Data pane,
    // the history and the console stay
    const Mode was = m_mode;
    m_mode = mode;
    const bool changed = mode != was;
    const bool fromPlot = was == Mode::Plot, toPlot = mode == Mode::Plot;
    static const char* const plotOnly[] = {"EditingDock", "PropertiesDock", "FormattingDock",
                                           "ViewToolbar", "InsertToolbar",  "EditToolbar"};
    for (const char* n : plotOnly) {
        auto* w = findChild<QWidget*>(QLatin1String(n), Qt::FindDirectChildrenOnly);
        if (!w)
            continue;
        if (!toPlot) {
            if (fromPlot && !w->isHidden()) {
                m_plotShown << QLatin1String(n);
                if (qobject_cast<QDockWidget*>(w))
                    m_plotDockSizes.insert(QLatin1String(n), w->size());
            }
            w->hide();
        } else if (changed && m_plotShown.contains(QLatin1String(n))) {
            w->show();
        }
    }
    if (toPlot && changed) {
        m_plotShown.clear();
        // (the panes hidden together lose their sizes: put back)
        QList<QDockWidget*> docks;
        QList<int> heights, widths;
        for (auto it = m_plotDockSizes.cbegin(); it != m_plotDockSizes.cend(); ++it)
            if (auto* d = findChild<QDockWidget*>(it.key(), Qt::FindDirectChildrenOnly);
                d && !d->isHidden() && !d->isFloating()) {
                docks << d;
                heights << it.value().height();
                widths << it.value().width();
            }
        if (!docks.isEmpty()) {
            resizeDocks(docks, heights, Qt::Vertical);
            resizeDocks(docks, widths, Qt::Horizontal);
        }
        m_plotDockSizes.clear();
    }
    if (mode == Mode::Data)
        if (auto* d = findChild<QDockWidget*>(QStringLiteral("DataDock")))
            d->show(); // (it chooses what the editor shows)
    if (m_modes)
        m_modes->setCurrentWidget(modeWidget(mode));
    if (m_summaryLabel)
        m_summaryLabel->setVisible(mode == Mode::Data && !m_summaryLabel->text().isEmpty());
    if (QAction* a = m_modeActions[size_t(mode)])
        a->setChecked(true);
    if (changed && m_undo)
        updateActions();
}

void MainWindow::showDataCreateDialog(const QString& dataset) {
    auto* d = findChild<DataCreateDialog*>();
    if (!d) {
        d = m_session->make<DataCreateDialog>(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!dataset.isEmpty())
        d->reEdit(dataset);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::showDataCreate2DDialog(const QString& dataset) {
    auto* d = findChild<DataCreate2DDialog*>();
    if (!d) {
        d = m_session->make<DataCreate2DDialog>(this);
        d->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!dataset.isEmpty())
        d->reEdit(dataset);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::recreateDataset(const QString& dataset) {
    // (Feusz, plan §7.6) what an operation makes is changed there
    if (const QString operation = madeBy(*document(), dataset); !operation.isEmpty()) {
        showPart(operation);
        return;
    }
    // Veusz recreate_register
    if (DataCreateDialog::canReEdit(*document(), dataset))
        showDataCreateDialog(dataset);
    else if (DataCreate2DDialog::canReEdit(*document(), dataset))
        showDataCreate2DDialog(dataset);
    else if (HistoDataDialog::canReEdit(*document(), dataset))
        showHistogramDialog(dataset);
    else if (FilterDialog::canReEdit(*document(), dataset))
        showFilterDialog(dataset);
    else if (const QString plugin = PluginDialog::pluginOf(*document(), dataset); !plugin.isEmpty())
        showPluginDialog(plugin, dataset);
}

void MainWindow::showReloadDialog() {
    // Veusz slotDataReload(): a new dialog, which reloads at once
    delete findChild<ReloadDialog*>();
    auto* d = m_session->make<ReloadDialog>(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::fillPluginMenu(QMenu* menu, PluginDialog::Kind kind) {
    // Veusz definePlugins(): the plugins in submenus by their menu paths
    // (read when first shown: this starts Python)
    if (!menu->isEmpty())
        return;
    QString error;
    const auto& plugins = PluginDialog::plugins(&error, kind);
    if (plugins.empty()) {
        menu->addAction(error.isEmpty() ? tr("(none)") : error)->setEnabled(false);
        return;
    }
    const QString prefix =
        kind == PluginDialog::Kind::Tools ? QStringLiteral("Tools.") : QStringLiteral("DataOps.");
    for (const auto& plugin : plugins) {
        QMenu* m = menu;
        for (qsizetype i = 0; i + 1 < plugin.menu.size(); ++i) {
            QMenu* sub = nullptr;
            for (QAction* a : m->actions())
                if (a->menu() && a->text() == plugin.menu[i])
                    sub = a->menu();
            m = sub ? sub : m->addMenu(plugin.menu[i]);
        }
        QString text = plugin.menu.value(plugin.menu.size() - 1, plugin.name);
        if (plugin.hasParameters)
            text += QStringLiteral("…");
        QAction* a = m->addAction(
            text, this, [this, kind, name = plugin.name] { showPluginDialog(name, {}, kind); });
        a->setObjectName(prefix + plugin.menu.join(QLatin1Char('.')));
        a->setStatusTip(plugin.descriptionShort);
    }
}

void MainWindow::showPluginDialog(const QString& plugin, const QString& dataset,
                                  PluginDialog::Kind kind) {
    // Veusz handlePlugin(): a dialog, or run at once if the plugin has no
    // fields
    const PluginDialog::Info* info = PluginDialog::plugin(plugin, kind);
    if (!info) {
        QString error;
        PluginDialog::plugins(&error, kind);
        QMessageBox::warning(this, tr("Error in %1").arg(plugin),
                             error.isEmpty() ? tr("Cannot find plugin '%1'").arg(plugin) : error);
        return;
    }
    auto currentWidget = [this] {
        const std::vector<Widget*> sel = selectedWidgets();
        return sel.empty() ? QStringLiteral("/") : sel.front()->path();
    };
    if (!info->hasParameters && dataset.isEmpty()) {
        QVariantMap fields;
        if (kind == PluginDialog::Kind::Tools)
            fields.insert(QStringLiteral("currentwidget"), currentWidget());
        const QString status = PluginDialog::run(this, *document(), plugin, fields, kind);
        if (!status.isEmpty())
            statusBar()->showMessage(status, 3000);
        return;
    }
    auto* d = findChild<PluginDialog*>();
    if (d && (d->pluginName() != plugin || d->kind() != kind)) {
        delete d;
        d = nullptr;
    }
    if (!d) {
        d = m_session->make<PluginDialog>(*info, this, kind, currentWidget);
        connect(d, &PluginDialog::operationRequested, this, &MainWindow::addOperation);
        d->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!dataset.isEmpty())
        d->reEdit(dataset);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::showFilterDialog(const QString& dataset) {
    auto* d = findChild<FilterDialog*>();
    if (!d) {
        d = m_session->make<FilterDialog>(this);
        connect(d, &FilterDialog::operationRequested, this, &MainWindow::addOperation);
        d->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!dataset.isEmpty())
        d->reEdit(dataset);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::showHistogramDialog(const QString& dataset) {
    auto* d = findChild<HistoDataDialog*>();
    if (!d) {
        d = m_session->make<HistoDataDialog>(this);
        connect(d, &HistoDataDialog::operationRequested, this, &MainWindow::addOperation);
        d->setAttribute(Qt::WA_DeleteOnClose);
    }
    if (!dataset.isEmpty())
        d->reEdit(dataset);
    d->show();
    d->raise();
    d->activateWindow();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (maybeSave()) {
        saveWindowState();
        event->accept();
    } else
        event->ignore();
}

void MainWindow::newDocument(const QString& mode) {
    setDocument(std::make_unique<Document>());
    // (Veusz makeDefaultDoc(): the user's own new document is trusted)
    document()->setTrusted(true);
    // Veusz makeDefaultDoc(): newest compatibility level, then a page
    // containing a graph of the kind asked for.
    document()->setCompatLevel(-1);
    m_session->commands().To(m_session->commands().Add(QStringLiteral("page")));
    if (mode == QLatin1String("graph3d")) {
        m_session->commands().To(m_session->commands().Add(QStringLiteral("scene3d")));
        m_session->commands().Add(QStringLiteral("graph3d"));
    } else {
        m_session->commands().Add(mode);
    }
    m_session->commands().To(QStringLiteral("/"));
    // Veusz setupDefaultDoc(): the color theme and the files chosen in
    // the preferences (their commands run as literal calls only)
    auto& prefs = Preferences::instance();
    try {
        m_session->commands().Set(QStringLiteral("/colorTheme"), prefs.value(QStringLiteral("colortheme_default")));
    } catch (const Error&) {
    }
    const struct {
        const char* key;
        QString descr, problem;
    } files[] = {{"stylesheet_default", tr("load stylesheet"),
                  tr("Unable to load default stylesheet '%1'\n\n%2")},
                 {"custom_default", tr("load custom definitions"),
                  tr("Unable to load custom definitions '%1'\n\n%2")}};
    for (const auto& f : files) {
        const QString filename = prefs.value(QString::fromLatin1(f.key)).toString();
        if (filename.isEmpty())
            continue;
        try {
            const QString warning = runCommandFile(*document(), filename, f.descr);
            if (!warning.isEmpty())
                QMessageBox::warning(
                    this, tr("Open document"),
                    tr("%1 was opened with the following limitations:\n\n%2")
                        .arg(QFileInfo(filename).fileName(), warning));
        } catch (const Error& e) {
            QMessageBox::warning(this, tr("Error - Feusz"), f.problem.arg(filename, e.message()));
        }
    }
    document()->clearHistory();
    document()->setModified(false);
    m_filename.clear();
    m_fileContents.clear();
    m_savedAsTrusted = false;
    updateTitle();
    // Veusz doInitialWidgetSelect(): two levels down the first children
    const Widget* w = document()->root();
    for (int i = 0; i < 2 && !w->children().empty(); ++i)
        w = w->children().front().get();
    selectPath(w->path());
    updateActions();
}

void MainWindow::reloadFile() {
    // Veusz slotFileReload()
    if (m_filename.isEmpty())
        return;
    if (QMessageBox::warning(
            this, tr("Reload file"), tr("Reload document from file, losing any changes?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    if (!QFileInfo::exists(m_filename)) {
        QMessageBox::critical(this, tr("Reload file"),
                              tr("File %1 no longer exists").arg(m_filename));
        return;
    }
    openFile(m_filename);
}

QString MainWindow::selectedWidgetPath() const {
    const Widget* w = selectedWidget();
    return w ? w->path() : QString();
}

Widget* MainWindow::selectedWidget() const {
    return (m_treeModel && m_tree) ? m_treeModel->widgetAt(m_tree->currentIndex()) : nullptr;
}

std::vector<Widget*> MainWindow::selectedWidgets() const {
    std::vector<Widget*> out;
    if (!m_treeModel || !m_tree)
        return out;
    QSet<const Widget*> selected;
    for (const QModelIndex& i : m_tree->selectionModel()->selectedRows())
        if (const Widget* w = m_treeModel->widgetAt(i))
            selected.insert(w);
    Widget* current = selectedWidget();
    if (current && (selected.contains(current) || selected.isEmpty()))
        out.push_back(current);
    std::function<void(Widget*)> walk = [&](Widget* w) {
        if (w != current && selected.contains(w))
            out.push_back(w);
        for (const auto& c : w->children())
            walk(c.get());
    };
    walk(document()->root());
    return out;
}

void MainWindow::selectWidget(const QString& path, const QString& mode) {
    // Veusz selectWidget()
    const QModelIndex idx = m_treeModel->indexForPath(path);
    if (!idx.isValid())
        return;
    m_tree->scrollTo(idx);
    QItemSelectionModel* sel = m_tree->selectionModel();
    if (mode == QLatin1String("new")) {
        selectPath(path);
        return;
    }
    const auto flag =
        mode == QLatin1String("toggle") ? QItemSelectionModel::Toggle : QItemSelectionModel::Select;
    sel->select(idx, flag | QItemSelectionModel::Rows);
    // (the current one stays selected, else one that is)
    if (!sel->isRowSelected(m_tree->currentIndex().row(), m_tree->currentIndex().parent()) &&
        sel->hasSelection())
        sel->setCurrentIndex(sel->selectedRows().constFirst(), QItemSelectionModel::NoUpdate);
    onSelectionChanged();
}

void MainWindow::selectTypeAndName(const QString& type, const QString& name, const QString& root) {
    // Veusz _selectWidgetsTypeAndOrName()
    Widget* top = document()->findWidget(root); // ("": all the document)
    std::function<void(Widget*)> walk = [&](Widget* w) {
        if ((type.isEmpty() || w->typeName() == type) && (name.isEmpty() || w->name() == name))
            m_tree->selectionModel()->select(m_treeModel->indexForPath(w->path()),
                                             QItemSelectionModel::Select |
                                                 QItemSelectionModel::Rows);
        for (const auto& c : w->children())
            walk(c.get());
    };
    if (!top)
        return;
    walk(top);
    onSelectionChanged();
}

void MainWindow::updateSelectMenu(QMenu* menu) {
    // Veusz updateSelectMenu()
    menu->clear();
    Widget* w = selectedWidget();
    if (!w)
        return;
    const QString type = w->typeName();
    const QString name = w->name();
    const Widget* page = w;
    while (page && page->typeName() != QLatin1String("page"))
        page = page->parent();
    menu->addAction(tr("All '%1' widgets").arg(type), this,
                    [this, type] { selectTypeAndName(type, QString(), QString()); });
    menu->addAction(tr("Siblings of '%1' with type '%2'").arg(name, type), this,
                    [this, path = w->path(), type] {
                        // Veusz _selectWidgetSiblings()
                        const Widget* me = document()->findWidget(path);
                        if (!me || !me->parent())
                            return;
                        for (const auto& c : me->parent()->children())
                            if (c.get() != me && c->typeName() == type)
                                m_tree->selectionModel()->select(
                                    m_treeModel->indexForPath(c->path()),
                                    QItemSelectionModel::Select | QItemSelectionModel::Rows);
                        onSelectionChanged();
                    });
    menu->addAction(tr("All '%1' widgets called '%2'").arg(type, name), this,
                    [this, type, name] { selectTypeAndName(type, name, QString()); });
    menu->addAction(tr("All widgets called '%1'").arg(name), this,
                    [this, name] { selectTypeAndName(QString(), name, QString()); });
    if (page && page != w)
        menu->addAction(tr("All widgets called '%1' on page '%2'").arg(name, page->name()), this,
                        [this, name, pagePath = page->path()] {
                            selectTypeAndName(QString(), name, pagePath);
                        });
}

Widget* MainWindow::insertionParent(const QString& type) const {
    for (Widget* w = selectedWidget(); w; w = w->parent())
        if (document()->spec().isAllowedParent(type, w->typeName()))
            return w;
    return nullptr;
}

void MainWindow::insertWidget(const QString& type) {
    Widget* parent = insertionParent(type);
    if (!parent)
        return;
    try {
        const QString parentPath = parent->path();
        m_session->commands().To(parentPath);
        selectPath(joinPath(parentPath, m_session->commands().Add(type)));
    } catch (const Error& e) {
        showError(e.message());
    }
}

QString MainWindow::clipboardWidgetText(bool convertImages) const {
    // Veusz getClipboardWidgetMime(): widgets, or an SVG or bitmap image
    // as an embedded image widget (only its type unless `convertImages`)
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    if (!mime)
        return {};
    if (mime->hasFormat(QLatin1String(kWidgetMimeType)))
        return QString::fromUtf8(mime->data(QLatin1String(kWidgetMimeType)));
    if (mime->hasFormat(QStringLiteral("image/svg+xml")))
        return imageWidgetMimeText(
            convertImages ? mime->data(QStringLiteral("image/svg+xml")) : QByteArray(), true);
    if (mime->hasImage()) {
        QByteArray png;
        if (convertImages) {
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            qvariant_cast<QImage>(mime->imageData()).save(&buffer, "PNG");
        }
        return imageWidgetMimeText(png, false);
    }
    return {};
}

void MainWindow::copySelected() {
    // Veusz slotWidgetCopy()
    std::vector<const Widget*> widgets;
    for (const Widget* w : selectedWidgets())
        if (!w->isRoot())
            widgets.push_back(w);
    if (widgets.empty())
        return;
    const QString widgetText = widgetsMimeText(widgets);
    // For other programs, the copied part (plan §7.5 stage 3): a page, or
    // the part of one holding the widgets copied. OLE containers (Word)
    // embed it as a plot to edit; others take its pictures (EMF, SVG, PNG,
    // a bitmap: each made when pasted, as by Copy as Image).
    QMimeData* mime = nullptr;
    QString note;
    if (const auto excerpt = render::excerptDocument(*document(), widgets)) {
        const render::ExportOptions options = clipboardImageOptions();
        const render::DisplayList list =
            render::renderPage(*excerpt, *render::pages(*excerpt).front()).list;
        auto* pictures = new PageImageMime(list, options, widgetText);
        registerOlePlotClipboardFormats();
        registerEmfClipboardFormat();
        const QByteArray emf = render::writeEmf(list, render::EmfOptions{options.title});
        const QString document = documentSaveText(*excerpt);
        // (the plot first: containers take the first format they can, in
        // the order formats() gives, as Qt's QWindowsMimeRegistry
        // allFormatsForMime() offers them; the EMF first is pasted as a
        // picture)
        const bool plot = addOlePlot(pictures, document, emf);
        pictures->setData(QStringLiteral("image/x-emf"), emf);
        if (plot) {
            // (tried in Word: with SVG, or PNG by Office's name, it pastes
            // that picture, not the plot to edit; with the others it embeds)
            pictures->withholdOfficePictures();
            // (ToriGraph checks so too: is the server there to edit it?)
            QString other;
            note = olePlotServerProblem(&other);
            if (note.isEmpty() && !other.isEmpty())
                note = tr("Copied: the plot pasted elsewhere is edited with the Feusz in %1")
                           .arg(other);
        } else if (olePlotMaxBytes() > 0) {
            note = tr("Copied as pictures only: the plot (%1 MB) is too large for other programs "
                      "to keep (at most %2 MB)")
                       .arg(document.toUtf8().size() / (1024 * 1024))
                       .arg(olePlotMaxBytes() / (1024 * 1024));
        }
        mime = pictures;
    } else {
        mime = new QMimeData;
        mime->setData(QLatin1String(kWidgetMimeType), widgetText.toUtf8());
        if (olePlotMaxBytes() > 0)
            note = tr("Copied for Feusz only: widgets of more than one page, or drawing "
                      "nothing, make no plot or picture for other programs");
    }
    QApplication::clipboard()->setMimeData(mime);
    if (!note.isEmpty())
        statusBar()->showMessage(note, 10000);
}

void MainWindow::pasteWidgets() {
    // Veusz slotWidgetPaste()
    Widget* w = selectedWidget();
    const QString text = clipboardWidgetText(true);
    if (!w || text.isEmpty())
        return;
    try {
        const QStringList paths = feusz::pasteWidgets(*document(), w->path(), text);
        if (!paths.isEmpty())
            selectPath(paths.first());
    } catch (const Error& e) {
        showError(e.message());
    }
}

void MainWindow::reorderSelected(bool front) {
    // (the first child is drawn last, on top: Veusz)
    std::vector<std::pair<int, QString>> items;
    for (const Widget* w : selectedWidgets())
        if (!w->isRoot())
            items.emplace_back(w->parent()->childIndex(w), w->path());
    if (items.empty())
        return;
    // (each to the end in turn: the nearest to it last, keeping the order)
    std::sort(items.begin(), items.end());
    if (front)
        std::reverse(items.begin(), items.end());
    auto op =
        std::make_unique<OperationMultiple>(front ? tr("bring to front") : tr("send to back"));
    for (const auto& [index, path] : items) {
        const Widget* parent = document()->resolveWidget(nullptr, path)->parent();
        op->add(std::make_unique<OperationWidgetMove>(
            path, parent->path(), front ? 0 : int(parent->children().size()) - 1));
    }
    try {
        document()->applyOperation(std::move(op));
    } catch (const Error& e) {
        showError(e.message());
    }
}

void MainWindow::moveSelected(int direction) {
    // Veusz slotWidgetMove()
    const Widget* w = selectedWidget();
    if (!w || w->isRoot())
        return;
    std::unique_ptr<Operation> op = moveUpDownOperation(*document(), *w, direction);
    if (!op)
        return;
    op = std::make_unique<OperationFollowLinks>(std::move(op));
    try {
        selectPath(document()->applyOperation(std::move(op)).toString());
    } catch (const Error& e) {
        showError(e.message());
    }
}

void MainWindow::setSelectedHidden(bool hidden) {
    // Veusz slotWidgetHide() / slotWidgetShow()
    auto op = std::make_unique<OperationMultiple>(hidden ? tr("hide widgets") : tr("show widgets"));
    for (const Widget* w : selectedWidgets())
        if (w->settings().findSetting(QStringLiteral("hide")))
            op->add(OperationSettingSet::value(
                (w->isRoot() ? QString() : w->path()) + QStringLiteral("/hide"), hidden));
    if (op->isEmpty())
        return;
    try {
        document()->applyOperation(std::move(op));
    } catch (const Error& e) {
        showError(e.message());
    }
    updateActions();
}

void MainWindow::deleteSelected() {
    // Veusz slotWidgetDelete(): all those selected, in one step
    const std::vector<Widget*> widgets = selectedWidgets();
    if (widgets.empty() ||
        std::any_of(widgets.begin(), widgets.end(), [](const Widget* w) { return w->isRoot(); }))
        return;
    const QString parentPath = widgets.front()->parent()->path();
    QStringList paths;
    for (const Widget* w : widgets)
        paths << w->path();
    // (a widget inside another deleted goes with it)
    QStringList outer;
    for (const QString& p : paths)
        if (std::none_of(paths.begin(), paths.end(),
                         [&p](const QString& q) { return p.startsWith(q + QLatin1Char('/')); }))
            outer << p;
    try {
        if (outer.size() == 1) {
            m_session->commands().Remove(outer.front());
        } else {
            auto op = std::make_unique<OperationMultiple>(tr("delete widgets"));
            for (const QString& p : outer)
                op->add(std::make_unique<OperationWidgetDelete>(p));
            document()->applyOperation(std::move(op));
        }
        m_selectedPaths.clear();
        selectPath(parentPath);
    } catch (const Error& e) {
        showError(e.message());
    }
}

void MainWindow::renameSelected() {
    Widget* w = selectedWidget();
    if (!w || w->isRoot())
        return;
    bool ok = false;
    // (the document may change while the dialog is open)
    const QString path = w->path(), old = w->name();
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name:"),
                                               QLineEdit::Normal, old, &ok);
    if (!ok || name == old)
        return;
    try {
        // ((Feusz) the links to its settings following)
        selectPath(document()
                       ->applyOperation(std::make_unique<OperationFollowLinks>(
                           std::make_unique<OperationWidgetRename>(path, name)))
                       .toString());
    } catch (const Error& e) {
        showError(e.message());
    }
}

void MainWindow::selectPath(const QString& path) {
    // fall back to the nearest existing ancestor (e.g. after undo)
    QString p = path;
    QModelIndex idx = m_treeModel->indexForPath(p);
    while (!idx.isValid() && p.lastIndexOf(QLatin1Char('/')) > 0) {
        p.truncate(p.lastIndexOf(QLatin1Char('/')));
        idx = m_treeModel->indexForPath(p);
    }
    if (!idx.isValid())
        idx = m_treeModel->index(0, 0);
    // (that one alone: QTreeView::setCurrentIndex() would add it to the
    // selection while Ctrl is held)
    m_tree->selectionModel()->setCurrentIndex(
        idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_tree->scrollTo(idx);
    onSelectionChanged();
}

void MainWindow::followFormatting() {
    auto* props = findChild<QDockWidget*>(QStringLiteral("PropertiesDock"), Qt::FindDirectChildrenOnly);
    auto* format = findChild<QDockWidget*>(QStringLiteral("FormattingDock"), Qt::FindDirectChildrenOnly);
    // (not tabs, or not both open: nothing to choose)
    if (!props || !format || !tabifiedDockWidgets(format).contains(props)) {
        m_formattingLeft = false;
        return;
    }
    if (m_mode != Mode::Plot || !props->toggleViewAction()->isChecked() ||
        !format->toggleViewAction()->isChecked())
        return;
    const auto raise = [this](QDockWidget* d) {
        m_raisingTab = true;
        d->raise();
        QTimer::singleShot(0, this, [this] { m_raisingTab = false; });
    };
    // (the tab in front: the one seen; those behind it are not hidden)
    const auto inFront = [](const QDockWidget* d) {
        return d->isVisible() && !d->visibleRegion().isEmpty();
    };
    const bool empty = m_formatting->groups().isEmpty();
    if (empty && inFront(format)) {
        raise(props);
        m_formattingLeft = true;
    } else if (!empty && m_formattingLeft) {
        if (inFront(props))
            raise(format);
        m_formattingLeft = false;
    }
}

void MainWindow::onSelectionChanged() {
    const Widget* w = selectedWidget();
    const QString path = w ? w->path() : QString();
    m_selectedPath = path;
    // Veusz slotTreeItemsSelected(): several edited together
    QStringList paths;
    for (const Widget* s : selectedWidgets())
        paths << s->path();
    m_selectedPaths = paths;
    m_properties->setWidgetPaths(paths);
    m_formatting->setWidgetPaths(paths);
    followFormatting();

    // show the page containing the selection
    const Widget* page = w;
    while (page && page->typeName() != QLatin1String("page"))
        page = page->parent();
    if (!page && !document()->root()->children().empty())
        page = document()->root()->children().front().get();
    m_pageView->setPagePath(page ? page->path() : QString());
    m_pageView->setSelectedPath(path);
    m_pageView->setSelectedPaths(paths);
    updateActions();
    emit selectionChanged(paths);
}

QString MainWindow::printPages(QPagedPaintDevice& device, const std::vector<int>& pages) {
    // Veusz printPages(): hidden pages are not printed
    std::vector<const Widget*> all;
    for (const auto& c : document()->root()->children())
        if (c->typeName() == QLatin1String("page"))
            all.push_back(c.get());
    std::vector<int> shown;
    for (int page : pages) {
        if (page < 0 || page >= int(all.size()))
            continue;
        const Setting* hide = all[size_t(page)]->settings().setting(QStringLiteral("hide"));
        if (hide && hide->value().toBool())
            continue;
        shown.push_back(page);
    }
    // (review 9eb892f #12) each page drawn once, on a worker from a copy of
    // the document, with Cancel; painted onto the printer here
    std::map<int, render::DisplayList> drawn;
    for (int page : shown)
        drawn.emplace(page, render::DisplayList());
    QStringList paths;
    for (const auto& [page, list] : drawn)
        paths << all[size_t(page)]->path();
    const std::shared_ptr<const Document> copy = document()->snapshot();
    QString error;
    const bool finished = runInBackground(
        this, tr("Printing…"), int(drawn.size()),
        [&](const std::atomic<bool>& cancel, std::atomic<int>& done) {
            render::RenderOptions options;
            options.cancel = &cancel;
            qsizetype i = 0;
            for (auto& [page, list] : drawn) {
                auto result = render::renderPage(
                    *copy, *copy->resolveWidget(nullptr, paths[i++]), options);
                if (result.cancelled)
                    return;
                if (!result.error.isEmpty()) {
                    error = result.error;
                    return;
                }
                list = std::move(result.list);
                ++done;
            }
        });
    if (!finished)
        return tr("Printing cancelled");
    if (!error.isEmpty())
        return error;
    std::vector<const render::DisplayList*> ptrs;
    for (int page : shown)
        ptrs.push_back(&drawn.at(page));
    return render::paintPages(ptrs, device);
}

void MainWindow::printDialog() {
    // Veusz document.printDialog()
    const QStringList pages = pagePaths();
    bool anyVisible = false;
    for (const QString& p : pages) {
        const Setting* hide = document()->findSetting(p + QStringLiteral("/hide"));
        anyVisible = anyVisible || !(hide && hide->value().toBool());
    }
    if (!anyVisible) {
        QMessageBox::warning(this, tr("Error - Feusz"), tr("No pages to print"));
        return;
    }
    QPrinter printer(QPrinter::HighResolution);
    printer.setColorMode(QPrinter::Color);
    printer.setCreator(tr("Feusz %1").arg(QApplication::applicationVersion()));
    if (!m_filename.isEmpty())
        printer.setDocName(m_filename);
    QPrintDialog dialog(&printer, this);
    dialog.setMinMax(1, int(pages.size()));
    if (dialog.exec() != QDialog::Accepted)
        return;
    int from = 1, to = int(pages.size());
    if (dialog.printRange() == QAbstractPrintDialog::PageRange) {
        from = dialog.fromPage();
        to = dialog.toPage();
    }
    // (Veusz repeats the pages for each copy; Feusz does only if the
    // printer will not make the copies itself)
    const int copies = printer.supportsMultipleCopies() ? 1 : printer.copyCount();
    const QString error = printPages(
        printer,
        render::printOrder(from, to, printer.pageOrder() == QPrinter::LastPageFirst, copies));
    if (error == tr("Printing cancelled"))
        statusBar()->showMessage(error, 5000);
    else if (!error.isEmpty())
        QMessageBox::critical(this, tr("Error - Feusz"), error);
}

QString MainWindow::exportPage(const QString& filename) {
    m_pageView->finishDrawing(); // (the page as the document is)
    const render::DisplayList& list = m_pageView->displayList();
    if (list.pageSize().isEmpty())
        return tr("There is no page to export");
    render::ExportOptions options;
    options.title = QFileInfo(m_filename).completeBaseName();
    return render::exportList(list, filename, options);
}

render::ExportOptions MainWindow::clipboardImageOptions() const {
    // (the export dialog's bitmap options)
    const Preferences& prefs = Preferences::instance();
    render::ExportOptions options;
    options.title = QFileInfo(m_filename).completeBaseName();
    options.dpi = prefs.value(QStringLiteral("export_DPI")).toInt();
    options.antialias = prefs.value(QStringLiteral("export_antialias")).toBool();
    options.background =
        render::DocColors(*document()).get(prefs.value(QStringLiteral("export_background")).toString());
    return options;
}

QString MainWindow::copyPageAsImage() {
    // Veusz slotWidgetCopyAsImage(), with PR #842: the page shown as SVG,
    // PNG, a bitmap and EMF on the clipboard, with the export dialog's
    // bitmap options, each made when pasted
    m_pageView->finishDrawing(); // (the page as the document is)
    const render::DisplayList& list = m_pageView->displayList();
    if (list.pageSize().isEmpty())
        return tr("There is no page to copy");
    const render::ExportOptions options = clipboardImageOptions();
    // (plan §7.5 stage 2) with the page, pasted into Feusz as widgets
    QString widgets;
    try {
        widgets = widgetsMimeText({document()->resolveWidget(nullptr, m_pageView->pagePath())});
    } catch (const Error&) {
    }
    registerEmfClipboardFormat();
    QGuiApplication::clipboard()->setMimeData(new PageImageMime(list, options, widgets));
    return QString();
}

void MainWindow::exportDialog() {
    // Veusz slotFileExport(): the export dialog, for the page shown
    if (auto* open = findChild<ExportDialog*>()) {
        open->raise();
        open->activateWindow();
        return;
    }
    auto* d = m_session->make<ExportDialog>(m_filename, shownPage(), this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
}

void MainWindow::updateActions() {
    if (!m_undo || !m_hide || !m_session || !m_tree)
        return;
    m_undo->setEnabled(document()->canUndo());
    m_undo->setText(document()->canUndo() ? tr("&Undo %1").arg(document()->undoDescription()) : tr("&Undo"));
    m_redo->setEnabled(document()->canRedo());
    m_redo->setText(document()->canRedo() ? tr("&Redo %1").arg(document()->redoDescription()) : tr("&Redo"));
    const Widget* w = selectedWidget();
    // Veusz _enableCorrectButtons()
    const std::vector<Widget*> selected = selectedWidgets();
    // (Feusz: the widgets' commands off in the other modes, whose tables
    // have the same keys, dataset_editor.md E10)
    const bool plotting = m_mode == Mode::Plot;
    const bool notRoot =
        plotting && !selected.empty() &&
        std::none_of(selected.begin(), selected.end(), [](const Widget* s) { return s->isRoot(); });
    for (QAction* a : {m_cut, m_copy, m_duplicate, m_moveUp, m_moveDown, m_toFront, m_toBack,
                       m_delete, m_rename})
        a->setEnabled(notRoot);
    bool anyHidden = false, anyShown = false;
    for (const Widget* s : selected)
        if (const Setting* hide = s->settings().findSetting(QStringLiteral("hide")))
            (hide->value().toBool() ? anyHidden : anyShown) = true;
    m_show->setEnabled(anyHidden);
    m_hide->setEnabled(anyShown);
    m_paste->setEnabled(
        plotting && w &&
        isWidgetMimePastable(*document(), const_cast<Widget*>(w), clipboardWidgetText(false)));
    for (QAction* a : m_insertActions)
        a->setEnabled(plotting && insertionParent(a->data().toString()) != nullptr);
    // Veusz PlotWindow.updatePageToolbar()
    const int page = shownPage();
    // Veusz slotUpdatePage()
    const qsizetype pages = pagePaths().size();
    m_pageLabel->setText(pages == 0 ? tr("No pages")
                                    : tr("Page %1/%2").arg(std::max(page, 0) + 1).arg(pages));
    m_prevPage->setEnabled(page > 0);
    m_nextPage->setEnabled(page >= 0 && page + 1 < pagePaths().size());
    if (auto* d = findChild<ExportDialog*>())
        d->setCurrentPage(page);
    // (Feusz: the page is not shown in the other modes, whose tables have
    // the same keys)
    for (QAction* a : m_zoomActions)
        a->setEnabled(plotting);
}

QStringList MainWindow::pagePaths() const {
    QStringList out;
    for (const auto& c : document()->root()->children())
        if (c->typeName() == QLatin1String("page"))
            out << c->path();
    return out;
}

int MainWindow::shownPage() const {
    return m_pageView ? int(pagePaths().indexOf(m_pageView->pagePath())) : -1;
}

void MainWindow::showPage(int step) {
    const QStringList pages = pagePaths();
    const int page = shownPage() + step;
    if (page >= 0 && page < pages.size())
        selectPath(pages[page]);
}

QMenu* MainWindow::createPageMenu(bool edit) {
    auto* menu = new QMenu(this);
    const bool widgets =
        std::any_of(m_selectedPaths.begin(), m_selectedPaths.end(),
                    [this](const QString& p) { return p != m_pageView->pagePath(); });
    if (edit && widgets) {
        menu->addActions({m_cut, m_copy, m_paste, m_duplicate, m_delete});
        menu->addSeparator();
        QMenu* order = menu->addMenu(tr("&Order"));
        order->setObjectName(QStringLiteral("PageOrder"));
        order->addActions({m_toFront, m_moveUp, m_moveDown, m_toBack});
        if (auto* arrange = findChild<QMenu*>(QStringLiteral("EditArrange"))) {
            menu->addMenu(arrange);
            // (its actions enabled as when shown from the Edit menu)
            emit arrange->aboutToShow();
        }
        addShowData(menu);
        menu->addSeparator();
    } else if (edit) {
        menu->addAction(m_paste);
        menu->addSeparator();
    }
    QMenu* zoom = menu->addMenu(tr("Zoom"));
    zoom->addActions(m_zoomActions);
    menu->addSeparator();
    menu->addAction(m_prevPage);
    menu->addAction(m_nextPage);
    menu->addSeparator();
    if (m_pageView->sceneBox()) {
        // plan §8.2: the selected 3D scene seen from a given side
        QMenu* views = menu->addMenu(tr("3D view"));
        views->setObjectName(QStringLiteral("SceneViews"));
        for (const PageView::SceneView& v : PageView::sceneViews())
            views
                ->addAction(PageView::tr(v.name), this,
                            [this, v] { m_pageView->setSceneRotation(v.angles, tr("3D view")); })
                ->setObjectName(QStringLiteral("SceneView.") + QLatin1String(v.name));
        menu->addSeparator();
    }
    // Veusz actionForceUpdate(): drawn again
    menu->addAction(tr("Force update"), this, [this] { m_pageView->refresh(); });
    menu->addAction(findChild<QAction*>(QStringLiteral("ViewFullScreen")));
    // Veusz' "Updates": how often the page is drawn again, remembered
    // (actionSetTimeout())
    QMenu* updates = menu->addMenu(tr("Updates"));
    updates->setObjectName(QStringLiteral("ViewUpdates"));
    auto* intervals = new QActionGroup(updates);
    for (const PageView::UpdateInterval& u : PageView::updateIntervals()) {
        QAction* a = updates->addAction(PageView::tr(u.text), this, [this, ms = u.ms] {
            m_pageView->setUpdateInterval(ms);
            Preferences::instance().setValue(QStringLiteral("plot_updatepolicy"), ms);
        });
        a->setCheckable(true);
        a->setChecked(u.ms == m_pageView->updateInterval());
        a->setData(u.ms);
        intervals->addAction(a);
    }
    menu->addSeparator();
    // Veusz actionAntialias()
    QAction* aa = menu->addAction(tr("Antialias"), this, [this](bool checked) {
        Preferences::instance().setValue(QStringLiteral("plot_antialias"), checked);
        m_pageView->update();
    });
    aa->setCheckable(true);
    aa->setChecked(Preferences::instance().value(QStringLiteral("plot_antialias")).toBool());
    return menu;
}

void MainWindow::showPicked(const QString& text) {
    // Veusz slotUpdatePickerLabel(): to the console and clipboard as the
    // preferences say
    m_pickerLabel->setText(text);
    const Preferences& prefs = Preferences::instance();
#ifdef FEUSZ_WITH_PYTHON
    if (m_console && prefs.value(QStringLiteral("picker_to_console")).toBool())
        m_console->appendError(text + QLatin1Char('\n'));
#endif
    if (prefs.value(QStringLiteral("picker_to_clipboard")).toBool()) {
        // (added to text there)
        QClipboard* clipboard = QApplication::clipboard();
        const QMimeData* mime = clipboard->mimeData();
        if (mime && mime->hasText())
            clipboard->setText(clipboard->text() + QLatin1Char('\n') + text);
        else
            clipboard->setText(text);
    }
}

void MainWindow::showError(const QString& msg) {
    statusBar()->showMessage(msg, 8000);
}

void MainWindow::about() {
    // Veusz slotHelpAbout()
    AboutDialog d(this);
    d.exec();
}

} // namespace feusz::app
