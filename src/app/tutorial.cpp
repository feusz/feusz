// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from Veusz veusz/windows/tutorial.py (Copyright (C) 2011
// Jeremy S. Sanders; GPL-2.0-or-later), its steps' texts with Veusz' name
// replaced by Feusz'.
#include "tutorial.h"

#include "core/document.h"
#include "core/error.h"
#include "core/setting.h"
#include "fileopen.h"
#include "icons.h"
#include "importdialog.h"
#include "mainwindow.h"
#include "propertyeditor.h"
#include "uicolors.h"

#include <QAction>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTabBar>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

namespace feusz::app {

namespace {

using Next = std::function<void()>;

// Veusz TutorialStep: its text; the widget to flash; whether Next waits
// for the user to do what it asks (disablenext); a Close button
// (closestep); `setup` connects what goes on to the next step, in
// `context`, deleted with the step
struct Step {
    QString text;
    std::function<QWidget*(MainWindow&)> flash = {};
    bool disableNext = false;
    bool closeStep = false;
    std::function<void(MainWindow&, QObject* context, const Next& next)> setup = {};
    // an icon shown in the text as its %1
    const char* icon = nullptr;
};

QWidget* named(MainWindow& w, const char* name) {
    return w.findChild<QWidget*>(QLatin1String(name));
}

// the button of a toolbar's action
QWidget* toolButton(MainWindow& w, const char* toolbar, const std::function<bool(QAction*)>& is) {
    auto* bar = w.findChild<QToolBar*>(QLatin1String(toolbar));
    if (!bar)
        return nullptr;
    for (QAction* a : bar->actions())
        if (is(a))
            return bar->widgetForAction(a);
    return nullptr;
}

std::function<QWidget*(MainWindow&)> actionButton(const char* toolbar, const char* action) {
    return [toolbar, action](MainWindow& w) {
        return toolButton(
            w, toolbar, [action](QAction* a) { return a->objectName() == QLatin1String(action); });
    };
}

// the Insert toolbar's button adding widgets of `type`
std::function<QWidget*(MainWindow&)> insertButton(const char* type) {
    return [type](MainWindow& w) {
        return toolButton(w, "InsertToolbar", [type](QAction* a) {
            return a->data().toString() == QLatin1String(type);
        });
    };
}

std::function<QWidget*(MainWindow&)> namedWidget(const char* name) {
    return [name](MainWindow& w) { return named(w, name); };
}

// (Veusz FunctionFormatLine) a label put on the formatting tab of `group`,
// to flash
std::function<QWidget*(MainWindow&)> formattingTab(const char* group) {
    return [group](MainWindow& w) -> QWidget* {
        auto* tabs = w.findChild<FormattingTabs*>();
        const qsizetype i = tabs ? tabs->groups().indexOf(QLatin1String(group)) : -1;
        if (i < 0)
            return nullptr;
        QTabBar* bar = tabs->tabBar();
        auto* label = new QLabel(QStringLiteral("  "), bar);
        bar->setTabButton(int(i), QTabBar::LeftSide, label);
        return label;
    };
}

// Veusz nextonsetting: on to the next step once the setting at `path`
// (when the document changes) satisfies `ok`
auto onSetting(const char* path, std::function<bool(const QVariant&)> ok) {
    return [path, ok](MainWindow& w, QObject* context, const Next& next) {
        QObject::connect(w.document(), &Document::changed, context, [&w, path, ok, next] {
            const Setting* s = w.document()->findSetting(QLatin1String(path));
            if (s && ok(s->value()))
                next();
        });
    };
}

bool nonEmpty(const QVariant& v) {
    return !v.toString().isEmpty();
}

// Veusz nextonselected: on once only the widget called `name` is selected
auto onSelected(const char* name) {
    return [name](MainWindow& w, QObject* context, const Next& next) {
        QObject::connect(&w, &MainWindow::selectionChanged, context,
                         [name, next](const QStringList& paths) {
                             if (paths.size() == 1 &&
                                 paths[0].section(QLatin1Char('/'), -1) == QLatin1String(name))
                                 next();
                         });
    };
}

// Veusz utils.pixmapAsHtml(getPixmap(name)): the icon in the text
QString iconHtml(QTextDocument& doc, const QString& name) {
    const QUrl url(QStringLiteral("icon:") + name);
    doc.addResource(QTextDocument::ImageResource, url, icon(name).pixmap(16, 16));
    return QStringLiteral("<img src=\"%1\">").arg(url.toString());
}

const std::vector<Step>& steps() {
    static const std::vector<Step> list = [] {
        std::vector<Step> s;
        // Introduction to widgets
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<h1>Welcome to Feusz!</h1>\n\n<p>This tutorial aims to get you "
                         "working with Feusz as quickly as\npossible.</p>\n\n<p>You can close "
                         "this tutorial at any time using the close button to\nthe top-right of "
                         "this panel. The tutorial can be replayed in the help\nmenu.</p>\n\n<p "
                         "class=\"usercmd\">Press Next to go to the next step</p>\n"),
                     {}});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<h1>Widgets</h1>\n\n<p>Plots in Feusz are constructed from <i>widgets</i>.  "
                 "Different\ntypes of widgets are used to make different parts of a plot. "
                 "For\nexample, there are widgets for axes, for a graph, for plotting data\nand "
                 "for plotting functions.</p>\n\n<p>There are also special widgets. The grid "
                 "widget arranges graphs\ninside it in a grid arrangement.</p>\n"),
             {}});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<p>Widgets can often be placed inside each other. For instance, a "
                 "graph\nwidget is placed in a page widget or a grid widget. Plotting "
                 "widgets\nare placed in graph widget.</p>\n\n<p>You can have multiple widgets "
                 "of different types. For example, you\ncan have several graphs on the page, "
                 "optionally arranged in a\ngrid. Several plotting widgets and axis widgets can "
                 "be put in a\ngraph.</p>\n"),
             {}});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Widget editing</h1>\n\n<p>The flashing window is the Editing "
                             "window, which shows the widgets\ncurrently in the plot in a "
                             "hierarchical tree. Each widget has a name\n(the left column) and a "
                             "type (the right column).</p>\n\n<p class=\"usercmd\">Press Next to "
                             "continue.</p>\n"),
             namedWidget("EditingDock")});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p>The graph widget is the currently selected widget.</p>\n\n<p "
                             "class=\"usercmd\">Expand the graph widget - click the arrow or "
                             "plus\nto its left in the editing window - and select the x axis "
                             "widget.</p>\n"),
             {},
             true,
             false,
             onSelected("x")});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<h1>Widget properties</h1>\n\n<p>This window shows the properties of the "
                 "currently selected widget,\nthe x axis widget of the graph.</p>\n\n<p "
                 "class=\"usercmd\">Enter a new label for the widget, by clicking in the\ntext "
                 "edit box to the right of \"Label\", typing some text and press the\nEnter "
                 "key.</p>\n"),
             namedWidget("PropertiesDock"), true, false,
             onSetting("/page1/graph1/x/label", nonEmpty)});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>Notice that the x axis label of your plot has now been "
                         "updated.\nFeusz supports LaTeX style formatting for labels, so you "
                         "could include\nsuperscripts, subscripts and fractions.</p>\n\n<p>Other "
                         "important axis properties include the minimum, maximum values\nof the "
                         "axis and whether the axis is logarithmic.</p>\n\n<p "
                         "class=\"usercmd\">Click Next to continue.</p>\n"),
                     {}});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<h1>Adding widgets</h1>\n\n<p>The flashing Add Widget toolbar and "
                         "the Insert menu add widgets to\nthe document. New widgets are inserted "
                         "in the currently selected\nwidget, if possible, or its "
                         "parents.</p>\n\n<p>Hold your mouse pointer over one of the toolbar "
                         "buttons to\nsee a description of a widget type.</p>\n\n<p "
                         "class=\"usercmd\">Press Next to continue.</p>\n"),
                     namedWidget("InsertToolbar")});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Add a function</h1>\n\n<p>We will now add a function plotting "
                             "widget to the current\ngraph.</p>\n\n<p class=\"usercmd\">Click on "
                             "the flashing icon, or go to the Insert menu\nand choosing \"Add "
                             "function\".</p>\n"),
             insertButton("function"), true, false,
             onSetting("/page1/graph1/function1/function", nonEmpty)});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>You have now added a function widget to the graph widget. "
                         "By\ndefault function widgets plot y=x.</p>\n\n<p "
                         "class=\"usercmd\">Go to the Function property and change the function "
                         "to\nbe <code>x**2</code>, plotting x squared.</p>\n\n<p>(Feusz uses "
                         "Python syntax for its functions, so the power operator\nis "
                         "<code>**</code>, rather than <code>^</code>)</p>\n"),
                     {},
                     true,
                     false,
                     onSetting("/page1/graph1/function1/function", [](const QVariant& v) {
                         return v.toString().trimmed() == QLatin1String("x**2");
                     })});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Formatting</h1>\n\n<p>Widgets have a number of formatting "
                             "options. The Formatting window\n(flashing) shows the options for the "
                             "currently selected widget, here\nthe function widget.</p>\n\n<p "
                             "class=\"usercmd\">Press Next to continue</p>\n"),
             namedWidget("FormattingDock")});
        // (Veusz FunctionFormatLine: a label on the Line tab flashes)
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<p>Different types of formatting properties are grouped under "
                 "separate\ntables. The options for drawing the function line are grouped "
                 "under\nthe flashing Line tab (%1).</p>\n\n<p class=\"usercmd\">Click on the "
                 "Line tab to continue.</p>\n"),
             formattingTab("Line"),
             true, false,
             [](MainWindow& w, QObject* context, const Next& next) {
                 auto* tabs = w.findChild<FormattingTabs*>();
                 if (!tabs)
                     return;
                 QObject::connect(tabs, &QTabWidget::currentChanged, context,
                                  [tabs, next](int index) {
                                      if (tabs->groups().value(index) == QLatin1String("Line"))
                                          next();
                                  });
             },
             "settings_plotline"});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p>Feusz lets you choose a line style, thickness and color for "
                             "the\nfunction line.</p>\n\n<p class=\"usercmd\">Choose a new line "
                             "color for the line.</p>\n"),
             {},
             true,
             false,
             onSetting("/page1/graph1/function1/Line/color", [](const QVariant& v) {
                 return v.toString().trimmed() != QLatin1String("black");
             })});
        // Datasets
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Datasets</h1>\n\n<p>Many widgets in Feusz plot datasets. "
                             "Datasets can be imported from\nfiles, entered manually or created "
                             "from existing datasets using\noperations or "
                             "expressions.</p>\n\n<p>Imported data can be linked to an external "
                             "file or embedded in the\ndocument.</p>\n\n<p class=\"usercmd\">Press "
                             "Next to continue</p>\n"),
             {}});
        // (Veusz DataImport: the example's data put in the import dialog)
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Importing data</h1>\n\n<p>Let us start by importing "
                             "data.</p>\n\n<p class=\"usercmd\">Click the flashing Data Import "
                             "icon, or choose\n\"Import…\"  From the Data menu.</p>\n"),
             actionButton("DataToolbar", "DataImport"), true, false,
             [](MainWindow& w, QObject* context, const Next& next) {
                 QObject::connect(&w, &MainWindow::dialogShown, context, [next](QDialog* dialog) {
                     auto* d = qobject_cast<ImportDialog*>(dialog);
                     if (!d)
                         return;
                     d->reset();
                     // (the datasets at the top level: the steps after
                     // name them so)
                     d->setFolder(QString());
                     d->setFileName(
                         QDir(exampleDirectory()).filePath(QStringLiteral("tutorialdata.csv")));
                     d->guessTab();
                     next();
                 });
             }});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<p>This is the data import dialog. In this tutorial, we have selected\nan "
                 "example CSV (comma separated value) file for you, but you would\nnormally "
                 "browse to find your data file.</p>\n\n<p>This example file defines three "
                 "datasets, <i>alpha</i>, <i>beta</i>\nand <i>gamma</i>, entered as columns in "
                 "the CSV file.</p>\n\n<p class=\"usercmd\">Press Next to continue</p>\n"),
             {}});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>Feusz will try to guess the datatype - numeric, text or date - "
                         "from\nthe data in the file or you can specify it "
                         "manually.</p>\n\n<p>Several different data formats are supported in "
                         "Feusz and plugins\ncan be defined to import any data format. The Link "
                         "option links data\nto the original file.</p>\n\n<p "
                         "class=\"usercmd\">Click the Import button in the dialog.</p>\n"),
                     {},
                     true,
                     false,
                     [](MainWindow& w, QObject* context, const Next& next) {
                         QObject::connect(w.document(), &Document::changed, context, [&w, next] {
                             if (w.document()->dataset(QStringLiteral("alpha")))
                                 next();
                         });
                     }});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>Notice how Feusz has loaded the three different datasets from "
                         "the\nfile. You could carry on importing new datasets from the Import "
                         "dialog\nbox or reopen it later.</p>\n\n<p class=\"usercmd\">Close the "
                         "Import dialog box.</p>\n"),
                     {},
                     true,
                     false,
                     [](MainWindow& w, QObject* context, const Next& next) {
                         auto* timer = new QTimer(context);
                         QObject::connect(timer, &QTimer::timeout, context, [&w, next] {
                             for (const ImportDialog* d : w.findChildren<ImportDialog*>())
                                 if (d->isVisible())
                                     return;
                             next();
                         });
                         timer->start(200);
                     }});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>The Data viewing window (flashing) shows the currently "
                         "loaded\ndatasets in the document.</p>\n\n<p>Hover your mouse over "
                         "datasets to get information about them. You\ncan see datasets in more "
                         "detail in the Data Edit dialog box.</p>\n\n<p "
                         "class=\"usercmd\">Click Next to continue</p>\n"),
                     namedWidget("DataDock")});
        // XY plotting
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Plotting data</h1>\n\n<p>The point plotting widget plots "
                             "datasets loaded in Feusz.</p>\n\n<p class=\"usercmd\">The flashing "
                             "icon adds a point plotting (xy)\nwidget. Click on this, or go to the "
                             "Insert menu and choose \"Add xy\".</p>\n"),
             insertButton("xy"), true, false, onSetting("/page1/graph1/xy1/xData", nonEmpty)});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>The datasets to be plotted are in the widget's "
                         "properties.</p>\n\n<p class=\"usercmd\">Change the \"X data\" setting "
                         "to be the\n<code>alpha</code> dataset. You can choose this from the "
                         "drop down\nmenu or type it.</p>\n"),
                     {},
                     true,
                     false,
                     onSetting("/page1/graph1/xy1/xData", [](const QVariant& v) {
                         return v.toString() == QLatin1String("alpha");
                     })});
        s.push_back({QCoreApplication::translate(
                         "Tutorial", "\n<p class=\"usercmd\">Change the \"Y data\" setting to be "
                                     "the\n<code>beta</code> dataset.</p>\n"),
                     {},
                     true,
                     false,
                     onSetting("/page1/graph1/xy1/yData", [](const QVariant& v) {
                         return v.toString() == QLatin1String("beta");
                     })});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial",
                 "\n<p>Feusz has now plotted the data on the graph. You can manipulate how\nthe "
                 "data are shown using the formatting settings.</p>\n\n<p "
                 "class=\"usercmd\">Make sure that the line Formatting tab (%1) for the\nwidget "
                 "is selected.</p>\n\n<p class=\"usercmd\">Click on the check box next to the "
                 "Hide option at\nthe bottom, to hide the line plotted between the data "
                 "points.</p>\n"),
             {},
             true,
             false,
             onSetting("/page1/graph1/xy1/PlotLine/hide",
                       [](const QVariant& v) { return v.toBool(); }),
             "settings_plotline"});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p>Now we will change the point color.</p>\n\n<p "
                             "class=\"usercmd\">Click on the \"Marker fill (%1)\" formatting "
                             "tab.\nChange the fill color of the plotted data.</p>\n"),
             {},
             true,
             false,
             onSetting("/page1/graph1/xy1/MarkerFill/color",
                       [](const QVariant& v) { return v.toString() != QLatin1String("black"); }),
             "settings_plotmarkerfill"});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Adding a second dataset</h1>\n\n<p>We will now plot dataset "
                             "<code>alpha</code> against\n<code>gamma</code> on the same "
                             "graph.</p>\n\n<p class=\"usercmd\">Add a second point plotting (xy) "
                             "widget using the\nflashing icon, or go to the Insert menu and choose "
                             "\"Add xy\".</p>\n"),
             insertButton("xy"), true, false, onSetting("/page1/graph1/xy2/xData", nonEmpty)});
        s.push_back({QCoreApplication::translate(
                         "Tutorial", "\n<p class=\"usercmd\">Change the \"X data\" setting to be "
                                     "the\n<code>alpha</code> dataset.</p>\n"),
                     {},
                     true,
                     false,
                     onSetting("/page1/graph1/xy2/xData", [](const QVariant& v) {
                         return v.toString() == QLatin1String("alpha");
                     })});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p class=\"usercmd\">Next, change the \"Y data\" setting to be "
                             "the\n<code>gamma</code> dataset.</p>\n"),
             {},
             true,
             false,
             onSetting("/page1/graph1/xy2/yData",
                       [](const QVariant& v) { return v.toString() == QLatin1String("gamma"); })});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>We can fill regions under plots using the Fill Below Formatting "
                         "tab\n(%1). If this tab is hidden, click the right arrow button in the "
                         "tabs,\nor make the window wider.</p>\n\n<p class=\"usercmd\">Go to "
                         "this tab, and unselect the \"Hide edge fill\"\noption.</p>\n"),
                     {},
                     true,
                     false,
                     onSetting("/page1/graph1/xy2/FillBelow/hide",
                               [](const QVariant& v) { return !v.toBool(); }),
                     "settings_plotfillbelow"});
        // (Feusz, Veusz #807: the Fill Below tab flashes too)
        s.back().flash = formattingTab("FillBelow");
        // Saving and exporting
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<h1>Saving</h1>\n\n<p>The document can be saved under the File "
                         "menu, choosing \"Save\nas…\", or by clicking on the Save icon "
                         "(flashing).</p>\n\n<p>Feusz documents are simple text files which can "
                         "be easily modified\noutside the program.</p>\n\n<p "
                         "class=\"usercmd\">Click Next to continue</p>\n"),
                     actionButton("MainToolbar", "FileSave")});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<h1>Exporting</h1>\n\n<p>The document can be exported in scalable "
                         "(PDF, SVG and EMF) or\nbitmap formats.</p>\n\n<p>The \"Export…\" "
                         "command under the File menu exports the selected\npage. Alternatively, "
                         "click on the Export icon (flashing).</p>\n\n<p class=\"usercmd\">Click "
                         "Next to continue</p>\n"),
                     actionButton("MainToolbar", "FileExport")});
        // Cut and paste
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Cut and paste</h1>\n\n<p>Widgets can be cut and pasted to "
                             "manipulate the document.</p>\n\n<p class=\"usercmd\">Select the "
                             "\"graph1\" widget in the Editing window.</p>\n"),
             {},
             true,
             false,
             onSelected("graph1")});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p class=\"usercmd\">Now click the Cut icon (flashing) or choose "
                             "\"Cut\"\nfrom the Edit menu.</p>\n\n<p>This copies the currently "
                             "selected widget to the clipboard and\ndeletes it from the "
                             "document.</p>\n"),
             actionButton("EditToolbar", "EditCut"), true, false,
             [](MainWindow& w, QObject* context, const Next& next) {
                 QObject::connect(w.document(), &Document::changed, context, [&w, next] {
                     try {
                         w.document()->resolveWidget(nullptr, QStringLiteral("/page1/graph1"));
                     } catch (const Error&) {
                         next(); // success!
                     }
                 });
             }});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<h1>Adding a grid</h1>\n\n<p>Now we will add a grid widget to "
                             "paste the graph back into.</p>\n\n<p class=\"usercmd\">Click on the "
                             "flashing Grid widget icon, or choose\n\"Add grid\" from the Insert "
                             "menu.</p>\n"),
             insertButton("grid"), true, false, onSetting("/page1/grid1/rows", nonEmpty)});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p class=\"usercmd\">Now click the Paste icon (flashing) or "
                             "choose \"Paste\"\nfrom the Edit menu.</p>\n\n<p>This pastes back the "
                             "widget from the clipboard.</p>\n"),
             actionButton("EditToolbar", "EditPaste"), true, false,
             onSetting("/page1/grid1/graph1/leftMargin", nonEmpty)});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p class=\"usercmd\">For a second time, click the Paste icon "
                             "(flashing)\nor choose \"Paste\" from the Edit menu.</p>\n\n<p>This "
                             "adds a second copy of the original graph to the grid.</p>\n"),
             actionButton("EditToolbar", "EditPaste"), true, false,
             onSetting("/page1/grid1/graph2/leftMargin", nonEmpty)});
        s.push_back(
            {QCoreApplication::translate(
                 "Tutorial", "\n<p>Having the graphs side-by-side looks a bit messy. We would like "
                             "to\nchange the graphs to be arranged in rows.</p>\n\n<p "
                             "class=\"usercmd\">Navigate to the grid1 widget properties. Change "
                             "the\nnumber of columns to 1.</p>\n"),
             {},
             true,
             false,
             onSetting("/page1/grid1/columns", [](const QVariant& v) { return v.toInt() == 1; })});
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<p>We could now adjust the margins of the graphs and the "
                         "grid.</p>\n\n<p>Axes can also be shared by the graphs of the grid by "
                         "moving them\ninto the grid widget. This shares the same axis scale for "
                         "graphs.</p>\n\n<p class=\"usercmd\">Click Next to continue</p>\n"),
                     {}});
        // (Veusz asks for comments by its mailing list)
        s.push_back({QCoreApplication::translate(
                         "Tutorial",
                         "\n<h1>The End</h1>\n\n<p>Thank you for working through this Feusz "
                         "tutorial. We hope you\nenjoy using Feusz!</p>\n\n<p>Please send "
                         "comments, bug reports and suggestions to the\ndevelopers: see "
                         "\"Suggestions and bugs\" in the help menu.</p>\n\n<p>You can try this "
                         "tutorial again from the Help menu.</p>\n"),
                     {},
                     true,
                     true});
        return s;
    }();
    return list;
}

} // namespace

int TutorialDock::stepCount() {
    return int(steps().size());
}

TutorialDock::TutorialDock(MainWindow* window) : QDockWidget(window), m_window(window) {
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumHeight(300);
    setWindowTitle(tr("Tutorial - Feusz"));
    setObjectName(QStringLiteral("TutorialDock"));
    // (Feusz, Veusz #667) Veusz' yellow note, or a dark one in a dark
    // scheme; on the text only, the scroll bars and buttons left the
    // style's own
    const bool dark = darkScheme();
    setStyleSheet(dark ? QStringLiteral("QTextEdit { background: #3a3720; color: #f0f0e0; }")
                       : QStringLiteral("QTextEdit { background: lightyellow; color: black; }"));

    auto* layout = new QVBoxLayout;
    auto* doc = new QTextDocument(this);
    doc->setDefaultStyleSheet(
        dark ? QStringLiteral("p.usercmd { color: #8cb4ff; } "
                              "h1 { font-size: x-large; color: #a8c8ff; } "
                              "code { color: #8fdc8f;} ")
             : QStringLiteral("p.usercmd { color: blue; } "
                              "h1 { font-size: x-large; color: darkblue; } "
                              "code { color: green;} "));
    m_text = new QTextEdit;
    m_text->setReadOnly(true);
    m_text->setDocument(doc);
    layout->addWidget(m_text);
    auto* buttons = new QDialogButtonBox;
    m_next = buttons->addButton(tr("Next"), QDialogButtonBox::ActionRole);
    m_next->setObjectName(QStringLiteral("TutorialNext"));
    connect(m_next, &QPushButton::clicked, this, &TutorialDock::next);
    m_close = buttons->addButton(tr("Close"), QDialogButtonBox::ActionRole);
    m_close->setObjectName(QStringLiteral("TutorialClose"));
    m_close->hide();
    connect(m_close, &QPushButton::clicked, this, &QDockWidget::close);
    // (Feusz) how far the tutorial has come (Veusz #98)
    m_stepLabel = new QLabel;
    m_stepLabel->setObjectName(QStringLiteral("TutorialStep"));
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_stepLabel);
    bottom->addWidget(buttons, 1);
    layout->addLayout(bottom);
    auto* widget = new QWidget;
    widget->setLayout(layout);
    setWidget(widget);

    // flashing what a step points at
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &TutorialDock::flashTimeout);
    timer->start(500);

    changeStep(0);
}

TutorialDock::~TutorialDock() {
    if (m_oldFlash)
        m_oldFlash->setStyleSheet(m_oldStyle);
}

void TutorialDock::next() {
    if (m_step + 1 < stepCount())
        changeStep(m_step + 1);
}

void TutorialDock::changeStep(int step) {
    const Step& s = steps()[size_t(step)];
    m_step = step;
    // (the previous step's connections; deleted later, as one of them may
    // be what called this)
    if (m_stepContext)
        m_stepContext->deleteLater();
    m_stepContext = new QObject(this);
    QTextDocument* doc = m_text->document();
    doc->setHtml(s.icon ? s.text.arg(iconHtml(*doc, QLatin1String(s.icon))) : s.text);

    m_flashCount = 20;
    m_flashOn = true;
    m_flash = s.flash ? s.flash(*m_window) : nullptr;
    // Veusz ensureShowFlashWidgets()
    for (QWidget* w = m_flash; w && w != m_window; w = w->parentWidget())
        w->show();

    m_stepLabel->setText(tr("Step %1 of %2").arg(step + 1).arg(stepCount()));
    m_next->setEnabled(!s.disableNext);
    m_close->setVisible(s.closeStep);
    if (s.setup) {
        // (queued: a step's condition met as it is shown waits for the
        // next change, as in Veusz)
        QPointer<TutorialDock> self(this);
        const int at = step;
        s.setup(*m_window, m_stepContext, [self, at] {
            if (self && self->m_step == at)
                QTimer::singleShot(0, self.data(), [self, at] {
                    if (self && self->m_step == at)
                        self->next();
                });
        });
    }
}

void TutorialDock::flashTimeout() {
    // Veusz slotFlashTimeout() (the widgets may have been deleted)
    if (m_oldFlash && m_flash != m_oldFlash) {
        m_oldFlash->setStyleSheet(m_oldStyle);
        m_oldFlash = nullptr;
    }
    if (!m_flash)
        return;
    if (!m_oldFlash)
        m_oldStyle = m_flash->styleSheet();
    m_flash->setStyleSheet(m_flashOn ? QStringLiteral("background: magenta;") : m_oldStyle);
    m_flashOn = !m_flashOn;
    m_oldFlash = m_flash;
    if (--m_flashCount == 0)
        m_flash = nullptr;
}

} // namespace feusz::app
