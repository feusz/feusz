// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, UI_plan.md) The main window's bars: the modes on the left with the
// console's button; one toolbar, of one height in every mode, whose middle is
// the mode's commands; the pages and the zoom under the page; and where a
// function, an equation or a result is put ("Into: page1 / graph2").
#include "mainwindow.h"

#include "analysispane.h"
#include "commandsearch.h"
#include "consolewindow.h"
#include "core/analysis.h"
#include "core/commandinterface.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/parts.h"
#include "core/preferences.h"
#include "core/widget.h"
#include "databrowser.h"
#include "dataeditor.h"
#include "functionspane.h"
#include "icons.h"
#include "pageview.h"
#include "plotdatadialog.h"
#include "shortcutsdialog.h"
#include "variablespane.h"

#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace feusz::app {

namespace {

constexpr char kInstant[] = "feuszInstantMenu"; // (its button only opens the menu)

// the field being typed in, if it has something of its own to undo or redo:
// the buttons then do as the keys, which such a field takes first
bool editText(bool undo) {
    QWidget* w = QApplication::focusWidget();
    if (auto* line = qobject_cast<QLineEdit*>(w)) {
        if (!(undo ? line->isUndoAvailable() : line->isRedoAvailable()))
            return false;
        undo ? line->undo() : line->redo();
        return true;
    }
    QTextDocument* text = nullptr;
    if (auto* e = qobject_cast<QTextEdit*>(w))
        text = e->isReadOnly() ? nullptr : e->document();
    else if (auto* p = qobject_cast<QPlainTextEdit*>(w))
        text = p->isReadOnly() ? nullptr : p->document();
    if (!text || !(undo ? text->isUndoAvailable() : text->isRedoAvailable()))
        return false;
    undo ? text->undo() : text->redo();
    return true;
}

// "/page1/graph2" as "page1 / graph2"
QString shownPath(const QString& path) {
    return path.mid(1).replace(QLatin1Char('/'), QStringLiteral(" / "));
}

} // namespace

QAction* MainWindow::insertActionOf(const QString& type) const {
    for (QAction* a : m_insertActions)
        if (a->data().toString() == type)
            return a;
    return nullptr;
}

QAction* MainWindow::insertMenuAction(const char* name, const QString& text, const QString& tip,
                                      const char* iconName, const QStringList& types) {
    auto* menu = new QMenu(this);
    menu->setObjectName(QLatin1String(name) + QStringLiteral("Items"));
    // (only what can go where the selection is: a function or a 3D one)
    connect(menu, &QMenu::aboutToShow, this, [this, menu, types] {
        menu->clear();
        for (const QString& t : types)
            if (t.isEmpty()) {
                menu->addSeparator();
            } else if (QAction* a = insertActionOf(t); a && a->isEnabled()) {
                menu->addAction(a);
            }
        const QList<QAction*> offered = menu->actions();
        if (std::all_of(offered.begin(), offered.end(),
                        [](const QAction* a) { return a->isSeparator(); })) {
            menu->clear();
            menu->addAction(tr("Choose a graph first, on the page or in Editing"))
                ->setEnabled(false);
        }
    });
    auto* a = new QAction(icon(QLatin1String(iconName)), text, this);
    a->setObjectName(QLatin1String(name));
    a->setToolTip(tip);
    a->setStatusTip(tip);
    a->setMenu(menu);
    a->setProperty(kInstant, true);
    return a;
}

void MainWindow::createToolbars() {
    auto named = [this](const char* name) {
        QAction* a = findChild<QAction*>(QLatin1String(name));
        Q_ASSERT_X(a, "MainWindow::createToolbars", name);
        return a;
    };
    // the icons of the menus: Feusz' for what is on the bars too, else Veusz'
    const std::pair<const char*, const char*> icons[] = {
        {"FileNew.graph", "kde-document-new-graph"},
        {"FileNew.graph3d", "kde-document-new-graph3d"},
        {"FileNew.polar", "kde-document-new-polar"},
        {"FileNew.ternary", "kde-document-new-ternary"},
        {"FileOpen", "feusz-open"},
        {"FileSave", "feusz-save"},
        {"FileSaveAs", "kde-document-save-as"},
        {"FilePrint", "kde-document-print"},
        {"FileExport", "feusz-export"},
        {"FileClose", "kde-window-close"},
        {"FileQuit", "kde-application-exit"},
        {"EditUndo", "feusz-undo"},
        {"EditRedo", "feusz-redo"},
        {"EditCut", "veusz-edit-cut"},
        {"EditCopy", "kde-edit-copy"},
        {"EditCopyAsImage", "feusz-copy-image"},
        {"EditPaste", "kde-edit-paste"},
        {"EditMoveup", "kde-go-up"},
        {"EditMovedown", "kde-go-down"},
        {"EditDelete", "kde-edit-delete"},
        {"EditRename", "kde-edit-rename"},
        {"EditPrefs", "veusz-edit-prefs"},
        {"EditCustom", "veusz-edit-custom"},
        {"EditStylesheet", "settings_stylesheet"},
        {"ViewPrevPage", "feusz-previous"},
        {"ViewNextPage", "feusz-next"},
        {"ViewSelect", "feusz-select"},
        {"ViewPick", "feusz-pick"},
        {"ViewGraphZoom", "veusz-zoom-graph"},
        {"ViewGraphZoomOut", "veusz-zoom-graph-out"},
        {"ViewGraphRecenter", "veusz-zoom-graph-recenter"},
        {"ViewGraphReset", "veusz-zoom-reset"},
        {"ViewFullScreen", "veusz-view-fullscreen"},
        {"InsertFit", "feusz-fit"},
        {"DataImport", "feusz-import"},
        {"DataEdit", "feusz-mode-data"},
        {"DataCreate", "kde-dataset-new-veuszedit"},
        {"DataCreate2D", "kde-dataset2d-new-veuszedit"},
        {"DataCapture", "veusz-capture-data"},
        {"DataFilter", "kde-filter"},
        {"DataHistogram", "button_bar"},
        {"DataReload", "feusz-reload"},
    };
    for (const auto& [name, iconName] : icons)
        named(name)->setIcon(icon(QLatin1String(iconName)));
    const char* zoomIcons[] = {"feusz-zoom-in",
                               "feusz-zoom-out",
                               "kde-zoom-1-veuszedit",
                               "kde-zoom-width-veuszedit",
                               "kde-zoom-height-veuszedit",
                               "kde-zoom-page-veuszedit"};
    for (qsizetype i = 0; i < m_zoomActions.size(); ++i) {
        m_zoomActions[i]->setIcon(icon(QLatin1String(zoomIcons[i])));
        m_zoomActions[i]->setObjectName(QStringLiteral("ViewZoom%1").arg(i));
    }

    // (the bar's own actions: a button's text and menu are not the menus')
    const auto add = [this](const char* name, const QString& text, const QString& tip,
                            const char* iconName, auto&& slot) {
        auto* a = new QAction(icon(QLatin1String(iconName)), text, this);
        a->setObjectName(QLatin1String(name));
        a->setToolTip(tip);
        a->setStatusTip(tip);
        connect(a, &QAction::triggered, this, std::forward<decltype(slot)>(slot));
        return a;
    };
    const auto separator = [this] {
        auto* a = new QAction(this);
        a->setSeparator(true);
        return a;
    };
    const auto small = [](QAction* a) { // (its icon says enough)
        a->setPriority(QAction::LowPriority);
        return a;
    };

    // in every mode
    QAction* newDoc = small(add("BarNew", tr("New"), tr("New graph document"), "feusz-new",
                                [named] { named("FileNew.graph")->trigger(); }));
    newDoc->setMenu(findChild<QMenu*>(QStringLiteral("FileNewMenu")));
    m_barUndo = small(add("BarUndo", tr("Undo"), QString(), "feusz-undo", [this] {
        if (!editText(true) && document()->canUndo())
            document()->undo();
    }));
    auto* steps = new QMenu(this);
    steps->setObjectName(QStringLiteral("UndoSteps"));
    connect(steps, &QMenu::aboutToShow, this, [this, steps] {
        // (the last ones; the History pane has all)
        steps->clear();
        const QStringList done = document()->undoDescriptions();
        for (qsizetype i = done.size() - 1; i >= 0 && i >= done.size() - 15; --i)
            steps->addAction(done[i], this, [this, n = done.size() - i] {
                for (qsizetype k = 0; k < n && document()->canUndo(); ++k)
                    document()->undo();
            });
        steps->addSeparator();
        if (auto* history = findChild<QDockWidget*>(QStringLiteral("HistoryDock")))
            steps->addAction(tr("History"), this, [history] {
                history->show();
                history->raise();
            });
    });
    m_barUndo->setMenu(steps);
    m_barRedo = small(add("BarRedo", tr("Redo"), QString(), "feusz-redo", [this] {
        if (!editText(false) && document()->canRedo())
            document()->redo();
    }));
    const QList<QAction*> always = {newDoc,        small(named("FileOpen")),
                                    small(named("FileSave")), separator(),
                                    m_barUndo,     m_barRedo,
                                    separator(),   small(m_back),
                                    small(m_forward), separator()};
    auto* space = new QWidget(this);
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* spacer = new QWidgetAction(this);
    spacer->setObjectName(QStringLiteral("BarSpace"));
    spacer->setDefaultWidget(space);
    QAction* exportPage = add("BarExport", tr("Export"), tr("Export the page to a file"),
                              "feusz-export", [named] { named("FileExport")->trigger(); });

    // Plot: what a click does; what is added; how it is arranged
    QAction* range = new QAction(icon(QStringLiteral("feusz-axis-range")), tr("Axis range"), this);
    range->setObjectName(QStringLiteral("BarAxisRange"));
    range->setToolTip(tr("Zoom the axes of a graph on the page (not the page itself)"));
    range->setStatusTip(range->toolTip());
    range->setProperty(kInstant, true);
    range->setCheckable(true);
    auto* rangeMenu = new QMenu(this);
    const QList<QAction*> ranges = {named("ViewGraphZoom"), named("ViewGraphZoomOut"),
                                    named("ViewGraphRecenter"), named("ViewGraphReset")};
    connect(rangeMenu, &QMenu::aboutToShow, this, [this, rangeMenu, ranges] {
        rangeMenu->clear();
        qDeleteAll(rangeMenu->findChildren<QMenu*>()); // (the 3D views of before)
        rangeMenu->addActions(ranges);
        if (m_pageView && m_pageView->sceneBox()) {
            rangeMenu->addSeparator();
            addSceneViews(rangeMenu);
        }
    });
    range->setMenu(rangeMenu);
    for (QAction* a : ranges)
        connect(a, &QAction::toggled, range, [range, ranges] {
            range->setChecked(std::any_of(ranges.begin(), ranges.end(),
                                          [](const QAction* r) { return r->isChecked(); }));
        });
    // (points of the kind that goes where the selection is)
    m_barXY = add("InsertXY", tr("XY"), QString(), "feusz-xy", [this] {
        for (const char* t : {"xy", "nonorthpoint", "point3d"})
            if (QAction* a = insertActionOf(QLatin1String(t)); a && a->isEnabled()) {
                a->trigger();
                return;
            }
    });
    const auto list = [](std::initializer_list<const char*> types) {
        QStringList out;
        for (const char* t : types)
            out << QLatin1String(t);
        return out;
    };
    QAction* plots = insertMenuAction(
        "InsertPlotMenu", tr("Plot"), tr("Add a plot to the graph chosen"), "feusz-plots",
        list({"xy", "nonorthpoint", "point3d", "function", "implicit", "nonorthfunc", "function3d",
              "", "bar", "histo", "boxplot", "", "image", "contour", "vectorfield", "covariance",
              "surface3d", "volume3d"}));
    QAction* axes =
        insertMenuAction("InsertAxisMenu", tr("Axis"), tr("Add an axis to the graph chosen"),
                         "feusz-axes", list({"axis", "axis-broken", "axis-function", "axis3d"}));
    QAction* graphs = insertMenuAction(
        "InsertGraphMenu", tr("Graph"), tr("Add a page, a graph or a grid of them"), "feusz-graphs",
        list({"graph", "grid", "page", "", "polar", "ternary", "scene3d", "graph3d", "", "binding"}));
    QAction* notes = insertMenuAction(
        "InsertNoteMenu", tr("Annotate"), tr("Add a text, a key, a shape or a picture"),
        "feusz-annotate",
        list({"label", "key", "colorbar", "", "line", "rect", "ellipse", "polygon", "", "imagefile",
              "svgfile"}));
    auto* arrange = new QAction(icon(QStringLiteral("feusz-arrange")), tr("Arrange"), this);
    arrange->setObjectName(QStringLiteral("BarArrange"));
    arrange->setToolTip(tr("Line up, space and order the widgets chosen"));
    arrange->setStatusTip(arrange->toolTip());
    arrange->setProperty(kInstant, true);
    auto* arrangeMenu = new QMenu(this);
    connect(arrangeMenu, &QMenu::aboutToShow, this, [this, arrangeMenu, named] {
        arrangeMenu->clear();
        if (auto* all = findChild<QMenu*>(QStringLiteral("EditArrange"))) {
            emit all->aboutToShow(); // (its actions enabled)
            arrangeMenu->addActions(all->actions());
        }
        arrangeMenu->addSeparator();
        arrangeMenu->addActions({m_toFront, m_moveUp, m_moveDown, m_toBack});
        arrangeMenu->addSeparator();
        arrangeMenu->addAction(named("ViewSnapGrid"));
    });
    arrange->setMenu(arrangeMenu);

    // the three modes of parts: where what they give is put
    m_targetButton = new QToolButton(this);
    m_targetButton->setObjectName(QStringLiteral("TargetButton"));
    m_targetButton->setIcon(icon(QStringLiteral("feusz-target")));
    m_targetButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_targetButton->setPopupMode(QToolButton::InstantPopup);
    m_targetButton->setFocusPolicy(Qt::TabFocus);
    m_targetButton->setToolTip(tr("The graph that functions, equations and results are added to"));
    auto* targets = new QMenu(m_targetButton);
    targets->setObjectName(QStringLiteral("TargetMenu"));
    connect(targets, &QMenu::aboutToShow, this, [this, targets] { fillTargets(targets); });
    m_targetButton->setMenu(targets);
    auto* target = new QWidgetAction(this);
    target->setDefaultWidget(m_targetButton);

    // Data
    auto* importMenu = new QMenu(this);
    importMenu->addActions({named("DataImport"), named("DataCapture")});
    QAction* import = add("BarImport", tr("Import"), tr("Import data into Feusz"), "feusz-import",
                          [named] { named("DataImport")->trigger(); });
    import->setMenu(importMenu);
    QAction* reload = add("BarReload", tr("Reload"), tr("Reload linked datasets"), "feusz-reload",
                          [named] { named("DataReload")->trigger(); });
    QAction* newData =
        add("BarNewData", tr("New data"), tr("New datasets: values, an expression or an operation"),
            "feusz-add", [this] {
                // (the editor's own menu, which shows what is made)
                QWidget* b = m_bar->widgetForAction(findChild<QAction*>(QStringLiteral("BarNewData")));
                m_dataEditor->newMenu()->popup(b ? b->mapToGlobal(QPoint(0, b->height()))
                                                 : QCursor::pos());
            });
    QAction* find = add("BarFind", tr("Find"), tr("Find and replace values"), "feusz-find",
                        [this] { m_dataEditor->showFind(); });
    QMenu* analysis = findChild<QMenu*>(QStringLiteral("AnalysisMenu"));
    QMenu* dataMenu = findChild<QMenu*>(QStringLiteral("DataMenu"));
    m_plotData = add("DataPlot", tr("Plot the chosen"),
                     tr("Plot the datasets chosen, in a graph there is or a new one"),
                     "feusz-mode-plot", [this] { showPlotDataDialog(); });
    dataMenu->addSeparator();
    dataMenu->addAction(m_plotData);

    // Variables, Functions, Analysis
    m_showValue = add("VariableLabel", tr("Add to a label"),
                      tr("Write the variable's value in the graph; it follows the variable"),
                      "feusz-annotate", [this] { showValue(m_variables->current()); });
    m_plotFunction = add("FunctionPlot", tr("Add curve"), tr("Draw the function in the graph"),
                         "feusz-curve", [this] { plotFunction(m_functions->current()); });
    m_showEquation = add("FunctionEquation", tr("Add equation"),
                         tr("Write the equation in the graph; it follows the function"),
                         "feusz-annotate", [this] { showEquation(m_functions->current()); });
    m_fitFunction = add("FunctionFit", tr("Fit it to data"),
                        tr("A new fit of this function, in the Analysis mode"), "feusz-fit", [this] {
                            addOperation(QStringLiteral("Fit"),
                                         fitSettings({{QStringLiteral("model"),
                                                       partReference(m_functions->current())}}));
                        });
    m_calculate = add("AnalysisRun", tr("Calculate"),
                      tr("Calculate the operation shown again"), "feusz-calculate",
                      [this] { m_analysis->calculate(); });
    m_calculateAll = add("AnalysisRunAll", tr("Calculate all out of date"),
                         tr("Calculate every operation whose data or settings have changed"),
                         "feusz-calculate-all", [this] { calculateAll(); });
    m_plotCurve = add("AnalysisPlot", tr("Add curve"),
                      tr("Draw the function or the curve it gives in the graph"), "feusz-curve",
                      [this] {
                          if (const auto plot = m_analysis->plotted())
                              addShown(QStringLiteral("xy"), *plot, tr("plot curve"));
                          else
                              plotFunction(m_analysis->curve());
                      });
    m_showResults = add("AnalysisSummary", tr("Add results"),
                        tr("Write what it gives in the graph; it follows the operation"),
                        "feusz-results", [this] { showSummary(m_analysis->current()); });
    analysis->addActions({m_calculate, m_calculateAll, separator(), m_plotCurve, m_showResults,
                          separator(), m_plotFunction, m_showEquation, m_fitFunction, separator(),
                          m_showValue});

    const auto of = [&](Mode mode, const QList<QAction*>& own) {
        m_barActions[size_t(mode)] = always + own + QList<QAction*>{spacer, exportPage};
    };
    of(Mode::Plot, {small(named("ViewSelect")), small(named("ViewPick")), range, separator(),
                    m_barXY, plots, axes, graphs, notes, separator(), arrange,
                    named("EditCopyAsImage"), separator(), named("InsertFit")});
    of(Mode::Data, {import, reload, separator(), newData, separator(), find, separator(), m_plotData});
    of(Mode::Variables, {m_showValue, target});
    of(Mode::Functions, {m_plotFunction, m_showEquation, target, separator(), m_fitFunction});
    of(Mode::Analysis, {m_calculate, m_calculateAll, separator(), m_plotCurve, m_showResults, target});
    named("EditCopyAsImage")->setIconText(tr("Copy as image"));
    named("InsertFit")->setIconText(tr("Fit"));

    m_bar = addToolBar(tr("Main toolbar"));
    m_bar->setObjectName(QStringLiteral("MainToolbar"));
    m_bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    // the modes, on a bar at the left (dataset_editor.md E2), named; under
    // them the console's
    m_modeBar = new QToolBar(tr("Modes"), this);
    m_modeBar->setObjectName(QStringLiteral("ModeToolbar"));
    m_modeBar->setMovable(false);
    m_modeBar->setFloatable(false);
    m_modeBar->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    addToolBar(Qt::LeftToolBarArea, m_modeBar);
    auto* modes = new QActionGroup(this);
    const auto addMode = [&](Mode mode, const char* name, const char* iconName, const QString& text,
                             const QString& tip, const char* menuAction) {
        QAction* a = m_modeBar->addAction(icon(QLatin1String(iconName)), text);
        a->setObjectName(QLatin1String(name));
        a->setCheckable(true);
        modes->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode] { setMode(mode); });
        // (with its key, which may be the user's)
        QAction* key = named(menuAction);
        const auto tell = [a, key, tip] {
            const QString keys = key->shortcut().toString(QKeySequence::NativeText);
            a->setToolTip(keys.isEmpty() ? tip : QStringLiteral("%1 (%2)").arg(tip, keys));
        };
        connect(key, &QAction::changed, a, tell);
        tell();
        m_modeActions[size_t(mode)] = a;
    };
    addMode(Mode::Plot, "ModePlot", "feusz-mode-plot", tr("Plot"), tr("The page, to plot"),
            "ViewModePlot");
    m_modeBar->addSeparator();
    addMode(Mode::Data, "ModeData", "feusz-mode-data", tr("Data"),
            tr("The datasets: columns of measured or calculated values"), "ViewModeData");
    addMode(Mode::Variables, "ModeVariables", "feusz-mode-variables", tr("Variables"),
            tr("Single values: constants, results of expressions, texts and dates"),
            "ViewModeVariables");
    addMode(Mode::Functions, "ModeFunctions", "feusz-mode-functions", tr("Functions"),
            tr("Functions, to plot, to use in expressions and to fit"), "ViewModeFunctions");
    addMode(Mode::Analysis, "ModeAnalysis", "feusz-mode-analysis", tr("Analysis"),
            tr("Fits, statistics and other calculations"), "ViewModeAnalysis");
    m_modeActions[size_t(m_mode)]->setChecked(true);
    // (marks at the corners of the buttons, by shape and not only colour)
    const auto badge = [this](QAction* a, const char* name) {
        auto* b = new QLabel(QStringLiteral("!"), m_modeBar->widgetForAction(a));
        b->setObjectName(QLatin1String(name));
        b->setProperty("feuszBadge", true);
        b->setAlignment(Qt::AlignCenter);
        b->hide();
        b->parentWidget()->installEventFilter(this);
        return b;
    };
    m_staleBadge = badge(m_modeActions[size_t(Mode::Analysis)], "AnalysisBadge");
    auto* below = new QWidget(m_modeBar);
    below->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    m_modeBar->addWidget(below);
    if (auto* console = findChild<QAction*>(QStringLiteral("ViewConsole"))) {
        console->setIcon(icon(QStringLiteral("feusz-console")));
        m_modeBar->addSeparator();
        m_modeBar->addAction(console);
        m_consoleBadge = badge(console, "ConsoleBadge");
    }

    styleBars();
    setToolbarIconSize(Preferences::instance().value(QStringLiteral("toolbar_size")).toInt());
    fillBar();
    // (plan §8.2) the shortcuts chosen
    ShortcutsDialog::applyShortcuts(this);
}

void MainWindow::setToolbarIconSize(int size) {
    for (QToolBar* t : findChildren<QToolBar*>(Qt::FindDirectChildrenOnly))
        t->setIconSize(QSize(size, size));
    fitBar();
}

void MainWindow::styleBars() {
    if (!m_modeBar)
        return;
    // (a line and a background, rather than a button pressed in)
    const QString accent = accentColor().name();
    QColor soft = accentColor();
    soft.setAlphaF(0.14f);
    const QString back = QStringLiteral("rgba(%1,%2,%3,%4)")
                             .arg(soft.red()).arg(soft.green()).arg(soft.blue()).arg(soft.alpha());
    m_modeBar->setStyleSheet(
        QStringLiteral("QToolBar#ModeToolbar{border:none;spacing:2px;padding:2px 0}"
                       "QToolBar#ModeToolbar QToolButton{border:none;border-left:3px solid "
                       "transparent;padding:5px 5px 4px 2px;min-width:56px;margin:0}"
                       "QToolBar#ModeToolbar QToolButton:hover{background:%2}"
                       "QToolBar#ModeToolbar QToolButton:focus{border:1px dotted %1}"
                       "QToolBar#ModeToolbar QToolButton:checked{border-left:3px solid %1;"
                       "background:%2;color:%1}"
                       "QLabel[feuszBadge=\"true\"]{background:#b45309;color:white;border-radius:3px;"
                       "font-weight:bold}")
            .arg(accent, back));
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.9);
    m_modeBar->setFont(f);
    for (QToolButton* b : m_modeBar->findChildren<QToolButton*>())
        b->setFont(f);
    for (QLabel* b : m_modeBar->findChildren<QLabel*>())
        if (b->property("feuszBadge").toBool())
            b->setFont(f);
    m_targetButton->setStyleSheet(
        QStringLiteral("QToolButton{border:1px solid %1;border-radius:4px;color:%1;"
                       "padding:3px 18px 3px 6px;margin-left:4px}"
                       "QToolButton::menu-indicator{subcontrol-position:right center;"
                       "subcontrol-origin:padding;right:5px}")
            .arg(accent));
    m_mainStyle = QStringLiteral("QToolButton{background:%1;color:%2;border:1px solid %1;"
                                 "border-radius:4px;padding:3px 6px}"
                                 "QToolButton:disabled{background:transparent;color:palette(mid);"
                                 "border-color:palette(mid)}")
                      .arg(accent, accentColor().lightnessF() > 0.6 ? QStringLiteral("black")
                                                                    : QStringLiteral("white"));
}

void MainWindow::fillBar() {
    if (!m_bar)
        return;
    m_bar->setUpdatesEnabled(false);
    m_bar->clear();
    m_bar->addActions(m_barActions[size_t(m_mode)]);
    for (QAction* a : m_bar->actions()) {
        auto* b = qobject_cast<QToolButton*>(m_bar->widgetForAction(a));
        if (!b || b == m_targetButton)
            continue;
        if (a->menu())
            b->setPopupMode(a->property(kInstant).toBool() ? QToolButton::InstantPopup
                                                           : QToolButton::MenuButtonPopup);
        // (the mode's main command)
        if (a == m_calculate || a == m_plotData)
            b->setStyleSheet(m_mainStyle);
    }
    fitBar();
    m_bar->setUpdatesEnabled(true);
}

void MainWindow::fitBar() {
    // the names of the commands beside their icons while there is room
    if (!m_bar || !m_bar->layout())
        return;
    m_bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_bar->layout()->invalidate();
    // (one height in every mode, whatever is in it: nothing below moves)
    if (m_bar->sizeHint().width() > width()) {
        m_bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
        m_bar->layout()->invalidate();
    }
    const int text = m_bar->fontMetrics().height();
    m_bar->setFixedHeight(std::max(m_bar->iconSize().height(), text) + 18);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (event->size().width() != event->oldSize().width())
        fitBar();
}

bool MainWindow::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::Resize && o->parent() == m_modeBar)
        for (QLabel* b : o->findChildren<QLabel*>())
            if (b->property("feuszBadge").toBool()) {
                const int side = b->fontMetrics().height();
                b->setGeometry(static_cast<QWidget*>(o)->width() - side - 5, 3, side, side);
            }
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if ((event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange) &&
        m_modeBar && !m_styling) {
        m_styling = true;
        styleBars();
        fillBar();
        m_styling = false;
    }
}

void MainWindow::updateBar() {
    if (!m_bar || !m_session || !m_analysis)
        return;
    const Document& doc = *document();
    const auto tell = [](QAction* a, const QString& text, const QKeySequence& key) {
        const QString keys = key.toString(QKeySequence::NativeText);
        a->setToolTip(keys.isEmpty() ? text : QStringLiteral("%1 (%2)").arg(text, keys));
    };
    m_barUndo->setEnabled(doc.canUndo());
    tell(m_barUndo, doc.canUndo() ? tr("Undo: %1").arg(doc.undoDescription()) : tr("Undo"),
         m_undo->shortcut());
    m_barRedo->setEnabled(doc.canRedo());
    tell(m_barRedo, doc.canRedo() ? tr("Redo: %1").arg(doc.redoDescription()) : tr("Redo"),
         m_redo->shortcut());
    // why there is none now, if it cannot be
    const bool points = m_mode == Mode::Plot && (insertionParent(QStringLiteral("xy")) ||
                                                 insertionParent(QStringLiteral("nonorthpoint")) ||
                                                 insertionParent(QStringLiteral("point3d")));
    m_barXY->setEnabled(points);
    m_barXY->setToolTip(points ? tr("Plot points with lines and errorbars")
                               : tr("Plot points: choose a graph first, on the page or in Editing"));
    m_plotData->setEnabled(!doc.datasets().empty());

    const QString variable = m_variables->current();
    m_showValue->setEnabled(m_mode == Mode::Variables && m_variables->hasValue());
    const QString function = m_functions->current();
    m_plotFunction->setEnabled(m_mode == Mode::Functions && m_functions->canPlot());
    m_showEquation->setEnabled(m_mode == Mode::Functions && m_functions->isFunction());
    m_fitFunction->setEnabled(m_mode == Mode::Functions && m_functions->canFit());
    const Analysis* a = m_mode == Mode::Analysis ? doc.analysis(m_analysis->current()) : nullptr;
    m_calculate->setEnabled(a && a->manual);
    m_calculate->setToolTip(a && !a->manual
                                ? tr("It is calculated again whenever something it uses changes")
                                : tr("Calculate the operation shown again"));
    m_plotCurve->setEnabled(a && (m_analysis->plotted() || !m_analysis->curve().isEmpty()));
    m_showResults->setEnabled(a);

    const QString path = targetGraph(targetType());
    m_targetButton->setText(tr("Into: %1").arg(
        path.isEmpty() ? (m_target == QLatin1String("+") ? tr("a new page") : tr("a new graph"))
                       : shownPath(path)));
    m_targetButton->updateGeometry();
    if (PartsPane* pane = partsPane())
        pane->setPage(path.isEmpty() ? m_pageView->pagePath() : path.section(QLatin1Char('/'), 0, 1),
                      path);
}

// --- back and forward ---

PartsPane* MainWindow::partsPane() const {
    return m_mode == Mode::Variables   ? static_cast<PartsPane*>(m_variables)
           : m_mode == Mode::Functions ? static_cast<PartsPane*>(m_functions)
           : m_mode == Mode::Analysis  ? static_cast<PartsPane*>(m_analysis)
                                       : nullptr;
}

void MainWindow::notePlace() {
    if (m_going || !m_back || !m_session || !m_analysis)
        return;
    Place now;
    now.mode = m_mode;
    if (const PartsPane* pane = partsPane())
        now.what = QStringList{pane->current()};
    else
        now.what = m_mode == Mode::Data ? m_data->selectedNames() : m_selectedPaths;
    now.what.removeAll(QString());
    if (m_place < 0 || !(m_places[size_t(m_place)] == now)) {
        // (the first thing shown in a mode, or another widget: the same place)
        const bool same = m_place >= 0 && m_places[size_t(m_place)].mode == now.mode &&
                          (now.mode == Mode::Plot || m_places[size_t(m_place)].what.isEmpty());
        if (same) {
            m_places[size_t(m_place)] = now;
        } else {
            m_places.resize(size_t(m_place + 1));
            m_places.push_back(now);
            constexpr size_t kMost = 100;
            if (m_places.size() > kMost)
                m_places.erase(m_places.begin());
            m_place = int(m_places.size()) - 1;
        }
    }
    m_back->setEnabled(m_place > 0);
    m_forward->setEnabled(m_place + 1 < int(m_places.size()));
}

void MainWindow::goPlace(int by) {
    const int to = m_place + by;
    if (to < 0 || to >= int(m_places.size()))
        return;
    m_place = to;
    const Place place = m_places[size_t(to)];
    {
        const QScopedValueRollback<bool> going(m_going, true);
        setMode(place.mode);
        // (what is there no more is not looked for)
        if (PartsPane* pane = partsPane()) {
            if (!place.what.isEmpty())
                pane->select(place.what.first());
        } else if (m_mode == Mode::Data) {
            QStringList there;
            for (const QString& n : place.what)
                if (document()->dataset(n))
                    there << n;
            if (!there.isEmpty())
                m_data->select(there);
        } else {
            QString how = QStringLiteral("new");
            for (const QString& path : place.what)
                if (document()->findWidget(path))
                    selectWidget(path, std::exchange(how, QStringLiteral("add")));
        }
    }
    m_back->setEnabled(m_place > 0);
    m_forward->setEnabled(m_place + 1 < int(m_places.size()));
}

CommandSearch* MainWindow::findCommand() {
    updateActions();
    QList<CommandSearch::Entry> all = CommandSearch::commandsOf(menuBar());
    const std::function<void(const Widget&)> visit = [&](const Widget& w) {
        if (w.parent())
            all << CommandSearch::Entry{w.path(), tr("widget: %1").arg(w.typeName()), {}, {}, {},
                                        [this, path = w.path()] {
                                            setMode(Mode::Plot);
                                            selectWidget(path, QStringLiteral("new"));
                                        }};
        for (const auto& c : w.children())
            visit(*c);
    };
    visit(*document()->root());
    for (const auto& [name, entry] : document()->datasets())
        all << CommandSearch::Entry{name, tr("dataset"), {}, {}, {}, [this, n = name] {
                                        setMode(Mode::Data);
                                        m_data->select({n});
                                    }};
    for (const auto& [name, part] : document()->parts())
        all << CommandSearch::Entry{name,
                                    std::holds_alternative<Analysis>(part) ? tr("operation")
                                    : std::holds_alternative<Function>(part) ? tr("function")
                                                                             : tr("variable"),
                                    {}, {}, {}, [this, n = name] { showPart(n); }};
    auto* d = new CommandSearch(all, this);
    d->open();
    return d;
}

// --- where what a mode gives is put ---

QString MainWindow::targetType() const {
    if (m_mode == Mode::Functions && m_functions)
        if (const QString type = m_functions->plotType(); !type.isEmpty())
            return type;
    return QStringLiteral("function");
}

QStringList MainWindow::graphPaths(const QString& type) const {
    QStringList out;
    const std::function<void(const Widget&)> visit = [&](const Widget& w) {
        if (document()->spec().isAllowedParent(type, w.typeName()))
            out << w.path();
        for (const auto& c : w.children())
            visit(*c);
    };
    visit(*document()->root());
    return out;
}

void MainWindow::setTarget(const QString& path) {
    m_target = path;
    updateBar();
    fitBar();
}

void MainWindow::fillTargets(QMenu* menu) {
    menu->clear();
    const auto add = [&](const QString& text, const QString& path) {
        QAction* a = menu->addAction(text, this, [this, path] { setTarget(path); });
        a->setData(path);
        a->setCheckable(true);
        a->setChecked(path == m_target);
    };
    add(tr("The graph chosen in the Plot mode"), QString());
    menu->addSeparator();
    for (const QString& path : graphPaths(targetType()))
        add(shownPath(path), path);
    menu->addSeparator();
    add(tr("A new page"), QStringLiteral("+"));
}

QString MainWindow::targetGraph(const QString& type) const {
    if (m_target == QLatin1String("+"))
        return {};
    // (one deleted or renamed since is no target)
    if (!m_target.isEmpty())
        if (const Widget* w = document()->findWidget(m_target);
            w && document()->spec().isAllowedParent(type, w->typeName()))
            return m_target;
    if (const Widget* w = insertionParent(type))
        return w->path();
    // the first there is on the page shown
    const Widget* page = nullptr;
    for (const Widget* w = selectedWidget(); w; w = w->parent())
        if (w->typeName() == QLatin1String("page"))
            page = w;
    const QString in = page ? page->path() : m_pageView ? m_pageView->pagePath() : QString();
    for (const QString& path : graphPaths(type))
        if (!in.isEmpty() && path.startsWith(in + QLatin1Char('/')))
            return path;
    return {};
}

QString MainWindow::graphFor(const QString& type, CommandInterface& ci) {
    if (const QString there = targetGraph(type); !there.isEmpty())
        return there;
    const auto join = [](const QString& parent, const QString& name) {
        return parent + QLatin1Char('/') + name;
    };
    const bool flat = type != QLatin1String("function3d");
    const Widget* page = nullptr;
    if (m_target != QLatin1String("+")) {
        for (const Widget* w = selectedWidget(); w; w = w->parent())
            if (w->typeName() == QLatin1String("page"))
                page = w;
        if (!page)
            page = document()->findWidget(m_pageView->pagePath());
        if (page && page->typeName() != QLatin1String("page"))
            page = nullptr; // (no page: the document itself)
    }
    m_target.clear(); // (it is chosen once made)
    ci.To(QStringLiteral("/"));
    QString path = page ? page->path() : join(QString(), ci.Add(QStringLiteral("page")));
    ci.To(path);
    if (!flat) {
        path = join(path, ci.Add(QStringLiteral("scene3d")));
        ci.To(path);
    }
    return join(path, ci.Add(flat ? QStringLiteral("graph") : QStringLiteral("graph3d")));
}

void MainWindow::showPlotDataDialog() {
    PlotDataDialog d(document(), m_data->selectedNames(), graphPaths(QStringLiteral("xy")),
                     targetGraph(QStringLiteral("xy")), this);
    if (d.exec() == QDialog::Accepted)
        plotDatasets(d.x(), d.y(), d.graph());
}

void MainWindow::plotDatasets(const QString& x, const QStringList& y, const QString& graph) {
    const QString before = std::exchange(m_target, graph.isEmpty() ? QStringLiteral("+") : graph);
    QStringList made;
    try {
        document()->applyBatch(tr("plot data"), [&] {
            CommandInterface ci(*document());
            const QString in = graphFor(QStringLiteral("xy"), ci);
            for (const QString& name : y) {
                ci.To(in);
                // (names from the top level, whatever the graph's data scope)
                const bool grid = document()->dataset(name)->dimensions() == 2;
                const QString type = grid ? QStringLiteral("image") : QStringLiteral("xy");
                KwArgs args;
                if (grid)
                    args << qMakePair(QStringLiteral("data"), QVariant(name));
                else
                    args << qMakePair(QStringLiteral("xData"), QVariant(x))
                         << qMakePair(QStringLiteral("yData"), QVariant(name));
                made << in + QLatin1Char('/') + ci.Add(type, args);
            }
        });
    } catch (const Error& e) {
        m_target = before;
        showError(e.message());
        return;
    }
    m_target = before == QLatin1String("+") ? QString() : before;
    setMode(Mode::Plot);
    for (qsizetype i = 0; i < made.size(); ++i)
        selectWidget(made[i], i ? QStringLiteral("add") : QStringLiteral("new"));
}

void MainWindow::showValue(const QString& name) {
    addShown(QStringLiteral("label"),
             {{QStringLiteral("label"),
               QStringLiteral("%1 = %{{ %2 }}%").arg(name.section(QLatin1Char('/'), -1),
                                                     partReference(name))},
              {QStringLiteral("xPos"), QVariantList{0.05}},
              {QStringLiteral("yPos"), QVariantList{0.9}}},
             tr("show value"));
}

// --- what is out of date ---

QStringList MainWindow::outOfDateOperations() const {
    // (only those the user calculates: the others follow by themselves)
    QStringList out;
    for (const auto& [name, part] : document()->parts())
        if (const auto* a = std::get_if<Analysis>(&part); a && a->manual && document()->outOfDate(name))
            out << name;
    return out;
}

void MainWindow::updateStale() {
    if (!m_session || !m_staleButton)
        return;
    const int n = int(outOfDateOperations().size());
    m_staleButton->setText(tr("%n operation(s) to calculate again", nullptr, n));
    m_staleButton->setVisible(n > 0);
    m_staleBadge->setVisible(n > 0);
    m_calculateAll->setEnabled(n > 0);
}

void MainWindow::calculateAll() {
    // (one may use what another gives: those first, so until none is left or
    // nothing more can be done)
    const QString shown = m_analysis->current();
    QStringList failed;
    for (;;) {
        QString next;
        for (const QString& name : outOfDateOperations()) {
            if (failed.contains(name))
                continue;
            const QStringList inputs = partInputs(*document(), name);
            const bool waits = std::any_of(inputs.begin(), inputs.end(), [&](const QString& i) {
                const QString by = madeBy(*document(), i);
                const Analysis* a = by.isEmpty() ? nullptr : document()->analysis(by);
                return a && a->manual && !failed.contains(by) && document()->outOfDate(by);
            });
            if (!waits) {
                next = name;
                break;
            }
        }
        if (next.isEmpty())
            break;
        m_analysis->select(next);
        const quint64 before = document()->changeset();
        m_analysis->calculate();
        if (document()->changeset() == before || document()->outOfDate(next))
            failed << next;
    }
    if (!failed.isEmpty()) {
        setMode(Mode::Analysis);
        m_analysis->select(failed.first());
        m_analysis->calculate(); // (why it cannot be, under its editor)
        showError(tr("Could not be calculated: %1").arg(failed.join(QStringLiteral(", "))));
    } else if (!shown.isEmpty()) {
        m_analysis->select(shown);
    }
    updateStale();
}

// --- under the page ---

QWidget* MainWindow::createPageFooter() {
    auto* foot = new QWidget;
    foot->setObjectName(QStringLiteral("PageFooter"));
    auto* l = new QHBoxLayout(foot);
    l->setContentsMargins(4, 1, 4, 1);
    l->setSpacing(4);
    const auto button = [&](QAction* a) {
        auto* b = new QToolButton(foot);
        b->setDefaultAction(a);
        b->setAutoRaise(true);
        b->setIconSize(QSize(16, 16));
        b->setToolButtonStyle(Qt::ToolButtonIconOnly);
        l->addWidget(b);
        return b;
    };
    l->addStretch(1);
    m_pageButtons[0] = button(m_prevPage);
    l->addWidget(m_pageLabel);
    m_pageButtons[1] = button(m_nextPage);
    l->addSpacing(20);
    button(m_zoomActions[1]);
    m_zoomLabel = new QToolButton(foot);
    m_zoomLabel->setObjectName(QStringLiteral("ZoomLabel"));
    m_zoomLabel->setAutoRaise(true);
    m_zoomLabel->setPopupMode(QToolButton::InstantPopup);
    m_zoomLabel->setToolTip(tr("How large the page is shown (its axes are not changed)"));
    auto* zooms = new QMenu(m_zoomLabel);
    zooms->addActions(m_zoomActions);
    m_zoomLabel->setMenu(zooms);
    l->addWidget(m_zoomLabel);
    button(m_zoomActions[0]);
    l->addStretch(1);
    return foot;
}

} // namespace feusz::app
