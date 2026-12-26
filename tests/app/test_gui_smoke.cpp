// SPDX-License-Identifier: GPL-3.0-or-later
// Offscreen smoke test of the main window. Set FEUSZ_SMOKE_SCREENSHOT to
// a file path to save a rendering of the window for visual review.
#include "backgroundwork.h"
#include "core/analysis.h"
#include "core/commandinterface.h"
#include "core/dataset.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pngembed.h"
#include "core/preferences.h"
#include "core/pyrepr.h"
#include "core/readhdf5.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "databrowser.h"
#include "datasetpicker.h"
#include "tabletext.h"
#ifdef FEUSZ_WITH_PYTHON
#include "consolewindow.h"
#include "python/runtime.h"
#endif
#include "aboutdialog.h"
#include "capturedialog.h"
#include "customdialog.h"
#include "palettedialog.h"
#include "core/binding.h"
#include "datacreate2ddialog.h"
#include "datacreatedialog.h"
#include "dataeditor.h"
#include "exportdialog.h"
#include "filterdialog.h"
#include "fullscreenview.h"
#include "histodatadialog.h"
#include "historyview.h"
#include "icons.h"
#include "imageclipboard.h"
#include "importdialog.h"
#include "importtreemodel.h"
#include "mainwindow.h"
#include "oleclipboard.h"
#include "olelink/editlink.h"
#include "pageview.h"
#include "plugindialog.h"
#include "preferencesdialog.h"
#include "propertyeditor.h"
#include "reloaddialog.h"
#include "render/painter.h"
#include "render/emfwriter.h"
#include "render/fit.h"
#include "render/renderer.h"
#include "render/style.h"
#include "render/text.h"
#include "settingicons.h"
#include "shortcutsdialog.h"
#include "stylesheetdialog.h"
#include "textformat.h"
#include "translation.h"
#include "commandsearch.h"
#include "plotdatadialog.h"
#include "tutorial.h"
#include "uicolors.h"
#include "analysispane.h"
#include "functionspane.h"
#include "variablespane.h"
#include "updatecheck.h"
#include "widgettreemodel.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QListWidget>
#include <QTableWidget>
#include <QDataStream>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QLocalServer>
#include <QLocalSocket>
#include <QDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QWidgetAction>
#include <QPdfWriter>
#include <QProgressDialog>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProxyStyle>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStringListModel>
#include <QCompleter>
#include <QStandardItemModel>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStyleOptionSlider>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QWheelEvent>

#include <atomic>
#include <cmath>
#include <functional>
#include <future>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

using feusz::app::DataBrowser;
using feusz::app::DataCreateDialog;
using feusz::app::DataEditor;
using feusz::app::datasetDescription;
using feusz::app::ImportDialog;
using feusz::app::MainWindow;
using feusz::app::PageView;
using feusz::app::PropertyEditor;
using feusz::app::TutorialDock;

// Presses `button` in the next message box shown (waiting for it)
static void answerNextBox(QMessageBox::StandardButton button) {
    auto* timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, button] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box)
            return;
        timer->stop();
        timer->deleteLater();
        if (QAbstractButton* b = box->button(button))
            b->click();
        else
            box->reject();
    });
    timer->start(10);
}

// receives the URLs the application opens
class UrlCatcher : public QObject {
    Q_OBJECT

public:
    QList<QUrl> urls;

public slots:
    void open(const QUrl& url) { urls << url; }
};

// (QDragEnterEvent: Qt 6.12 takes a QPointF and deprecates the QPoint it took
// before)
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPoint = QPointF;
#else
using DragPoint = QPoint;
#endif

class TestGuiSmoke : public QObject {
    Q_OBJECT

private:
    static QAction* action(QWidget* w, const QString& text) {
        for (QAction* a : w->findChildren<QAction*>())
            if (a->text() == text)
                return a;
        return nullptr;
    }

    static int countRows(const QAbstractItemModel* m, const QModelIndex& parent = {}) {
        int n = m->rowCount(parent);
        int total = n;
        for (int r = 0; r < n; ++r)
            total += countRows(m, m->index(r, 0, parent));
        return total;
    }

private slots:
    void initTestCase() {
        // (the preferences of a test user, not the real ones)
        QStandardPaths::setTestModeEnabled(true);
        // (a run that failed may have left some set)
        feusz::Preferences::instance().resetAll();
        // (the data navigator's datasets as a plain list, unless a test
        // groups them)
        feusz::Preferences::instance().setValue(QStringLiteral("navtree_grouping"),
                                                QStringLiteral("none"));
        // (the data editor's sheets by tag, unless a test has folders)
        feusz::Preferences::instance().setValue(QStringLiteral("dataeditor_sheets"),
                                                QStringLiteral("tag"));
        // (pages drawn before a test looks at them, however slow the build:
        // asyncPageDrawing() tests the other way)
        PageView::setRenderWait(-1);
#ifdef FEUSZ_WITH_PYTHON
        // (and the console's commands done: consoleStop() tests the other way)
        feusz::app::ConsoleWindow::setWait(-1);
#endif
    }

    // (each test with the preferences initTestCase() sets: dialogs keep
    // what their boxes held, Veusz' History* widgets)
    void init() {
        feusz::Preferences::instance().resetAll();
        feusz::Preferences::instance().setValue(QStringLiteral("navtree_grouping"),
                                                QStringLiteral("none"));
        // (the data editor's sheets by tag, unless a test has folders)
        feusz::Preferences::instance().setValue(QStringLiteral("dataeditor_sheets"),
                                                QStringLiteral("tag"));
    }

    // Review 9eb892f #12: a slow page is drawn on a worker; the window
    // shows the old one until it is ready, a newer change cancels it, and
    // what it derived is kept in the document
    void asyncPageDrawing() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("Feusz was built without Python");
#else
        MainWindow w;
        w.show();
        auto* view = w.findChild<PageView*>();
        QVERIFY(view);
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("slow(v)"),
                     QStringLiteral("__import__('time').sleep(0.6) or v"));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("slow(x)*2"), {}, {}, {}, true);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("xy1/xData"), QStringLiteral("x"));
        ci.Set(QStringLiteral("xy1/yData"), QStringLiteral("e"));
        view->setPagePath(QStringLiteral("/page1"));
        QTRY_VERIFY_WITH_TIMEOUT(!view->isDrawing(), 10000);

        PageView::setRenderWait(0);
        QSignalSpy drawn(view, &PageView::drawn);
        // a change of data: drawn again, slowly, on the worker
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3, 4});
        view->refresh();
        QVERIFY(view->isDrawing());
        // ... the window answering meanwhile; a newer change replaces it
        ci.SetData(QStringLiteral("x"), QVariantList{5, 6});
        view->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!view->isDrawing(), 10000);
        QTest::qWait(800); // (the replaced one would have been shown by now)
        PageView::setRenderWait(-1);
        QCOMPARE(drawn.count(), 1);
        QVERIFY(!view->displayList().isEmpty());
        // the values derived for the page are the document's now
        QElapsedTimer timer;
        timer.start();
        const auto e = doc.evaluated(QStringLiteral("e"));
        QVERIFY2(timer.elapsed() < 300, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(e && e->size() == 2);

        // what needs the page as the document is (copy, export) waits for it
        PageView::setRenderWait(0);
        ci.SetData(QStringLiteral("x"), QVariantList{7, 8, 9});
        view->refresh();
        QVERIFY(view->isDrawing());
        view->finishDrawing();
        PageView::setRenderWait(-1);
        QVERIFY(!view->isDrawing());
        QCOMPARE(drawn.count(), 2);
        QCOMPARE(doc.evaluated(QStringLiteral("e"))->size(), qsizetype(3));
#endif
    }

    void hdf5Documents() {
        if (!feusz::hdf5Supported())
            QSKIP("Feusz was built without HDF5");
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        MainWindow w;
        QVERIFY(w.openFile(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"), false));
        for (const auto& ext : {QStringLiteral(".vszh5"), QStringLiteral(".fszh5")}) {
            const QString path = tmp.filePath(QStringLiteral("plot") + ext);
            QVERIFY(w.saveFile(path));
            QVERIFY(feusz::isHdf5File(path));
            QVERIFY(w.openFile(path, false));
            QVERIFY(w.document()->dataset(QStringLiteral("x")));
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(path)});
            QCOMPARE(MainWindow::droppedDocuments(&mime), QStringList{path});
        }
        feusz::CommandInterface(*w.document()).SetData(QStringLiteral("extra"), QVariantList{7});
        auto* save = w.findChild<QAction*>(QStringLiteral("FileSave"));
        QVERIFY(save);
        save->trigger();
        QVERIFY(!w.document()->isModified());
        QVERIFY(feusz::readVszh5Document(w.fileName()).datasets.contains(QStringLiteral("extra")));
    }

    void saveAsProtectsExistingFiles() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        MainWindow w;
        auto* saveAs = w.findChild<QAction*>(QStringLiteral("FileSaveAs"));
        QVERIFY(saveAs);
        for (const QString& ext : {QStringLiteral(".fsz"), QStringLiteral(".unsupported")}) {
            const QString base = tmp.filePath(QStringLiteral("figure"));
            QFile file(base + ext);
            const bool existing = ext == QLatin1String(".fsz");
            if (existing) {
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write("original");
                file.close();
            }
            const QString target = existing ? base : file.fileName();
            bool warned = false;
            QTimer timer;
            connect(&timer, &QTimer::timeout, [&] {
                auto* modal = QApplication::activeModalWidget();
                if (auto* box = qobject_cast<QMessageBox*>(modal)) {
                    warned = true;
                    box->reject();
                } else if (auto* dialog = qobject_cast<QFileDialog*>(modal)) {
                    if (warned) {
                        dialog->reject();
                        return;
                    }
                    dialog->selectFile(target);
                    if (auto* edit = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
                        edit->setText(target);
                    static_cast<QDialog*>(dialog)->accept();
                }
            });
            timer.start(10);
            const auto attr = Qt::AA_DontUseNativeDialogs;
            const bool previous = QApplication::testAttribute(attr);
            QApplication::setAttribute(attr);
            saveAs->trigger();
            QApplication::setAttribute(attr, previous);
            timer.stop();
            QVERIFY(warned);
            QVERIFY(w.fileName().isEmpty());
            if (existing) {
                QVERIFY(file.open(QIODevice::ReadOnly));
                QCOMPARE(file.readAll(), QByteArray("original"));
            } else {
                QVERIFY(!file.exists());
            }
        }
    }

    // (Feusz, for its OLE server) feusz --ole-presentation: before each
    // save to the document, the first page as EMF, drawn as the window
    // draws it (expressions evaluated); a save elsewhere leaves it
    // Editing a plot embedded by Feusz' OLE server (feusz --ole-edit):
    // linked to a stand-in of the server, Feusz gets the plot, and Save
    // puts it back, with its first page as drawn here (expressions
    // evaluated), until the server closes the link
    void oleEdit() {
        const QString text =
            QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                           "Add('graph', name='graph1')\nTo('graph1')\n"
                           "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                           "Set('xData', '[1, 2, 3]')\nSet('yData', '[2, 4, 8]')\n");
        const QString name =
            QStringLiteral("feusz-test-%1").arg(QCoreApplication::applicationPid());
        // the stand-in server, in a thread of its own (Feusz waits for it):
        // it answers the first save with "taken", the second "not", and
        // then closes the link
        std::promise<void> listening;
        std::mutex lock;
        std::vector<feusz::ole::EditMessage> received;
        std::thread server([&] {
            QLocalServer listener;
            listener.setSocketOptions(QLocalServer::UserAccessOption);
            const bool ok = listener.listen(name);
            listening.set_value();
            if (!ok || !listener.waitForNewConnection(20000))
                return;
            feusz::ole::EditChannel link(listener.nextPendingConnection());
            const auto take = [&](std::optional<feusz::ole::EditMessage> m) {
                std::lock_guard<std::mutex> guard(lock);
                if (m)
                    received.push_back(*m);
                return m.has_value();
            };
            if (!take(link.waitForMessage(20000)))
                return;
            link.send({feusz::ole::EditMessage::Plot,
                       text,
                       {},
                       0,
                       QStringLiteral("Document1 - Microsoft Word")});
            if (!take(link.waitForMessage(20000)))
                return;
            link.send({feusz::ole::EditMessage::Saved, {}, {}, 1, {}});
            if (!take(link.waitForMessage(20000)))
                return;
            link.send({feusz::ole::EditMessage::Saved, {}, {}, 0, QStringLiteral("Not now.")});
            link.waitForMessage(500);
            link.close();
        });
        listening.get_future().wait();
        QString boxText;
        QTimer dismissError;
        connect(&dismissError, &QTimer::timeout, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                boxText = box->text();
                dismissError.stop();
                box->close();
            }
        });
        MainWindow w;
        QVERIFY(w.editOlePlot(name, QStringLiteral("key")));
        QVERIFY(w.editsOlePlot());
        QVERIFY(w.fileName().isEmpty());
        QVERIFY(w.windowTitle().contains(QStringLiteral("Document1 - Microsoft Word")));
        QCOMPARE(w.document()->root()->children().size(), size_t(1));
        {
            std::lock_guard<std::mutex> guard(lock);
            QCOMPARE(received.size(), size_t(1));
            QCOMPARE(received[0].type, feusz::ole::EditMessage::Hello);
            QCOMPARE(received[0].text, QStringLiteral("key"));
            QCOMPARE(received[0].value, feusz::ole::editLinkVersion);
        }
        QAction* save = nullptr;
        for (QAction* a : w.findChildren<QAction*>())
            if (a->shortcut() == QKeySequence(QKeySequence::Save))
                save = a;
        QVERIFY(save);
        // taken
        w.document()->setModified(true);
        save->trigger();
        QVERIFY(!w.document()->isModified());
        QByteArray drawn;
        {
            std::lock_guard<std::mutex> guard(lock);
            QCOMPARE(received.size(), size_t(2));
            QCOMPARE(received[1].type, feusz::ole::EditMessage::Save);
            // (the document as saved: the plot's widgets)
            QVERIFY(received[1].text.contains(QStringLiteral("Add('xy', name='xy1'")));
            drawn = received[1].presentation;
        }
        const auto* page = feusz::render::pages(*w.document()).front();
        QCOMPARE(drawn,
                 feusz::render::writeEmf(feusz::render::renderPage(*w.document(), *page).list));
#ifdef FEUSZ_WITH_PYTHON
        // (the expressions are evaluated: drawn otherwise without them)
        QVERIFY(feusz::expressionEvaluator());
        QByteArray unevaluated;
        {
            // (no evaluator on this thread only: the page view's worker
            // keeps the process's)
            const feusz::EvaluatorScope none(nullptr);
            QVERIFY(!feusz::expressionEvaluator());
            unevaluated =
                feusz::render::writeEmf(feusz::render::renderPage(*w.document(), *page).list);
        }
        QVERIFY(feusz::expressionEvaluator());
        QVERIFY(drawn != unevaluated);
#endif
        // not taken: the user is told why
        w.document()->setModified(true);
        dismissError.start(10);
        save->trigger();
        QVERIFY(w.document()->isModified());
        QVERIFY(boxText.contains(QStringLiteral("Not now.")));
        // the server closing the link: the user is told (a box, closed
        // here), and the plot is no longer saved into
        boxText.clear();
        QTimer closer;
        QObject::connect(&closer, &QTimer::timeout, [&boxText] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                boxText = box->text();
                box->close();
            }
        });
        closer.start(50);
        QTRY_VERIFY_WITH_TIMEOUT(!w.editsOlePlot(), 10000);
        QTRY_VERIFY(!boxText.isEmpty());
        closer.stop();
        server.join();
        QVERIFY(!w.windowTitle().contains(QStringLiteral("Microsoft Word")));
    }

    // A plot the server does not give (no server, or it closes the link):
    // Feusz says so and keeps its document
    void oleEditFails() {
        MainWindow w;
        QString boxText;
        QTimer::singleShot(0, [&boxText] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                boxText = box->text();
                box->close();
            }
        });
        QVERIFY(!w.editOlePlot(
            QStringLiteral("feusz-test-none-%1").arg(QCoreApplication::applicationPid()),
            QStringLiteral("key")));
        QVERIFY2(boxText.contains(QStringLiteral("document may have been closed")),
                 qPrintable(boxText));
        QVERIFY(!w.editsOlePlot());
    }

    // Opening a command-line document must survive initial widget layout and
    // painting; OLE editors exercise this path rather than File > Open.
    void commandLineDocument() {
        QTemporaryDir dir;
        const QString filename = dir.filePath(QStringLiteral("startup.fsz"));
        QFile file(filename);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("Add('page', name='page1')\nTo('page1')\n"
                   "Add('graph', name='graph1')\n");
        file.close();
        const QString executable = QStringLiteral(FEUSZ_EXECUTABLE);
        QProcess editor;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("FEUSZ_TEST_MODE"), QStringLiteral("1"));
        editor.setProcessEnvironment(environment);
        editor.start(executable, {filename});
        QVERIFY2(editor.waitForStarted(), qPrintable(editor.errorString()));
        QTest::qWait(2000);
        const bool running = editor.state() == QProcess::Running;
        const QByteArray error = editor.readAllStandardError();
        if (running) {
            editor.terminate();
            if (!editor.waitForFinished(3000)) {
                editor.kill();
                editor.waitForFinished();
            }
        }
        QVERIFY2(running, error.constData());
    }

    void newDocumentAndInsert() {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));

        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        QVERIFY(tree);
        // root + page1 + graph1 + x + y
        QCOMPARE(countRows(tree->model()), 5);

        // graph1 is selected: insert an xy plotter and a function
        QAction* addXy = action(&w, QStringLiteral("Add xy"));
        QVERIFY(addXy);
        QVERIFY(addXy->isEnabled());
        addXy->trigger();
        action(&w, QStringLiteral("Add function"))->trigger();
        QCOMPARE(countRows(tree->model()), 7);

        // property editors show the selected widget's settings
        const auto editors = w.findChildren<PropertyEditor*>();
        QCOMPARE(editors.size(), 2);
        for (PropertyEditor* e : editors)
            QVERIFY(e->topLevelItemCount() > 0);

        // undo both insertions
        QAction* undo = action(&w, QStringLiteral("&Undo add"));
        QVERIFY(undo);
        undo->trigger();
        action(&w, QStringLiteral("&Undo add"))->trigger();
        QCOMPARE(countRows(tree->model()), 5);

        const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT");
        if (!shot.isEmpty()) {
            action(&w, QStringLiteral("&Redo add"))->trigger();
            QTest::qWait(50);
            QVERIFY(w.grab().save(shot));
        }
    }

    // Veusz widget actions: a button in the property editor (the grid's
    // Zero margins here; the fit's needs Python)
    void actionButtons() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("grid"));
        ci.To(QStringLiteral("grid1"));
        ci.Add(QStringLiteral("graph"));
        PropertyEditor editor(&doc, PropertyEditor::Mode::Properties);
        editor.setWidgetPath(QStringLiteral("/page1/grid1"));
        const auto buttons = editor.findChildren<QPushButton*>();
        QPushButton* zero = nullptr;
        for (QPushButton* b : buttons)
            if (b->text() == QStringLiteral("Zero margins"))
                zero = b;
        QVERIFY(zero);
        zero->click();
        QTRY_COMPARE(
            doc.resolveSetting(nullptr, QStringLiteral("/page1/grid1/graph1/leftMargin"))->value(),
            QVariant(QStringLiteral("0cm")));
        // (not for other widgets)
        editor.setWidgetPath(QStringLiteral("/page1/grid1/graph1"));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (QPushButton* b : editor.findChildren<QPushButton*>())
            QVERIFY(b->text() != QStringLiteral("Zero margins"));
    }

    // 33df658 #17: opening another document in the window closes the tools
    // bound to the old one (modeless dialogs, docks) and stops the page
    // being drawn from it, before the old document goes
    void replaceDocumentWithToolsOpen() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document* old = w.document();
        feusz::CommandInterface ci(*old);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
#ifdef FEUSZ_WITH_PYTHON
        // (a page that takes a while: still being drawn when replaced)
        old->setTrusted(true);
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("slow(v)"),
                     QStringLiteral("__import__('time').sleep(1) or v"));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("slow(x)"), {}, {}, {}, true);
        ci.Set(QStringLiteral("xy1/yData"), QStringLiteral("e"));
#endif
        const auto trigger = [&](const QString& text) {
            for (QAction* a : w.findChildren<QAction*>())
                if (a->text() == text) {
                    a->trigger();
                    return true;
                }
            return false;
        };
        QVERIFY(trigger(QStringLiteral("Custom definitions…")));
        QVERIFY(trigger(QStringLiteral("&Export...")));
        QVERIFY(!w.findChildren<feusz::app::CustomDialog*>().isEmpty());
        QVERIFY(!w.findChildren<feusz::app::ExportDialog*>().isEmpty());
        auto* view = w.findChild<PageView*>();
        QVERIFY(view);
        PageView::setRenderWait(0);
        view->refresh();
        const bool drawing = view->isDrawing();
        QVERIFY(w.openFile(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"), false));
        PageView::setRenderWait(-1);
        QVERIFY(w.document() != old);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(w.findChildren<feusz::app::CustomDialog*>().isEmpty());
        QVERIFY(w.findChildren<feusz::app::ExportDialog*>().isEmpty());
        // the page of the new document is drawn (by a new view)
        auto* newView = w.findChild<PageView*>();
        QVERIFY(newView);
        QTRY_VERIFY_WITH_TIMEOUT(!newView->isDrawing(), 10000);
        QVERIFY(!newView->displayList().isEmpty());
#ifdef FEUSZ_WITH_PYTHON
        QVERIFY(drawing);
#else
        Q_UNUSED(drawing);
#endif
    }

    // The panes keep their sizes when the Data mode is left (Ctrl+E twice)
    // and when another document is opened; the docks are the window's, the
    // same ones throughout. (Deleting them with each document crashed
    // Feusz when a maximized window's saved layout still pointed at them.)
    // Veusz #838: opening a document open in another window shows that
    // window, not a second copy
    void openTwice() {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("doc.vsz"));
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page')\n");
        }
        MainWindow a, b;
        QVERIFY(a.openFile(path, false));
        QCOMPARE(MainWindow::showing(path), &a);
        QCOMPARE(a.windowFilePath(), QFileInfo(path).absoluteFilePath());
#ifndef Q_OS_MACOS
        // (Veusz #299: the folder in the title)
        QVERIFY(a.windowTitle().contains(QDir::toNativeSeparators(QFileInfo(path).absolutePath())));
#endif
        QVERIFY(b.isBlank());
        QVERIFY(b.openFile(path, false));
        QVERIFY(b.isBlank());
        QVERIFY(b.windowFilePath().isEmpty());
        // (reopening in its own window reads it again)
        QVERIFY(a.openFile(path, false));
        QCOMPARE(MainWindow::showing(path), &a);
    }

    // Veusz #168: a selected plotter, which has no controls, is outlined
    // on the page where it drew
    void plotterHighlighted() {
        MainWindow w;
        w.resize(1200, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(QStringLiteral(FEUSZ_GOLDEN_DIR "/coloredpoints.vsz"), false));
        auto* view = w.findChild<PageView*>();
        QVERIFY(view);
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        QTest::qWait(100);
        const QImage before = view->grab().toImage();
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        QTest::qWait(100);
        const QImage after = view->grab().toImage();
        const QRgb highlight = view->palette().color(QPalette::Highlight).rgb();
        const auto count = [highlight](const QImage& img) {
            // (inside the page's box, which the page selected shows)
            int n = 0;
            for (int y = img.height() / 5; y < img.height() * 4 / 5; ++y)
                for (int x = img.width() * 3 / 20; x < img.width() * 17 / 20; ++x)
                    n += img.pixel(x, y) == highlight;
            return n;
        };
        QVERIFY2(count(after) > count(before) + 50,
                 qPrintable(QStringLiteral("%1 -> %2").arg(count(before)).arg(count(after))));
    }

    // Veusz #420: a dataset setting's choices grouped; (Feusz, dataset
    // hierarchy H4) as a tree of folders, the file of each in its tip
    void datasetsGroupedByFile() {
        QTemporaryDir tmp;
        const auto write = [&](const char* name, const QByteArray& text) {
            QFile f(tmp.filePath(QLatin1String(name)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        write("one.csv", "p,q\n1,2\n");
        write("two.csv", "r\n3\n");
        write("doc.vsz", "ImportFileCSV('one.csv', linked=True)\n"
                         "ImportFileCSV('two.csv', linked=True)\n"
                         "SetData('u', [1, 2])\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                         "Add('xy', name='xy1', autoadd=False)\n"
                         "Set('xy1/xData', 'q')\n");
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(tmp.filePath(QStringLiteral("doc.vsz")), false));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        auto* xData = qobject_cast<feusz::app::DatasetPicker*>(
            editorOf(w, QStringLiteral("/page1/graph1/xy1/xData")));
        QVERIFY(xData);
        QCOMPARE(comboItems(xData), (QStringList{QStringLiteral("p"), QStringLiteral("q"),
                                                 QStringLiteral("r"), QStringLiteral("u")}));
        QCOMPARE(xData->currentText(), QStringLiteral("q"));
        xData->showPopup();
        QTreeWidget* tree = xData->tree();
        QVERIFY(tree && tree->isVisible());
        QTreeWidgetItem* r = nullptr;
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->text(0) == QLatin1String("r"))
                r = *it;
        QVERIFY(r);
        QCOMPARE(r->toolTip(0), QStringLiteral("r\ntwo.csv"));
        QCOMPARE(tree->currentItem()->text(0), QStringLiteral("q"));
        emit tree->itemClicked(r, 0);
        QVERIFY(!tree->isVisible());
        QTRY_COMPARE(feusz::CommandInterface(*w.document())
                         .Get(QStringLiteral("/page1/graph1/xy1/xData"))
                         .toString(),
                     QStringLiteral("r"));
    }

    // Veusz #119: a document changed by another program is offered for
    // reloading; saving it here is not such a change
    void changedOnDisk() {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("doc.vsz"));
        const auto write = [&](const QByteArray& text) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        write("Add('page', name='first')\n");
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(path, false));
        auto* notice = w.findChild<QToolButton*>(QStringLiteral("ChangedOnDisk"));
        QVERIFY(notice && notice->isHidden());
        QVERIFY(w.saveFile(path));
        QTest::qWait(600);
        QVERIFY(notice->isHidden());

        QTest::qWait(1100); // (a new modification time)
        write("Add('page', name='second')\n");
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isHidden(), 5000);
        QVERIFY(notice->text().contains(QLatin1String("doc.vsz")));
        notice->click();
        QVERIFY(notice->isHidden());
        QCOMPARE(w.document()->root()->children().front()->name(), QStringLiteral("second"));

        // deleted, and (later) there again
        QVERIFY(QFile::remove(path));
        QTRY_VERIFY_WITH_TIMEOUT(notice->text().contains(QLatin1String("deleted")), 5000);
        QVERIFY(!notice->isEnabled());
        QTest::qWait(500);
        write("Add('page', name='third')\n");
        QTRY_VERIFY_WITH_TIMEOUT(notice->isEnabled(), 5000);
        notice->click();
        QCOMPARE(w.document()->root()->children().front()->name(), QStringLiteral("third"));
    }

    // a named pipe is read without holding the window up
    void capturePipe() {
#ifndef Q_OS_WIN
        QSKIP("QLocalServer makes no named pipe here");
#endif
        QLocalServer server;
        QVERIFY(server.listen(QStringLiteral("feusz-test-%1").arg(QCoreApplication::applicationPid())));
        MainWindow w;
        w.findChild<QAction*>(QStringLiteral("DataCapture"))->trigger();
        auto* d = w.findChild<feusz::app::CaptureDialog*>();
        QVERIFY(d);
        d->findChild<QLineEdit*>(QStringLiteral("Descriptor"))->setText(QStringLiteral("x"));
        d->findChild<QLineEdit*>(QStringLiteral("Filename"))->setText(server.fullServerName());
        QPointer<feusz::app::CapturingDialog> c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY(server.hasPendingConnections());
        QTest::qWait(100); // (nothing sent: nothing waits)
        QVERIFY(c->isReading());
        QLocalSocket* s = server.nextPendingConnection();
        s->write("4\n5\n");
        QTRY_COMPARE(c->capture().counts().size(), size_t(1));
        s->disconnectFromServer();
        QTRY_VERIFY(!c->isReading());
        c->finish();
        const auto x = std::dynamic_pointer_cast<const feusz::Dataset1D>(
            w.document()->dataset(QStringLiteral("x")));
        QVERIFY(x);
        QCOMPARE(x->data(), (feusz::Column{4, 5}));
    }

    // numbers in the user's language, and Esc as Cancel
    void captureDialogDetails() {
        const QLocale before;
        const auto back = qScopeGuard([&] { QLocale::setDefault(before); });
        QLocale::setDefault(QLocale(QLocale::German));
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("data.txt"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1\n2\n");
        }
        QTimer closer; // (a message box, if any)
        connect(&closer, &QTimer::timeout, &closer, [] {
            if (QWidget* box = QApplication::activeModalWidget())
                box->close();
        });
        closer.start(100);
        MainWindow w;
        w.findChild<QAction*>(QStringLiteral("DataCapture"))->trigger();
        auto* d = w.findChild<feusz::app::CaptureDialog*>();
        const auto field = [&](const char* name) {
            return d->findChild<QLineEdit*>(QLatin1String(name));
        };
        field("Descriptor")->setText(QStringLiteral("x"));
        field("Filename")->setText(file);
        d->findChild<QAbstractButton*>(QStringLiteral("StopTime"))->click();
        field("Time")->setText(QStringLiteral("3000000")); // (over 2^31 ms)
        d->findChild<QCheckBox*>(QStringLiteral("UpdateCheck"))->setChecked(true);
        field("UpdateInterval")->setText(QStringLiteral("0,05"));
        QPointer<feusz::app::CapturingDialog> c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY(w.document()->dataset(QStringLiteral("x")));
        QTest::qWait(100);
        QVERIFY(c->isReading());
        QTest::keyClick(c.data(), Qt::Key_Escape);
        QVERIFY(!w.document()->dataset(QStringLiteral("x")));
        QTRY_VERIFY(!c);

        // creating again a dataset with decimals
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetDataExpression(QStringLiteral("p"), QStringLiteral("t"), {}, {}, {}, true,
                             QVariant::fromValue(feusz::PyTuple{{0.25, 1.5, qlonglong(3)}}));
        DataCreateDialog create(&doc);
        QVERIFY(create.reEdit(QStringLiteral("p")));
        QCOMPARE(create.findChild<QComboBox*>(QStringLiteral("TStart"))->currentText(),
                 QStringLiteral("0,25"));
        QVERIFY(create.findChild<QPushButton*>(QStringLiteral("CreateButton"))->isEnabled());
        QCOMPARE(create.findChild<QComboBox*>(QStringLiteral("TEnd"))->currentText(),
                 QStringLiteral("1,5"));
    }

    // each change of a list is one undo step, and + and - keep what was
    // typed just before
    void listEditorSteps() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("y"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("z"), QVariantList{3.0, 4.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("bar"));
        w.selectWidget(QStringLiteral("/page1/graph1/bar1"), QStringLiteral("new"));
        const auto cellFor = [&](const QString& name) -> QWidget* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/graph1/bar1/") + name)
                        return p->itemWidget(*it, 1);
            return nullptr;
        };
        const auto value = [&](const char* name) {
            return w.document()
                ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/bar1/") + QLatin1String(name))
                ->toUIText();
        };
        // (Enter in the box: both signals)
        auto* combo = cellFor(QStringLiteral("lengths"))
                          ->findChild<QComboBox*>(QStringLiteral("ListItem"));
        const auto before = w.document()->changeset();
        combo->setEditText(QStringLiteral("z"));
        emit combo->lineEdit()->editingFinished();
        emit combo->activated(combo->currentIndex());
        QTRY_COMPARE(value("lengths"), QStringLiteral("z"));
        QCoreApplication::processEvents();
        QCOMPARE(w.document()->changeset(), before + 1);
        // typed, then + at once
        auto* edit = cellFor(QStringLiteral("keys"))->findChild<QLineEdit*>(QStringLiteral("ListItem"));
        edit->setText(QStringLiteral("first"));
        edit->setModified(true);
        cellFor(QStringLiteral("keys"))->findChild<QToolButton*>(QStringLiteral("ListAdd"))->click();
        QTRY_COMPARE(value("keys"), QStringLiteral("first, "));

        // the → of a name within a data scope
        ci.SetData(QStringLiteral("run/a"), QVariantList{1.0});
        ci.SetData(QStringLiteral("a"), QVariantList{2.0});
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("p")}});
        ci.Set(QStringLiteral("p/dataScope"), QStringLiteral("run"));
        ci.Set(QStringLiteral("p/xData"), QStringLiteral("a"));
        w.selectWidget(QStringLiteral("/page1/graph1/p"), QStringLiteral("new"));
        QWidget* cell = nullptr;
        for (PropertyEditor* p : allEditors(w))
            for (QTreeWidgetItemIterator it(p); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                    QStringLiteral("/page1/graph1/p/xData"))
                    cell = p->itemWidget(*it, 1);
        QVERIFY(cell);
        cell->findChild<QToolButton*>(QStringLiteral("ShowDataButton"))->click();
        QCOMPARE(w.findChild<DataBrowser*>()->selectedNames(), QStringList{QStringLiteral("run/a")});

        // the page's zoom is off in the Data mode, where the table has the
        // same keys
        auto* zoom = w.findChild<QAction*>(QStringLiteral("ViewZoom0"));
        QVERIFY(!zoom->isEnabled());
        w.setDataMode(false);
        QVERIFY(zoom->isEnabled());
    }

    // another widget chosen while a handle is dragged ends the drag
    void selectionChangedInDrag() {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        QTRY_VERIFY(view->axisBox());
        const feusz::render::AxisBox axis = *view->axisBox();
        const QPoint from = view->viewPos({(axis.minpos + axis.maxpos) / 2, axis.axispos}).toPoint();
        const auto before = w.document()->changeset();
        QTest::mousePress(view, Qt::LeftButton, {}, from);
        QTest::mouseMove(view, from + QPoint(0, -20));
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        QTest::mouseMove(view, from + QPoint(0, -40));
        QTest::mouseRelease(view, Qt::LeftButton, {}, from + QPoint(0, -40));
        QVERIFY(!view->axisBox());
        QCOMPARE(w.document()->changeset(), before);
    }

    // a palette renamed in the lists of lines and fills too, and nothing
    // to press without a palette
    void paletteRenameSets() {
        feusz::Document doc;
        feusz::app::PaletteDialog d(&doc);
        for (const char* n : {"StopAdd", "StopRemove", "StopColor", "StopsEven", "PaletteInvert",
                              "PaletteToLibrary", "RangeStart", "RangeEnd"})
            QVERIFY2(!d.findChild<QWidget*>(QLatin1String(n))->isEnabled(), n);
        d.findChild<QComboBox*>(QStringLiteral("PaletteSource"))
            ->setCurrentText(QStringLiteral("viridis"));
        d.findChild<QPushButton*>(QStringLiteral("PaletteAdd"))->click();
        QVERIFY(d.findChild<QWidget*>(QStringLiteral("StopAdd"))->isEnabled());
        QCOMPARE(d.current(), QStringLiteral("viridis_2"));
        feusz::CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("bar"), {{QStringLiteral("name"), QStringLiteral("b")}});
        const auto row = [](const QVariantList& items) {
            return QVariant::fromValue(feusz::PyTuple{items});
        };
        ci.Set(QStringLiteral("b/BarLine/lines"),
               QVariantList{row({QStringLiteral("solid"), QStringLiteral("1pt"),
                                 QStringLiteral("auto:viridis_2"), false})});
        ci.Set(QStringLiteral("b/BarFill/fills"),
               QVariantList{row({QStringLiteral("solid"), QStringLiteral("auto:-viridis_2"), false}),
                            row({QStringLiteral("solid"), QStringLiteral("red"), true})});
        const auto text = [&](const char* path) {
            return feusz::pyRepr(doc.resolveSetting(nullptr, QLatin1String(path))->value());
        };
        const QString lines = text("/page1/graph1/b/BarLine/lines");
        const QString fills = text("/page1/graph1/b/BarFill/fills");
        QVERIFY(lines.contains(QLatin1String("viridis_2")));
        d.setCurrent(QStringLiteral("viridis_2"));
        auto* name = d.findChild<QLineEdit*>(QStringLiteral("PaletteName"));
        name->setText(QStringLiteral("mine"));
        emit name->editingFinished();
        QCOMPARE(d.current(), QStringLiteral("mine"));
        QCOMPARE(text("/page1/graph1/b/BarLine/lines"),
                 QString(lines).replace(QLatin1String("viridis_2"), QLatin1String("mine")));
        QCOMPARE(text("/page1/graph1/b/BarFill/fills"),
                 QString(fills).replace(QLatin1String("viridis_2"), QLatin1String("mine")));
    }

    // the Data pane: several datasets edited together, rows dragged only
    // where folders show, and no deleting from a list to choose in
    void dataBrowserDetails() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        ci.SetData(QStringLiteral("b"), QVariantList{2.0});
        auto* browser = w.findChild<DataBrowser*>();
        browser->select({QStringLiteral("a"), QStringLiteral("b")});
        QSignalSpy editData(browser, &DataBrowser::editDataRequested);
        std::unique_ptr<QMenu> menu(browser->createContextMenu());
        for (QAction* a : menu->actions())
            if (a->text() == QLatin1String("Edit data"))
                a->trigger();
        QCOMPARE(editData.size(), 1);
        QCOMPARE(browser->selectedNames(), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        auto& prefs = feusz::Preferences::instance();
        const QVariant grouping = prefs.value(QStringLiteral("navtree_grouping"));
        const auto back =
            qScopeGuard([&] { prefs.setValue(QStringLiteral("navtree_grouping"), grouping); });
        for (const char* kind : {"folder", "type", "none"}) {
            prefs.setValue(QStringLiteral("navtree_grouping"), QLatin1String(kind));
            DataBrowser b(w.document());
            QCOMPARE(b.findChild<QTreeWidget*>()->dragEnabled(),
                     QLatin1String(kind) == QLatin1String("folder"));
        }
        DataBrowser choose(w.document(), nullptr, true);
        for (QAction* a : choose.findChild<QTreeWidget*>()->actions())
            QVERIFY(a->shortcut() != QKeySequence(QKeySequence::Delete));
    }

    // the tutorial closed while something flashes leaves it as it was
    void tutorialClosed() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QPointer<TutorialDock> t = w.showTutorial();
        while (!t->flashing() && t->step() + 1 < TutorialDock::stepCount())
            t->next();
        QPointer<QWidget> flashing = t->flashing();
        QVERIFY(flashing);
        QTRY_VERIFY(flashing->styleSheet().contains(QLatin1String("magenta")));
        t->close();
        QTRY_VERIFY(!t);
        QVERIFY(flashing);
        QCOMPARE(flashing->styleSheet(), QString());
    }

    // modules with digits in their names, imported as a whole
    void customModules() {
        feusz::Document doc;
        feusz::app::CustomDialog d(&doc);
        QAbstractItemModel* model = nullptr;
        for (QTableView* v : d.findChildren<QTableView*>())
            if (v->model()->headerData(0, Qt::Horizontal).toString() == QLatin1String("Module"))
                model = v->model();
        QVERIFY(model);
        const auto set = [&](int row, int column, const char* text) {
            return model->setData(model->index(row, column), QLatin1String(text), Qt::EditRole);
        };
        QVERIFY(!set(0, 1, "")); // (nothing entered)
        QCOMPARE(model->rowCount(), 1);
        QVERIFY(set(0, 0, "my_mod2.sub3"));
        QVERIFY(!set(0, 0, "2mod") && !set(0, 0, "a..b"));
        QVERIFY(set(0, 1, "f, g"));
        QVERIFY(set(0, 1, ""));
        const auto imports = doc.customs(feusz::CustomKind::Import);
        QCOMPARE(imports.size(), size_t(1));
        QCOMPARE(imports[0].first, QStringLiteral("my_mod2.sub3"));
        QCOMPARE(imports[0].second.toString(), QString());
    }

    // the page exported as "the current one" is the one shown now
    void exportPageShown() {
        QTemporaryDir tmp;
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("two")}});
        ci.Set(QStringLiteral("/two/width"), QStringLiteral("5cm"));
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        w.findChild<QAction*>(QStringLiteral("FileExport"))->trigger();
        auto* d = w.findChild<feusz::app::ExportDialog*>();
        QVERIFY(d);
        d->findChild<QCheckBox*>(QStringLiteral("Overwrite"))->setChecked(true);
        const auto exported = [&](const char* name) {
            const QString file = tmp.filePath(QLatin1String(name));
            d->findChild<QLineEdit*>(QStringLiteral("FileName"))->setText(file);
            if (!d->exportPages())
                return QByteArray();
            QFile f(file);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        };
        const QByteArray first = exported("one.svg");
        QVERIFY(!first.isEmpty());
        w.selectWidget(QStringLiteral("/two"), QStringLiteral("new"));
        const QByteArray second = exported("two.svg");
        QVERIFY(!second.isEmpty());
        QVERIFY(first.left(600) != second.left(600));
    }

    // Veusz #654: View > Windows > Reset layout docks the panes again
    void resetLayout() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* tree = w.findChild<QDockWidget*>(QStringLiteral("EditingDock"));
        auto* props = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
        QVERIFY(tree && props);
        const bool propsShown = props->isVisible();
        tree->setFloating(true);
        props->hide();
        w.resetLayout();
        QTest::qWait(50);
        QVERIFY(!tree->isFloating());
        QCOMPARE(props->isVisible(), propsShown);
    }

    // the panes of the Plot mode are as wide after each other mode as before
    // it, also where the editors there leave the panes less room
    void plotPanesKeepTheirWidth_data() {
        QTest::addColumn<int>("window");
        QTest::addColumn<int>("pane");
        QTest::newRow("wide") << 1500 << 420;
        QTest::newRow("laptop") << 1280 << 460;
        QTest::newRow("narrow") << 1000 << 330;
    }
    void plotPanesKeepTheirWidth() {
        QFETCH(int, window);
        QFETCH(int, pane);
        using Mode = MainWindow::Mode;
        MainWindow w;
        w.resize(window, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* tree = w.findChild<QDockWidget*>(QStringLiteral("EditingDock"));
        auto* props = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
        auto* fmt = w.findChild<QDockWidget*>(QStringLiteral("FormattingDock"));
        auto* data = w.findChild<QDockWidget*>(QStringLiteral("DataDock"));
        QVERIFY(tree && props && fmt && data);
        w.resizeDocks({props}, {pane}, Qt::Horizontal);
        QTest::qWait(50);
        const auto widths = [&] {
            return QList<int>{tree->width(), props->width(), fmt->width(),
                              data->isVisible() ? data->width() : 0};
        };
        const QList<int> before = widths();
        QVERIFY2(before[1] > pane - 60, qPrintable(QString::number(before[1])));
        for (const QList<Mode>& way :
             {QList<Mode>{Mode::Data}, {Mode::Variables}, {Mode::Functions}, {Mode::Analysis},
              {Mode::Data, Mode::Variables}, {Mode::Analysis, Mode::Data}}) {
            for (const Mode m : way) {
                w.setMode(m);
                QTest::qWait(50);
            }
            w.setMode(Mode::Plot);
            QTest::qWait(50);
            QString how;
            for (const Mode m : way)
                how += QString::number(int(m)) + QLatin1Char(' ');
            for (const int n : widths())
                how += QString::number(n) + QLatin1Char(',');
            how += QStringLiteral(" before ");
            for (const int n : before)
                how += QString::number(n) + QLatin1Char(',');
            QVERIFY2(widths() == before, qPrintable(how));
        }
    }

    // (reported) panes in one place as tabs, as they come back when the window
    // is opened: the one behind has never been laid out, and its size is not
    // the place's
    void tabbedPanesKeepTheirWidth() {
        QByteArray state;
        {
            MainWindow w;
            w.resize(1500, 900);
            w.show();
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            auto* props = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
            w.tabifyDockWidget(props, w.findChild<QDockWidget*>(QStringLiteral("FormattingDock")));
            props->raise();
            w.resizeDocks({props}, {400}, Qt::Horizontal);
            QTest::qWait(50);
            state = w.saveState(2);
        }
        MainWindow w;
        w.resize(1500, 900);
        QVERIFY(w.restoreState(state, 2));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QTest::qWait(50);
        auto* props = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
        auto* fmt = w.findChild<QDockWidget*>(QStringLiteral("FormattingDock"));
        QCOMPARE(w.tabifiedDockWidgets(props), QList<QDockWidget*>{fmt});
        for (QDockWidget* front : {props, fmt}) {
            front->raise();
            QTest::qWait(50);
            const QSize before = front->size();
            QVERIFY2(before.width() > 350, qPrintable(QString::number(before.width())));
            w.setMode(MainWindow::Mode::Variables);
            QTest::qWait(50);
            w.setMode(MainWindow::Mode::Plot);
            QTest::qWait(50);
            QVERIFY(!front->visibleRegion().isEmpty()); // (still the one in front)
            QCOMPARE(front->size(), before);
        }
    }

    // (Feusz) a fill's kind is chosen first, and only what it uses is shown
    void fillKinds() {
        MainWindow w;
        w.resize(1300, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("rect"));
        ci.Add(QStringLiteral("rect"));
        const QString one = QStringLiteral("/page1/graph1/rect1/Fill/");
        const QString two = QStringLiteral("/page1/graph1/rect2/Fill/");
        w.selectWidget(QStringLiteral("/page1/graph1/rect1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/rect2"), QStringLiteral("add"));
        const auto rows = [&] {
            // (the names of the Fill tab's rows, from Type on)
            QStringList out;
            for (PropertyEditor* p : allEditors(w))
                if (p->findChild<QComboBox*>(QStringLiteral("FillKind"))) {
                    bool on = false;
                    for (int i = 0; i < p->topLevelItemCount(); ++i) {
                        on = on || p->topLevelItem(i)->text(0) == QLatin1String("Type");
                        if (on)
                            out << p->topLevelItem(i)->text(0);
                    }
                }
            return out.join(QLatin1Char('|'));
        };
        const auto choose = [&](const char* kind) {
            (void)allEditors(w);
            auto* combo = w.findChild<QComboBox*>(QStringLiteral("FillKind"));
            const int i = combo->findText(QLatin1String(kind));
            combo->setCurrentIndex(i);
            emit combo->activated(i);
            QTest::qWait(20);
        };
        const auto value = [&](const QString& path) {
            return doc.resolveSetting(nullptr, path)->value().toString();
        };
        QTest::qWait(20);
        QCOMPARE(rows(), QStringLiteral("Type|Color|Transparency|Hide"));
        choose("Gradient");
        QCOMPARE(rows(), QStringLiteral(
                             "Type|Direction|First color|Second color|Transparency|Hide"));
        for (const QString& r : {one, two}) {
            QCOMPARE(value(r + QStringLiteral("gradient")), QStringLiteral("vertical"));
            QVERIFY(!doc.resolveSetting(nullptr, r + QStringLiteral("hide"))->value().toBool());
        }
        auto* way = qobject_cast<QComboBox*>(editorOf(w, one + QStringLiteral("gradient")));
        QVERIFY(way);
        QCOMPARE(way->count(), 5);
        way->setCurrentIndex(2);
        emit way->activated(2);
        QTest::qWait(20);
        QCOMPARE(value(two + QStringLiteral("gradient")), QStringLiteral("diagonal down"));
        const QString first = value(one + QStringLiteral("color"));
        (void)allEditors(w);
        w.findChild<QToolButton*>(QStringLiteral("SwapColors"))->click();
        QTest::qWait(20);
        QCOMPARE(value(one + QStringLiteral("color")), QStringLiteral("white"));
        QCOMPARE(value(two + QStringLiteral("gradientColor")), first);
        choose("Pattern");
        QCOMPARE(rows(), QStringLiteral("Type|Pattern|Color|Transparency|Spacing|Line width|"
                                        "Line style|Back hide|Hide"));
        QCOMPARE(value(one + QStringLiteral("gradient")), QStringLiteral("none"));
        ci.Set(one + QStringLiteral("backhide"), false);
        QTest::qWait(20);
        QVERIFY(rows().endsWith(QStringLiteral("Back hide|Back color|Back trans.|Hide")));
        // (one step each)
        doc.undo();
        doc.undo();
        QCOMPARE(value(one + QStringLiteral("style")), QStringLiteral("solid"));
        QCOMPARE(value(two + QStringLiteral("gradient")), QStringLiteral("diagonal down"));
    }

    // a click on a switch checks it, in the row made anew too
    void switchIsChecked() {
        MainWindow w;
        w.resize(1300, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("axis-function"));
        const QString axis = QStringLiteral("/page1/graph1/axis-function1");
        w.selectWidget(axis, QStringLiteral("new"));
        for (const bool on : {true, false, true}) {
            QTest::qWait(30);
            auto* box = qobject_cast<QCheckBox*>(editorOf(w, axis + QStringLiteral("/linked")));
            QVERIFY(box && box->isVisible());
            QCOMPARE(box->isChecked(), !on);
            QTest::mouseClick(box, Qt::LeftButton, {}, QPoint(8, box->height() / 2));
            QTest::qWait(30);
            QCOMPARE(w.document()->resolveSetting(nullptr, axis + QStringLiteral("/linked"))
                         ->value().toBool(), on);
            box = qobject_cast<QCheckBox*>(editorOf(w, axis + QStringLiteral("/linked")));
            QVERIFY(box);
            QCOMPARE(box->isChecked(), on);
            // (what Qt's Windows 11 style does to the current row's editor)
            QPalette pal = box->palette();
            pal.setColor(box->backgroundRole(), Qt::white);
            QVERIFY(!pal.isBrushSet(QPalette::Active, QPalette::Button));
        }
    }

    // Veusz BoolSwitch, ChoiceSwitch: only the settings that do something
    void switchesShowWhatIsUsed() {
        MainWindow w;
        w.resize(1300, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("axis-function"));
        ci.Add(QStringLiteral("axis-function"));
        ci.Add(QStringLiteral("boxplot"));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("scene3d"));
        ci.To(QStringLiteral("scene3d1"));
        ci.Add(QStringLiteral("graph3d"));
        ci.To(QStringLiteral("graph3d1"));
        ci.Add(QStringLiteral("function3d"));
        // which of the names have a row
        const auto shown = [&](const QString& part, const char* names) {
            QTest::qWait(20);
            QStringList out;
            for (const QString& n : QString::fromLatin1(names).split(QLatin1Char(' ')))
                if (editorOf(w, part + QLatin1Char('/') + n))
                    out << n;
            return out.join(QLatin1Char(' '));
        };
        const QString axis = QStringLiteral("/page1/graph1/axis-function1");
        const char* const range = "linked min max linkedaxis mint maxt";
        w.selectWidget(axis, QStringLiteral("new"));
        QCOMPARE(shown(axis, range), QStringLiteral("linked min max mint maxt"));
        ci.Set(axis + QStringLiteral("/linked"), true);
        QCOMPARE(shown(axis, range), QStringLiteral("linked linkedaxis mint maxt"));
        // (two together, one linked: what either uses)
        w.selectWidget(QStringLiteral("/page1/graph1/axis-function2"), QStringLiteral("add"));
        QCOMPARE(shown(axis, range), QString::fromLatin1(range));
        // (an ordinary axis has its range)
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        QCOMPARE(shown(QStringLiteral("/page1/graph1/x"), "min max"), QStringLiteral("min max"));

        const QString box = QStringLiteral("/page1/graph1/boxplot1");
        const char* const stats = "whiskermode values boxmin whiskermin boxmax whiskermax mean median";
        w.selectWidget(box, QStringLiteral("new"));
        QCOMPARE(shown(box, stats), QStringLiteral("whiskermode values"));
        ci.Set(box + QStringLiteral("/calculate"), false);
        QCOMPARE(shown(box, stats),
                 QStringLiteral("boxmin whiskermin boxmax whiskermax mean median"));

        const QString fn = QStringLiteral("/page1/scene3d1/graph3d1/function3d1");
        w.selectWidget(fn, QStringLiteral("new"));
        QCOMPARE(shown(fn, "fnx fny fnz"), QStringLiteral("fnx fny fnz"));
        ci.Set(fn + QStringLiteral("/mode"), QStringLiteral("z=fn(x,y)"));
        QCOMPARE(shown(fn, "fnx fny fnz"), QStringLiteral("fnz"));
        ci.Set(fn + QStringLiteral("/mode"), QStringLiteral("x,z=fns(y)"));
        QCOMPARE(shown(fn, "fnx fny fnz"), QStringLiteral("fnx fnz"));
    }

    void dockSizesKept() {
        MainWindow w;
        w.resize(1200, 900);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* tree = w.findChild<QDockWidget*>(QStringLiteral("EditingDock"));
        auto* props = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
        auto* fmt = w.findChild<QDockWidget*>(QStringLiteral("FormattingDock"));
        QVERIFY(tree && props && fmt);
        w.resizeDocks({tree, props}, {150, 420}, Qt::Vertical);
        w.resizeDocks({props}, {380}, Qt::Horizontal);
        QTest::qWait(50);
        const auto sizes = [&] {
            return QList<QSize>{tree->size(), props->size(), fmt->size()};
        };
        const QList<QSize> before = sizes();
        QCOMPARE(before[1].height() > before[0].height(), true);

        QAction* edit = w.findChild<QAction*>(QStringLiteral("DataEdit"));
        edit->trigger();
        QTest::qWait(50);
        QVERIFY(props->isHidden());
        w.setMode(MainWindow::Mode::Plot);
        QTest::qWait(50);
        QVERIFY(!props->isHidden());
        QCOMPARE(sizes(), before);

        QVERIFY(w.openFile(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"), false));
        QTest::qWait(50);
        QCOMPARE(w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock")), props);
        QCOMPARE(w.findChildren<QDockWidget*>(QStringLiteral("PropertiesDock")).size(), 1);
        QCOMPARE(sizes(), before);
    }

    // The panes as in Veusz: the widgets' icons in the tree; no blank
    // strip left of a group's tab; names never drawn over the types when
    // the tree is narrow (it scrolls sideways instead)
    void paneDetails() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(QStringLiteral(FEUSZ_GOLDEN_DIR "/coloredpoints.vsz"), false));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = qobject_cast<feusz::app::WidgetTreeModel*>(tree->model());
        QVERIFY(model);
        const QModelIndex xy = model->indexForPath(QStringLiteral("/page1/graph1/xy1"));
        QVERIFY(xy.isValid());
        QVERIFY(!model->data(xy, Qt::DecorationRole).value<QIcon>().isNull());
        // (Veusz #401) a check box shows or hides the widget, undoably
        QCOMPARE(model->data(xy, Qt::CheckStateRole).value<Qt::CheckState>(), Qt::Checked);
        QVERIFY(model->flags(xy) & Qt::ItemIsUserCheckable);
        QVERIFY(!(model->flags(model->index(0, 0)) & Qt::ItemIsUserCheckable));
        QVERIFY(model->setData(xy, Qt::Unchecked, Qt::CheckStateRole));
        QCOMPARE(feusz::CommandInterface(*w.document())
                     .Get(QStringLiteral("/page1/graph1/xy1/hide"))
                     .toBool(),
                 true);
        w.findChild<QAction*>(QStringLiteral("EditUndo"))->trigger();
        QCOMPARE(model->data(model->indexForPath(QStringLiteral("/page1/graph1/xy1")),
                             Qt::CheckStateRole)
                     .value<Qt::CheckState>(),
                 Qt::Checked);
        QVERIFY(!tree->header()->stretchLastSection());
        // (Veusz #430) the names' width dragged by the user is kept
        QCOMPARE(tree->header()->sectionResizeMode(0), QHeaderView::Interactive);
        QVERIFY(tree->columnWidth(0) >= tree->header()->minimumSectionSize());
        const int dragged = tree->columnWidth(0) + 77;
        tree->header()->resizeSection(0, dragged);
        w.findChild<QAction*>(QStringLiteral("EditRedo"))->trigger();
        QCOMPARE(tree->columnWidth(0), dragged);
        // (xy1 is three levels down)
        QVERIFY(tree->header()->minimumSectionSize() > tree->indentation() * 3);
        // (Feusz) a shallow indent; scrolling to a row leaves the tree's
        // sideways position, so its top levels stay in sight
        QVERIFY(tree->indentation() < tree->fontMetrics().height());
        tree->header()->resizeSection(0, tree->viewport()->width() * 3);
        QVERIFY(tree->horizontalScrollBar()->maximum() > 0);
        tree->horizontalScrollBar()->setValue(0);
        tree->scrollTo(model->indexForPath(QStringLiteral("/page1/graph1/xy1")));
        QCOMPARE(tree->horizontalScrollBar()->value(), 0);
        tree->header()->resizeSection(0, dragged);

        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        auto* fmt = w.findChild<feusz::app::FormattingTabs*>();
        QVERIFY(fmt && fmt->count() > 1);
        fmt->setCurrentIndex(1);
        QVERIFY(fmt->currentEditor());
        QVERIFY(!fmt->currentEditor()->rootIsDecorated());
    }

    // CODE_REVIEW §1 (document teardown): every widget made for a document
    // goes when another document is opened. Whatever the window made
    // after it was built, and still holds after the switch, was left
    // bound to the old document: a dialog or dock not made through the
    // window's DocumentSession.
    void noWidgetOutlivesItsDocument() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const QList<QWidget*> built = w.findChildren<QWidget*>();
        const QSet<QWidget*> chrome(built.begin(), built.end());

        // every tool bound to the document, opened
        w.showTutorial(); // (in this window: it has no document yet)
        w.showImportDialog();
        w.showDataCreateDialog();
        w.showDataCreate2DDialog();
        w.showHistogramDialog();
        w.showFilterDialog();
        w.showReloadDialog();
        w.showDataEditor();
#ifdef FEUSZ_WITH_PYTHON
        for (const auto& info : feusz::app::PluginDialog::plugins())
            if (info.hasParameters && !info.fields.empty()) {
                w.showPluginDialog(info.name);
                QVERIFY(!w.findChildren<feusz::app::PluginDialog*>().isEmpty());
                break;
            }
#endif
        for (const char* name : {"DataCapture", "ViewFullScreen"}) {
            auto* a = w.findChild<QAction*>(QLatin1String(name));
            QVERIFY2(a, name);
            a->trigger();
        }
        for (QAction* a : w.findChildren<QAction*>())
            if (a->text() == QStringLiteral("Custom definitions…") ||
                a->text() == QStringLiteral("Default styles…") ||
                a->text() == QStringLiteral("&Export..."))
                a->trigger();
        for (const auto* type : {"ImportDialog", "DataCreateDialog", "DataCreate2DDialog",
                                 "HistoDataDialog", "FilterDialog", "ReloadDialog", "CaptureDialog",
                                 "FullScreenView", "CustomDialog", "StylesheetDialog",
                                 "ExportDialog", "TutorialDock"}) {
            bool open = false;
            for (QWidget* c : w.findChildren<QWidget*>())
                open = open || QByteArray(c->metaObject()->className()).endsWith(type);
            QVERIFY2(open, type);
        }
        std::vector<QPointer<QWidget>> before;
        for (QWidget* c : w.findChildren<QWidget*>())
            before.emplace_back(c);

        QVERIFY(w.openFile(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"), false));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        // (only the outermost of what is left: its children go with it)
        QStringList outer;
        for (const QPointer<QWidget>& c : before)
            if (c && !chrome.contains(c.data()) &&
                !qobject_cast<QToolBar*>(c->parentWidget()) && // (made again for each mode)
                (c->parentWidget() == &w || chrome.contains(c->parentWidget())))
                outer << QStringLiteral("%1 \"%2\"").arg(QLatin1String(c->metaObject()->className()),
                                                         c->objectName());
        QVERIFY2(outer.isEmpty(), qPrintable(outer.join(QStringLiteral(", "))));
    }

    // CODE_REVIEW §2 (cancelling in the GUI): export, printing and a fit
    // run on a worker with a progress dialog; its Cancel stops them soon,
    // and nothing is written or changed
    void cancelBackgroundWork() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("Feusz was built without Python");
#else
        // about 20 s of evaluation, as thousands of Python calls, so a
        // cancel is seen within a fraction of a second
        const QString slowBody =
            QStringLiteral("sum(__import__('time').sleep(0.001) or 0 for i in range(20000)) + v");
        // the progress dialog of the work, cancelled once shown for a while
        const auto cancelSoon = [](QTimer& timer, bool& cancelled) {
            cancelled = false;
            auto since = std::make_shared<QElapsedTimer>();
            QObject::connect(&timer, &QTimer::timeout, [since, &cancelled] {
                for (QWidget* widget : QApplication::allWidgets()) {
                    auto* progress = qobject_cast<QProgressDialog*>(widget);
                    if (!progress || cancelled)
                        continue;
                    if (!since->isValid())
                        since->start();
                    else if (since->elapsed() > 800) {
                        // (its Cancel button, as a user would: cancel()
                        // itself does not emit canceled())
                        if (auto* button = progress->findChild<QPushButton*>()) {
                            button->click();
                            cancelled = true;
                        }
                    }
                }
            });
            timer.start(50);
        };
        constexpr qint64 soon = 8000; // ms: well before the work would end

        // export and printing: page 2 is slow, page 1 (the one shown) is not.
        // (A function plot: evaluated only when its page is drawn, where a
        // dataset expression is evaluated by the Data pane at once.)
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("slow(v)"), slowBody);
        // (after the new document's own page)
        QCOMPARE(int(doc.root()->children().size()), 1);
        ci.To(QStringLiteral("/"));
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("function"));
        ci.Set(QStringLiteral("function1/function"), QStringLiteral("slow(x)"));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        {
            QTimer timer;
            bool cancelled = false;
            cancelSoon(timer, cancelled);
            QPdfWriter pdf(tmp.filePath(QStringLiteral("printed.pdf")));
            QElapsedTimer t;
            t.start();
            QCOMPARE(w.printPages(pdf, {1}), QStringLiteral("Printing cancelled"));
            QVERIFY(cancelled);
            QVERIFY2(t.elapsed() < soon, qPrintable(QString::number(t.elapsed())));
        }
        {
            // (the dialog keeps its choices in the preferences: put back
            // for the tests after this one)
            feusz::Preferences& prefs = feusz::Preferences::instance();
            QVariantMap kept;
            for (const char* key :
                 {"export_multipage", "export_format", "export_page", "export_overwrite",
                  "export_antialias", "export_embed_document", "export_quality",
                  "export_background", "export_DPI", "dirname_export"})
                kept.insert(QLatin1String(key), prefs.value(QLatin1String(key)));
            const auto restore = qScopeGuard([&] {
                for (auto it = kept.cbegin(); it != kept.cend(); ++it)
                    prefs.setValue(it.key(), it.value());
            });
            w.findChild<QAction*>(QStringLiteral("FileExport"))->trigger();
            auto* d = w.findChild<feusz::app::ExportDialog*>();
            QVERIFY(d);
            const QString out = tmp.filePath(QStringLiteral("exported.pdf"));
            d->findChild<QLineEdit*>(QStringLiteral("FileName"))->setText(out);
            d->findChild<QAbstractButton*>(QStringLiteral("PagePages"))->click();
            d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("2"));
            QTimer timer;
            bool cancelled = false;
            cancelSoon(timer, cancelled);
            QElapsedTimer t;
            t.start();
            QVERIFY(!d->exportPages());
            QVERIFY(cancelled);
            QVERIFY2(t.elapsed() < soon, qPrintable(QString::number(t.elapsed())));
            QCOMPARE(d->status(), QStringLiteral("Export cancelled"));
            QVERIFY(!QFileInfo::exists(out));
            // Page 1 commits before cancellation interrupts the slow second page.
            timer.stop();
            auto* multi = d->findChild<QAbstractButton*>(QStringLiteral("MultiPage"));
            if (multi->isChecked())
                multi->click();
            d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("1,2"));
            d->findChild<QLineEdit*>(QStringLiteral("FileName"))
                ->setText(tmp.filePath(QStringLiteral("partial-%PAGE%.pdf")));
            QTimer second;
            cancelSoon(second, cancelled);
            QVERIFY(!d->exportPages());
            QVERIFY(cancelled);
            QCOMPARE(d->status(), QStringLiteral("Export stopped after writing 1 file(s)"));
            QVERIFY(QFileInfo::exists(tmp.filePath(QStringLiteral("partial-1.pdf"))));
            QVERIFY(!QFileInfo::exists(tmp.filePath(QStringLiteral("partial-2.pdf"))));
            d->close();
        }

        // a fit (from the property editor)
        QString error;
        QVERIFY2(feusz::python::initialize(&error), qPrintable(error));
        feusz::python::installExpressionEvaluator();
        feusz::render::registerWidgetActions();
        feusz::Document fitDoc;
        fitDoc.setTrusted(true);
        feusz::CommandInterface fci(fitDoc);
        fci.SetData(QStringLiteral("x"), QVariantList{0, 1, 2, 3, 4});
        fci.SetData(QStringLiteral("y"), QVariantList{1, 3, 5, 7, 9});
        fci.AddCustom(QStringLiteral("definition"), QStringLiteral("slow(v)"), slowBody);
        fci.To(fci.Add(QStringLiteral("page")));
        fci.To(fci.Add(QStringLiteral("graph")));
        fci.Add(QStringLiteral("fit"));
        fci.Set(QStringLiteral("fit1/function"), QStringLiteral("slow(a) + b*x"));
        fci.Set(QStringLiteral("fit1/fitter"), QStringLiteral("lm"));
        const int steps = int(fitDoc.undoDescriptions().size());
        PropertyEditor editor(&fitDoc, PropertyEditor::Mode::Properties);
        editor.setWidgetPath(QStringLiteral("/page1/graph1/fit1"));
        QPushButton* fit = nullptr;
        for (QPushButton* b : editor.findChildren<QPushButton*>())
            if (b->text() == QStringLiteral("Fit function"))
                fit = b;
        QVERIFY(fit);
        QStringList messages;
        connect(&editor, &PropertyEditor::errorMessage,
                [&](const QString& message) { messages << message; });
        QTimer timer;
        bool cancelled = false;
        cancelSoon(timer, cancelled);
        QElapsedTimer t;
        t.start();
        fit->click(); // (the fit starts once the click has been handled)
        QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty() ||
                                     int(fitDoc.undoDescriptions().size()) != steps,
                                 30000);
        QVERIFY(cancelled);
        QVERIFY2(t.elapsed() < soon, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(messages, QStringList{QStringLiteral("Cancelled: nothing changed")});
        QCOMPARE(int(fitDoc.undoDescriptions().size()), steps);
#endif
    }

    // review 9eb892f #12: the fit's button fits on a worker, from a copy of
    // the document, and sets the results as one step
    void fitButton() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("Feusz was built without Python");
#else
        QString error;
        QVERIFY2(feusz::python::initialize(&error), qPrintable(error));
        feusz::python::installExpressionEvaluator();
        feusz::render::registerWidgetActions(); // (as the application does)
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{0, 1, 2, 3, 4});
        ci.SetData(QStringLiteral("y"), QVariantList{1, 3, 5, 7, 9});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("fit"));
        ci.Set(QStringLiteral("fit1/function"), QStringLiteral("a + b*x"));
        ci.Set(QStringLiteral("fit1/fitter"), QStringLiteral("lm"));
        const int steps = int(doc.undoDescriptions().size());
        PropertyEditor editor(&doc, PropertyEditor::Mode::Properties);
        editor.setWidgetPath(QStringLiteral("/page1/graph1/fit1"));
        QPushButton* fit = nullptr;
        for (QPushButton* b : editor.findChildren<QPushButton*>())
            if (b->text() == QStringLiteral("Fit function"))
                fit = b;
        QVERIFY(fit);
        QStringList errors;
        connect(&editor, &PropertyEditor::errorMessage, [&](const QString& e) { errors << e; });
        fit->click();
        QTRY_VERIFY_WITH_TIMEOUT(int(doc.undoDescriptions().size()) == steps + 1 ||
                                     !errors.isEmpty(),
                                 10000);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QLatin1Char('\n'))));
        QCOMPARE(doc.undoDescription(), QStringLiteral("fit"));
        const QVariantMap values =
            doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/fit1/values"))
                ->value()
                .toMap();
        // (to the fitter's tolerance)
        QVERIFY(std::abs(values.value(QStringLiteral("a")).toDouble() - 1) < 1e-3);
        QVERIFY(std::abs(values.value(QStringLiteral("b")).toDouble() - 2) < 1e-3);
        doc.undo();
        QCOMPARE(int(doc.undoDescriptions().size()), steps);
#endif
    }

    // the editor of a setting (by its path) in either property editor
    // the property editors, those of all the formatting tabs made (the
    // tab shown stays)
    static QList<PropertyEditor*> allEditors(QWidget& w) {
        if (auto* tabs = w.findChild<feusz::app::FormattingTabs*>()) {
            const int shown = tabs->currentIndex();
            for (const QString& g : tabs->groups())
                tabs->showGroup(g);
            tabs->setCurrentIndex(shown);
        }
        return w.findChildren<PropertyEditor*>();
    }

    static QWidget* editorOf(MainWindow& w, const QString& path) {
        for (PropertyEditor* e : allEditors(w))
            for (QTreeWidgetItemIterator it(e); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() == path)
                    return feusz::app::PropertyEditor::valueEditor(e->itemWidget(*it, 1));
        return nullptr;
    }

    static QStringList comboItems(const QComboBox* c) {
        QStringList out;
        for (int i = 0; i < c->count(); ++i)
            out << c->itemText(i);
        return out;
    }

    // Veusz #758: datasets chosen for several widgets, in turn; ((Feusz,
    // dataset hierarchy) each named in its widget's data scope)
    void datasetsInTurn() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        ci.SetData(QStringLiteral("b"), QVariantList{2.0});
        ci.SetData(QStringLiteral("run/b"), QVariantList{3.0});
        ci.To(QStringLiteral("/page1/graph1"));
        for (int i = 0; i < 3; ++i)
            ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("/page1/graph1/xy3/dataScope"), QStringLiteral("run"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("add"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy3"), QStringLiteral("add"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        auto* picker = qobject_cast<feusz::app::DatasetPicker*>(
            editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        QVERIFY(picker);
        picker->showPopup();
        QVERIFY(picker->applyButton()->isVisible());
        QTreeWidget* tree = picker->tree();
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            (*it)->setSelected((*it)->text(0) == QLatin1String("a") ||
                               ((*it)->text(0) == QLatin1String("b") && !(*it)->parent()));
        picker->applyButton()->click();
        const auto get = [&](const char* p) { return ci.Get(QLatin1String(p)).toString(); };
        QTRY_COMPARE(get("/page1/graph1/xy1/yData"), QStringLiteral("a"));
        QCOMPARE(get("/page1/graph1/xy2/yData"), QStringLiteral("b"));
        // (the third: the first again, outside its scope)
        QCOMPARE(get("/page1/graph1/xy3/yData"), QStringLiteral("/a"));
        doc.undo();
        QCOMPARE(get("/page1/graph1/xy1/yData"), QStringLiteral("y"));
        QCOMPARE(get("/page1/graph1/xy3/yData"), QStringLiteral("y"));
        // one widget: no Apply
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        auto* one = qobject_cast<feusz::app::DatasetPicker*>(
            editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        one->showPopup();
        QVERIFY(!one->applyButton()->isVisible());
        one->hidePopup();
    }

    // (Feusz, colour design §2) bindings from the user interface: made from
    // a setting of several widgets; its targets shown with their values,
    // sorted; a bound setting greyed, with Go to binding and Unbind; a text
    // dataset of dataset names from the data browser
    void bindingsInterface() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        ci.SetData(QStringLiteral("b"), QVariantList{2.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        const auto get = [&](const char* p) { return ci.Get(QLatin1String(p)); };

        // the names of a and b as a text dataset
        auto* browser = w.findChild<DataBrowser*>();
        browser->select({QStringLiteral("a"), QStringLiteral("b")});
        std::unique_ptr<QMenu> dataMenu(browser->createContextMenu());
        dataMenu->findChild<QAction*>(QStringLiteral("DataNamesDataset"))->trigger();
        const auto* names =
            dynamic_cast<const feusz::DatasetText*>(doc.dataset(QStringLiteral("names")).get());
        QVERIFY(names);
        QCOMPARE(names->data(), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));

        // bound from the menu of xy1's yData with xy2 chosen too
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("add"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        PropertyEditor* props = nullptr;
        for (PropertyEditor* e : w.findChildren<PropertyEditor*>())
            if (!w.findChild<feusz::app::FormattingTabs*>()->isAncestorOf(e))
                props = e;
        std::unique_ptr<QMenu> menu(props->settingMenu(QStringLiteral("/page1/graph1/xy1/yData")));
        menu->findChild<QAction*>(QStringLiteral("BindSetting"))->trigger();
        const feusz::Widget* b = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding1"));
        QVERIFY(b);
        QCOMPARE(feusz::binding::targetPaths(*b),
                 (QStringList{QStringLiteral("../xy1/yData"), QStringLiteral("../xy2/yData")}));
        // (the binding chosen, to give it its values)
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/binding1/values")));
        ci.Set(QStringLiteral("/page1/graph1/binding1/values"), QStringLiteral("names"));
        QCOMPARE(get("/page1/graph1/xy1/yData").toString(), QStringLiteral("a"));
        QCOMPARE(get("/page1/graph1/xy2/yData").toString(), QStringLiteral("b"));
        // (how Values reads, beside it)
        QTRY_VERIFY(w.findChild<QLabel*>(QStringLiteral("ValuesReading")) &&
                    w.findChild<QLabel*>(QStringLiteral("ValuesReading"))->text() ==
                        QStringLiteral("dataset: 2 value(s)"));
        // the targets with their values now
        QTRY_COMPARE(w.findChildren<QLabel*>(QStringLiteral("TargetValue")).size(), 2);
        QStringList now;
        for (QLabel* l : w.findChildren<QLabel*>(QStringLiteral("TargetValue")))
            now << l->text();
        now.sort();
        QCOMPARE(now, (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        // sorted in tree order
        ci.Set(QStringLiteral("/page1/graph1/binding1/targets"),
               QVariant::fromValue(feusz::PyTuple{{QStringLiteral("../xy2/yData"),
                                                   QStringLiteral("../xy1/yData")}}));
        QCOMPARE(get("/page1/graph1/xy2/yData").toString(), QStringLiteral("a"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/binding1/values")));
        menu.reset(props->settingMenu(QStringLiteral("/page1/graph1/binding1/targets")));
        menu->findChild<QAction*>(QStringLiteral("SortTargets"))->trigger();
        QCOMPARE(feusz::binding::targetPaths(*b).front(), QStringLiteral("../xy1/yData"));
        QCOMPARE(get("/page1/graph1/xy1/yData").toString(), QStringLiteral("a"));
        // (Feusz) dragged to another place: a drop between the rows
        const QString targets = QStringLiteral("/page1/graph1/binding1/targets");
        const auto dragRow = [&](int row, bool atEnd, bool escape = false, bool outside = false) {
            QWidget* cell = nullptr;
            QTRY_VERIFY((cell = editorOf(w, targets)) &&
                        cell->findChildren<QLabel*>(QStringLiteral("ListDrag")).size() == 2);
            QVERIFY(cell->objectName() == QLatin1String("ListCell") ||
                    (cell = cell->findChild<QWidget*>(QStringLiteral("ListCell"))));
            auto* handle = cell->findChildren<QLabel*>(QStringLiteral("ListDrag"))[row];
            QVERIFY(handle->isVisible());
            const QPoint dest(outside ? -10 : 5, atEnd ? cell->height() - 1 : 0);
            const QPoint end = handle->mapFrom(cell, dest);
            QTest::mousePress(handle, Qt::LeftButton);
            QMouseEvent move(QEvent::MouseMove, end, handle->mapToGlobal(end),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(handle, &move);
            QCOMPARE(handle->cursor().shape(), Qt::ClosedHandCursor);
            if (escape)
                QTest::keyClick(handle, Qt::Key_Escape);
            QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, end);
        };
        dragRow(0, true, true);
        QCOMPARE(feusz::binding::targetPaths(*b).front(), QStringLiteral("../xy1/yData"));
        dragRow(0, true, false, true);
        QCOMPARE(feusz::binding::targetPaths(*b).front(), QStringLiteral("../xy1/yData"));
        dragRow(0, true);
        QTRY_COMPARE(feusz::binding::targetPaths(*b),
                     (QStringList{QStringLiteral("../xy2/yData"), QStringLiteral("../xy1/yData")}));
        QCOMPARE(get("/page1/graph1/xy2/yData").toString(), QStringLiteral("a"));
        dragRow(1, false);
        QTRY_COMPARE(feusz::binding::targetPaths(*b).front(), QStringLiteral("../xy1/yData"));
        QCOMPARE(get("/page1/graph1/xy1/yData").toString(), QStringLiteral("a"));

        // (Feusz) Properties and Formatting as tabs: a binding, with no
        // formatting, shows Properties; the next widget Formatting again
        auto dock = [&](const char* n) {
            return w.findChild<QDockWidget*>(QLatin1String(n), Qt::FindDirectChildrenOnly);
        };
        w.tabifyDockWidget(dock("PropertiesDock"), dock("FormattingDock"));
        // (the tab in front: the one seen)
        const auto front = [&](const char* n) {
            return dock(n)->isVisible() && !dock(n)->visibleRegion().isEmpty();
        };
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        dock("FormattingDock")->raise();
        QTRY_VERIFY(front("FormattingDock") && !front("PropertiesDock"));
        w.selectWidget(QStringLiteral("/page1/graph1/binding1"), QStringLiteral("new"));
        QTRY_VERIFY(front("PropertiesDock") && !front("FormattingDock"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("new"));
        QTRY_VERIFY(front("FormattingDock") && !front("PropertiesDock"));
        // (Properties chosen by the user meanwhile: it stays)
        w.selectWidget(QStringLiteral("/page1/graph1/binding1"), QStringLiteral("new"));
        QTRY_VERIFY(front("PropertiesDock") && !front("FormattingDock"));
        QTest::qWait(50);
        dock("FormattingDock")->raise();
        QTRY_VERIFY(front("FormattingDock") && !front("PropertiesDock"));
        dock("PropertiesDock")->raise();
        QTRY_VERIFY(front("PropertiesDock") && !front("FormattingDock"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        QTest::qWait(50);
        QVERIFY(front("PropertiesDock") && !front("FormattingDock"));
        w.selectWidget(QStringLiteral("/page1/graph1/binding1"), QStringLiteral("new"));
        QTRY_VERIFY(editorOf(w, targets));

        // a bound setting: greyed; Go to binding; Unbind keeps its value
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        QVERIFY(!editorOf(w, QStringLiteral("/page1/graph1/xy1/yData"))->isEnabled());
        menu.reset(props->settingMenu(QStringLiteral("/page1/graph1/xy1/yData")));
        QVERIFY(!menu->findChild<QAction*>(QStringLiteral("BindSetting")));
        menu->findChild<QAction*>(QStringLiteral("GoToBinding"))->trigger();
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/binding1/values")));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")));
        menu.reset(props->settingMenu(QStringLiteral("/page1/graph1/xy1/yData")));
        menu->findChild<QAction*>(QStringLiteral("Unbind"))->trigger();
        QCOMPARE(feusz::binding::targetPaths(*b), QStringList{QStringLiteral("../xy2/yData")});
        QCOMPARE(get("/page1/graph1/xy1/yData").toString(), QStringLiteral("a"));
        QCOMPARE(get("/page1/graph1/xy2/yData").toString(), QStringLiteral("a"));
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/xy1/yData")) &&
                    editorOf(w, QStringLiteral("/page1/graph1/xy1/yData"))->isEnabled());
    }

    // (Feusz, dataset hierarchy H5) the data browser exports datasets, or
    // a folder, as HDF5 with the folders as groups
    void dataExportHdf5() {
        if (!feusz::hdf5Supported())
            QSKIP("no HDF5");
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run1/x"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("run1/sub/y"), QVariantList{3.0});
        ci.SetData(QStringLiteral("t"), QVariantList{4.0});
        DataBrowser browser(&doc);
        browser.setGrouping(QStringLiteral("folder"));
        browser.select({QStringLiteral("t")});
        std::unique_ptr<QMenu> menu(browser.createContextMenu());
        QVERIFY(menu->findChild<QAction*>(QStringLiteral("DataExportHdf5")));
        QTemporaryDir tmp;
        const QString fn = tmp.filePath(QStringLiteral("run1.h5"));
        QVERIFY(browser.exportHdf5({QStringLiteral("run1/x"), QStringLiteral("run1/sub/y")}, fn));
        feusz::Document back;
        const auto r = feusz::loadCommandScript(
            back, QStringLiteral("ImportFileHDF5('run1.h5', ['/'], groupfolders=True)\n"),
            tmp.path());
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(back.dataset(QStringLiteral("run1/sub/y")));
        QVERIFY(back.dataset(QStringLiteral("run1/x")));
        QVERIFY(!back.dataset(QStringLiteral("t")));
    }

    // (Feusz, dataset hierarchy H5) Clone for folders: a clone for each
    // folder, its data scope set; Clone for datasets writes the names as
    // the clone's scope reads them
    void cloneForFolders() {
        MainWindow w;
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        for (const char* n : {"run1/x", "run1/y", "run2/x", "run2/y", "run3/x", "run3/y",
                              "run1/y2"})
            ci.SetData(QLatin1String(n), QVariantList{1.0, 2.0});
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}});
        ci.Set(QStringLiteral("/page1/g/dataScope"), QStringLiteral("run1"));
        ci.To(QStringLiteral("/page1/g"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("p")},
                                      {QStringLiteral("xData"), QStringLiteral("x")},
                                      {QStringLiteral("yData"), QStringLiteral("y")}});
        // (the plugins run directly: a problem fails the test, rather
        // than waiting in a message box)
        const auto run = [&](const QString& plugin, const QVariantMap& fields) {
            QVariantMap f = fields;
            f.insert(QStringLiteral("currentwidget"), QStringLiteral("/"));
            try {
                feusz::expressionEvaluator()->toolsPlugin(doc, plugin, f);
            } catch (const feusz::Error& e) {
                return e.message();
            }
            return QStringLiteral("Done");
        };
        QCOMPARE(run(QStringLiteral("Clone widgets for folders"),
                     {{QStringLiteral("widget"), QStringLiteral("/page1/g")},
                      {QStringLiteral("folders"), QVariantList{QStringLiteral("run[23]")}}}),
                 QStringLiteral("Done"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g run2/dataScope")).toString(),
                 QStringLiteral("/run2"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g run3/dataScope")).toString(),
                 QStringLiteral("/run3"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g run3/p/xData")).toString(), QStringLiteral("x"));
        doc.undo();
        QCOMPARE(ci.GetChildren(QStringLiteral("/page1")).size(), 2); // (graph1, g)

        // datasets picked from the top level, written in the scope
        QCOMPARE(run(QStringLiteral("Clone widgets for datasets"),
                     {{QStringLiteral("widget"), QStringLiteral("/page1/g/p")},
                      {QStringLiteral("ds1"), QStringLiteral("run1/y")},
                      {QStringLiteral("ds1repl"), QVariantList{QStringLiteral("run1/y2"),
                                                               QStringLiteral("run2/y")}}}),
                 QStringLiteral("Done"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p run1_y2/yData")).toString(),
                 QStringLiteral("y2"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p run2_y/yData")).toString(),
                 QStringLiteral("/run2/y"));
    }

    // (Feusz, dataset hierarchy H4) the data browser marks the selected
    // widget's data scope, and sets it from a folder's menu
    void dataScopeFromBrowser() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("run1/a"), QVariantList{1});
        ci.SetData(QStringLiteral("run2/a"), QVariantList{2});
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("p")},
                                        {QStringLiteral("autoadd"), false}});
        ci.To(QStringLiteral("p"));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")},
                                         {QStringLiteral("autoadd"), false}});
        ci.Set(QStringLiteral("/p/g/dataScope"), QStringLiteral("run1"));
        auto* browser = w.findChild<DataBrowser*>();
        browser->setGrouping(QStringLiteral("folder"));
        w.selectWidget(QStringLiteral("/p/g"), QStringLiteral("new"));
        QTRY_COMPARE(browser->selectedScope(), QStringLiteral("run1"));
        auto folderItem = [&](const QString& f) -> QTreeWidgetItem* {
            for (QTreeWidgetItemIterator it(browser->view()); *it; ++it)
                if ((*it)->toolTip(0).startsWith(f) && (*it)->text(0) == f)
                    return *it;
            return nullptr;
        };
        QVERIFY(folderItem(QStringLiteral("run1")));
        QVERIFY(folderItem(QStringLiteral("run1"))->font(0).bold());
        QVERIFY(!folderItem(QStringLiteral("run2"))->font(0).bold());
        // from the folder's menu
        browser->view()->clearSelection();
        folderItem(QStringLiteral("run2"))->setSelected(true);
        std::unique_ptr<QMenu> menu(browser->createContextMenu());
        QAction* use = menu->findChild<QAction*>(QStringLiteral("FolderUseAsScope"));
        QVERIFY(use && use->isEnabled());
        use->trigger();
        QCOMPARE(ci.Get(QStringLiteral("/p/g/dataScope")).toString(), QStringLiteral("run2"));
        QTRY_VERIFY(folderItem(QStringLiteral("run2")) &&
                    folderItem(QStringLiteral("run2"))->font(0).bold());
        w.document()->undo();
        QCOMPARE(ci.Get(QStringLiteral("/p/g/dataScope")).toString(), QStringLiteral("run1"));
    }

    // (Feusz, dataset hierarchy H4) DatasetPicker: its tree from the data
    // scope; the whole document's datasets named from the top level;
    // folders for a data scope; back-quoted names for expressions;
    // completion through folders
    void datasetPicker() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run1/a"), QVariantList{1});
        ci.SetData(QStringLiteral("run1/sub/b"), QVariantList{2});
        ci.SetData(QStringLiteral("run2/a"), QVariantList{3});
        ci.SetData(QStringLiteral("c"), QVariantList{4});
        ci.SetDataText(QStringLiteral("run1/t"), QVariantList{QStringLiteral("x")});
        using feusz::app::DatasetPicker;
        auto leaves = [](QTreeWidget* tree) {
            QStringList out;
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if (const QString v = DatasetPicker::itemValue(*it); !v.isEmpty())
                    out << v;
            return out;
        };
        QWidget host;
        host.show();
        auto* p = new DatasetPicker(&doc, &host);
        p->setScope(QStringLiteral("run1"));
        p->setFilter([](const feusz::Dataset& ds) {
            return ds.dataType() == QLatin1String("numeric");
        });
        QCOMPARE(p->names(), (QStringList{QStringLiteral("a"), QStringLiteral("sub/b")}));
        p->addItems(p->names());
        p->showPopup();
        QCOMPARE(p->findChild<QLabel*>(QStringLiteral("PickerScope"))->text(),
                 QStringLiteral("run1/"));
        QCOMPARE(leaves(p->tree()), (QStringList{QStringLiteral("sub/b"), QStringLiteral("a")}));
        QVERIFY(p->wholeDocument()->isVisible());
        // the whole document: outside the scope from the top level
        p->wholeDocument()->setChecked(true);
        QStringList all = leaves(p->tree());
        all.sort();
        QCOMPARE(all, (QStringList{QStringLiteral("/c"), QStringLiteral("/run2/a"),
                                   QStringLiteral("a"), QStringLiteral("sub/b")}));
        QSignalSpy activated(p, &QComboBox::activated);
        QTreeWidgetItem* run2a = nullptr;
        for (QTreeWidgetItemIterator it(p->tree()); *it; ++it)
            if (DatasetPicker::itemValue(*it) == QLatin1String("/run2/a"))
                run2a = *it;
        emit p->tree()->itemClicked(run2a, 0);
        QCOMPARE(p->currentText(), QStringLiteral("/run2/a"));
        QCOMPARE(activated.size(), 1);
        // completion through the folders
        p->updateCompleter();
        auto* words = qobject_cast<QStringListModel*>(p->completer()->model());
        QVERIFY(words);
        QVERIFY(words->stringList().contains(QStringLiteral("sub/")));
        QVERIFY(words->stringList().contains(QStringLiteral("/run2/a")));

        // folders, from the parent's scope
        auto* f = new DatasetPicker(&doc, &host);
        f->setMode(DatasetPicker::Mode::Folders);
        f->setScope(QStringLiteral("run1"));
        QCOMPARE(f->names(), (QStringList{QString(), QStringLiteral(".."), QStringLiteral("/"),
                                          QStringLiteral("/run1"), QStringLiteral("sub"),
                                          QStringLiteral("/run2")}));
        f->showPopup();
        QCOMPARE(leaves(f->tree()), (QStringList{QStringLiteral(".."), QStringLiteral("/"),
                                                 QStringLiteral("sub")}));
        f->hidePopup();

        // for expressions: back-quoted
        auto* e = new DatasetPicker(&doc, &host);
        e->setForExpressions(true);
        e->pick(QStringLiteral("run1/a"));
        QCOMPARE(e->currentText(), QStringLiteral("`run1/a`"));
        e->pick(QStringLiteral("c"));
        QCOMPARE(e->currentText(), QStringLiteral("c"));
    }

    // (Feusz, dataset hierarchy H3) a graph's data scope narrows the
    // datasets its plotters offer, named in it; a name not found in it is
    // marked; the scope's own editor offers the folders
    void dataScopeEditors() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("scopes.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('run1/a', [1.0, 2.0])\nSetData('run1/b', [3.0, 4.0])\n"
                    "SetData('c', [5.0, 6.0])\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Set('dataScope', 'run1')\n"
                    "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                    "Set('xData', 'a')\nSet('yData', 'c')\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        const QModelIndex graph = model->index(0, 0, model->index(0, 0, model->index(0, 0)));
        tree->setCurrentIndex(model->index(0, 0, graph));
        QCOMPARE(tree->currentIndex().data().toString(), QStringLiteral("xy1"));
        const QString xy = QStringLiteral("/page1/graph1/xy1/");
        auto* xData = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("xData")));
        QVERIFY(xData);
        QCOMPARE(comboItems(xData), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        QVERIFY(!xData->findChild<QAction*>(QStringLiteral("DatasetMissing")));
        // (c is at the top level: not in run1)
        auto* yData = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("yData")));
        QAction* missing = yData->findChild<QAction*>(QStringLiteral("DatasetMissing"));
        QVERIFY(missing);
        QCOMPARE(missing->toolTip(), QStringLiteral("Not found: run1/c"));
        // its own scope: inherited
        auto* scope = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("dataScope")));
        QVERIFY(scope);
        QCOMPARE(scope->lineEdit()->placeholderText(), QStringLiteral("(inherited: run1)"));
        QVERIFY(comboItems(scope).contains(QStringLiteral("..")));

        // the graph's: the folders; the top level offers them all
        tree->setCurrentIndex(graph);
        auto* graphScope = qobject_cast<QComboBox*>(
            editorOf(w, QStringLiteral("/page1/graph1/dataScope")));
        QVERIFY(graphScope);
        QCOMPARE(graphScope->currentText(), QStringLiteral("run1"));
        QVERIFY(comboItems(graphScope).contains(QStringLiteral("run1")));
        QCOMPARE(graphScope->lineEdit()->placeholderText(),
                 QStringLiteral("(inherited: top level)"));
        // a folder that is not there: marked
        w.document()->applyOperation(feusz::OperationSettingSet::value(
            QStringLiteral("/page1/graph1/dataScope"), QStringLiteral("run9")));
        tree->setCurrentIndex(model->index(0, 0, graph));
        tree->setCurrentIndex(graph);
        QTRY_VERIFY(editorOf(w, QStringLiteral("/page1/graph1/dataScope")) &&
                    editorOf(w, QStringLiteral("/page1/graph1/dataScope"))
                        ->findChild<QAction*>(QStringLiteral("DataScopeMissing")));
        // the plotter now offers nothing in it
        tree->setCurrentIndex(model->index(0, 0, graph));
        QTRY_VERIFY(editorOf(w, xy + QStringLiteral("xData")));
        QCOMPARE(comboItems(qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("xData")))),
                 QStringList{QStringLiteral("a")});
    }

    // Veusz setting/controls.py: editors for colours, integers, datasets,
    // axes and fonts
    void settingEditors() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("editors.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('a', [1.0, 2.0])\nSetData('b', [3.0, 4.0])\n"
                    "SetDataText('t', ['p', 'q'])\nSetData2D('img', [[1.0, 2.0], [3.0, 4.0]])\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Add('axis', name='x', autoadd=False)\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nTo('..')\n"
                    "Add('axis', name='x2', autoadd=False)\n"
                    "Add('xy', name='xy1', autoadd=False)\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        // select xy1 (root, page1, graph1, then its fourth child)
        const QModelIndex graph = model->index(0, 0, model->index(0, 0, model->index(0, 0)));
        tree->setCurrentIndex(model->index(3, 0, graph));
        QCOMPARE(tree->currentIndex().data().toString(), QStringLiteral("xy1"));
        const QString xy = QStringLiteral("/page1/graph1/xy1/");

        // datasets of the dimensions and type wanted
        auto* xData = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("xData")));
        QVERIFY(xData);
        QCOMPARE(comboItems(xData),
                 (QStringList{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("x")}));
        QCOMPARE(xData->currentText(), QStringLiteral("x")); // (not a dataset)
        auto* labels = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("labels")));
        QVERIFY(labels);
        QVERIFY(comboItems(labels).contains(QStringLiteral("t")));
        QVERIFY(!comboItems(labels).contains(QStringLiteral("a")));
        xData->setCurrentIndex(0);
        emit xData->activated(0);
        QTRY_COMPARE(editorOf(w, xy + QStringLiteral("xData"))->property("currentText").toString(),
                     QStringLiteral("a"));

        // axes in the setting's direction, up the tree
        auto* xAxis = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("xAxis")));
        QVERIFY(xAxis);
        QCOMPARE(comboItems(xAxis), (QStringList{QStringLiteral("x"), QStringLiteral("x2")}));
        auto* yAxis = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("yAxis")));
        QCOMPARE(comboItems(yAxis), QStringList{QStringLiteral("y")});

        // (Feusz, colour design §1) no master colour (Veusz' Main → Color,
        // hidden): the parts' own. "auto", Veusz' automatic colour of the
        // theme, is a fixed choice; Series is a palette's ("auto:<palette>"),
        // and Fixed from it gives the colour it has now
        feusz::Document& doc = *w.document();
        QVERIFY(!editorOf(w, xy + QStringLiteral("color")));
        auto* ftabs = w.findChild<feusz::app::FormattingTabs*>();
        QVERIFY(ftabs->showGroup(QStringLiteral("PlotLine")));
        const QString line = xy + QStringLiteral("PlotLine/color");
        QTRY_VERIFY(editorOf(w, line));
        QWidget* color = editorOf(w, line);
        auto* mode = color->findChild<QToolButton*>(QStringLiteral("ColorMode"));
        QVERIFY(mode);
        QCOMPARE(mode->text(), QStringLiteral("F"));
        QCOMPARE(color->findChild<QComboBox*>()->currentText(), QStringLiteral("auto"));
        mode->menu()->findChild<QAction*>(QStringLiteral("ColorModeS"))->trigger();
        QTRY_COMPARE(doc.resolveSetting(nullptr, line)->value().toString(),
                     QStringLiteral("auto:viridis"));
        QTRY_COMPARE(editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("ColorMode"))->text(),
                     QStringLiteral("S"));
        // (the palettes, not the theme)
        auto* own = editorOf(w, line)->findChild<QComboBox*>(QStringLiteral("ElementPalette"));
        QVERIFY(own);
        QCOMPARE(own->currentText(), QStringLiteral("viridis"));
        QCOMPARE(own->findText(QStringLiteral("theme")), -1);
        QVERIFY(own->findText(QStringLiteral("magma")) >= 0);
        own->setCurrentIndex(own->findText(QStringLiteral("magma")));
        emit own->activated(own->currentIndex());
        QTRY_COMPARE(doc.resolveSetting(nullptr, line)->value().toString(),
                     QStringLiteral("auto:magma"));
        // (reversed)
        auto* invert = editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("PaletteInvert"));
        QVERIFY(invert->isEnabled() && !invert->isChecked());
        invert->click();
        QTRY_COMPARE(doc.resolveSetting(nullptr, line)->value().toString(),
                     QStringLiteral("auto:-magma"));
        QTRY_VERIFY(
            editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("PaletteInvert"))->isChecked());
        QCOMPARE(editorOf(w, line)
                     ->findChild<QComboBox*>(QStringLiteral("ElementPalette"))
                     ->currentText(),
                 QStringLiteral("magma"));
        doc.undo();
        doc.undo();
        QTRY_COMPARE(editorOf(w, line)
                         ->findChild<QComboBox*>(QStringLiteral("ElementPalette"))
                         ->currentText(),
                     QStringLiteral("viridis"));
        mode = editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("ColorMode"));
        mode->menu()->findChild<QAction*>(QStringLiteral("ColorModeF"))->trigger();
        const QString now = feusz::render::autoPaletteColorName(
            doc, *doc.resolveWidget(nullptr, xy.chopped(1)), QStringLiteral("viridis"));
        QTRY_COMPARE(doc.resolveSetting(nullptr, line)->value().toString(), now);
        QTRY_COMPARE(editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("ColorMode"))->text(),
                     QStringLiteral("F"));
        doc.undo();
        QTRY_COMPARE(editorOf(w, line)->findChild<QToolButton*>(QStringLiteral("ColorMode"))->text(),
                     QStringLiteral("S"));
        doc.undo();
        // colours: the document's, with swatches ("auto" first)
        QTRY_VERIFY(editorOf(w, line)->findChild<QComboBox*>() &&
                    editorOf(w, line)->findChild<QComboBox*>()->currentText() ==
                        QStringLiteral("auto"));
        color = editorOf(w, line);
        auto* colors = color->findChild<QComboBox*>();
        QCOMPARE(colors->itemText(0), QStringLiteral("auto"));
        QVERIFY(comboItems(colors).contains(QStringLiteral("theme1")));
        QVERIFY(!colors->itemIcon(colors->findText(QStringLiteral("red"))).isNull());
        QVERIFY(color->findChild<QToolButton*>());
        const int red = colors->findText(QStringLiteral("red"));
        colors->setCurrentIndex(red);
        emit colors->activated(red);
        QTRY_COMPARE(editorOf(w, line)->findChild<QComboBox*>()->currentText(),
                     QStringLiteral("red"));
        // (3B) given to the widget's other parts, from the label's menu
        QTRY_COMPARE(doc.resolveSetting(nullptr, line)->value().toString(), QStringLiteral("red"));
        {
            std::unique_ptr<QMenu> menu(ftabs->currentEditor()->settingMenu(line));
            QAction* apply = menu->findChild<QAction*>(QStringLiteral("ApplyToOtherParts"));
            QVERIFY(apply);
            apply->trigger();
            for (const char* part : {"MarkerLine", "MarkerFill", "ErrorBarLine"})
                QCOMPARE(doc.resolveSetting(nullptr, xy + QLatin1String(part) +
                                                         QStringLiteral("/color"))
                             ->value()
                             .toString(),
                         QStringLiteral("red"));
            doc.undo();
            QCOMPARE(doc.resolveSetting(nullptr, xy + QStringLiteral("MarkerFill/color"))
                         ->value()
                         .toString(),
                     QStringLiteral("auto"));
        }
        // Points: the element's colour map; Color mapping then shows the
        // points' values; Series again: the map off
        const QString fill = xy + QStringLiteral("MarkerFill/color");
        QVERIFY(ftabs->showGroup(QStringLiteral("MarkerFill")));
        QTRY_VERIFY(editorOf(w, fill));
        auto modeOf = [&](const QString& p) {
            return editorOf(w, p)->findChild<QToolButton*>(QStringLiteral("ColorMode"));
        };
        // (Veusz' grey map, at its default, with no points' values: not
        // Points; "auto", Veusz' automatic colour: Fixed)
        QCOMPARE(modeOf(fill)->text(), QStringLiteral("F"));
        QVERIFY(modeOf(fill)->menu()->findChild<QAction*>(QStringLiteral("ColorModeP"))->isEnabled());
        // (the colour map is chosen in the colour's row, and its Invert
        // shown in Points only)
        QVERIFY(!editorOf(w, xy + QStringLiteral("MarkerFill/colorMap")));
        QVERIFY(!editorOf(w, xy + QStringLiteral("MarkerFill/colorMapInvert")));
        // (Color mapping, among the properties: all its fields, whatever
        // the parts' modes)
        QVERIFY(editorOf(w, xy + QStringLiteral("Color/points")));
        QVERIFY(editorOf(w, xy + QStringLiteral("Color/value")));
        QVERIFY(ftabs->showGroup(QStringLiteral("MarkerFill")));
        QTRY_VERIFY(editorOf(w, fill));
        modeOf(fill)->menu()->findChild<QAction*>(QStringLiteral("ColorModeP"))->trigger();
        QTRY_COMPARE(modeOf(fill)->text(), QStringLiteral("P"));
        QVERIFY(!doc.resolveSetting(nullptr, xy + QStringLiteral("MarkerFill/colorMap"))->isDefault());
        QCOMPARE(editorOf(w, fill)->findChild<QComboBox*>()->currentText(), QStringLiteral("grey"));
        QVERIFY(!editorOf(w, xy + QStringLiteral("MarkerFill/colorMap")));
        QVERIFY(editorOf(w, xy + QStringLiteral("MarkerFill/colorMapInvert")));
        QTRY_VERIFY(editorOf(w, xy + QStringLiteral("Color/points")));
        QVERIFY(editorOf(w, xy + QStringLiteral("Color/value")));
        QVERIFY(ftabs->showGroup(QStringLiteral("MarkerFill")));
        QTRY_VERIFY(editorOf(w, fill));
        modeOf(fill)->menu()->findChild<QAction*>(QStringLiteral("ColorModeS"))->trigger();
        QTRY_COMPARE(doc.resolveSetting(nullptr, xy + QStringLiteral("MarkerFill/colorMap"))
                         ->value()
                         .toString(),
                     QStringLiteral("none"));
        QTRY_COMPARE(modeOf(fill)->text(), QStringLiteral("S"));
        QCOMPARE(doc.resolveSetting(nullptr, fill)->value().toString(),
                 QStringLiteral("auto:viridis"));
        QVERIFY(editorOf(w, xy + QStringLiteral("Color/value")));
        QVERIFY(ftabs->showGroup(QString()));

        // style choices with Veusz' icons; distances in points
        auto iconOf = [&](const QString& setting, const QString& value) {
            auto* c = qobject_cast<QComboBox*>(editorOf(w, xy + setting));
            return c ? c->itemIcon(c->findText(value)) : QIcon();
        };
        QVERIFY(!iconOf(QStringLiteral("marker"), QStringLiteral("circle")).isNull());
        QVERIFY(!iconOf(QStringLiteral("PlotLine/style"), QStringLiteral("dashed")).isNull());
        // (the patterns are there for a fill of that type)
        doc.applyOperation(feusz::OperationSettingSet::value(
            xy + QStringLiteral("FillBelow/style"), QStringLiteral("cross")));
        QTest::qWait(20);
        QVERIFY(!iconOf(QStringLiteral("FillBelow/style"), QStringLiteral("forward 2")).isNull());
        QCOMPARE(qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("PlotLine/style")))
                     ->iconSize(),
                 QSize(24, 8));
        auto* size = qobject_cast<QComboBox*>(editorOf(w, xy + QStringLiteral("markerSize")));
        QVERIFY(size);
        QVERIFY(comboItems(size).contains(QStringLiteral("0.25pt")));
        QCOMPARE(size->currentText(), QStringLiteral("3pt"));

        // integers within their limits (thinfactor: 1 to 1000000)
        auto* thin = qobject_cast<QSpinBox*>(editorOf(w, xy + QStringLiteral("thinfactor")));
        QVERIFY(thin);
        QCOMPARE(thin->minimum(), 1);
        QCOMPARE(thin->value(), 1);
        thin->setValue(3);
        QTRY_COMPARE(
            qobject_cast<QSpinBox*>(editorOf(w, xy + QStringLiteral("thinfactor")))->value(), 3);

        // font families (the label font of an axis)
        const QString family = QStringLiteral("/page1/graph1/x/Label/font");
        tree->setCurrentIndex(model->index(0, 0, graph));
        auto* font = qobject_cast<QComboBox*>(editorOf(w, family));
        QVERIFY(font);
        QVERIFY(font->isEditable());

        // distances: the number in other units (the graph's margins,
        // 1.7cm by default)
        tree->setCurrentIndex(graph);
        auto* margin =
            qobject_cast<QComboBox*>(editorOf(w, QStringLiteral("/page1/graph1/leftMargin")));
        QVERIFY(margin);
        QCOMPARE(margin->currentText(), QStringLiteral("1.7cm"));
        QCOMPARE(comboItems(margin),
                 (QStringList{QStringLiteral("1.7pt"), QStringLiteral("1.7cm"),
                              QStringLiteral("1.7mm"), QStringLiteral("1.7in"),
                              QStringLiteral("1.7%"), QStringLiteral("1/1.7")}));
    }

    // Veusz ControlMarginBox: a selected graph is resized by its corners
    // and moved by its edges; its margins keep their units
    void dragMarginBox() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("graph.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Set('leftMargin', '2cm')\nSet('rightMargin', '2cm')\n"
                    "Set('topMargin', '2cm')\nSet('bottomMargin', '20mm')\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        // (the page is selected: its box, from the top left)
        QVERIFY(view->marginBox());
        QCOMPARE(view->marginBox()->topLeft(), QPointF(0, 0));
        tree->setCurrentIndex(model->index(0, 0, model->index(0, 0, model->index(0, 0))));
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/graph1"));
        QVERIFY(view->marginBox());
        const QRectF box = *view->marginBox();
        const double cm = 720.0 / 25.4;

        auto setting = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/graph1/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(to).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        };
        auto near = [&](const QString& text, double expected) {
            // within a view pixel
            const auto pt = feusz::render::distanceToPt(text, 1000);
            return pt && std::abs(*pt - expected) <= 1.5 / view->zoomFactor();
        };

        // the top left corner, 1cm in and down: left and top margins grow
        drag(box.topLeft(), box.topLeft() + QPointF(cm, cm));
        QTRY_VERIFY(setting(QStringLiteral("leftMargin")).endsWith(QLatin1String("cm")));
        QVERIFY2(near(setting(QStringLiteral("leftMargin")), 3 * cm),
                 qPrintable(setting(QStringLiteral("leftMargin"))));
        QVERIFY(near(setting(QStringLiteral("topMargin")), 3 * cm));
        QCOMPARE(setting(QStringLiteral("rightMargin")), QStringLiteral("2cm"));
        QCOMPARE(setting(QStringLiteral("bottomMargin")), QStringLiteral("20mm")); // (in mm)

        // one step to undo
        QAction* undo = action(&w, QStringLiteral("&Undo resize margins"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_COMPARE(setting(QStringLiteral("leftMargin")), QStringLiteral("2cm"));
        QCOMPARE(*view->marginBox(), box);

        // the top edge, 1cm left: moved, as large as it was
        const QPointF top((box.left() + box.right()) / 2, box.top());
        drag(top, top - QPointF(cm, 0));
        QTRY_VERIFY(near(setting(QStringLiteral("leftMargin")), cm));
        QVERIFY(near(setting(QStringLiteral("rightMargin")), 3 * cm));
        QCOMPARE(setting(QStringLiteral("topMargin")), QStringLiteral("2cm"));
        // not out of the page: 5cm further left stops at its edge
        const QRectF moved = *view->marginBox();
        const QPointF top2((moved.left() + moved.right()) / 2, moved.top());
        drag(top2, top2 - QPointF(5 * cm, 0));
        QTRY_COMPARE(setting(QStringLiteral("leftMargin")), QStringLiteral("0cm"));
        QVERIFY(near(setting(QStringLiteral("rightMargin")), 4 * cm));

        // away from the handles, a click still selects: the graph inside
        // (its background), the page outside
        QTest::mouseClick(view, Qt::LeftButton, {}, view->viewPos(box.center()).toPoint());
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/graph1"));
        QTest::mouseClick(view, Qt::LeftButton, {},
                          view->viewPos(QPointF(box.right() + cm, box.center().y())).toPoint());
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1"));
        QCOMPARE(view->marginBox()->topLeft(), QPointF(0, 0)); // (the page's)
    }

    // Veusz Page and Root ControlMarginBox: a page's corners change its
    // size (in the units it has); the document's, all pages'
    void dragPageSize() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("page.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Set('width', '15cm')\nSet('height', '100mm')\n"
                    "Add('page', name='page1', autoadd=False)\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1"));
        const double cm = 720.0 / 25.4;
        QVERIFY(view->marginBox());
        const QRectF page = *view->marginBox();
        QVERIFY(std::abs(page.width() - 15 * cm) < 1e-6);
        QVERIFY(std::abs(page.height() - 10 * cm) < 1e-6);

        auto value = [&](const QString& path) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == path)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(to).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        };
        auto pt = [&](const QString& text) {
            return feusz::render::distanceToPt(text, 0).value_or(-1);
        };

        // the bottom right corner 1cm out: the page's own size, in the
        // document's units (cm and mm)
        drag(page.bottomRight(), page.bottomRight() + QPointF(cm, cm));
        QTRY_VERIFY(value(QStringLiteral("/page1/width")).endsWith(QLatin1String("cm")) &&
                    std::abs(pt(value(QStringLiteral("/page1/width"))) - 16 * cm) <
                        1.5 / view->zoomFactor());
        QVERIFY2(value(QStringLiteral("/page1/height")).endsWith(QLatin1String("mm")),
                 qPrintable(value(QStringLiteral("/page1/height"))));
        QVERIFY(std::abs(pt(value(QStringLiteral("/page1/height"))) - 11 * cm) <
                1.5 / view->zoomFactor());
        QTRY_VERIFY(std::abs(view->marginBox()->width() - 16 * cm) < 1.5 / view->zoomFactor());
        // (edges do not move it)
        const QRectF grown = *view->marginBox();
        drag(QPointF(grown.center().x(), grown.bottom()),
             QPointF(grown.center().x(), grown.bottom() + cm));
        QCOMPARE(*view->marginBox(), grown);
        QAction* undo = action(&w, QStringLiteral("&Undo change page size"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_VERIFY(std::abs(view->marginBox()->width() - 15 * cm) < 1e-6);

        // the document selected: its size
        view->setSelectedPath(QStringLiteral("/"));
        QVERIFY(view->marginBox());
        drag(page.bottomRight(), page.bottomRight() - QPointF(cm, 0));
        QTRY_VERIFY(std::abs(view->marginBox()->width() - 14 * cm) < 1.5 / view->zoomFactor());
        view->setSelectedPath(QStringLiteral("/page1"));
        QTRY_VERIFY(std::abs(view->marginBox()->width() - 14 * cm) < 1.5 / view->zoomFactor());
    }

    // Veusz ControlMovableBox: a label's positions are dragged with their
    // text; the new position is rounded to what a pixel changes
    void dragLabel() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("label.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('label', name='label1', autoadd=False)\nTo('label1')\n"
                    "Set('label', 'Some text')\n"
                    "Set('xPos', [0.25])\nSet('yPos', [0.5])\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(view->labelBoxes().empty()); // (the page is selected)
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        tree->setCurrentIndex(model->index(0, 0, model->index(0, 0, model->index(0, 0))));
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/label1"));
        QCOMPARE(view->labelBoxes().size(), size_t(1));
        const QRectF box = view->labelBoxes()[0];
        const double cm = 720.0 / 25.4;
        QVERIFY(!view->marginBox());

        auto value = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/label1/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        QCOMPARE(value(QStringLiteral("xPos")), QStringLiteral("0.25"));

        // its text, 1cm right and 1cm up: 0.1 and 0.2 of the page further
        const QPointF from = box.center(), to = from + QPointF(cm, -cm);
        QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
        QTest::mouseMove(view, view->viewPos(to).toPoint());
        QVERIFY(view->labelBoxes()[0] != box); // (shown where it is going)
        QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        QTRY_VERIFY(value(QStringLiteral("xPos")) != QStringLiteral("0.25"));
        bool ok = false;
        const double x = value(QStringLiteral("xPos")).toDouble(&ok);
        QVERIFY2(ok && std::abs(x - 0.35) < 0.005, qPrintable(value(QStringLiteral("xPos"))));
        const double y = value(QStringLiteral("yPos")).toDouble(&ok);
        QVERIFY2(ok && std::abs(y - 0.7) < 0.005, qPrintable(value(QStringLiteral("yPos"))));
        // rounded: no more than 4 decimals at this size
        QVERIFY(value(QStringLiteral("xPos")).size() <= 6);
        // the box follows
        QTRY_VERIFY(std::abs(view->labelBoxes()[0].left() - (box.left() + cm)) < 2);

        QAction* undo = action(&w, QStringLiteral("&Undo move label"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("xPos")), QStringLiteral("0.25"));
        QCOMPARE(value(QStringLiteral("yPos")), QStringLiteral("0.5"));
    }

    // plan §8.2: a widget moved over a graph snaps to its axes' major ticks
    void tickSnapping() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.Set(QStringLiteral("/page1/graph1/x/min"), 0.0);
        ci.Set(QStringLiteral("/page1/graph1/x/max"), 10.0);
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("label"));
        ci.Set(QStringLiteral("label1/label"), QStringLiteral("text"));
        ci.Set(QStringLiteral("label1/xPos"), QVariantList{0.3});
        ci.Set(QStringLiteral("label1/yPos"), QVariantList{0.5});
        w.selectWidget(QStringLiteral("/page1/graph1/label1"), QStringLiteral("new"));
        auto* view = w.findChild<PageView*>();
        QTRY_COMPARE(view->labelBoxes().size(), size_t(1));
        const QRectF box = view->labelBoxes()[0];
        const auto x = std::find_if(view->axisBoxes().begin(), view->axisBoxes().end(),
                                    [](const feusz::render::AxisBox& a) {
                                        return a.path == QLatin1String("/page1/graph1/x");
                                    });
        QVERIFY(x != view->axisBoxes().end());
        const double tick = x->ticks[3]; // (6)
        const double pixel = view->displayList().pageSize().width() / view->pageRect().width();
        // its left edge dragged 2 pixels past the tick
        const QPointF from = box.center();
        const QPointF to = from + QPointF(tick + 2 * pixel - box.left(), 0);
        QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
        QTest::mouseMove(view, view->viewPos(to).toPoint());
        QVERIFY(!view->snapGuides().empty());
        QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        QTRY_VERIFY(view->labelBoxes().size() == 1 && view->labelBoxes()[0] != box);
        QVERIFY2(std::abs(view->labelBoxes()[0].left() - tick) < pixel,
                 qPrintable(QStringLiteral("%1 %2").arg(view->labelBoxes()[0].left()).arg(tick)));
    }

    // Veusz PR #840 (plan §8.2): the long-text editor's formatting buttons
    // wrap the selection in Veusz' markup, undoably; Ctrl+B, I and U do so
    // there and in the one-line text editors
    void labelFormatting() {
        // (every palette entry a symbol the text renderer knows)
        for (const QStringList* names :
             {&feusz::app::TextFormatBar::greekLetters(), &feusz::app::TextFormatBar::symbols()})
            for (const QString& n : *names)
                QVERIFY2(!feusz::render::textSymbol(n).isEmpty(), qPrintable(n));

        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("label"));
        w.selectWidget(QStringLiteral("/page1/graph1/label1"), QStringLiteral("new"));
        const auto cellFor = [&](const QString& path) -> QWidget* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == path)
                        return p->itemWidget(*it, 1);
            return nullptr;
        };
        QWidget* cell = nullptr;
        QTRY_VERIFY((cell = cellFor(QStringLiteral("/page1/graph1/label1/label"))));
        auto* more = cell->findChild<QToolButton*>(QStringLiteral("EditTextButton"));
        more->click();
        auto* edit = more->findChild<QTextEdit*>(QStringLiteral("TextPopup"));
        auto* bar = more->findChild<QWidget*>(QStringLiteral("TextFormatBar"));
        QVERIFY(edit && bar);
        const auto button = [&](const char* name) {
            return bar->findChild<QToolButton*>(QLatin1String(name));
        };
        edit->setPlainText(QStringLiteral("abc"));
        edit->selectAll();
        button("FormatBold")->click();
        QCOMPARE(edit->toPlainText(), QStringLiteral("\\bold{abc}"));
        edit->undo(); // (one step)
        QCOMPARE(edit->toPlainText(), QStringLiteral("abc"));
        // nothing selected: put in, the cursor inside
        edit->moveCursor(QTextCursor::End);
        button("FormatSuperscript")->click();
        QTest::keyClicks(edit, QStringLiteral("2"));
        QCOMPARE(edit->toPlainText(), QStringLiteral("abc^{2}"));
        edit->selectAll();
        QTest::keyClick(edit, Qt::Key_I, Qt::ControlModifier);
        QCOMPARE(edit->toPlainText(), QStringLiteral("\\italic{abc^{2}}"));
        edit->moveCursor(QTextCursor::End);
        bar->findChild<QMenu*>(QStringLiteral("FormatSizeMenu"))->actions()[3]->trigger();
        QTest::keyClicks(edit, QStringLiteral("x"));
        QVERIFY(edit->toPlainText().endsWith(QStringLiteral("\\size{12pt}{x}")));
        bar->findChild<QMenu*>(QStringLiteral("FormatColorMenu"))->actions()[1]->trigger();
        QVERIFY(edit->toPlainText().endsWith(QStringLiteral("{x\\color{red}{}}")));
        edit->setPlainText(QStringLiteral("T = "));
        edit->moveCursor(QTextCursor::End);
        bar->findChild<QToolButton*>(QStringLiteral("Symbol\\alpha"))->click();
        QCOMPARE(edit->toPlainText(), QStringLiteral("T = \\alpha"));
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(w.document()
                         ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/label1/label"))
                         ->toUIText(),
                     QStringLiteral("T = \\alpha"));

        // a one-line editor (an axis' label): Ctrl+B on the selection
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        QTRY_VERIFY((cell = cellFor(QStringLiteral("/page1/graph1/x/label"))));
        auto* line = qobject_cast<QLineEdit*>(PropertyEditor::valueEditor(cell));
        QVERIFY(line);
        line->setFocus();
        line->setText(QStringLiteral("time"));
        line->selectAll();
        QTest::keyClick(line, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(line->text(), QStringLiteral("\\bold{time}"));
        line->undo();
        QCOMPARE(line->text(), QStringLiteral("time"));
    }

    // plan §8.2: a picture's edge dragged with Ctrl crops it there, its box
    // following, as one step
    void cropPicture() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QImage img(4, 2, QImage::Format_RGB32);
        img.fill(Qt::red);
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        QVERIFY(img.save(&buf, "PNG"));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Remove(QStringLiteral("graph1"));
        ci.Set(QStringLiteral("width"), QStringLiteral("10cm"));
        ci.Set(QStringLiteral("height"), QStringLiteral("10cm"));
        ci.Add(QStringLiteral("imagefile"));
        ci.To(QStringLiteral("imagefile1"));
        ci.Set(QStringLiteral("filename"), QStringLiteral("{embedded}"));
        ci.Set(QStringLiteral("embeddedImageData"), QString::fromLatin1(png.toBase64()));
        ci.Set(QStringLiteral("width"), QVariantList{0.4});
        ci.Set(QStringLiteral("height"), QVariantList{0.2});
        w.selectWidget(QStringLiteral("/page1/imagefile1"), QStringLiteral("new"));
        auto* view = w.findChild<PageView*>();
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        const feusz::render::ShapeBox box = view->shapeBoxes()[0];
        const double cm = 72 / 2.54;
        const auto get = [&](const char* name) {
            const QVariant v = ci.Get(QLatin1String(name));
            return v.typeId() == QMetaType::QVariantList ? v.toList()[0].toDouble() : v.toDouble();
        };
        // the left edge 1cm in: a quarter of the picture cut, the box 3cm
        // wide, its right edge staying (not at its middle, which resizes)
        const QPointF from = (3 * box.corner(0) + box.corner(2)) / 4;
        const QPointF to = from + QPointF(cm, 0);
        QTest::mousePress(view, Qt::LeftButton, Qt::ControlModifier, view->viewPos(from).toPoint());
        QMouseEvent move(QEvent::MouseMove, view->viewPos(to), view->mapToGlobal(view->viewPos(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        QApplication::sendEvent(view, &move);
        QTest::mouseRelease(view, Qt::LeftButton, Qt::ControlModifier, view->viewPos(to).toPoint());
        QTRY_VERIFY(get("cropLeft") > 0);
        const double pixel = 10 * cm / view->pageRect().width(); // (points)
        const double tol = 2 * pixel / (10 * cm);
        QVERIFY2(std::abs(get("cropLeft") - 0.25) < tol,
                 qPrintable(QString::number(get("cropLeft"))));
        QVERIFY(std::abs(get("width") - 0.3) < tol);
        QVERIFY(std::abs(get("xPos") - 0.55) < tol);
        w.document()->undo();
        QCOMPARE(get("cropLeft"), 0.0);
        QCOMPARE(get("width"), 0.4);
    }

    // Veusz PlotWindow.updateControlGraphs(): every selected shape shows its
    // controls, and each can be dragged; other widgets are outlined
    void multipleSelectedShapes() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Set(QStringLiteral("width"), QStringLiteral("10cm"));
        ci.Set(QStringLiteral("height"), QStringLiteral("10cm"));
        for (const char* name : {"rect1", "rect2"}) {
            ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QLatin1String(name)}});
            const QString r = QLatin1String(name) + QLatin1Char('/');
            ci.Set(r + QStringLiteral("xPos"), QVariantList{name[4] == '1' ? 0.25 : 0.75});
            ci.Set(r + QStringLiteral("yPos"), QVariantList{0.5});
            ci.Set(r + QStringLiteral("width"), QVariantList{0.2});
            ci.Set(r + QStringLiteral("height"), QVariantList{0.2});
        }
        auto* view = w.findChild<PageView*>();
        w.selectWidget(QStringLiteral("/page1/rect1"), QStringLiteral("new"));
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        emit view->widgetClicked(QStringLiteral("/page1/rect2"), Qt::ControlModifier);
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(2));
        QVERIFY(view->isSelected(QStringLiteral("/page1/rect1")));
        QVERIFY(view->isSelected(QStringLiteral("/page1/rect2")));
        QVERIFY(!view->isSelected(QStringLiteral("/page1/graph1")));
        // and with a graph too: the shapes' controls kept (the graph outlined)
        emit view->widgetClicked(QStringLiteral("/page1/graph1"), Qt::ControlModifier);
        QVERIFY(view->isSelected(QStringLiteral("/page1/graph1")));
        QCOMPARE(view->shapeBoxes().size(), size_t(2));
        emit view->widgetClicked(QStringLiteral("/page1/graph1"), Qt::ControlModifier);

        // the one not current moved by its edge: the other moves as far
        // (plan §8.2; in Veusz each moves alone), in one step
        const QString current = view->selectedPath();
        QVERIFY(current.startsWith(QLatin1String("/page1/rect")));
        feusz::render::ShapeBox box;
        for (const feusz::render::ShapeBox& b : view->shapeBoxes())
            if (b.path != current)
                box = b;
        QVERIFY(!box.path.isEmpty());
        const double cm = 72 / 2.54;
        // (the left edge, not at its middle, which resizes)
        const QPointF from = (3 * box.corner(0) + box.corner(2)) / 4;
        const QPointF to = from + QPointF(0, cm);
        QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, view->viewPos(from).toPoint());
        QMouseEvent move(QEvent::MouseMove, view->viewPos(to), view->mapToGlobal(view->viewPos(to)),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(view, &move);
        QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, view->viewPos(to).toPoint());
        const auto yPos = [&](const QString& path) {
            return ci.Get(path + QStringLiteral("/yPos")).toList()[0].toDouble();
        };
        QTRY_VERIFY(yPos(box.path) != 0.5);
        QCOMPARE(yPos(current), yPos(box.path));
        QVERIFY(std::abs(yPos(current) - 0.4) < 0.01); // (1cm down a 10cm page)
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("move widgets"));
        w.document()->undo();
        QCOMPARE(yPos(box.path), 0.5);
        QCOMPARE(yPos(current), 0.5);

        // the arrow keys move both too
        const auto xPos = [&](const QString& path) {
            return ci.Get(path + QStringLiteral("/xPos")).toList()[0].toDouble();
        };
        const double x1 = xPos(box.path), x2 = xPos(current);
        view->setFocus();
        QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        QTRY_VERIFY(xPos(box.path) > x1);
        QVERIFY(std::abs((xPos(current) - x2) - (xPos(box.path) - x1)) < 1e-9);
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("move widgets"));
    }

    // plan §8.2: shapes handled as in PowerPoint: dragged from inside (and
    // chosen so if not yet), resized by their edges' middles, corners
    // keeping proportions with Shift and resizing about the centre with
    // Ctrl, moves kept across or down with Shift, rotated in 15 degree
    // steps with Shift, copied when let go with Ctrl or by Ctrl+D; Esc,
    // Ctrl+A and Tab choose
    void powerPointHandling() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Remove(QStringLiteral("graph1"));
        ci.Set(QStringLiteral("width"), QStringLiteral("10cm"));
        ci.Set(QStringLiteral("height"), QStringLiteral("10cm"));
        for (const char* name : {"rect1", "rect2"}) {
            ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QLatin1String(name)}});
            const QString r = QLatin1String(name) + QLatin1Char('/');
            ci.Set(r + QStringLiteral("xPos"), QVariantList{name[4] == '1' ? 0.3 : 0.7});
            ci.Set(r + QStringLiteral("yPos"), QVariantList{0.5});
            ci.Set(r + QStringLiteral("width"), QVariantList{0.2});
            ci.Set(r + QStringLiteral("height"), QVariantList{0.2});
        }
        const QString rect1 = QStringLiteral("/page1/rect1"),
                      rect2 = QStringLiteral("/page1/rect2");
        auto* view = w.findChild<PageView*>();
        w.selectWidget(rect1, QStringLiteral("new"));
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        const double cm = 72 / 2.54;
        const auto get = [&](const QString& path, const char* name) {
            const QVariant v = ci.Get(path + QLatin1Char('/') + QLatin1String(name));
            return v.typeId() == QMetaType::QVariantList ? v.toList()[0].toDouble() : v.toDouble();
        };
        const auto box = [&](const QString& path) {
            for (const feusz::render::ShapeBox& b : view->shapeBoxes())
                if (b.path == path)
                    return b;
            return feusz::render::ShapeBox();
        };
        const auto drag = [&](QPointF from, QPointF to, Qt::KeyboardModifiers mods = {}) {
            QTest::mousePress(view, Qt::LeftButton, mods, view->viewPos(from).toPoint());
            QMouseEvent move(QEvent::MouseMove, view->viewPos(to),
                             view->mapToGlobal(view->viewPos(to)), Qt::NoButton, Qt::LeftButton,
                             mods);
            QApplication::sendEvent(view, &move);
            QTest::mouseRelease(view, Qt::LeftButton, mods, view->viewPos(to).toPoint());
        };
        const auto near = [](double v, double expected) { return std::abs(v - expected) < 0.005; };
        auto* doc = w.document();

        // inside, not moved: a click (nothing changes)
        const feusz::render::ShapeBox b1 = box(rect1);
        drag(b1.center, b1.center);
        QCOMPARE(get(rect1, "yPos"), 0.5);
        QCOMPARE(view->selectedPath(), rect1);
        // dragged from inside: moved (Veusz moves shapes by their edges only)
        drag(b1.center, b1.center + QPointF(0, cm));
        QTRY_VERIFY(get(rect1, "yPos") != 0.5);
        QVERIFY(near(get(rect1, "yPos"), 0.4));
        doc->undo();
        // with Shift, across only
        drag(b1.center, b1.center + QPointF(cm, 0.3 * cm), Qt::ShiftModifier);
        QTRY_VERIFY(get(rect1, "xPos") != 0.3);
        QVERIFY(near(get(rect1, "xPos"), 0.4));
        QCOMPARE(get(rect1, "yPos"), 0.5);
        doc->undo();

        // a shape not selected, dragged from inside: chosen and moved
        QTRY_COMPARE(get(rect1, "xPos"), 0.3);
        const QPointF c2(7 * cm, 5 * cm);
        drag(c2, c2 + QPointF(0, -cm));
        QCOMPARE(view->selectedPath(), rect2);
        QVERIFY(!view->isSelected(rect1));
        QTRY_VERIFY(get(rect2, "yPos") != 0.5);
        QVERIFY(near(get(rect2, "yPos"), 0.6));
        doc->undo();
        QTRY_COMPARE(get(rect2, "yPos"), 0.5);

        // the right edge's middle: wider only, the left edge staying
        feusz::render::ShapeBox b2 = box(rect2);
        drag(b2.edgeMiddle(1), b2.edgeMiddle(1) + QPointF(cm, 0.5 * cm));
        QTRY_VERIFY(get(rect2, "width") != 0.2);
        QVERIFY(near(get(rect2, "width"), 0.3));
        QVERIFY(near(get(rect2, "xPos"), 0.75));
        QCOMPARE(get(rect2, "height"), 0.2);
        doc->undo();
        // a corner with Shift: its proportions kept
        QTRY_COMPARE(get(rect2, "width"), 0.2);
        b2 = box(rect2);
        drag(b2.corner(3), b2.corner(3) + QPointF(cm, 0), Qt::ShiftModifier);
        QTRY_VERIFY(get(rect2, "width") != 0.2);
        QVERIFY(near(get(rect2, "width"), 0.3));
        QVERIFY(near(get(rect2, "height"), 0.3));
        doc->undo();
        // ... with Ctrl, about the centre
        QTRY_COMPARE(get(rect2, "width"), 0.2);
        b2 = box(rect2);
        drag(b2.corner(3), b2.corner(3) + QPointF(cm, cm), Qt::ControlModifier);
        QTRY_VERIFY(get(rect2, "width") != 0.2);
        QVERIFY(near(get(rect2, "width"), 0.4));
        QCOMPARE(get(rect2, "xPos"), 0.7);
        doc->undo();
        // the rotator, with Shift: to 15 degrees (81.5 to 75)
        QTRY_COMPARE(get(rect2, "width"), 0.2);
        b2 = box(rect2);
        drag(view->pagePos(view->rotatorPos(b2)), b2.center + QPointF(2 * cm, -0.3 * cm),
             Qt::ShiftModifier);
        QTRY_VERIFY(get(rect2, "rotate") != 0);
        QCOMPARE(get(rect2, "rotate"), 75.0);
        doc->undo();

        // let go with Ctrl: a copy moved, chosen; the shape staying
        QTRY_COMPARE(get(rect2, "rotate"), 0.0);
        b2 = box(rect2);
        drag(b2.center, b2.center + QPointF(0, 2 * cm), Qt::ControlModifier);
        QTRY_VERIFY(view->selectedPath() != rect2);
        const QString copy = view->selectedPath();
        QVERIFY(copy.startsWith(QLatin1String("/page1/rect")));
        QVERIFY(near(get(copy, "yPos"), 0.3));
        QVERIFY(near(get(copy, "xPos"), 0.7));
        QCOMPARE(get(rect2, "yPos"), 0.5);
        QCOMPARE(doc->undoDescription(), QStringLiteral("duplicate widget"));
        doc->undo();
        // Ctrl+D: beside it
        w.selectWidget(rect1, QStringLiteral("new"));
        auto* duplicate = w.findChild<QAction*>(QStringLiteral("EditDuplicate"));
        QVERIFY(duplicate && duplicate->isEnabled());
        duplicate->trigger();
        QTRY_VERIFY(view->selectedPath() != rect1);
        QVERIFY(near(get(view->selectedPath(), "xPos"), 0.325));
        QVERIFY(near(get(view->selectedPath(), "yPos"), 0.475));
        doc->undo();

        // Esc: the page; Ctrl+A: all on it; Tab: one after another
        w.selectWidget(rect1, QStringLiteral("new"));
        view->setFocus();
        QTest::keyClick(view, Qt::Key_Escape);
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1"));
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(view->isSelected(rect1));
        QVERIFY(view->isSelected(rect2));
        QTest::keyClick(view, Qt::Key_Escape);
        QTest::keyClick(view, Qt::Key_Tab);
        QCOMPARE(view->selectedPath(), rect1);
        QTest::keyClick(view, Qt::Key_Tab);
        QCOMPARE(view->selectedPath(), rect2);
        QTest::keyClick(view, Qt::Key_Tab, Qt::ShiftModifier);
        QCOMPARE(view->selectedPath(), rect1);
        QVERIFY(view->hasFocus());

        // both selected: one resized by an edge, the other as much, each
        // keeping its own left edge, in one step
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(2));
        b2 = box(rect2);
        drag(b2.edgeMiddle(1), b2.edgeMiddle(1) + QPointF(cm, 0));
        QTRY_VERIFY(get(rect2, "width") != 0.2);
        QVERIFY(near(get(rect2, "width"), 0.3));
        QVERIFY(near(get(rect1, "width"), 0.3));
        QVERIFY(near(get(rect1, "xPos"), 0.35));
        QCOMPARE(get(rect1, "height"), 0.2);
        QCOMPARE(doc->undoDescription(), QStringLiteral("adjust shapes"));
        doc->undo();
        // ... and turned: both by as many degrees
        QTRY_COMPARE(get(rect1, "width"), 0.2);
        b2 = box(rect2);
        drag(view->pagePos(view->rotatorPos(b2)), b2.center + QPointF(2 * cm, -0.3 * cm),
             Qt::ShiftModifier);
        QTRY_VERIFY(get(rect2, "rotate") != 0);
        QCOMPARE(get(rect2, "rotate"), 75.0);
        QCOMPARE(get(rect1, "rotate"), 75.0);
        QCOMPARE(get(rect1, "xPos"), 0.3); // (about its own centre)
    }

    // plan §8.2: a widget dragged near the page's or another widget's edge
    // or centre snaps to it, showing guides; not with Alt
    void dragSnapping() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Remove(QStringLiteral("graph1"));
        ci.Set(QStringLiteral("width"), QStringLiteral("10cm"));
        ci.Set(QStringLiteral("height"), QStringLiteral("5cm"));
        ci.Add(QStringLiteral("rect"));
        ci.Set(QStringLiteral("rect1/xPos"), QVariantList{0.5});
        ci.Set(QStringLiteral("rect1/yPos"), QVariantList{0.5});
        ci.Set(QStringLiteral("rect1/width"), QVariantList{0.2});
        ci.Set(QStringLiteral("rect1/height"), QVariantList{0.4});
        w.selectWidget(QStringLiteral("/page1/rect1"), QStringLiteral("new"));
        auto* view = w.findChild<PageView*>();
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        const feusz::render::ShapeBox box = view->shapeBoxes()[0];
        const double cm = 72 / 2.54;
        const double pixel = 10 * cm / view->pageRect().width(); // (points)
        const auto xPos = [&] {
            return ci.Get(QStringLiteral("/page1/rect1/xPos")).toList()[0].toDouble();
        };
        // the left edge (moving it) 1cm and 3 pixels right: its left edge
        // snaps to the page's middle, a guide shown meanwhile
        const auto drag = [&](Qt::KeyboardModifiers mods, QPointF by = {}) {
            const QPointF from = (3 * box.corner(0) + box.corner(2)) / 4;
            const QPointF to = from + (by.isNull() ? QPointF(cm + 3 * pixel, 0) : by);
            QTest::mousePress(view, Qt::LeftButton, mods, view->viewPos(from).toPoint());
            QMouseEvent move(QEvent::MouseMove, view->viewPos(to),
                             view->mapToGlobal(view->viewPos(to)), Qt::NoButton, Qt::LeftButton,
                             mods);
            QApplication::sendEvent(view, &move);
            const bool guides = !view->snapGuides().empty();
            QTest::mouseRelease(view, Qt::LeftButton, mods, view->viewPos(to).toPoint());
            return guides;
        };
        QVERIFY(drag({}));
        QVERIFY(view->snapGuides().empty()); // (gone when let go)
        QTRY_VERIFY(xPos() != 0.5);
        QVERIFY2(std::abs(xPos() - 0.6) < 0.001, qPrintable(QString::number(xPos())));
        w.document()->undo();
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        QVERIFY(!drag(Qt::AltModifier));
        QTRY_VERIFY(xPos() != 0.5);
        QVERIFY2(xPos() - 0.6 > 2 * pixel / (10 * cm), qPrintable(QString::number(xPos())));
        // (Feusz) View > Snap to Grid: the left edge, 5 mm and 2 pixels on
        // from 4 cm, snaps to the 5 mm grid's line at 4.5 cm
        w.document()->undo();
        QTRY_COMPARE(view->shapeBoxes().size(), size_t(1));
        auto* grid = w.findChild<QAction*>(QStringLiteral("ViewSnapGrid"));
        QVERIFY(grid && !grid->isChecked());
        grid->trigger();
        QVERIFY(feusz::Preferences::instance().value(QStringLiteral("snap_grid")).toBool());
        drag({}, QPointF(cm / 2 + 2 * pixel, 0));
        QTRY_VERIFY(xPos() != 0.5);
        QVERIFY2(std::abs(xPos() - 0.55) < 0.001, qPrintable(QString::number(xPos())));
        grid->trigger();
        feusz::Preferences::instance().reset(QStringLiteral("snap_grid"));
    }

    // plan §8.2: Edit > Arrange lines up the widgets selected by their
    // edges or centres, or spaces them evenly, as one step
    void arrangeWidgets() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Remove(QStringLiteral("graph1"));
        const double xs[] = {0.2, 0.5, 0.7}, ws[] = {0.1, 0.2, 0.1}, ys[] = {0.2, 0.5, 0.8};
        for (int i = 0; i < 3; ++i) {
            ci.Add(QStringLiteral("rect"));
            const QString r = QStringLiteral("rect%1/").arg(i + 1);
            ci.Set(r + QStringLiteral("xPos"), QVariantList{xs[i]});
            ci.Set(r + QStringLiteral("yPos"), QVariantList{ys[i]});
            ci.Set(r + QStringLiteral("width"), QVariantList{ws[i]});
            ci.Set(r + QStringLiteral("height"), QVariantList{0.1});
        }
        const auto x = [&](int i) {
            return ci.Get(QStringLiteral("/page1/rect%1/xPos").arg(i)).toList()[0].toDouble();
        };
        auto* menu = w.findChild<QMenu*>(QStringLiteral("EditArrange"));
        const auto act = [&](const char* name) {
            return w.findChild<QAction*>(QStringLiteral("EditArrange.") + QLatin1String(name));
        };
        // one selected: nothing to line up
        w.selectWidget(QStringLiteral("/page1/rect1"), QStringLiteral("new"));
        emit menu->aboutToShow();
        QVERIFY(!act("AlignLeft")->isEnabled());
        w.selectWidget(QStringLiteral("/page1/rect2"), QStringLiteral("add"));
        emit menu->aboutToShow();
        QVERIFY(act("AlignLeft")->isEnabled());
        QVERIFY(!act("DistributeAcross")->isEnabled());
        w.selectWidget(QStringLiteral("/page1/rect3"), QStringLiteral("add"));
        emit menu->aboutToShow();
        QVERIFY(act("DistributeAcross")->isEnabled());

        // left edges: at the leftmost (0.15)
        act("AlignLeft")->trigger();
        QTRY_VERIFY(std::abs(x(2) - 0.25) < 0.002);
        QVERIFY(std::abs(x(1) - 0.2) < 0.002);
        QVERIFY(std::abs(x(3) - 0.2) < 0.002);
        w.document()->undo(); // (one step)
        QTRY_VERIFY(std::abs(x(2) - 0.5) < 1e-9);
        QCOMPARE(x(3), 0.7);
        // spaced across: the gaps between them equal (0.1), the outer two
        // staying
        act("DistributeAcross")->trigger();
        QTRY_VERIFY(std::abs(x(2) - 0.45) < 0.002);
        QVERIFY(std::abs(x(1) - 0.2) < 0.002);
        QVERIFY(std::abs(x(3) - 0.7) < 0.002);
    }

    // Veusz ControlResizableBox: a rect is resized by its corners, moved by
    // its edges and rotated by the handle on its top edge
    void dragShape() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("rect.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('rect', name='rect1', autoadd=False)\nTo('rect1')\n"
                    "Set('xPos', [0.5])\nSet('yPos', [0.5])\n"
                    "Set('width', [0.2])\nSet('height', [0.4])\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(view->shapeBoxes().empty());
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        tree->setCurrentIndex(model->index(0, 0, model->index(0, 0, model->index(0, 0))));
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/rect1"));
        QCOMPARE(view->shapeBoxes().size(), size_t(1));
        const feusz::render::ShapeBox box = view->shapeBoxes()[0];
        const double cm = 720.0 / 25.4;

        // (the document's, as the editor shows it)
        auto value = [&](const QString& name) {
            return w.document()
                ->resolveSetting(nullptr, QStringLiteral("/page1/rect1/") + name)
                ->toUIText();
        };
        auto near = [&](const char* name, double expected) {
            bool ok = false;
            const double v = value(QLatin1String(name)).toDouble(&ok);
            if (!ok || std::abs(v - expected) > 0.005)
                qWarning() << name << value(QLatin1String(name));
            return ok && std::abs(v - expected) <= 0.005;
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(to).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        };

        // the bottom right corner, 1cm right and down: the top left stays
        drag(box.corner(3), box.corner(3) + QPointF(cm, cm));
        QTRY_VERIFY(value(QStringLiteral("width")) != QStringLiteral("0.2"));
        QVERIFY(near("width", 0.3));
        QVERIFY(near("height", 0.6));
        QVERIFY(near("xPos", 0.55));
        QVERIFY(near("yPos", 0.4));
        QAction* undo = action(&w, QStringLiteral("&Undo adjust shape"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("width")), QStringLiteral("0.2"));

        // the left edge, 1cm right: moved (not at its middle, which resizes)
        const QPointF left = (3 * box.corner(0) + box.corner(2)) / 4;
        drag(left, left + QPointF(cm, 0));
        QTRY_VERIFY(near("xPos", 0.6));
        QVERIFY(near("yPos", 0.5));
        QCOMPARE(value(QStringLiteral("width")), QStringLiteral("0.2"));
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("xPos")), QStringLiteral("0.5"));

        // the rotator, to the right of the centre: a quarter turn
        // (the angle is not rounded: within the half pixel of the mouse's
        // position, whatever the view's scale)
        drag(view->pagePos(view->rotatorPos(box)), box.center + QPointF(2 * cm, 0));
        QTRY_VERIFY(value(QStringLiteral("rotate")) != QStringLiteral("0"));
        QVERIFY2(std::abs(value(QStringLiteral("rotate")).toDouble() - 90) < 0.5,
                 qPrintable(value(QStringLiteral("rotate"))));
        QTRY_VERIFY(std::abs(view->shapeBoxes()[0].angle - 90) < 0.5);
    }

    // Veusz ControlKey: a key is dragged anywhere in it; dropped near a
    // place keys are aligned to it takes its name, elsewhere fractions
    void dragKey() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("key.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=True)\nTo('graph1')\n"
                    "Add('xy', name='xy1')\nTo('xy1')\n"
                    "Set('xData', [1, 2, 3])\nSet('yData', [1, 2, 3])\n"
                    "Set('key', 'A line')\nTo('..')\n"
                    "Add('key', name='key1')\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(!view->keyBox());
        view->setSelectedPath(QStringLiteral("/page1/graph1/key1"));
        QVERIFY(view->keyBox());
        const QRectF box = *view->keyBox();
        QVERIFY(view->selectedKey());
        const QRectF graph = view->selectedKey()->parent; // (within its axes)
        const double th = view->selectedKey()->textheight;

        auto value = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/graph1/key1/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        // (selected in the tree too, for its settings)
        emit view->widgetClicked(QStringLiteral("/page1/graph1/key1"));
        QTRY_COMPARE(value(QStringLiteral("horzPosn")), QStringLiteral("right"));
        auto drag = [&](QPointF by) {
            const QPointF from = view->keyBox()->center();
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(from + by).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(from + by).toPoint());
        };

        // to a fifth right of and above the graph's middle (its centre
        // snaps): manual, as fractions from the left and bottom
        const QPointF to = graph.center() + QPointF(graph.width(), -graph.height()) / 5;
        drag(to - box.center());
        QTRY_COMPARE(value(QStringLiteral("horzPosn")), QStringLiteral("manual"));
        QCOMPARE(value(QStringLiteral("vertPosn")), QStringLiteral("manual"));
        const QRectF manual = *view->keyBox();
        QVERIFY(std::abs(manual.center().x() - to.x()) < 3 / view->zoomFactor());
        const double hm = value(QStringLiteral("horzManual")).toDouble();
        QVERIFY2(std::abs(hm - (manual.left() - graph.left()) / graph.width()) < 1e-3,
                 qPrintable(value(QStringLiteral("horzManual"))));
        QAction* undo = action(&w, QStringLiteral("&Undo move key"));
        QVERIFY(undo);

        // to the top left, a few pixels short of it: snapped
        const QPointF target =
            graph.topLeft() + QPointF(th, th) + QPointF(4, 4) / view->zoomFactor();
        drag(target - view->keyBox()->topLeft());
        QTRY_COMPARE(value(QStringLiteral("horzPosn")), QStringLiteral("left"));
        QCOMPARE(value(QStringLiteral("vertPosn")), QStringLiteral("top"));
        QTRY_VERIFY(std::abs(view->keyBox()->left() - (graph.left() + th)) < 1e-6);

        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("horzPosn")), QStringLiteral("manual"));
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("horzPosn")), QStringLiteral("right"));
        QCOMPARE(*view->keyBox(), box);
    }

    // Veusz ControlLine: a line's ends are dragged alone, the line by
    // both; values that did not move are kept
    void dragLine() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("line.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('line', name='line1', autoadd=False)\nTo('line1')\n"
                    "Set('xPos', [0.2])\nSet('yPos', [0.5])\n"
                    "Set('length', [0.5])\nSet('angle', [0])\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(view->lineBoxes().empty());
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        tree->setCurrentIndex(model->index(0, 0, model->index(0, 0, model->index(0, 0))));
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/line1"));
        QCOMPARE(view->lineBoxes().size(), size_t(1));
        const feusz::render::LineBox line = view->lineBoxes()[0];
        const double cm = 720.0 / 25.4;

        auto value = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/line1/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(to).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        };

        // the second end 1cm up: its length and angle, the first end kept
        drag(line.p2, line.p2 - QPointF(0, cm));
        QTRY_VERIFY(value(QStringLiteral("angle")) != QStringLiteral("0"));
        const double angle = value(QStringLiteral("angle")).toDouble();
        QVERIFY2(std::abs(angle - (360 - std::atan(0.2) * 180 / std::numbers::pi)) < 0.5,
                 qPrintable(value(QStringLiteral("angle"))));
        QVERIFY2(std::abs(value(QStringLiteral("length")).toDouble() - std::hypot(5, 1) / 10) <
                     0.005,
                 qPrintable(value(QStringLiteral("length"))));
        QCOMPARE(value(QStringLiteral("xPos")), QStringLiteral("0.2"));
        QCOMPARE(value(QStringLiteral("yPos")), QStringLiteral("0.5"));
        QAction* undo = action(&w, QStringLiteral("&Undo adjust lines"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("angle")), QStringLiteral("0"));

        // the line, by its middle 1cm right: moved, as long as it was
        drag((line.p1 + line.p2) / 2, (line.p1 + line.p2) / 2 + QPointF(cm, 0));
        QTRY_VERIFY(value(QStringLiteral("xPos")) != QStringLiteral("0.2"));
        QVERIFY(std::abs(value(QStringLiteral("xPos")).toDouble() - 0.3) < 0.005);
        QCOMPARE(value(QStringLiteral("yPos")), QStringLiteral("0.5"));
        QCOMPARE(value(QStringLiteral("length")), QStringLiteral("0.5"));
        QCOMPARE(value(QStringLiteral("angle")), QStringLiteral("0"));
        QTRY_VERIFY(std::abs(view->lineBoxes()[0].p1.x() - (line.p1.x() + cm)) < 2);
    }

    // Veusz ControlAxisLine: an axis' ends and line move it, the handles
    // beside it zoom it, a double click on one resets that end
    void dragAxis() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("axis.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=True)\nTo('graph1')\n"
                    "Set('x/min', 0.)\nSet('x/max', 10.)\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(!view->axisBox());
        emit view->widgetClicked(QStringLiteral("/page1/graph1/x"));
        QTRY_COMPARE(view->selectedPath(), QStringLiteral("/page1/graph1/x"));
        QVERIFY(view->axisBox());
        const feusz::render::AxisBox axis = *view->axisBox();
        QVERIFY(axis.horizontal && axis.zoomable);
        const double len = axis.maxpos - axis.minpos;

        auto value = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/graph1/x/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            if (auto* s = qobject_cast<QSlider*>(e))
                return QString::number(s->value());
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        auto drag = [&](QPointF from, QPointF to) {
            QTest::mousePress(view, Qt::LeftButton, {}, view->viewPos(from).toPoint());
            QTest::mouseMove(view, view->viewPos(to).toPoint());
            QTest::mouseRelease(view, Qt::LeftButton, {}, view->viewPos(to).toPoint());
        };
        auto near = [&](const char* name, double expected, double tol) {
            bool ok = false;
            const double v = value(QLatin1String(name)).toDouble(&ok);
            if (!ok || std::abs(v - expected) > tol)
                qWarning() << name << value(QLatin1String(name));
            return ok && std::abs(v - expected) <= tol;
        };

        // the left end, a quarter along: lowerPosition
        drag(view->axisHandle(axis, 0), view->axisHandle(axis, 0) + QPointF(len / 4, 0));
        QTRY_VERIFY(near("lowerPosition", 0.25, 0.006));
        QVERIFY(near("upperPosition", 1, 0));
        QAction* undo = action(&w, QStringLiteral("&Undo adjust axis"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_VERIFY(near("lowerPosition", 0, 0));

        // the line, half the graph up: otherPosition
        const QPointF mid((axis.minpos + axis.maxpos) / 2, axis.axispos);
        drag(mid, mid - QPointF(0, axis.maxposn.height() / 2));
        QTRY_VERIFY(near("otherPosition", 0.5, 0.006));
        undo->trigger();
        QTRY_VERIFY(near("otherPosition", 0, 0));

        // the range's left end, a tenth along: min is about 1
        drag(view->axisHandle(axis, 2), view->axisHandle(axis, 2) + QPointF(len / 10, 0));
        QTRY_VERIFY(near("min", 1, 0.05));
        QCOMPARE(value(QStringLiteral("max")), QStringLiteral("10"));
        // a double click on it: Auto
        const auto zoomed = *view->axisBox();
        QTest::mouseDClick(view, Qt::LeftButton, {},
                           view->viewPos(view->axisHandle(zoomed, 2)).toPoint());
        QTRY_COMPARE(value(QStringLiteral("min")), QStringLiteral("Auto"));
        QAction* undoReset = action(&w, QStringLiteral("&Undo reset axis"));
        QVERIFY(undoReset);
    }

    // plan §8.2: a selected 3D scene is rotated by dragging inside it (a
    // click there still chooses), zoomed by the wheel over it, and seen
    // from a side chosen in the page's menu
    void sceneMouse() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Remove(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("scene3d"));
        ci.To(QStringLiteral("scene3d1"));
        ci.Add(QStringLiteral("graph3d"));
        auto* view = w.findChild<PageView*>();
        w.selectWidget(QStringLiteral("/page1/scene3d1"), QStringLiteral("new"));
        QTRY_VERIFY(view->sceneBox().has_value());
        const auto get = [&](const char* name) {
            return ci.Get(QStringLiteral("/page1/scene3d1/") + QLatin1String(name));
        };
        // the views: the side named nearest the viewer (its face drawn
        // larger than the opposite one)
        const auto face = [&](int axis, bool high) {
            const auto c = view->sceneBox()->corners();
            QRectF r;
            for (int i = 0; i < 8; ++i)
                if (bool(i & (1 << axis)) == high)
                    r |= QRectF(c[size_t(i)], QSizeF(1e-9, 1e-9));
            return r.width() * r.height();
        };
        const auto nearer = [&](int axis, bool high) {
            return face(axis, high) > face(axis, !high);
        };
        QMenu* menu = w.createPageMenu();
        auto* views = menu->findChild<QMenu*>(QStringLiteral("SceneViews"));
        QVERIFY(views);
        const struct {
            const char* name;
            int axis;
            bool high;
        } sides[] = {{"Front", 2, false}, {"Back", 2, true}, {"Left", 0, false},
                     {"Right", 0, true},  {"Top", 1, true},  {"Bottom", 1, false}};
        for (const auto& side : sides) {
            views->findChild<QAction*>(QStringLiteral("SceneView.") + QLatin1String(side.name))
                ->trigger();
            QTRY_VERIFY(view->sceneBox().has_value());
            QVERIFY2(nearer(side.axis, side.high), side.name);
        }
        menu->findChild<QAction*>(QStringLiteral("SceneView.Isometric"))->trigger();
        QVERIFY(nearer(0, true) && nearer(1, true) && nearer(2, false));
        delete menu;
        w.document()->undo(); // (each one step)
        QCOMPARE(get("xRotation").toDouble(), 90.0);

        // the wheel: the size from Auto, then larger
        QCOMPARE(get("size").toString(), QStringLiteral("Auto"));
        const QRectF b = view->sceneBox()->bounds;
        const QPointF mid = view->viewPos(b.center());
        const auto wheel = [&](int delta) {
            QWheelEvent e(mid, view->mapToGlobal(mid), QPoint(), QPoint(0, delta), Qt::NoButton, {},
                          Qt::NoScrollPhase, false);
            QApplication::sendEvent(view, &e);
        };
        wheel(120);
        QTRY_VERIFY(get("size").toString() != QStringLiteral("Auto"));
        const double size = get("size").toDouble();
        QVERIFY(size > 0);
        wheel(120);
        QTRY_VERIFY(get("size").toDouble() > size * 1.05);

        // (plan §8.2) dragging inside with Shift: panned, the box drawn
        // with it meanwhile, as one step
        const double pixel = view->displayList().pageSize().width() / view->pageRect().width();
        const QPointF corner0 = view->sceneBox()->corners()[0];
        const double rotX = get("xRotation").toDouble();
        QTest::mousePress(view, Qt::LeftButton, Qt::ShiftModifier, mid.toPoint());
        QTest::mouseMove(view, (mid + QPointF(40, -20)).toPoint());
        const QPointF moved = view->sceneBox()->corners()[0] - corner0;
        QVERIFY2(std::abs(moved.x() - 40 * pixel) < 1e-6 && std::abs(moved.y() + 20 * pixel) < 1e-6,
                 qPrintable(QStringLiteral("%1 %2").arg(moved.x()).arg(moved.y())));
        QTest::mouseRelease(view, Qt::LeftButton, Qt::ShiftModifier,
                            (mid + QPointF(40, -20)).toPoint());
        QTRY_VERIFY(get("xOffset").toDouble() != 0);
        // (rounded to two or three figures)
        QVERIFY(std::abs(get("xOffset").toDouble() - 40 * pixel / b.width()) < 0.005);
        QVERIFY(std::abs(get("yOffset").toDouble() + 20 * pixel / b.height()) < 0.005);
        QCOMPARE(get("xRotation").toDouble(), rotX);
        // (drawn there: the box's corner moved as far)
        QTRY_VERIFY((view->sceneBox()->corners()[0] - corner0 - moved).manhattanLength() <
                    2 * pixel);
        w.document()->undo();
        QTRY_COMPARE(get("xOffset").toDouble(), 0.0);
        QCOMPARE(get("yOffset").toDouble(), 0.0);

        // dragging inside: rotated
        const double y0 = get("yRotation").toDouble();
        QTest::mousePress(view, Qt::LeftButton, {}, mid.toPoint());
        QTest::mouseMove(view, (mid + QPointF(20, 0)).toPoint());
        QTest::mouseRelease(view, Qt::LeftButton, {}, (mid + QPointF(20, 0)).toPoint());
        QTRY_VERIFY(get("yRotation").toDouble() != y0);
        // a click inside: not rotated, the scene chosen (Feusz' 3D drawing
        // is the scene's); from the page too
        const double y1 = get("yRotation").toDouble();
        const QPointF corner = view->viewPos(view->sceneBox()->corners()[3]);
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        QTest::mouseClick(view, Qt::LeftButton, {}, corner.toPoint());
        QTRY_COMPARE(view->selectedPath(), QStringLiteral("/page1/scene3d1"));
        QTest::mouseClick(view, Qt::LeftButton, {}, mid.toPoint());
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/scene3d1"));
        QCOMPARE(get("yRotation").toDouble(), y1);
    }

    // Veusz ControlSceneRotation: dragging a scene's controls rotates it
    void rotateScene() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("scene.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('scene3d', name='scene1', autoadd=False)\nTo('scene1')\n"
                    "Set('xRotation', 0.)\nSet('yRotation', 0.)\nSet('zRotation', 0.)\n"
                    "Add('graph3d', name='graph1', autoadd=True)\n");
        }
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        QVERIFY(!view->sceneBox());
        emit view->widgetClicked(QStringLiteral("/page1/scene1"));
        QTRY_COMPARE(view->selectedPath(), QStringLiteral("/page1/scene1"));
        QVERIFY(view->sceneBox());
        QVERIFY(view->marginBox()); // (and its margins)
        if (const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(view->grab().save(QFileInfo(shot).path() + QLatin1Char('/') +
                                      QFileInfo(shot).completeBaseName() +
                                      QStringLiteral("-scene.png")));

        auto value = [&](const QString& name) {
            QWidget* e = nullptr;
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/scene1/") + name)
                        e = feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            if (auto* l = qobject_cast<QLineEdit*>(e))
                return l->text();
            // (a slider and its number: Veusz FloatSlider)
            if (auto* l = e ? e->findChild<QLineEdit*>() : nullptr)
                return l->text();
            auto* c = qobject_cast<QComboBox*>(e);
            return c ? c->currentText() : QString();
        };
        auto drag = [&](int mode, QPoint by) {
            const QPoint from = view->sceneControl(mode).center().toPoint();
            QTest::mousePress(view, Qt::LeftButton, {}, from);
            QTest::mouseMove(view, from + by);
            QTest::mouseRelease(view, Qt::LeftButton, {}, from + by);
        };

        // left and right by 10 pixels: 10 degrees about y
        const auto before = view->sceneBox()->corners();
        drag(2, QPoint(10, 0));
        QTRY_VERIFY(value(QStringLiteral("yRotation")).toDouble() == -10);
        QCOMPARE(value(QStringLiteral("xRotation")).toDouble(), 0.0);
        QTRY_VERIFY(view->sceneBox()->corners() != before);
        QAction* undo = action(&w, QStringLiteral("&Undo rotate scene"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_COMPARE(value(QStringLiteral("yRotation")).toDouble(), 0.0);
        // up and down: about x
        drag(1, QPoint(0, 10));
        QTRY_VERIFY(value(QStringLiteral("xRotation")).toDouble() == -10);
    }

    // Veusz' History* boxes in the import dialog: what they held, and the
    // entries used, back when it is opened again; its last tab; help;
    // (Feusz) a file dropped on it
    // (Feusz, dataset hierarchy H2) the Folder box: $BASENAME by default,
    // its text kept (not the document's folders); several files, each
    // into its folder, one undo step; folders that cannot be refused
    void importFolders() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QDir(tmp.path()).mkpath(QStringLiteral("exp 1"));
        const QString one = tmp.filePath(QStringLiteral("exp 1/one.csv"));
        const QString two = tmp.filePath(QStringLiteral("exp 1/two.data.csv"));
        for (const QString& f : {one, two}) {
            QFile file(f);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("a,b\n1,2\n3,4\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        auto names = [&] {
            QStringList out;
            for (const auto& kv : doc.datasets())
                out << kv.first;
            return out.join(u' ');
        };
        w.findChild<QAction*>(QStringLiteral("DataImport"))->trigger();
        auto* d = w.findChild<ImportDialog*>();
        QVERIFY(d);
        auto* folder = d->findChild<QComboBox*>(QStringLiteral("Folder"));
        auto* target = d->findChild<QLabel*>(QStringLiteral("ImportTarget"));
        auto* count = d->findChild<QLabel*>(QStringLiteral("FileCount"));
        QVERIFY(folder && target && count);
        QCOMPARE(d->folder(), QStringLiteral("$BASENAME"));
        d->setFileName(one);
        d->guessTab();
        QCOMPARE(d->folderFor(one), QStringLiteral("one"));
        QVERIFY2(target->text().contains(QLatin1String("'one'")), qPrintable(target->text()));
        QVERIFY(count->isHidden());
        d->doImport();
        QCOMPARE(names(), QStringLiteral("one/a one/b"));
        // (into it again: said)
        QVERIFY2(target->text().contains(QLatin1String("2 dataset(s)")), qPrintable(target->text()));
        // the variables, and folders in folders
        QCOMPARE(d->folderFor(two), QStringLiteral("two.data"));
        d->setFolder(QStringLiteral("$DIRNAME/$FILENAME"));
        QCOMPARE(d->folderFor(two), QStringLiteral("exp 1/two.data.csv"));
        d->setFolder(QStringLiteral("/runs//$BASENAME/"));
        QCOMPARE(d->folderFor(two), QStringLiteral("runs/two.data"));
        // (the document's folders offered)
        QVERIFY(folder->findText(QStringLiteral("one")) >= 0);
        // refused: odd folders, and several files into one
        d->setFolder(QStringLiteral("a/../b"));
        QVERIFY(!d->importButton()->isEnabled());
        QVERIFY(target->text().contains(QLatin1String("cannot be used")));
        d->setFolder(QStringLiteral("all"));
        d->setFileNames({one, two});
        QCOMPARE(d->fileNames(), (QStringList{one, two}));
        QCOMPARE(d->fileName(), one);
        QVERIFY(count->isVisible());
        QCOMPARE(count->text(), QStringLiteral("2 file(s)"));
        QVERIFY(!d->importButton()->isEnabled());
        // several files, each into its own folder: one undo step
        d->setFolder(QStringLiteral("$BASENAME"));
        QVERIFY(d->importButton()->isEnabled());
        const int steps = int(doc.undoDescriptions().size());
        d->doImport();
        QCOMPARE(names(), QStringLiteral("one/a one/b two.data/a two.data/b"));
        QCOMPARE(int(doc.undoDescriptions().size()), steps + 1);
        QVERIFY(d->lastResult().contains(QStringLiteral("two.data.csv:")));
        // (linked, each to its file)
        QVERIFY(doc.datasets().at(QStringLiteral("two.data/a")).link);
        doc.undo();
        QCOMPARE(names(), QStringLiteral("one/a one/b"));
        // the top level
        d->setFileName(two);
        d->setFolder(QString());
        QVERIFY(target->text().contains(QLatin1String("top level")));
        d->doImport();
        QVERIFY(doc.dataset(QStringLiteral("a")));

        // dropped: several files
        {
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(one), QUrl::fromLocalFile(two)});
            QDragEnterEvent enter(DragPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton,
                                  Qt::NoModifier);
            QApplication::sendEvent(d, &enter);
            QVERIFY(enter.isAccepted());
            QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(d, &drop);
            QCOMPARE(d->fileNames(), (QStringList{QDir::toNativeSeparators(one),
                                                  QDir::toNativeSeparators(two)}));
        }

        // Different extensions are reported before committing a batch.
        const QString other = tmp.filePath(QStringLiteral("exp 1/other.txt"));
        QVERIFY(QFile::copy(two, other));
        d->setFileNames({one, other});
        d->setFolder(QStringLiteral("$BASENAME"));
        QVERIFY(target->text().contains(QStringLiteral("other.txt")));
        QVERIFY(d->importButton()->isEnabled());
        d->setFolder(QStringLiteral("$DIRNAME"));
        QVERIFY(!d->importButton()->isEnabled());
        QVERIFY(target->text().contains(QStringLiteral("unique folder")));
        const QString before = names();
        d->doImport();
        QCOMPARE(names(), before);

        // its text kept, not the document's folders
        d->setFolder(QStringLiteral("$DIRNAME"));
        d->close();
        QCOMPARE(feusz::Preferences::instance().value(
                     QStringLiteral("ImportDialog_Folder_HistoryValueCombo")),
                 QVariant(QStringLiteral("$DIRNAME")));
        QTRY_VERIFY(!w.findChild<ImportDialog*>());
        w.findChild<QAction*>(QStringLiteral("DataImport"))->trigger();
        d = w.findChild<ImportDialog*>();
        QCOMPARE(d->folder(), QStringLiteral("$DIRNAME"));
        d->reset();
        QCOMPARE(d->folder(), QStringLiteral("$BASENAME"));
    }

    void importDialogHistory() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString csv = tmp.filePath(QStringLiteral("table.csv"));
        const QString dat = tmp.filePath(QStringLiteral("values.dat"));
        for (const QString& f : {csv, dat}) {
            QFile file(f);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("1 2\n3 4\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QAction* open = w.findChild<QAction*>(QStringLiteral("DataImport"));
        open->trigger();
        auto* d = w.findChild<ImportDialog*>();
        QVERIFY(d);
        d->setFolder(QString()); // (the top level, as before folders)
        QCOMPARE(d->tabs()->currentIndex(), 0);
        // (Veusz' defaults)
        auto* prefix = d->findChild<QComboBox*>(QStringLiteral("Prefix"));
        QCOMPARE(prefix->currentText(), QString());
        QVERIFY(prefix->findText(QStringLiteral("$FILENAME")) >= 0);
        QVERIFY(d->findChild<QCheckBox*>(QStringLiteral("Linked"))->isChecked());
        QVERIFY(d->findChild<QCheckBox*>(QStringLiteral("IgnoreText"))->isChecked());

        d->setFileName(dat);
        d->findChild<QComboBox*>(QStringLiteral("Descriptor"))->setEditText(QStringLiteral("a b"));
        d->findChild<QCheckBox*>(QStringLiteral("Blocks"))->setChecked(true);
        d->findChild<QCheckBox*>(QStringLiteral("Linked"))->setChecked(false);
        prefix->setEditText(QStringLiteral("p_"));
        auto* twod = d->findChild<QWidget*>(QStringLiteral("TwoDTab"));
        twod->findChild<QComboBox*>(QStringLiteral("Datasets"))->setEditText(QStringLiteral("m"));
        auto* nd = d->findChild<QWidget*>(QStringLiteral("NDTab"));
        // (the same box name in two tabs, each kept apart)
        nd->findChild<QComboBox*>(QStringLiteral("Mode"))->setCurrentIndex(1);
        auto* csvTab = d->findChild<QWidget*>(QStringLiteral("CsvTab"));
        d->tabs()->setCurrentWidget(csvTab);
        csvTab->findChild<QComboBox*>(QStringLiteral("Delimiter"))
            ->setEditText(QStringLiteral(";"));
        csvTab->findChild<QSpinBox*>(QStringLiteral("RowsIgnore"))->setValue(2);
        // help on each way of writing files
        csvTab->findChild<QPushButton*>(QStringLiteral("HelpButton"))->click();
        auto* csvHelp = d->findChild<QDialog*>(QStringLiteral("CsvImportHelp"));
        QVERIFY(csvHelp && csvHelp->isVisible());
        QVERIFY(csvHelp->findChild<QTextBrowser*>()->toPlainText().contains(
            QStringLiteral("Headers")));
        csvHelp->close();
        d->findChild<QWidget*>(QStringLiteral("StandardTab"))
            ->findChild<QPushButton*>(QStringLiteral("HelpButton"))
            ->click();
        auto* help = d->findChild<QDialog*>(QStringLiteral("ImportHelp"));
        QVERIFY(help && help->findChild<QTextBrowser*>()->toPlainText().contains(
                            QStringLiteral("descriptor")));
        help->close();

        d->close();
        QTRY_VERIFY(!w.findChild<ImportDialog*>());
        open->trigger();
        d = w.findChild<ImportDialog*>();
        QVERIFY(d);
        d->setFolder(QString()); // (the top level, as before folders)
        QTRY_COMPARE(d->fileName(), dat);
        QCOMPARE(d->tabs()->currentWidget()->objectName(), QStringLiteral("CsvTab"));
        QCOMPARE(d->findChild<QComboBox*>(QStringLiteral("Descriptor"))->currentText(),
                 QStringLiteral("a b"));
        QVERIFY(d->findChild<QCheckBox*>(QStringLiteral("Blocks"))->isChecked());
        QVERIFY(!d->findChild<QCheckBox*>(QStringLiteral("Linked"))->isChecked());
        prefix = d->findChild<QComboBox*>(QStringLiteral("Prefix"));
        QCOMPARE(prefix->currentText(), QStringLiteral("p_"));
        QVERIFY(prefix->findText(QStringLiteral("$FILENAME")) >= 0); // (still offered)
        QCOMPARE(d->findChild<QWidget*>(QStringLiteral("TwoDTab"))
                     ->findChild<QComboBox*>(QStringLiteral("Datasets"))
                     ->currentText(),
                 QStringLiteral("m"));
        QCOMPARE(d->findChild<QWidget*>(QStringLiteral("NDTab"))
                     ->findChild<QComboBox*>(QStringLiteral("Mode"))
                     ->currentIndex(),
                 1);
        QCOMPARE(d->findChild<QWidget*>(QStringLiteral("TwoDTab"))
                     ->findChild<QComboBox*>(QStringLiteral("Mode"))
                     ->currentIndex(),
                 0);
        csvTab = d->findChild<QWidget*>(QStringLiteral("CsvTab"));
        auto* delimiter = csvTab->findChild<QComboBox*>(QStringLiteral("Delimiter"));
        QCOMPARE(delimiter->currentText(), QStringLiteral(";"));
        QVERIFY(delimiter->findText(QStringLiteral("{tab}")) >= 0); // (its own choices)
        QCOMPARE(csvTab->findChild<QSpinBox*>(QStringLiteral("RowsIgnore"))->value(), 2);
        // Reset: the values, not the entries remembered
        d->reset();
        QCOMPARE(d->findChild<QComboBox*>(QStringLiteral("Prefix"))->currentText(), QString());
        QVERIFY(d->findChild<QComboBox*>(QStringLiteral("Prefix"))->findText(QStringLiteral("p_")) >=
                0);

        // a file dropped on the dialog: read with the tab for its kind
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(csv)});
        QDragEnterEvent enter(DragPoint(5, 5), Qt::CopyAction, &mime, Qt::LeftButton,
                              Qt::NoModifier);
        QApplication::sendEvent(d, &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(d, &drop);
        QCOMPARE(QDir::fromNativeSeparators(d->fileName()), csv);
        QCOMPARE(d->tabs()->currentWidget()->objectName(), QStringLiteral("CsvTab"));
        QVERIFY(d->importButton()->isEnabled());
        d->close();
    }

    // Veusz ImportDialog: a file previewed and imported with the Standard
    // and CSV tabs, with a prefix and tags; undoable
    void importDialog() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dat = tmp.filePath(QStringLiteral("values.dat"));
        const QString csv = tmp.filePath(QStringLiteral("table.csv"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2\n3 4\n5 x\n");
            QFile g(csv);
            QVERIFY(g.open(QIODevice::WriteOnly));
            g.write("a,b\n1,2\n3,4\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QAction* open = w.findChild<QAction*>(QStringLiteral("DataImport"));
        QVERIFY(open);
        QCOMPARE(open->shortcut(), QKeySequence(QStringLiteral("Ctrl+I")));
        open->trigger();
        auto* d = w.findChild<ImportDialog*>();
        QVERIFY(d);
        d->setFolder(QString()); // (the top level, as before folders)
        open->trigger(); // (the same one again)
        QCOMPARE(w.findChildren<ImportDialog*>().size(), 1);
        QVERIFY(!d->importButton()->isEnabled()); // (no file)

        // a text file: previewed, read with a descriptor
        d->setFileName(dat);
        QVERIFY(d->importButton()->isEnabled());
        auto* preview = d->findChild<QWidget*>(QStringLiteral("StandardTab"))
                            ->findChild<QPlainTextEdit*>(QStringLiteral("Preview"));
        QVERIFY(preview->toPlainText().startsWith(QLatin1String("1 2\n3 4")));
        d->findChild<QComboBox*>(QStringLiteral("Descriptor"))->setEditText(QStringLiteral("x y"));
        d->findChild<QComboBox*>(QStringLiteral("Prefix"))->setEditText(QStringLiteral("p_"));
        d->findChild<QComboBox*>(QStringLiteral("Tags"))->setEditText(QStringLiteral("t1 t2"));
        d->importButton()->click();
        const QStringList result = d->lastResult();
        QVERIFY2(result.contains(QStringLiteral("1 conversions failed for dataset \"y\"")),
                 qPrintable(result.join(QLatin1Char('|'))));
        QVERIFY(result.contains(QStringLiteral("p_x: 1D (length 3)")));
        QVERIFY(result.contains(QStringLiteral("p_y: 1D (length 3)")));
        QVERIFY(result.last().startsWith(QLatin1String("Datasets were linked to file")));
        QCOMPARE(preview->toPlainText(), result.join(QLatin1Char('\n')));
        // in the document, tagged
        auto* data = w.findChild<DataBrowser*>()->view();
        const auto row = [&](const QString& name) -> QTreeWidgetItem* {
            for (int i = 0; i < data->topLevelItemCount(); ++i)
                if (data->topLevelItem(i)->text(0) == name)
                    return data->topLevelItem(i);
            return nullptr;
        };
        QTRY_VERIFY(row(QStringLiteral("p_x")));
        QCOMPARE(row(QStringLiteral("p_x"))->text(data->columnCount() - 1),
                 QStringLiteral("t1 t2"));
        QAction* undo = action(&w, QStringLiteral("&Undo import data"));
        QVERIFY(undo);
        undo->trigger();
        QTRY_VERIFY(!row(QStringLiteral("p_x")));

        // a CSV file: its tab chosen by its extension, the rows shown
        d->reset();
        d->setFolder(QString());
        d->setFileName(csv);
        d->guessTab();
        QCOMPARE(d->tabs()->currentWidget()->objectName(), QStringLiteral("CsvTab"));
        auto* table = d->findChild<QTableWidget*>(QStringLiteral("CsvPreview"));
        QTRY_COMPARE(table->rowCount(), 3);
        QCOMPARE(table->columnCount(), 2);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("b"));
        if (const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(d->grab().save(QFileInfo(shot).path() + QLatin1Char('/') +
                                   QFileInfo(shot).completeBaseName() +
                                   QStringLiteral("-import.png")));
        // (a delimiter of two characters cannot be read)
        auto* delim = d->findChild<QComboBox*>(QStringLiteral("Delimiter"));
        delim->setEditText(QStringLiteral(",,"));
        QVERIFY(!d->importButton()->isEnabled());
        delim->setEditText(QStringLiteral(","));
        QVERIFY(d->importButton()->isEnabled());
        d->findChild<QCheckBox*>(QStringLiteral("Linked"))->setChecked(false);
        d->importButton()->click();
        QCOMPARE(d->lastResult(), (QStringList{QStringLiteral("Imported data for datasets:"),
                                               QStringLiteral("a: 1D (length 2)"),
                                               QStringLiteral("b: 1D (length 2)")}));
        QCOMPARE(table->rowCount(), 3); // (the result)
        QTRY_VERIFY(row(QStringLiteral("a")) && row(QStringLiteral("b")));
        QVERIFY(action(&w, QStringLiteral("&Undo import CSV data")));

        // a matrix with the 2D tab, its X range given; results and
        // problems shown in its preview
        const QString mat = tmp.filePath(QStringLiteral("matrix.txt"));
        {
            QFile f(mat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2 3\n4 5 6\n");
        }
        d->reset();
        d->setFolder(QString());
        auto* twod = d->findChild<QWidget*>(QStringLiteral("TwoDTab"));
        d->tabs()->setCurrentWidget(twod);
        d->setFileName(mat);
        auto* twodPreview = twod->findChild<QPlainTextEdit*>(QStringLiteral("Preview"));
        QVERIFY(twodPreview->toPlainText().startsWith(QLatin1String("1 2 3")));
        d->importButton()->click();
        QCOMPARE(twodPreview->toPlainText(),
                 QStringLiteral("At least one dataset needs to be given"));
        twod->findChild<QComboBox*>(QStringLiteral("Datasets"))->setEditText(QStringLiteral("img"));
        twod->findChild<QComboBox*>(QStringLiteral("XMin"))->setEditText(QStringLiteral("10"));
        twod->findChild<QComboBox*>(QStringLiteral("XMax"))->setEditText(QStringLiteral("40"));
        auto* gridAtEdge = twod->findChild<QCheckBox*>(QStringLiteral("GridAtEdge"));
        gridAtEdge->setChecked(true); // (clears and disables the ranges)
        QVERIFY(twod->findChild<QComboBox*>(QStringLiteral("XMin"))->currentText().isEmpty());
        QVERIFY(!twod->findChild<QComboBox*>(QStringLiteral("XMin"))->isEnabled());
        gridAtEdge->setChecked(false);
        twod->findChild<QComboBox*>(QStringLiteral("XMin"))->setEditText(QStringLiteral("10"));
        twod->findChild<QComboBox*>(QStringLiteral("XMax"))->setEditText(QStringLiteral("40"));
        QVERIFY(!twod->findChild<QComboBox*>(QStringLiteral("CsvDelimiter"))->isEnabled());
        d->importButton()->click();
        QCOMPARE(twodPreview->toPlainText(),
                 QString::fromUtf8("Successfully read datasets:\n"
                                   "img: 2D (2×3), numeric, x=10->40, y=0->2"));
        QTRY_VERIFY(row(QStringLiteral("img")));
        QVERIFY(action(&w, QStringLiteral("&Undo import 2D data")));

        // ... and as n-dimensional data, reshaped
        auto* nd = d->findChild<QWidget*>(QStringLiteral("NDTab"));
        d->tabs()->setCurrentWidget(nd);
        auto* ndPreview = nd->findChild<QPlainTextEdit*>(QStringLiteral("Preview"));
        nd->findChild<QComboBox*>(QStringLiteral("Dataset"))->setEditText(QStringLiteral("n"));
        auto* shape = nd->findChild<QComboBox*>(QStringLiteral("Shape"));
        QCOMPARE(shape->currentText(), QStringLiteral("Auto"));
        shape->setEditText(QStringLiteral("3 a"));
        d->importButton()->click();
        QCOMPARE(ndPreview->toPlainText(), QStringLiteral("Shape entries should be integers"));
        shape->setEditText(QStringLiteral("4, 2"));
        d->importButton()->click();
        QVERIFY2(ndPreview->toPlainText().startsWith(QLatin1String("Error importing datasets:\n ")),
                 qPrintable(ndPreview->toPlainText()));
        shape->setEditText(QStringLiteral("3x2"));
        d->importButton()->click();
        QCOMPARE(ndPreview->toPlainText(),
                 QString::fromUtf8("Successfully read:\nn: ND (3×2), numeric"));
        QTRY_VERIFY(row(QStringLiteral("n")));

        // a binary file: the Plugins tab and its plugin chosen by the
        // extension, the plugin's fields given; problems in the preview
        const QString bin = tmp.filePath(QStringLiteral("bytes.bin"));
        {
            QFile f(bin);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QByteArray("AB\0", 3));
        }
        d->reset();
        d->setFolder(QString());
        d->setFileName(bin);
        d->guessTab();
        auto* plugins = d->tabs()->currentWidget();
        QCOMPARE(plugins->objectName(), QStringLiteral("PluginTab"));
        QCOMPARE(plugins->findChild<QComboBox*>(QStringLiteral("Plugin"))->currentText(),
                 QStringLiteral("Binary import"));
        QVERIFY(plugins->findChild<QLabel*>(QStringLiteral("PluginDescription"))
                    ->text()
                    .startsWith(QLatin1String("Binary import (Jeremy Sanders)\n")));
        auto* pluginPreview = plugins->findChild<QPlainTextEdit*>(QStringLiteral("Preview"));
        QCOMPARE(pluginPreview->toPlainText(),
                 QStringLiteral("File length: 3 bytes\n0000  41 42 00   AB."));
        QVERIFY(d->importButton()->isEnabled());
        d->importButton()->click();
        QCOMPARE(pluginPreview->toPlainText(),
                 QStringLiteral("Please provide a name for the dataset"));
        plugins->findChild<QLineEdit*>(QStringLiteral("name"))->setText(QStringLiteral("bytes"));
        plugins->findChild<QComboBox*>(QStringLiteral("datatype"))
            ->setCurrentText(QStringLiteral("uint8"));
        plugins->findChild<QSpinBox*>(QStringLiteral("offset"))->setValue(1);
        d->importButton()->click();
        QCOMPARE(pluginPreview->toPlainText(),
                 QStringLiteral("Imported data for datasets:\nbytes: 1D (length 2)"));
        QTRY_VERIFY(row(QStringLiteral("bytes")));
        QVERIFY(action(&w, QStringLiteral("&Undo import using plugin")));
        // (other plugins have their own fields)
        plugins->findChild<QComboBox*>(QStringLiteral("Plugin"))
            ->setCurrentText(QStringLiteral("QDP import"));
        QVERIFY(!plugins->findChild<QSpinBox*>(QStringLiteral("offset")));
        QVERIFY(plugins->findChild<QPlainTextEdit*>(QStringLiteral("names")));
    }

    // Veusz ConsoleWindow: Python statements and document commands
    // ("Cmd a b" too), values of expressions printed, statements over
    // several lines, errors as tracebacks, the history; the variables
    // kept when another document is opened
    void consoleWindow() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("Feusz was built without Python");
#else
        MainWindow w;
        w.show();
        auto* c = w.findChild<feusz::app::ConsoleWindow*>();
        QVERIFY(c);
        QVERIFY(c->isHidden());
        const auto output = [&] { return c->output()->toPlainText(); };
        qsizetype from = output().size();
        const auto newOutput = [&] {
            const QString text = output().mid(from);
            from = output().size();
            return text;
        };
        c->enter(QStringLiteral("1+2"));
        QCOMPARE(newOutput(), QStringLiteral(">>> 1+2\n3\n"));
        QVERIFY(c->isHidden()); // (it does not come by itself)
        c->enter(QStringLiteral("x = 5"));
        c->enter(QStringLiteral("x*2"));
        QCOMPARE(newOutput(), QStringLiteral(">>> x = 5\n>>> x*2\n10\n"));

        // document commands, also typed without brackets
        c->enter(QStringLiteral("SetData 'y' [1,2]"));
        c->enter(QStringLiteral("Add('page')"));
        QCOMPARE(newOutput(), QStringLiteral(">>> SetData 'y' [1,2]\n>>> Add('page')\n'page2'\n"));
        bool found = false;
        auto* list = w.findChild<DataBrowser*>()->view();
        for (int i = 0; i < list->topLevelItemCount(); ++i)
            found = found || list->topLevelItem(i)->text(0) == QLatin1String("y");
        QVERIFY(found);

        // a statement of several lines
        c->enter(QStringLiteral("for i in range(2):\n    print(i)\ni*3"));
        QCOMPARE(newOutput(), QStringLiteral(">>> for i in range(2):\n...     print(i)\n... i*3\n"
                                             "0\n1\n3\n"));

        // a stream kept from an earlier command, and output of other threads
        // (which goes where it would without the console)
        c->enter(QStringLiteral("import sys, threading; out = sys.stdout"));
        newOutput();
        c->enter(QStringLiteral("n = out.write('kept\\n')"));
        QCOMPARE(newOutput(), QStringLiteral(">>> n = out.write('kept\\n')\nkept\n"));
        const QString other =
            QStringLiteral("t = threading.Thread(target=print, args=('elsewhere',)); t.start(); t.join()");
        c->enter(other);
        QCOMPARE(newOutput(), QStringLiteral(">>> %1\n").arg(other));

        // errors
        c->enter(QStringLiteral("1/0"));
        QVERIFY(newOutput().contains(QLatin1String("ZeroDivisionError: division by zero")));
        c->enter(QStringLiteral("Export('x.pdf')"));
        QVERIFY(newOutput().contains(QLatin1String("Export() is not supported by Feusz yet")));
        c->enter(QStringLiteral("input()"));
        QVERIFY(newOutput().contains(QLatin1String("Interactive input not supported")));

        // commands typed; the history, by prefix
        for (const char* typed : {"x*2", "y2 = 1", "x+1"}) {
            QTest::keyClicks(c->input(), QLatin1String(typed));
            QTest::keyClick(c->input(), Qt::Key_Return);
        }
        QCOMPARE(newOutput(), QStringLiteral(">>> x*2\n10\n>>> y2 = 1\n>>> x+1\n6\n"));
        QTest::keyClicks(c->input(), QStringLiteral("x"));
        QTest::keyClick(c->input(), Qt::Key_Up);
        QCOMPARE(c->input()->text(), QStringLiteral("x+1"));
        QTest::keyClick(c->input(), Qt::Key_Up); // (skipping y2 = 1)
        QCOMPARE(c->input()->text(), QStringLiteral("x*2"));
        QTest::keyClick(c->input(), Qt::Key_Down);
        QTest::keyClick(c->input(), Qt::Key_Down);
        QCOMPARE(c->input()->text(), QStringLiteral("x"));
        c->input()->clear();

        // another document: the same console and variables
        QTemporaryDir tmp;
        const QString vsz = tmp.filePath(QStringLiteral("z.vsz"));
        {
            QFile f(vsz);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('z', [1])\n");
        }
        QVERIFY(w.openFile(vsz, false));
        QCOMPARE(w.findChild<feusz::app::ConsoleWindow*>(), c);
        c->enter(QStringLiteral("x"));
        c->enter(QStringLiteral("GetDatasets()"));
        QCOMPARE(newOutput(), QStringLiteral(">>> x\n5\n>>> GetDatasets()\n['z']\n"));
#endif
    }

    // Veusz DataCreate2DDialog: a function of x and y, an expression of
    // 2D datasets and x, y, z values made into datasets (with Python);
    // steps checked; datasets re-edited, also from the dataset editor
    void dataCreate2DDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("DataCreate2D"))->trigger();
            QVERIFY(w.findChild<feusz::app::DataCreate2DDialog*>());
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("b c"), QVariantList{3.0, 4.0});
        feusz::app::DataCreate2DDialog d(&doc);
        const auto combo = [&](const char* name) {
            return d.findChild<QComboBox*>(QLatin1String(name));
        };
        auto* create = d.findChild<QPushButton*>(QStringLiteral("CreateButton"));
        auto* status = d.findChild<QLabel*>(QStringLiteral("Status"));
        // 1D datasets offered, escaped as in expressions
        QVERIFY(qobject_cast<feusz::app::DatasetPicker*>(combo("XExpr")));
        QCOMPARE(combo("XExpr")->itemText(0), QStringLiteral("a"));
        QCOMPARE(combo("XExpr")->itemText(1), QStringLiteral("`b c`"));
        QVERIFY(!create->isEnabled());

        d.findChild<QRadioButton*>(QStringLiteral("FromXYFunc"))->click();
        combo("NameEdit")->setEditText(QStringLiteral("f"));
        combo("XExpr")->setEditText(QStringLiteral("0:1"));
        combo("YExpr")->setEditText(QStringLiteral("0:2:1"));
        combo("ZExpr")->setEditText(QStringLiteral("x+y"));
        QVERIFY(!create->isEnabled()); // (not min:max:step)
        combo("XExpr")->setEditText(QStringLiteral("0:1:0.5"));
        QVERIFY(create->isEnabled());
        create->click();
        if (!feusz::expressionEvaluator()) {
            QVERIFY2(status->text().startsWith(QLatin1String("Failed to create dataset 'f' (")),
                     qPrintable(status->text()));
            ci.SetData2DXYFunc(
                QStringLiteral("f"), QVariant::fromValue(feusz::PyTuple{{0.0, 1.0, 0.5}}),
                QVariant::fromValue(feusz::PyTuple{{0.0, 2.0, 1.0}}), QStringLiteral("x+y"), true);
        } else {
            QCOMPARE(status->text(), QStringLiteral("Created dataset 'f'"));
            QCOMPARE(doc.dataset(QStringLiteral("f"))->veuszClass(),
                     QStringLiteral("Dataset2DXYFunc"));
            // an expression of it, as values
            d.findChild<QRadioButton*>(QStringLiteral("From2DExpr"))->click();
            QVERIFY(!combo("XExpr")->isEnabled());
            QCOMPARE(combo("ZExpr")->itemText(0), QStringLiteral("f"));
            d.findChild<QCheckBox*>(QStringLiteral("LinkCheck"))->setChecked(false);
            combo("NameEdit")->setEditText(QStringLiteral("g"));
            combo("ZExpr")->setEditText(QStringLiteral("f*2"));
            create->click();
            QCOMPARE(status->text(), QStringLiteral("Created dataset 'g'"));
            const auto& g =
                dynamic_cast<const feusz::Dataset2D&>(*doc.dataset(QStringLiteral("g")));
            QCOMPARE(g.columnCount(), 3);
            QCOMPARE(g.rowCount(), 3);
            QCOMPARE(g.rows()[2][2], 6.0); // ((1+2)*2)
            // an empty result fails
            combo("ZExpr")->setEditText(QStringLiteral("nosuchdataset"));
            create->click();
            QVERIFY2(status->text().startsWith(QLatin1String("Failed to create dataset 'g'")),
                     qPrintable(status->text()));
        }

        // re-editing
        QVERIFY(d.reEdit(QStringLiteral("f")));
        QVERIFY(d.findChild<QRadioButton*>(QStringLiteral("FromXYFunc"))->isChecked());
        QCOMPARE(combo("XExpr")->currentText(), QStringLiteral("0:1:0.5"));
        QCOMPARE(combo("YExpr")->currentText(), QStringLiteral("0:2:1"));
        QCOMPARE(combo("ZExpr")->currentText(), QStringLiteral("x+y"));
        QVERIFY(!d.reEdit(QStringLiteral("a")));
        QVERIFY(feusz::app::DataEditor::canRecreate(doc, QStringLiteral("f")));
        QVERIFY(!feusz::app::DataEditor::canRecreate(doc, QStringLiteral("a")));
    }

    // Veusz HistoDataDialog: a histogram made; bad parameters; bins
    // generated, added and removed; a histogram re-edited
    void histogramDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("DataHistogram"))->trigger();
            QVERIFY(w.findChild<feusz::app::HistoDataDialog*>());
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0, 4.0});
        feusz::app::HistoDataDialog d(&doc);
        const auto combo = [&](const char* name) {
            return d.findChild<QComboBox*>(QLatin1String(name));
        };
        auto* status = d.findChild<QLabel*>(QStringLiteral("Status"));
        auto* apply = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
        QCOMPARE(combo("InDataset")->itemText(0), QStringLiteral("a"));
        combo("InDataset")->setEditText(QStringLiteral("a"));
        combo("OutDataset")->setEditText(QStringLiteral("a"));
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Invalid parameters: Output datasets cannot be "
                                                "the same as input datasets"));
        combo("OutDataset")->setEditText(QStringLiteral("hv"));
        combo("OutBins")->setEditText(QStringLiteral("hb"));
        combo("MinVal")->setEditText(QStringLiteral("x"));
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Invalid parameters: Invalid minimum value"));
        combo("MinVal")->setEditText(QStringLiteral("Auto"));
        d.findChild<QSpinBox*>(QStringLiteral("NumBins"))->setValue(2);
        d.findChild<QRadioButton*>(QStringLiteral("fractions"))->click();
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Created datasets \"hb\" and \"hv\""));
        // (refused with the reason, not made empty)
        combo("InDataset")->setEditText(QStringLiteral("nosuch*2"));
        combo("OutDataset")->setEditText(QStringLiteral("hbad"));
        apply->click();
        QVERIFY2(status->text().startsWith(QLatin1String("Invalid expression: ")),
                 qPrintable(status->text()));
        QVERIFY(!doc.datasets().count(QStringLiteral("hbad")));
        combo("InDataset")->setEditText(QStringLiteral("a"));
        combo("OutDataset")->setEditText(QStringLiteral("hv"));
        const auto hv =
            std::dynamic_pointer_cast<const feusz::Dataset1D>(doc.evaluated(QStringLiteral("hv")));
        QCOMPARE(hv->data(), (feusz::Column{0.5, 0.5}));
        QCOMPARE(doc.dataset(QStringLiteral("hv"))->saveText(QStringLiteral("hv")), QString());

        // bins: generated from the parameters, added, removed
        auto* bins = d.findChild<QListView*>(QStringLiteral("ManualBins"))->model();
        d.findChild<QPushButton*>(QStringLiteral("BinGenerate"))->click();
        QCOMPARE(bins->rowCount(), 3);
        QCOMPARE(bins->index(1, 0).data().toDouble(), 2.5);
        d.findChild<QPushButton*>(QStringLiteral("BinAdd"))->click();
        QCOMPARE(bins->rowCount(), 4);
        QCOMPARE(bins->index(0, 0).data().toDouble(), 0.0);
        QVERIFY(bins->setData(bins->index(0, 0), QStringLiteral("5"), Qt::EditRole));
        QVERIFY(!bins->setData(bins->index(0, 0), QStringLiteral("x"), Qt::EditRole));
        auto* view = d.findChild<QListView*>(QStringLiteral("ManualBins"));
        view->selectionModel()->select(bins->index(1, 0), QItemSelectionModel::ClearAndSelect);
        d.findChild<QPushButton*>(QStringLiteral("BinRemove"))->click();
        QCOMPARE(bins->rowCount(), 3);
        // manual bins are sorted
        combo("OutDataset")->setEditText(QStringLiteral("hv2"));
        combo("OutBins")->setEditText(QString());
        apply->click();
        const auto& hv2 =
            dynamic_cast<const feusz::DatasetHistoValues&>(*doc.dataset(QStringLiteral("hv2")));
        QCOMPARE(hv2.params()->binmanual.toList(), (QVariantList{2.5, 4.0, 5.0}));

        // re-editing the first histogram: without the bins of the other
        QCOMPARE(bins->rowCount(), 3);
        QVERIFY(d.reEdit(QStringLiteral("hv")));
        QCOMPARE(bins->rowCount(), 0);
        QVERIFY(d.reEdit(QStringLiteral("hv2")));
        QCOMPARE(bins->rowCount(), 3);

        // re-editing the first histogram, from its bins dataset
        d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Reset)->click();
        QCOMPARE(bins->rowCount(), 0);
        QVERIFY(d.reEdit(QStringLiteral("hb")));
        QCOMPARE(combo("InDataset")->currentText(), QStringLiteral("a"));
        QCOMPARE(combo("OutDataset")->currentText(), QStringLiteral("hv"));
        QCOMPARE(combo("OutBins")->currentText(), QStringLiteral("hb"));
        QCOMPARE(d.findChild<QSpinBox*>(QStringLiteral("NumBins"))->value(), 2);
        QCOMPARE(combo("MaxVal")->currentText(), QStringLiteral("Auto"));
        QVERIFY(d.findChild<QRadioButton*>(QStringLiteral("fractions"))->isChecked());
        QVERIFY(!d.reEdit(QStringLiteral("a")));
        QVERIFY(feusz::app::DataEditor::canRecreate(doc, QStringLiteral("hv")));
    }

    // Veusz FilterDialog: missing settings reported; checked datasets
    // filtered (with Python); a filter re-edited; checks kept while the
    // document changes
    void filterDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("DataFilter"))->trigger();
            QVERIFY(w.findChild<feusz::app::FilterDialog*>());
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1.0, 2.0, 3.0, 4.0});
        ci.SetData(QStringLiteral("y"), QVariantList{5.0, 6.0, 7.0, 8.0});
        feusz::app::FilterDialog d(&doc);
        const auto combo = [&](const char* name) {
            return d.findChild<QComboBox*>(QLatin1String(name));
        };
        auto* status = d.findChild<QLabel*>(QStringLiteral("Status"));
        auto* apply = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Prefix and/or suffix must be entered"));
        combo("Suffix")->setEditText(QStringLiteral("_f"));
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Enter a valid filter expression"));
        auto* exprPicker = qobject_cast<feusz::app::DatasetPicker*>(combo("FilterExpr"));
        QVERIFY(exprPicker);
        exprPicker->pick(QStringLiteral("run/data"));
        QCOMPARE(exprPicker->currentText(), QStringLiteral("`run/data`"));
        combo("FilterExpr")->setEditText(QStringLiteral("x > 2"));
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Choose at least one dataset to filter"));

        auto* browser = d.findChild<feusz::app::DataBrowser*>(QStringLiteral("FilterDatasets"));
        QTreeWidget* view = browser->view();
        QCOMPARE(view->topLevelItemCount(), 2);
        view->topLevelItem(0)->setCheckState(0, Qt::Checked);
        view->topLevelItem(1)->setCheckState(0, Qt::Checked);
        QCOMPARE(browser->checkedNames(), (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
        d.findChild<QCheckBox*>(QStringLiteral("Invert"))->setChecked(true);
        apply->click();
        if (!feusz::expressionEvaluator()) {
            QVERIFY2(status->text().endsWith(QLatin1String("Invalid filter expression: 'x > 2'")),
                     qPrintable(status->text()));
            ci.FilterDatasets(QStringLiteral("x > 2"), {QStringLiteral("x"), QStringLiteral("y")},
                              QString(), QStringLiteral("_f"), true, false);
        } else {
            QCOMPARE(status->text(), QStringLiteral("Filtered 2 datasets"));
            const auto yf = std::dynamic_pointer_cast<const feusz::Dataset1D>(
                doc.evaluated(QStringLiteral("y_f")));
            QCOMPARE(yf->data(), (feusz::Column{5.0, 6.0}));
        }
        // checks kept as datasets are added
        QCOMPARE(view->topLevelItemCount(), 4);
        QCOMPARE(browser->checkedNames(), (QStringList{QStringLiteral("x"), QStringLiteral("y")}));

        d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Reset)->click();
        QCOMPARE(status->text(), QStringLiteral("Dialog reset"));
        QVERIFY(browser->checkedNames().isEmpty());
        QCOMPARE(view->topLevelItem(0)->checkState(0), Qt::Unchecked);
        QVERIFY(d.reEdit(QStringLiteral("y_f")));
        QCOMPARE(combo("FilterExpr")->currentText(), QStringLiteral("x > 2"));
        QCOMPARE(combo("Suffix")->currentText(), QStringLiteral("_f"));
        QVERIFY(d.findChild<QCheckBox*>(QStringLiteral("Invert"))->isChecked());
        QCOMPARE(browser->checkedNames(), (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
        QVERIFY(!d.reEdit(QStringLiteral("x")));
        QVERIFY(feusz::app::DataEditor::canRecreate(doc, QStringLiteral("x_f")));
    }

    // Veusz PluginDialog: the Operations menu; a plugin run from its
    // dialog; bad fields and plugin errors reported; list fields; plugin
    // datasets re-edited
    // the undo history panel (plan §8.2): choosing a step undoes or redoes
    // back to it
    void historyPanel() {
        MainWindow w;
        auto* dock = w.findChild<QDockWidget*>(QStringLiteral("HistoryDock"));
        QVERIFY(dock);
        QVERIFY(dock->isHidden());
        auto* view = dock->findChild<feusz::app::HistoryView*>();
        QVERIFY(view);
        feusz::Document& doc = *w.document();
        doc.clearHistory();
        QCOMPARE(view->count(), 1);
        feusz::CommandInterface ci(doc);
        ci.Set(QStringLiteral("/page1/width"), QStringLiteral("10cm"));
        ci.Set(QStringLiteral("/page1/width"), QStringLiteral("11cm"));
        ci.Set(QStringLiteral("/page1/width"), QStringLiteral("12cm"));
        QCOMPARE(view->count(), 4);
        QCOMPARE(view->currentRow(), 3);
        const auto width = [&] { return ci.Get(QStringLiteral("/page1/width")).toString(); };
        view->setCurrentRow(1);
        QCOMPARE(width(), QStringLiteral("10cm"));
        QCOMPARE(view->count(), 4);
        QCOMPARE(view->currentRow(), 1);
        QVERIFY(view->item(3)->foreground() != view->item(1)->foreground());
        view->setCurrentRow(3);
        QCOMPARE(width(), QStringLiteral("12cm"));
        view->setCurrentRow(0);
        QVERIFY(!doc.canUndo());
        // a new step forgets those undone
        ci.Set(QStringLiteral("/page1/width"), QStringLiteral("9cm"));
        QCOMPARE(view->count(), 2);
        QCOMPARE(view->currentRow(), 1);
    }

    // Veusz Tools menu: the tools plugins (plugins/toolsplugin.py)
    void toolsPlugins() {
        MainWindow w;
        auto* tools = w.findChild<QMenu*>(QStringLiteral("ToolsMenu"));
        QVERIFY(tools);
        emit tools->aboutToShow();
        if (!feusz::expressionEvaluator()) {
            QCOMPARE(tools->actions().size(), 1);
            QVERIFY(tools->actions().first()->text().contains(QLatin1String("Python")));
            return;
        }
        QVERIFY(w.findChild<QAction*>(QStringLiteral("Tools.Colors.Sequence")));
        auto* replaceText = w.findChild<QAction*>(QStringLiteral("Tools.General.Replace text"));
        QVERIFY(replaceText);
        QCOMPARE(replaceText->text(), QStringLiteral("Replace text…"));

        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("y"), QVariantList{3.0, 4.0});
        ci.SetData(QStringLiteral("y2"), QVariantList{5.0, 6.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("x/label"), QStringLiteral("time (s)"));
        const auto get = [&](const QString& path) { return ci.Get(path).toString(); };
        using feusz::app::PluginDialog;
        const auto run = [&](const QString& plugin, const QVariantMap& fields) {
            QVariantMap f = fields;
            f.insert(QStringLiteral("currentwidget"), QStringLiteral("/"));
            return PluginDialog::run(&w, doc, plugin, f, PluginDialog::Kind::Tools);
        };

        // colours in sequence (in HSV from the first to the second; Veusz'
        // master colour, hidden: the parts following it); one
        // undoable step
        const QString before = get(QStringLiteral("/page1/graph1/xy1/PlotLine/color"));
        QCOMPARE(run(QStringLiteral("Create color sequence"),
                     {{QStringLiteral("color1"), QStringLiteral("#ff0000")},
                      {QStringLiteral("color2"), QStringLiteral("#4000ff")}}),
                 QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1/PlotLine/color")), QStringLiteral("#ff0000"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy2/PlotLine/color")), QStringLiteral("#4000ff"));
        doc.undo();
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1/PlotLine/color")), before);
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy2/PlotLine/color")), before);
        ci.Set(QStringLiteral("/page1/graph1/xy1/PlotLine/color"), QStringLiteral("#ff0000"));

        // replacing a colour, as Qt reads it
        QCOMPARE(run(QStringLiteral("Replace colors"),
                     {{QStringLiteral("color1"), QStringLiteral("red")},
                      {QStringLiteral("color2"), QStringLiteral("blue")}}),
                 QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1/PlotLine/color")), QStringLiteral("blue"));

        // text
        QCOMPARE(run(QStringLiteral("Replace text"),
                     {{QStringLiteral("text1"), QStringLiteral("(s)")},
                      {QStringLiteral("text2"), QStringLiteral("(ms)")}}),
                 QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/x/label")), QStringLiteral("time (ms)"));

        // font sizes, following the stylesheet
        const double size = get(QStringLiteral("/page1/graph1/x/Label/size")).chopped(2).toDouble();
        QCOMPARE(run(QStringLiteral("Increase font sizes"), {{QStringLiteral("delta"), 2.0}}),
                 QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/x/Label/size")),
                 QStringLiteral("%1pt").arg(size + 2));

        // a clone for each other dataset
        QCOMPARE(run(QStringLiteral("Clone widgets for datasets"),
                     {{QStringLiteral("widget"), QStringLiteral("/page1/graph1/xy1")},
                      {QStringLiteral("ds1"), QStringLiteral("y")},
                      {QStringLiteral("ds1repl"), QVariantList{QStringLiteral("y2")}}}),
                 QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1 y2/yData")), QStringLiteral("y2"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1/yData")), QStringLiteral("y"));

        // colours along a colour map
        QCOMPARE(run(QStringLiteral("Create color sequence using color map"),
                     {{QStringLiteral("colormap"), QStringLiteral("grey")},
                      {QStringLiteral("match"), QString()}}),
                 QStringLiteral("Done"));
        // (the master colour, as Veusz: the line here has its own, from
        // replacing above)
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1/color")), QStringLiteral("#000000"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/xy1 y2/color")), QStringLiteral("#ffffff"));

        // the dialog: the widget field lists the widgets, and Apply runs it
        replaceText->trigger();
        auto* d = w.findChild<PluginDialog*>();
        QVERIFY(d);
        QCOMPARE(d->kind(), PluginDialog::Kind::Tools);
        auto* widget = d->findChild<QComboBox*>(QStringLiteral("widget"));
        QVERIFY(widget);
        QCOMPARE(widget->currentData().toString(), QStringLiteral("/"));
        QVERIFY(widget->findData(QStringLiteral("/page1/graph1/xy1 y2")) >= 0);
        d->findChild<QLineEdit*>(QStringLiteral("text1"))->setText(QStringLiteral("time"));
        d->findChild<QLineEdit*>(QStringLiteral("text2"))->setText(QStringLiteral("t"));
        d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        QCOMPARE(d->findChild<QLabel*>(QStringLiteral("Status"))->text(), QStringLiteral("Done"));
        QCOMPARE(get(QStringLiteral("/page1/graph1/x/label")), QStringLiteral("t (ms)"));

        // colour maps and colours chosen from lists with previews
        w.findChild<QAction*>(QStringLiteral("Tools.Colors.Colormap Sequence"))->trigger();
        d = w.findChild<PluginDialog*>();
        auto* cmap = d->findChild<QWidget*>(QStringLiteral("colormap"))
                         ->findChild<QComboBox*>(QStringLiteral("Choice"));
        QVERIFY(cmap);
        QCOMPARE(cmap->currentText(), QStringLiteral("grey"));
        QCOMPARE(cmap->iconSize(), QSize(32, 12));
        const int viridis = cmap->findText(QStringLiteral("viridis"));
        QVERIFY(viridis >= 0);
        QVERIFY(!cmap->itemIcon(viridis).isNull());
        QVERIFY(cmap->findText(QStringLiteral("grey-step5")) >= 0);
        w.findChild<QAction*>(QStringLiteral("Tools.Colors.Replace"))->trigger();
        d = w.findChild<PluginDialog*>();
        auto* color = d->findChild<QWidget*>(QStringLiteral("color1"))
                          ->findChild<QComboBox*>(QStringLiteral("Choice"));
        QVERIFY(color);
        QCOMPARE(color->currentText(), QStringLiteral("black"));
        QVERIFY(color->findText(QStringLiteral("red")) >= 0);
        QVERIFY(!color->itemIcon(color->findText(QStringLiteral("red"))).isNull());
    }

    // Veusz controls Colormap: the maps, with previews
    void colormapEditor() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("image"));
        w.selectWidget(QStringLiteral("/page1/graph1/image1"), QStringLiteral("new"));
        QComboBox* combo = nullptr;
        for (PropertyEditor* p : allEditors(w))
            for (QTreeWidgetItemIterator it(p); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                    QStringLiteral("/page1/graph1/image1/colorMap"))
                    combo = qobject_cast<QComboBox*>(
                        PropertyEditor::valueEditor(p->itemWidget(*it, 1)));
        QVERIFY(combo);
        QCOMPARE(combo->currentText(), QStringLiteral("grey"));
        QCOMPARE(combo->iconSize(), QSize(32, 12));
        const int heat = combo->findText(QStringLiteral("heat"));
        QVERIFY(heat >= 0);
        QVERIFY(!combo->itemIcon(heat).isNull());
        combo->setCurrentIndex(heat);
        emit combo->activated(heat);
        QTRY_COMPARE(ci.Get(QStringLiteral("/page1/graph1/image1/colorMap")).toString(),
                     QStringLiteral("heat"));
    }

    void pluginDialog() {
        // the text of the next message box, which is closed
        QString boxText;
        const auto closeBox = [&boxText] {
            QTimer::singleShot(0, [&boxText] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    boxText = box->text();
                    box->close();
                }
            });
        };
        {
            MainWindow w;
            auto* ops = w.findChild<QMenu*>(QStringLiteral("DataOps"));
            QVERIFY(ops);
            emit ops->aboutToShow();
            if (!feusz::expressionEvaluator()) {
                QCOMPARE(ops->actions().size(), 1);
                QVERIFY(!ops->actions().first()->isEnabled());
                QVERIFY(ops->actions().first()->text().contains(QLatin1String("Python")));
                return;
            }
            auto* multiply = w.findChild<QAction*>(QStringLiteral("DataOps.Multiply.By constant"));
            QVERIFY(multiply);
            QCOMPARE(multiply->text(), QStringLiteral("By constant…"));
            multiply->trigger();
            auto* d = w.findChild<feusz::app::PluginDialog*>();
            QVERIFY(d);
            QCOMPARE(d->windowTitle(), QStringLiteral("Multiply: By constant"));
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1.0, 2.0, 3.0});
        ci.SetData(QStringLiteral("t"), QVariantList{4.0});
        const auto* info = feusz::app::PluginDialog::plugin(QStringLiteral("Multiply"));
        QVERIFY(info);
        feusz::app::PluginDialog d(&doc, *info);
        auto* status = d.findChild<QLabel*>(QStringLiteral("Status"));
        auto* apply = d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply);
        auto* in = d.findChild<QComboBox*>(QStringLiteral("ds_in"));
        auto* factor = d.findChild<QComboBox*>(QStringLiteral("factor"));
        auto* out = d.findChild<QComboBox*>(QStringLiteral("ds_out"));
        QCOMPARE(in->itemText(0), QStringLiteral("t")); // (sorted)
        QCOMPARE(factor->currentText(), QStringLiteral("1"));
        in->setEditText(QStringLiteral("x"));
        out->setEditText(QStringLiteral("y"));
        factor->setEditText(QStringLiteral("abc"));
        closeBox();
        apply->click();
        QCOMPARE(boxText, QStringLiteral("Invalid value for 'Factor': 'abc'"));
        QVERIFY(!doc.dataset(QStringLiteral("y")));
        factor->setEditText(QStringLiteral("2"));
        apply->click();
        QCOMPARE(status->text(), QStringLiteral("Created datasets: y"));
        const auto y =
            std::dynamic_pointer_cast<const feusz::Dataset1D>(doc.evaluated(QStringLiteral("y")));
        QCOMPARE(y->data(), (feusz::Column{2.0, 4.0, 6.0}));
        // the plugin's own error: nothing made
        in->setEditText(QStringLiteral("nosuch"));
        out->setEditText(QStringLiteral("y2"));
        boxText.clear();
        closeBox();
        apply->click();
        QVERIFY2(!boxText.isEmpty(), "no message box");
        QVERIFY(!doc.dataset(QStringLiteral("y2")));
        // in the list of datasets once made
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        QCOMPARE(in->itemText(0), QStringLiteral("a"));

        // Reset; re-editing
        d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Reset)->click();
        factor = d.findChild<QComboBox*>(QStringLiteral("factor"));
        QCOMPARE(factor->currentText(), QStringLiteral("1"));
        QCOMPARE(feusz::app::PluginDialog::pluginOf(doc, QStringLiteral("y")),
                 QStringLiteral("Multiply"));
        QVERIFY(d.reEdit(QStringLiteral("y")));
        QCOMPARE(d.findChild<QComboBox*>(QStringLiteral("ds_in"))->currentText(),
                 QStringLiteral("x"));
        QCOMPARE(factor->currentText(), QStringLiteral("2"));
        QVERIFY(!d.reEdit(QStringLiteral("x")));
        QVERIFY(feusz::app::DataEditor::canRecreate(doc, QStringLiteral("y")));

        // a list of datasets, with + and -
        feusz::app::PluginDialog c(
            &doc, *feusz::app::PluginDialog::plugin(QStringLiteral("Concatenate")));
        auto* list = c.findChild<QWidget*>(QStringLiteral("ds_in"));
        QCOMPARE(list->findChildren<QComboBox*>().size(), 1);
        list->findChildren<QToolButton*>().first()->click(); // +
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        auto combos = list->findChildren<QComboBox*>();
        QCOMPARE(combos.size(), 2);
        QCOMPARE(list->findChildren<feusz::app::DatasetPicker*>().size(), 2);
        combos[0]->setEditText(QStringLiteral("x"));
        combos[1]->setEditText(QStringLiteral("t"));
        c.findChild<QComboBox*>(QStringLiteral("ds_out"))->setEditText(QStringLiteral("cat"));
        c.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
        const auto cat =
            std::dynamic_pointer_cast<const feusz::Dataset1D>(doc.evaluated(QStringLiteral("cat")));
        QCOMPARE(cat->data(), (feusz::Column{1.0, 2.0, 3.0, 4.0}));
        QVERIFY(c.reEdit(QStringLiteral("cat")));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        combos = list->findChildren<QComboBox*>();
        QCOMPARE(combos.size(), 2);
        QCOMPARE(combos[1]->currentText(), QStringLiteral("t"));
    }

    // Veusz ReloadData: nothing linked; datasets reloaded when opened and
    // again, listed by file; reloaded when the file changes
    void reloadDialog() {
        {
            MainWindow w;
            auto* action = w.findChild<QAction*>(QStringLiteral("DataReload"));
            QCOMPARE(action->shortcut(), QKeySequence(Qt::Key_F5));
            action->trigger();
            auto* d = w.findChild<feusz::app::ReloadDialog*>();
            QVERIFY(d);
            QCOMPARE(d->findChild<QPlainTextEdit*>(QStringLiteral("Output"))->toPlainText(),
                     QStringLiteral("Nothing to do. No linked datasets."));
        }
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        const auto write = [&](const char* text) {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(text);
        };
        write("1 2\n");
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.ImportFile(dat, QStringLiteral("x y"), false, true);
        feusz::app::ReloadDialog d(&doc);
        auto* out = d.findChild<QPlainTextEdit*>(QStringLiteral("Output"));
        QCOMPARE(out->toPlainText(), QStringLiteral("Reloaded (1)\n\nLinked to %1\n"
                                                    " x: 1D (length 1)\n y: 1D (length 1)")
                                         .arg(dat));
        write("1 2\n3 q\n");
        d.findChild<QPushButton*>(QStringLiteral("ReloadAgain"))->click();
        QCOMPARE(out->toPlainText(), QStringLiteral("Reloaded (2)\n"
                                                    "1 conversions failed for dataset \"y\"\n\n"
                                                    "Linked to %1\n"
                                                    " x: 1D (length 2)\n y: 1D (length 2)")
                                         .arg(dat));
        // unchanged: not reloaded; changed: reloaded
        d.reloadIfChanged();
        QVERIFY(out->toPlainText().startsWith(QLatin1String("Reloaded (2)")));
        write("1 2\n3 4\n5 6\n");
        d.reloadIfChanged();
        QVERIFY2(out->toPlainText().startsWith(QLatin1String("Reloaded (3)")),
                 qPrintable(out->toPlainText()));
        QCOMPARE(doc.dataset(QStringLiteral("x"))->size(), 3);
    }

    // Veusz TreeEditDock widget actions: copy and paste (Veusz' clipboard
    // format), cut, move up and down, hide and show, images pasted as
    // image widgets; actions enabled as in Veusz
    void widgetEditActions() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        const auto action = [&](const char* name) {
            auto* a = w.findChild<QAction*>(QLatin1String(name));
            if (!a)
                qFatal("no action %s", name);
            return a;
        };
        const QModelIndex root = model->index(0, 0);
        const auto page = [&] { return model->index(0, 0, root); };
        const auto child = [&](const QModelIndex& parent, int row) {
            return model->index(row, 0, parent);
        };
        const auto name = [&](const QModelIndex& i) { return i.data().toString(); };

        // the root: nothing to copy, nowhere to paste a graph
        tree->setCurrentIndex(root);
        QVERIFY(!action("EditCopy")->isEnabled());
        QVERIFY(!action("EditCut")->isEnabled());
        QVERIFY(!action("EditMoveup")->isEnabled());

        // copy graph1, paste: graph2 on the page
        tree->setCurrentIndex(child(page(), 0));
        QCOMPARE(name(tree->currentIndex()), QStringLiteral("graph1"));
        QVERIFY(action("EditHide")->isEnabled());
        QVERIFY(!action("EditShow")->isEnabled());
        action("EditCopy")->trigger();
        const QMimeData* data = QApplication::clipboard()->mimeData();
        QVERIFY(data->hasFormat(QStringLiteral("text/x-vnd.veusz-widget-3")));
        QVERIFY(QString::fromUtf8(data->data(QStringLiteral("text/x-vnd.veusz-widget-3")))
                    .startsWith(QLatin1String("1\ngraph\n'graph1'\n'/page1/graph1'\n")));
        QVERIFY(action("EditPaste")->isEnabled());
        tree->setCurrentIndex(root);
        QVERIFY(!action("EditPaste")->isEnabled()); // (a graph needs a page)
        tree->setCurrentIndex(child(page(), 0));
        action("EditPaste")->trigger();
        QCOMPARE(name(tree->currentIndex()), QStringLiteral("graph2"));
        QCOMPARE(model->rowCount(page()), 2);
        QCOMPARE(model->rowCount(child(page(), 1)), 2); // (its axes)

        // move graph2 up, before graph1; then down again
        action("EditMoveup")->trigger();
        QCOMPARE(name(child(page(), 0)), QStringLiteral("graph2"));
        QCOMPARE(name(tree->currentIndex()), QStringLiteral("graph2"));
        action("EditMovedown")->trigger();
        QCOMPARE(name(child(page(), 1)), QStringLiteral("graph2"));

        // hide and show
        action("EditHide")->trigger();
        QVERIFY(action("EditShow")->isEnabled());
        QVERIFY(!action("EditHide")->isEnabled());
        action("EditShow")->trigger();
        QVERIFY(action("EditHide")->isEnabled());

        // cut: gone, and on the clipboard
        action("EditCut")->trigger();
        QCOMPARE(model->rowCount(page()), 1);
        QVERIFY(QString::fromUtf8(QApplication::clipboard()->mimeData()->data(
                                      QStringLiteral("text/x-vnd.veusz-widget-3")))
                    .startsWith(QLatin1String("1\ngraph\n'graph2'\n")));

        // a bitmap on the clipboard: an embedded image widget
        QImage image(4, 3, QImage::Format_RGB32);
        image.fill(Qt::red);
        QApplication::clipboard()->setImage(image);
        tree->setCurrentIndex(page());
        QVERIFY(action("EditPaste")->isEnabled());
        action("EditPaste")->trigger();
        QCOMPARE(name(tree->currentIndex()), QStringLiteral("imagefile1"));
    }

    // Veusz PreferencesDialog's "New documents": the stylesheet, custom
    // definitions and color theme new documents start with
    void preferencesNewDocuments() {
        auto& prefs = feusz::Preferences::instance();
        QTemporaryDir tmp;
        const QString vst = tmp.filePath(QStringLiteral("s.vst"));
        const QString custom = tmp.filePath(QStringLiteral("c.vsz"));
        auto write = [](const QString& filename, const QByteArray& text) {
            QFile f(filename);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        write(vst, "Set('StyleSheet/Font/size', '16pt')\n");
        write(custom, "AddCustom('constant', 'k', '2')\n");
        {
            feusz::app::PreferencesDialog d;
            d.findChild<QLineEdit*>(QStringLiteral("StylesheetDefault"))->setText(vst);
            d.findChild<QLineEdit*>(QStringLiteral("CustomDefault"))->setText(custom);
            auto* theme = d.findChild<QComboBox*>(QStringLiteral("ColorThemeDefault"));
            QCOMPARE(theme->currentText(), QStringLiteral("default-latest"));
            QVERIFY(theme->findText(QStringLiteral("black")) >= 0);
            theme->setCurrentText(QStringLiteral("black"));
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("colortheme_default")).toString(),
                 QStringLiteral("black"));

        MainWindow w;
        auto* doc = w.document();
        QCOMPARE(doc->findSetting(QStringLiteral("/StyleSheet/Font/size"))->value().toString(),
                 QStringLiteral("16pt"));
        QCOMPARE(doc->findSetting(QStringLiteral("/colorTheme"))->value().toString(),
                 QStringLiteral("black"));
        QCOMPARE(doc->customs(feusz::CustomKind::Definition).size(), size_t(1));
        QVERIFY(!doc->isModified());
        QVERIFY(!doc->canUndo());

        prefs.reset(QStringLiteral("stylesheet_default"));
        prefs.reset(QStringLiteral("custom_default"));
        prefs.reset(QStringLiteral("colortheme_default"));
        QVERIFY(w.findChild<QAction*>(QStringLiteral("EditPrefs")));
    }

    // Veusz file.filerecent: documents saved and opened listed newest
    // first; one chosen is opened, one gone is taken off the list
    void recentFiles() {
        QVERIFY(QStandardPaths::isTestModeEnabled());
        auto& prefs = feusz::Preferences::instance();
        prefs.reset(QStringLiteral("main_recentfiles"));
        QTemporaryDir tmp;
        const QString a = QDir::cleanPath(tmp.filePath(QStringLiteral("a.vsz")));
        const QString b = QDir::cleanPath(tmp.filePath(QStringLiteral("b.vsz")));
        MainWindow w;
        QVERIFY(w.saveFile(a));
        QVERIFY(w.saveFile(b));
        QCOMPARE(prefs.recentFiles(), (QStringList{b, a}));

        auto* menu = w.findChild<QMenu*>(QStringLiteral("FileRecent"));
        emit menu->aboutToShow();
        QCOMPARE(menu->actions().size(), 2);
        QCOMPARE(menu->actions()[1]->text(), QStringLiteral("a.vsz"));
        menu->actions()[1]->trigger();
        QCOMPARE(w.fileName(), a);
        QCOMPARE(prefs.recentFiles(), (QStringList{a, b}));

        QVERIFY(QFile::remove(b));
        emit menu->aboutToShow();
        QTimer::singleShot(0, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                box->accept();
        });
        menu->actions()[1]->trigger();
        QCOMPARE(prefs.recentFiles(), QStringList{a});
        QCOMPARE(w.fileName(), a);
    }

    // Veusz printPages(): the pages chosen, hidden ones left out
    void printPages() {
        MainWindow w;
        auto* doc = w.document();
        for (int i = 0; i < 2; ++i)
            doc->applyOperation(std::make_unique<feusz::OperationWidgetAdd>(
                QStringLiteral("/"), QStringLiteral("page"), QString(), false, -1));
        feusz::CommandInterface(*doc).Set(QStringLiteral("/page2/hide"), true);
        QVERIFY(w.findChild<QAction*>(QStringLiteral("FilePrint")));
        auto sheets = [&](const std::vector<int>& pages) {
            QByteArray data;
            {
                QBuffer buffer(&data);
                buffer.open(QIODevice::WriteOnly);
                QPdfWriter pdf(&buffer);
                if (!w.printPages(pdf, pages).isEmpty())
                    return -1;
            }
            static const QRegularExpression sheet(QStringLiteral("/Type\\s*/Page[^s]"));
            return int(QString::fromLatin1(data).count(sheet));
        };
        QCOMPARE(sheets({0, 1, 2}), 2);
        QCOMPARE(sheets({2, 0, 2, 0}), 4);
    }

    // Veusz help.home and help.bug open the project's pages
    void helpLinks() {
        MainWindow w;
        UrlCatcher catcher;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &catcher, "open");
        w.findChild<QAction*>(QStringLiteral("HelpHome"))->trigger();
        w.findChild<QAction*>(QStringLiteral("HelpBug"))->trigger();
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        QCOMPARE(catcher.urls.size(), 2);
        QVERIFY(catcher.urls[0].toString().startsWith(QLatin1String("https://github.com/")));
        QCOMPARE(catcher.urls[1].toString(), catcher.urls[0].toString() + QLatin1String("/issues"));
    }

    // Veusz help.examples: the example documents of the examples folder,
    // sorted, each opened (here in the window, which has no document)
    void exampleDocuments() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char* name : {"zeta.vsz", "alpha.vsz", "data.csv"}) {
            QFile f(dir.filePath(QString::fromLatin1(name)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\n");
        }
        qputenv("FEUSZ_EXAMPLES_DIR", QFile::encodeName(dir.path()));
        {
            MainWindow w;
            auto* menu = w.findChild<QMenu*>(QStringLiteral("HelpExamples"));
            QVERIFY(menu);
            QVERIFY(menu->isEnabled());
            const QList<QAction*> actions = menu->actions();
            QCOMPARE(actions.size(), 2);
            QCOMPARE(actions[0]->text(), QStringLiteral("alpha"));
            QCOMPARE(actions[1]->text(), QStringLiteral("zeta"));
            QVERIFY(w.isBlank());
            actions[0]->trigger();
            QVERIFY(!w.isBlank());
            QVERIFY(w.windowTitle().contains(QStringLiteral("alpha")));
        }
        // none: the menu is disabled
        qputenv("FEUSZ_EXAMPLES_DIR", QFile::encodeName(dir.filePath(QStringLiteral("none"))));
        {
            MainWindow w;
            auto* menu = w.findChild<QMenu*>(QStringLiteral("HelpExamples"));
            QVERIFY(menu && !menu->isEnabled() && menu->actions().isEmpty());
        }
        qunsetenv("FEUSZ_EXAMPLES_DIR");
    }

    // Veusz' tutorial (Help > Tutorial): worked through as the user would,
    // each step going on once what it asks is done
    void tutorial() {
        qputenv("FEUSZ_EXAMPLES_DIR", QByteArray(FEUSZ_GOLDEN_DIR));
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        TutorialDock* t = w.showTutorial();
        QVERIFY(t);
        QCOMPARE(w.showTutorial(), t); // (one at a time)
        QCOMPARE(t->step(), 0);
        // (Veusz #98) the step's number
        auto* stepLabel = t->findChild<QLabel*>(QStringLiteral("TutorialStep"));
        QVERIFY(stepLabel);
        QCOMPARE(stepLabel->text(),
                 QStringLiteral("Step 1 of %1").arg(TutorialDock::stepCount()));
        auto next = [&] {
            QVERIFY(t->nextButton()->isEnabled());
            t->nextButton()->click();
        };
        auto action = [&](const char* name) { return w.findChild<QAction*>(QLatin1String(name)); };
        auto insert = [&](const char* type) {
            for (QAction* a : w.findChildren<QAction*>())
                if (a->data().toString() == QLatin1String(type)) {
                    a->trigger();
                    return;
                }
        };
        feusz::CommandInterface ci(*w.document());
        auto waitFor = [&](int step) { QTRY_COMPARE(t->step(), step); };

        next();
        next();
        next();
        QCOMPARE(t->step(), 3);
        QCOMPARE(t->flashing(), w.findChild<QWidget*>(QStringLiteral("EditingDock")));
        next();
        // waits for the x axis to be selected
        QVERIFY(!t->nextButton()->isEnabled());
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        waitFor(5);
        ci.Set(QStringLiteral("/page1/graph1/x/label"), QStringLiteral("Time"));
        waitFor(6);
        next();
        next();
        QCOMPARE(t->step(), 8);
        QVERIFY(t->flashing());
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        insert("function");
        waitFor(9);
        ci.Set(QStringLiteral("/page1/graph1/function1/function"), QStringLiteral("x**2"));
        waitFor(10);
        next();
        // the Line tab of the formatting
        auto* tabs = w.findChild<feusz::app::FormattingTabs*>();
        QVERIFY(t->flashing() && t->flashing()->parentWidget() == tabs->tabBar());
        tabs->setCurrentIndex(int(tabs->groups().indexOf(QStringLiteral("Line"))));
        waitFor(12);
        ci.Set(QStringLiteral("/page1/graph1/function1/Line/color"), QStringLiteral("red"));
        waitFor(13);
        next();
        // the import dialog, given the example's data
        action("DataImport")->trigger();
        waitFor(15);
        auto* import = w.findChild<ImportDialog*>();
        QVERIFY(import);
        QVERIFY(import->fileName().endsWith(QLatin1String("tutorialdata.csv")));
        next();
        import->doImport();
        waitFor(17);
        QVERIFY(w.document()->dataset(QStringLiteral("alpha")));
        import->close();
        waitFor(18);
        next();
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        insert("xy");
        waitFor(20);
        ci.Set(QStringLiteral("/page1/graph1/xy1/xData"), QStringLiteral("alpha"));
        waitFor(21);
        ci.Set(QStringLiteral("/page1/graph1/xy1/yData"), QStringLiteral("beta"));
        waitFor(22);
        ci.Set(QStringLiteral("/page1/graph1/xy1/PlotLine/hide"), true);
        waitFor(23);
        ci.Set(QStringLiteral("/page1/graph1/xy1/MarkerFill/color"), QStringLiteral("blue"));
        waitFor(24);
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        insert("xy");
        waitFor(25);
        ci.Set(QStringLiteral("/page1/graph1/xy2/xData"), QStringLiteral("alpha"));
        waitFor(26);
        ci.Set(QStringLiteral("/page1/graph1/xy2/yData"), QStringLiteral("gamma"));
        waitFor(27);
        // (Veusz #807) the Fill Below tab flashes
        QVERIFY(t->flashing() && t->flashing()->parentWidget() ==
                                     w.findChild<feusz::app::FormattingTabs*>()->tabBar());
        ci.Set(QStringLiteral("/page1/graph1/xy2/FillBelow/hide"), false);
        waitFor(28);
        next();
        next();
        // cut, a grid, pasted twice, in one column
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        waitFor(31);
        action("EditCut")->trigger();
        waitFor(32);
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        insert("grid");
        waitFor(33);
        w.selectWidget(QStringLiteral("/page1/grid1"), QStringLiteral("new"));
        action("EditPaste")->trigger();
        waitFor(34);
        w.selectWidget(QStringLiteral("/page1/grid1"), QStringLiteral("new"));
        action("EditPaste")->trigger();
        waitFor(35);
        ci.Set(QStringLiteral("/page1/grid1/columns"), 1);
        waitFor(36);
        next();
        QCOMPARE(t->step(), TutorialDock::stepCount() - 1);
        QVERIFY(!t->nextButton()->isEnabled());
        auto* close = t->findChild<QPushButton*>(QStringLiteral("TutorialClose"));
        QVERIFY(close && close->isVisible());
        QPointer<TutorialDock> guard(t);
        close->click();
        QTRY_VERIFY(!guard);
        qunsetenv("FEUSZ_EXAMPLES_DIR");

        // from a window with a document: in a new window
        MainWindow other;
        feusz::CommandInterface(*other.document())
            .Set(QStringLiteral("/page1/graph1/x/label"), QStringLiteral("changed"));
        QVERIFY(!other.isBlank());
        TutorialDock* t2 = other.showTutorial();
        QVERIFY(t2 && t2->window() != &other);
        t2->window()->close();
    }

    // Veusz askTutorial(): offered once (on the first start), whatever
    // the answer
    void tutorialOffer() {
        auto& prefs = feusz::Preferences::instance();
        prefs.setValue(QStringLiteral("ask_tutorial"), false);
        MainWindow w;
        answerNextBox(QMessageBox::Yes);
        QVERIFY(w.offerTutorial());
        QVERIFY(w.findChild<TutorialDock*>());
        QVERIFY(prefs.value(QStringLiteral("ask_tutorial")).toBool());
        QVERIFY(!w.offerTutorial()); // (not asked again)

        prefs.setValue(QStringLiteral("ask_tutorial"), false);
        MainWindow no;
        answerNextBox(QMessageBox::No);
        QVERIFY(no.offerTutorial());
        QVERIFY(!no.findChild<TutorialDock*>());
        QVERIFY(prefs.value(QStringLiteral("ask_tutorial")).toBool());
    }

    // Veusz's graph tools: clicking a graph zooms, recentres or resets the
    // ranges of its axes; a rectangle drawn zooms into it
    void graphTools() {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        for (const char* a : {"x", "y"}) {
            ci.Set(QStringLiteral("/page1/graph1/%1/min").arg(QLatin1String(a)), 0.0);
            ci.Set(QStringLiteral("/page1/graph1/%1/max").arg(QLatin1String(a)), 10.0);
        }
        // (the graph's box is where its axes are)
        auto* view = w.findChild<PageView*>();
        QVERIFY(view->marginBox());
        const QRectF inner = *view->marginBox();
        // Veusz axisvalueslabel: the axes' values under the mouse
        {
            const QPointF quarter(inner.left() + inner.width() / 4, inner.center().y());
            const auto values = view->axisValuesAt(view->viewPos(quarter));
            QCOMPARE(values.size(), size_t(2));
            QCOMPARE(values[0].first, QStringLiteral("x"));
            QVERIFY(std::abs(values[0].second - 2.5) < 0.01);
            QCOMPARE(values[1].first, QStringLiteral("y"));
            QVERIFY(std::abs(values[1].second - 5) < 0.01);
            QCOMPARE(PageView::axisValuesText(
                         {{QStringLiteral("x"), 1.0}, {QStringLiteral("y"), 12.345}}),
                     QStringLiteral("x=1.000, y=12.35"));
            // (Veusz #170, #818) a date axis' value as a date
            QCOMPARE(PageView::axisValuesText({{QStringLiteral("x"), 3600.4}},
                                              {QStringLiteral("x")}),
                     QStringLiteral("x=2009-01-01T01:00:00"));
            auto* axisLabel = w.findChild<QLabel*>(QStringLiteral("AxisValuesLabel"));
            QTest::mouseMove(view, view->viewPos(quarter).toPoint());
            QVERIFY2(axisLabel->text().startsWith(QLatin1String("x=2.")),
                     qPrintable(axisLabel->text()));
            QTest::mouseMove(view, view->viewPos(QPointF(1, 1)).toPoint());
            QCOMPARE(axisLabel->text(), QStringLiteral("No position"));
            // Veusz pagelabel
            QCOMPARE(w.findChild<QLabel*>(QStringLiteral("PageLabel"))->text(),
                     QStringLiteral("Page 1/1"));
            ci.Add(QStringLiteral("page"));
            QTRY_COMPARE(w.findChild<QLabel*>(QStringLiteral("PageLabel"))->text(),
                         QStringLiteral("Page 1/2"));
            w.document()->undo();
        }
        auto range = [&](const char* a) {
            const QVariant lo =
                ci.Get(QStringLiteral("/page1/graph1/%1/min").arg(QLatin1String(a)));
            const QVariant hi =
                ci.Get(QStringLiteral("/page1/graph1/%1/max").arg(QLatin1String(a)));
            return std::pair<QVariant, QVariant>(lo, hi);
        };
        auto click = [&](QPointF pagePoint) {
            const QPoint p = view->viewPos(pagePoint).toPoint();
            QTest::mousePress(view, Qt::LeftButton, {}, p);
            QTest::mouseRelease(view, Qt::LeftButton, {}, p);
        };

        // a quarter of the way in: the range moves there, its width kept
        w.findChild<QAction*>(QStringLiteral("ViewGraphRecenter"))->trigger();
        QCOMPARE(view->clickMode(), PageView::ClickMode::GraphRecenter);
        click(QPointF(inner.left() + inner.width() / 4, inner.center().y()));
        auto [lo, hi] = range("x");
        QVERIFY2(std::abs(lo.toDouble() + 2.5) < 0.2, qPrintable(lo.toString()));
        QVERIFY(std::abs(hi.toDouble() - lo.toDouble() - 10) < 1e-6);
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("recenter graph"));

        // zoomed out about the middle: 1/0.8 as wide
        w.document()->undo();
        w.findChild<QAction*>(QStringLiteral("ViewGraphZoomOut"))->trigger();
        click(inner.center());
        std::tie(lo, hi) = range("y");
        QVERIFY(std::abs(hi.toDouble() - lo.toDouble() - 12.5) < 0.2);

        // a rectangle over the middle half of x: 2.5 to 7.5
        w.document()->undo();
        w.findChild<QAction*>(QStringLiteral("ViewGraphZoom"))->trigger();
        const QPoint from =
            view->viewPos(QPointF(inner.left() + inner.width() / 4, inner.top() + 5)).toPoint();
        const QPoint to =
            view->viewPos(QPointF(inner.right() - inner.width() / 4, inner.bottom() - 5)).toPoint();
        QTest::mousePress(view, Qt::LeftButton, {}, from);
        QTest::mouseMove(view, to);
        QTest::mouseRelease(view, Qt::LeftButton, {}, to);
        std::tie(lo, hi) = range("x");
        QVERIFY2(std::abs(lo.toDouble() - 2.5) < 0.2, qPrintable(lo.toString()));
        QVERIFY2(std::abs(hi.toDouble() - 7.5) < 0.2, qPrintable(hi.toString()));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("zoom axes"));

        // reset: both axes Auto
        w.findChild<QAction*>(QStringLiteral("ViewGraphReset"))->trigger();
        click(inner.center());
        QCOMPARE(range("x").first.toString(), QStringLiteral("Auto"));
        QCOMPARE(range("y").second.toString(), QStringLiteral("Auto"));

        // the mode stays for a new document; outside a graph nothing changes
        w.document()->setModified(false); // (no question about saving)
        w.findChild<QAction*>(QStringLiteral("FileNew.graph"))->trigger();
        view = w.findChild<PageView*>(); // (a new view for the new document)
        QCOMPARE(view->clickMode(), PageView::ClickMode::GraphReset);
        QVERIFY(!w.document()->canUndo());
        click(QPointF(1, 1));
        QVERIFY(!w.document()->canUndo());
        w.findChild<QAction*>(QStringLiteral("ViewSelect"))->trigger();
        QCOMPARE(w.findChild<PageView*>()->clickMode(), PageView::ClickMode::Select);
    }

    // Veusz dirname and dirname_usecwd: the open and save dialogs start in
    // the folder last used (kept), or the working directory; and
    // plot_antialias for the page shown
    void dialogDirectoryAndView() {
        auto& prefs = feusz::Preferences::instance();
        QTemporaryDir first, second;
        prefs.setValue(QStringLiteral("dirname"), first.path());
        const QString file = QDir(second.path()).filePath(QStringLiteral("d.vsz"));
        {
            MainWindow w;
            QCOMPARE(w.dialogDirectory(), first.path());
            QVERIFY(w.saveFile(file));
            QCOMPARE(w.dialogDirectory(), first.path()); // (as Veusz)
            QVERIFY(w.openFile(file));
            QCOMPARE(w.dialogDirectory(), QFileInfo(file).absolutePath());
            QCOMPARE(prefs.value(QStringLiteral("dirname")).toString(),
                     QFileInfo(file).absolutePath());
        }
        {
            feusz::app::PreferencesDialog d;
            QVERIFY(d.findChild<QRadioButton*>(QStringLiteral("DocDirPrev"))->isChecked());
            d.findChild<QRadioButton*>(QStringLiteral("DocDirCwd"))->setChecked(true);
            auto* aa = d.findChild<QCheckBox*>(QStringLiteral("ViewAntialias"));
            QVERIFY(aa->isChecked());
            aa->setChecked(false);
            d.accept();
        }
        MainWindow w;
        QCOMPARE(w.dialogDirectory(), QDir::currentPath());
        QVERIFY(w.openFile(file));
        QCOMPARE(w.dialogDirectory(), QDir::currentPath());

        // the page drawn without antialiasing, then with it
        w.resize(800, 600);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* view = w.findChild<PageView*>();
        const QImage aliased = view->grab().toImage();
        prefs.setValue(QStringLiteral("plot_antialias"), true);
        QVERIFY(view->grab().toImage() != aliased);

        for (const char* k : {"dirname", "dirname_usecwd", "plot_antialias"})
            prefs.reset(QLatin1String(k));
    }

    // Veusz DatasetBrowser.datasetContextMenu(): Edit (made again) or
    // Edit data, Delete, Unlink, Tags, Copy, Use as and Paste
    void dataNavigatorMenu() {
        QApplication::clipboard()->clear();
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0});
        ci.SetDataRange(QStringLiteral("r"), 2, QVariantList{0.0, 1.0}, {}, {}, {}, true);
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        auto* browser = w.findChild<DataBrowser*>();
        auto texts = [](QMenu* m) {
            QStringList out;
            for (QAction* a : m->actions())
                if (!a->isSeparator())
                    out << a->text();
            return out;
        };
        auto find = [](QMenu* m, const QString& text) -> QAction* {
            for (QAction* a : m->actions())
                if (a->text() == text)
                    return a;
            return nullptr;
        };
        QVERIFY(!browser->createContextMenu()); // (none selected)

        // a plain dataset: its values edited; used as the xy's data
        browser->select({QStringLiteral("a")});
        std::unique_ptr<QMenu> menu(browser->createContextMenu());
        QStringList expected{QStringLiteral("Edit data"), QStringLiteral("Rename"),
                             QStringLiteral("Delete"), QStringLiteral("Move to folder…"),
                             QStringLiteral("Tags"), QStringLiteral("Copy"),
                             QStringLiteral("Create text dataset of names"),
                             QStringLiteral("Export as CSV…")};
        if (feusz::hdf5Supported())
            expected << QStringLiteral("Export as HDF5…");
        expected << QStringLiteral("Use as");
        QCOMPARE(texts(menu.get()), expected);
        QSignalSpy editData(browser, &DataBrowser::editDataRequested);
        find(menu.get(), QStringLiteral("Edit data"))->trigger();
        QCOMPARE(editData.size(), 1);
        QCOMPARE(editData[0][0].toString(), QStringLiteral("a"));
        QVERIFY(w.dataMode()); // (its values shown)
        w.setDataMode(false);
        QMenu* useAs = find(menu.get(), QStringLiteral("Use as"))->menu();
        QVERIFY(texts(useAs).contains(QStringLiteral("/page1/graph1/xy1/xData")));
        QVERIFY(texts(useAs).contains(QStringLiteral("/page1/graph1/xy1/yData")));
        find(useAs, QStringLiteral("/page1/graph1/xy1/yData"))->trigger();
        QCOMPARE(w.document()
                     ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/yData"))
                     ->value()
                     .toString(),
                 QStringLiteral("a"));

        // a range: made again in its dialog, or unlinked
        browser->select({QStringLiteral("r")});
        menu.reset(browser->createContextMenu());
        QCOMPARE(texts(menu.get()).mid(0, 5),
                 QStringList({QStringLiteral("Edit"), QStringLiteral("Rename"),
                              QStringLiteral("Delete"),
                              QStringLiteral("Move to folder…"), QStringLiteral("Unlink relation")}));
        QSignalSpy edit(browser, &DataBrowser::editRequested);
        find(menu.get(), QStringLiteral("Edit"))->trigger();
        QCOMPARE(edit.size(), 1);
        find(menu.get(), QStringLiteral("Unlink relation"))->trigger();
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("unlink datasets"));
        QVERIFY(!feusz::app::DataEditor::canRecreate(*w.document(), QStringLiteral("r")));

        // tags: added to both, then taken off by choosing it again
        w.document()->applyOperation(std::make_unique<feusz::OperationDataTag>(
            QStringLiteral("t"), QStringList{QStringLiteral("a")}));
        browser->select({QStringLiteral("a"), QStringLiteral("r")});
        menu.reset(browser->createContextMenu());
        QVERIFY(!find(menu.get(), QStringLiteral("Use as"))); // (one dataset only)
        QAction* t = find(find(menu.get(), QStringLiteral("Tags"))->menu(), QStringLiteral("t"));
        QVERIFY(t && !t->isChecked());
        t->trigger();
        QCOMPARE(w.document()->datasets().at(QStringLiteral("r")).tags,
                 QStringList{QStringLiteral("t")});
        menu.reset(browser->createContextMenu());
        t = find(find(menu.get(), QStringLiteral("Tags"))->menu(), QStringLiteral("t"));
        QVERIFY(t->isChecked());
        t->trigger();
        QVERIFY(w.document()->datasets().at(QStringLiteral("a")).tags.isEmpty());
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("remove dataset tags"));

        // copied: their values as text, and pasted back after deleting
        find(menu.get(), QStringLiteral("Copy"))->trigger();
        const QMimeData* clip = QApplication::clipboard()->mimeData();
        QVERIFY(clip->hasFormat(QStringLiteral("text/x-vnd.veusz-data-1")));
        QCOMPARE(clip->text(), QStringLiteral("1\n2\n\n0\n1\n"));
        answerNextBox(QMessageBox::Yes); // (a is used by the xy)
        find(menu.get(), QStringLiteral("Delete"))->trigger();
        QVERIFY(w.document()->datasets().empty());
        menu.reset(browser->createContextMenu()); // (none selected: Paste)
        QVERIFY(menu);
        QCOMPARE(texts(menu.get()), QStringList{QStringLiteral("Paste")});
        menu->actions().front()->trigger();
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("paste data"));
        QCOMPARE(w.document()->datasets().size(), size_t(2));
        QApplication::clipboard()->clear();
    }

    // Veusz controls WidgetChoice (the widgets a setting may name) and
    // Filename (a browse button beside the name)
    void choiceAndFilenameEditors() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("label"));
        ci.Add(QStringLiteral("colorbar"));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("/page1/graph2"));
        ci.Add(QStringLiteral("xy")); // (not under the colour bar's graph: not listed)
        ci.Add(QStringLiteral("xy"));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("imagefile"));
        const auto* bar =
            w.document()->resolveWidget(nullptr, QStringLiteral("/page1/graph1/colorbar1"));
        const auto choices = feusz::widgetChoices(
            *bar, bar->settings().setting(QStringLiteral("widgetName"))->spec().widgetTypes);
        QStringList names;
        for (const auto& [name, widget] : choices)
            names << name + QLatin1Char('=') + widget->path();
        QCOMPARE(names, QStringList({QStringLiteral("xy1=/page1/graph1/xy1")}));

        auto cellFor = [&](const QString& settingPath) -> QWidget* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == settingPath)
                        return p->itemWidget(*it, 1);
            return nullptr;
        };
        w.selectWidget(QStringLiteral("/page1/graph1/colorbar1"), QStringLiteral("new"));
        auto* combo = qobject_cast<QComboBox*>(PropertyEditor::valueEditor(
            cellFor(QStringLiteral("/page1/graph1/colorbar1/widgetName"))));
        QVERIFY(combo);
        QVERIFY(combo->findText(QStringLiteral("xy1")) >= 0);

        w.selectWidget(QStringLiteral("/page1/imagefile1"), QStringLiteral("new"));
        QWidget* cell = cellFor(QStringLiteral("/page1/imagefile1/filename"));
        QVERIFY(cell);
        QVERIFY(cell->findChild<QToolButton*>(QStringLiteral("BrowseButton")));
        auto* edit = qobject_cast<QLineEdit*>(PropertyEditor::valueEditor(cell));
        QVERIFY(edit && edit->completer());
        edit->setText(QStringLiteral("picture.png"));
        edit->setModified(true);
        emit edit->editingFinished();
        QTRY_COMPARE(w.document()
                         ->resolveSetting(nullptr, QStringLiteral("/page1/imagefile1/filename"))
                         ->toUIText(),
                     QStringLiteral("picture.png"));

        // Veusz controls String: a larger editor; Return keeps its text (on
        // one line), Escape the old
        w.selectWidget(QStringLiteral("/page1/graph1/label1"), QStringLiteral("new"));
        cell = cellFor(QStringLiteral("/page1/graph1/label1/label"));
        // (a dataset or text: Veusz DatasetOrString)
        QVERIFY(qobject_cast<QComboBox*>(PropertyEditor::valueEditor(cell)));
        auto* more = cell->findChild<QToolButton*>(QStringLiteral("EditTextButton"));
        QVERIFY(more);
        more->click();
        auto* popup = more->findChild<QTextEdit*>(QStringLiteral("TextPopup"));
        QVERIFY(popup);
        popup->setPlainText(QStringLiteral("long\ntext"));
        QTest::keyClick(popup, Qt::Key_Return);
        auto labelText = [&] {
            return w.document()
                ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/label1/label"))
                ->toUIText();
        };
        QTRY_COMPARE(labelText(), QStringLiteral("longtext"));
        cell = cellFor(QStringLiteral("/page1/graph1/label1/label"));
        more = cell->findChild<QToolButton*>(QStringLiteral("EditTextButton"));
        more->click();
        popup = more->findChild<QTextEdit*>(QStringLiteral("TextPopup"));
        popup->setPlainText(QStringLiteral("other"));
        QTest::keyClick(popup, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(labelText(), QStringLiteral("longtext"));
        // plain text (Veusz String): an axis' label
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        cell = cellFor(QStringLiteral("/page1/graph1/x/label"));
        QVERIFY(qobject_cast<QLineEdit*>(PropertyEditor::valueEditor(cell)));
        QVERIFY(cell->findChild<QToolButton*>(QStringLiteral("EditTextButton")));
    }

    // Veusz controls Datasets and Strings: a row for each item, with + and -
    void listEditors() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("y"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("z"), QVariantList{3.0, 4.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("bar"));
        w.selectWidget(QStringLiteral("/page1/graph1/bar1"), QStringLiteral("new"));
        auto cellFor = [&](const QString& name) -> QWidget* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() ==
                        QStringLiteral("/page1/graph1/bar1/") + name)
                        return p->itemWidget(*it, 1);
            return nullptr;
        };
        auto value = [&](const QString& name) {
            return w.document()
                ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/bar1/") + name)
                ->toUIText();
        };
        QWidget* cell = cellFor(QStringLiteral("lengths"));
        QVERIFY(cell);
        auto rows = [&] { return cell->findChildren<QComboBox*>(QStringLiteral("ListItem")); };
        QCOMPARE(rows().size(), 1);
        QVERIFY(rows()[0]->findText(QStringLiteral("z")) >= 0);
        QVERIFY(!cell->findChild<QToolButton*>(QStringLiteral("ListRemove"))->isEnabled());
        // + : an empty item after it
        cell->findChild<QToolButton*>(QStringLiteral("ListAdd"))->click();
        QTRY_COMPARE(value(QStringLiteral("lengths")), QStringLiteral("y, "));
        cell = cellFor(QStringLiteral("lengths"));
        QCOMPARE(rows().size(), 2);
        rows()[1]->setEditText(QStringLiteral("z"));
        emit rows()[1] -> lineEdit()->editingFinished();
        QTRY_COMPARE(value(QStringLiteral("lengths")), QStringLiteral("y, z"));
        // - : the first gone
        cell = cellFor(QStringLiteral("lengths"));
        cell->findChildren<QToolButton*>(QStringLiteral("ListRemove"))[0]->click();
        QTRY_COMPARE(value(QStringLiteral("lengths")), QStringLiteral("z"));
        // text items
        cell = cellFor(QStringLiteral("keys"));
        auto* key = cell->findChild<QLineEdit*>(QStringLiteral("ListItem"));
        QVERIFY(key);
        key->setText(QStringLiteral("first"));
        key->setModified(true);
        emit key->editingFinished();
        QTRY_COMPARE(value(QStringLiteral("keys")), QStringLiteral("first"));

        // Veusz LineSet and FillSet: a row for each line or fill
        auto lines = [&] {
            QVariantList rows;
            feusz::pySequence(
                w.document()
                    ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/bar1/BarLine/lines"))
                    ->value(),
                &rows);
            QStringList out;
            for (const QVariant& r : rows) {
                QVariantList f;
                feusz::pySequence(r, &f);
                out << QStringLiteral("%1 %2 %3 %4")
                           .arg(f[0].toString(), f[1].toString(), f[2].toString())
                           .arg(f[3].toBool() ? QStringLiteral("true") : QStringLiteral("false"));
            }
            return out.join(u';');
        };
        QCOMPARE(lines(), QStringLiteral("solid 0.5pt black false"));
        cell = cellFor(QStringLiteral("BarLine/lines"));
        cell->findChild<QPushButton*>(QStringLiteral("SetAdd"))->click();
        QTRY_COMPARE(lines(), QStringLiteral("solid 0.5pt black false;solid 0.5pt black false"));
        cell = cellFor(QStringLiteral("BarLine/lines"));
        auto* style = cell->findChildren<QComboBox*>(QStringLiteral("SetStyle"))[1];
        const int dashed = style->findData(QStringLiteral("dashed"));
        QVERIFY(dashed >= 0);
        style->setCurrentIndex(dashed);
        emit style->activated(dashed);
        QTRY_COMPARE(lines(), QStringLiteral("solid 0.5pt black false;dashed 0.5pt black false"));
        cell = cellFor(QStringLiteral("BarLine/lines"));
        auto* width = cell->findChildren<QLineEdit*>(QStringLiteral("SetWidth"))[0];
        width->setText(QStringLiteral("2pt"));
        width->setModified(true);
        emit width->editingFinished();
        QTRY_COMPARE(lines(), QStringLiteral("solid 2pt black false;dashed 0.5pt black false"));
        cell = cellFor(QStringLiteral("BarLine/lines"));
        cell->findChildren<QCheckBox*>(QStringLiteral("SetHide"))[1]->setChecked(true);
        QTRY_COMPARE(lines(), QStringLiteral("solid 2pt black false;dashed 0.5pt black true"));
        cell = cellFor(QStringLiteral("BarLine/lines"));
        cell->findChild<QPushButton*>(QStringLiteral("SetDelete"))->click();
        QTRY_COMPARE(lines(), QStringLiteral("solid 2pt black false"));
        // ((Feusz) a line's colour: automatic, at its dataset's place on
        // a palette)
        cell = cellFor(QStringLiteral("BarLine/lines"));
        {
            QMenu* autos = cell->findChild<QMenu*>(QStringLiteral("SetColorAuto"));
            QVERIFY(autos);
            QAction* viridis = nullptr;
            for (QAction* act : autos->actions())
                if (act->data().toString() == QLatin1String("auto:viridis"))
                    viridis = act;
            QVERIFY(viridis);
            viridis->trigger();
        }
        QTRY_COMPARE(lines(), QStringLiteral("solid 2pt auto:viridis false"));
        w.document()->undo();
        QTRY_COMPARE(lines(), QStringLiteral("solid 2pt black false"));
        // fills: their styles named
        cell = cellFor(QStringLiteral("BarFill/fills"));
        style = cell->findChild<QComboBox*>(QStringLiteral("SetStyle"));
        QVERIFY(style->findText(QStringLiteral("forward diagonals")) >= 0);

        // Veusz _FillBox: the other options of a fill, kept when closed
        const auto fill = [&] {
            QVariantList rows, f;
            feusz::pySequence(
                w.document()
                    ->resolveSetting(nullptr, QStringLiteral("/page1/graph1/bar1/BarFill/fills"))
                    ->value(),
                &rows);
            feusz::pySequence(rows.value(0), &f);
            return f;
        };
        QCOMPARE(fill().size(), 3);
        cell->findChild<QToolButton*>(QStringLiteral("SetMore"))->click();
        auto* popup = cell->findChild<QFrame*>(QStringLiteral("FillPopup"));
        QVERIFY(popup);
        QVERIFY(popup->isVisible());
        auto* fstyle = popup->findChild<QComboBox*>(QStringLiteral("style"));
        const int diag = fstyle->findData(QStringLiteral("forward diagonals"));
        fstyle->setCurrentIndex(diag);
        emit fstyle->activated(diag);
        popup->findChild<QLineEdit*>(QStringLiteral("patternspacing"))
            ->setText(QStringLiteral("3pt"));
        popup->findChild<QSpinBox*>(QStringLiteral("transparency"))->setValue(20);
        // ((Feusz) each dataset's place on a palette offered too)
        auto* fcolor = popup->findChild<QComboBox*>(QStringLiteral("color"));
        QVERIFY(fcolor->findText(QStringLiteral("auto:viridis")) >= 0);
        QVERIFY(!fcolor->itemIcon(fcolor->findText(QStringLiteral("auto:viridis"))).isNull());
        popup->close();
        QTRY_COMPARE(fill().size(), 10);
        QCOMPARE(fill()[0].toString(), QStringLiteral("forward diagonals"));
        QCOMPARE(fill()[3].toInt(), 20);
        QCOMPARE(fill()[6].toString(), QStringLiteral("3pt"));
        QCOMPARE(fill()[7].toString(), QStringLiteral("background"));
        // back to solid and opaque: the three options again
        cell = cellFor(QStringLiteral("BarFill/fills"));
        cell->findChild<QToolButton*>(QStringLiteral("SetMore"))->click();
        popup = cell->findChild<QFrame*>(QStringLiteral("FillPopup"));
        fstyle = popup->findChild<QComboBox*>(QStringLiteral("style"));
        fstyle->setCurrentIndex(0);
        emit fstyle->activated(0);
        popup->findChild<QSpinBox*>(QStringLiteral("transparency"))->setValue(0);
        QTest::keyClick(popup, Qt::Key_Escape);
        QTRY_COMPARE(fill().size(), 3);
        QCOMPARE(fill()[0].toString(), QStringLiteral("solid"));
    }

    // Veusz PlotWindow scrolltimer: a click selects when let go; held
    // down, dragging scrolls the page instead
    void pageScrollDrag() {
        MainWindow w;
        w.resize(700, 500);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* view = w.findChild<PageView*>();
        auto* area = w.findChild<QScrollArea*>(QStringLiteral("PageScroll"));
        view->setZoomFactor(4);
        QTRY_VERIFY(area->verticalScrollBar()->maximum() > 200);
        area->horizontalScrollBar()->setValue(100);
        area->verticalScrollBar()->setValue(100);
        const QPoint p = view->mapFrom(area->viewport(), QPoint(200, 200));

        // a click: on release
        QSignalSpy clicked(view, &PageView::widgetClicked);
        QTest::mousePress(view, Qt::LeftButton, {}, p);
        QCOMPARE(clicked.size(), 0);
        QTest::mouseRelease(view, Qt::LeftButton, {}, p);
        QCOMPARE(clicked.size(), 1);

        // held: a drag scrolls, nothing chosen. (On the screen: the panes
        // beside the page may change their widths while it is held.)
        const QPoint start = view->mapToGlobal(p);
        QTest::mousePress(view, Qt::LeftButton, {}, p);
        QTest::qWait(PageView::kScrollHoldMs + 150);
        QCOMPARE(QApplication::overrideCursor()->shape(), Qt::SizeAllCursor);
        QMouseEvent move(QEvent::MouseMove, QPointF(p - QPoint(30, 40)),
                         QPointF(start - QPoint(30, 40)), Qt::NoButton,
                         Qt::LeftButton, {});
        QApplication::sendEvent(view, &move);
        QCOMPARE(area->horizontalScrollBar()->value(), 130);
        QCOMPARE(area->verticalScrollBar()->value(), 140);
        QTest::mouseRelease(view, Qt::LeftButton, {}, p - QPoint(30, 40));
        QCOMPARE(clicked.size(), 1);
        QVERIFY(!QApplication::overrideCursor());
    }

    // plan §8.2: shapes chosen inside their outlines, Alt+click for the
    // widgets below, and a rectangle dragged to choose those in it
    void pageSelection() {
        MainWindow w;
        w.resize(800, 700);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("rect"));
        ci.Set(QStringLiteral("rect1/xPos"), QVariantList{0.5});
        ci.Set(QStringLiteral("rect1/yPos"), QVariantList{0.5});
        ci.Set(QStringLiteral("rect1/width"), QVariantList{0.2});
        ci.Set(QStringLiteral("rect1/height"), QVariantList{0.2});
        ci.Set(QStringLiteral("rect1/Fill/hide"), true);
        // (first among the page's children: drawn last, on top, as in Veusz)
        ci.MoveWidget(QStringLiteral("rect1"), QStringLiteral("/page1"), 0);
        auto* view = w.findChild<PageView*>();
        QTRY_VERIFY(!view->widgetsAtPos(view->viewPos({0, 0}) + QPointF(1, 1)).isEmpty() ||
                    view->pagePath() == QStringLiteral("/page1"));
        // the middle of the page: inside the (unfilled) rectangle, over
        // the graph
        const QRectF page = view->pageRect();
        const QPointF mid = page.center();
        QTRY_COMPARE(view->widgetAtPos(mid), QStringLiteral("/page1/rect1"));
        const QStringList all = view->widgetsAtPos(mid);
        QCOMPARE(all.front(), QStringLiteral("/page1/rect1"));
        QVERIFY(all.contains(QStringLiteral("/page1/graph1")));
        // Alt+click: each one below in turn, then the page, then round
        w.selectWidget(QStringLiteral("/page1/rect1"), QStringLiteral("new"));
        QStringList seen{view->selectedPath()};
        for (int i = 0; i < all.size() + 1; ++i) {
            QTest::mouseClick(view, Qt::LeftButton, Qt::AltModifier, mid.toPoint());
            QTRY_VERIFY(view->selectedPath() != seen.back());
            seen << view->selectedPath();
        }
        QCOMPARE(seen[1], all.value(1));
        QVERIFY(seen.contains(QStringLiteral("/page1")));
        QCOMPARE(seen.back(), QStringLiteral("/page1/rect1"));

        // a rectangle dragged round the shape chooses it alone
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        QSignalSpy banded(view, &PageView::widgetsBanded);
        const QPointF from = page.topLeft() + QPointF(page.width() * 0.35, page.height() * 0.35);
        const QPointF to = page.topLeft() + QPointF(page.width() * 0.65, page.height() * 0.65);
        QTest::mousePress(view, Qt::LeftButton, {}, from.toPoint());
        QMouseEvent move(QEvent::MouseMove, to, view->mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
                         {});
        QApplication::sendEvent(view, &move);
        QTest::mouseRelease(view, Qt::LeftButton, {}, to.toPoint());
        QCOMPARE(banded.size(), 1);
        QCOMPARE(banded[0][0].toStringList(), QStringList{QStringLiteral("/page1/rect1")});
        QTRY_COMPARE(view->selectedPath(), QStringLiteral("/page1/rect1"));
        // round the whole graph: the graph, not its parts
        const QPointF corner = page.bottomRight() + QPointF(5, 5);
        QTest::mousePress(view, Qt::LeftButton, {}, (page.topLeft() - QPointF(5, 5)).toPoint());
        QMouseEvent move2(QEvent::MouseMove, corner, view->mapToGlobal(corner), Qt::NoButton,
                          Qt::LeftButton, {});
        QApplication::sendEvent(view, &move2);
        QTest::mouseRelease(view, Qt::LeftButton, {}, corner.toPoint());
        QCOMPARE(banded.size(), 2);
        const QStringList inPage = banded[1][0].toStringList();
        // (the page's widgets, not their parts)
        QCOMPARE(inPage,
                 (QStringList{QStringLiteral("/page1/graph1"), QStringLiteral("/page1/rect1")}));

        // arrow keys move what is selected: a pixel, or ten with Shift; one
        // step each
        w.selectWidget(QStringLiteral("/page1/rect1"), QStringLiteral("new"));
        view->setFocus();
        const auto pos = [&](const char* name) {
            return ci.Get(QStringLiteral("/page1/rect1/") + QLatin1String(name))
                .toList()[0]
                .toDouble();
        };
        const double x0 = pos("xPos"), y0 = pos("yPos");
        QTest::keyClick(view, Qt::Key_Right);
        QTRY_VERIFY(pos("xPos") > x0);
        const double x1 = pos("xPos");
        QCOMPARE(pos("yPos"), y0);
        QTest::keyClick(view, Qt::Key_Down, Qt::ShiftModifier);
        QTRY_VERIFY(pos("yPos") < y0);
        // (ten pixels: about ten times as far)
        QVERIFY(std::abs((y0 - pos("yPos")) / (x1 - x0) - 10) < 2);
        w.document()->undo();
        QCOMPARE(pos("yPos"), y0);
        QCOMPARE(pos("xPos"), x1);
        // the page cannot be moved: the key is left to others
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        const quint64 before = w.document()->changeset();
        QTest::keyClick(view, Qt::Key_Left);
        QCOMPARE(w.document()->changeset(), before);
    }

    // Veusz WidgetTreeModel / WidgetTreeView: widgets dragged in the tree
    // are moved (copied with Ctrl, or from another document) into a widget
    // that holds them directly
    void treeDragAndDrop() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("function"));
        auto* model = w.findChild<feusz::app::WidgetTreeModel*>();
        QVERIFY(model);
        auto children = [&](const QString& path) {
            QStringList out;
            for (const auto& c : w.document()->resolveWidget(nullptr, path)->children())
                out << c->name();
            return out;
        };
        const QModelIndex xy = model->indexForPath(QStringLiteral("/page1/graph1/xy1"));
        const QModelIndex fn = model->indexForPath(QStringLiteral("/page1/graph1/function1"));
        QVERIFY(model->flags(xy) & Qt::ItemIsDragEnabled);
        QVERIFY(!(model->flags(model->indexForPath(QStringLiteral("/"))) & Qt::ItemIsDragEnabled));
        // (both columns of a row: the widget once; in the tree's order)
        std::unique_ptr<QMimeData> mime(model->mimeData({fn, xy, xy.siblingAtColumn(1)}));
        QVERIFY(mime->hasFormat(QStringLiteral("text/x-vnd.veusz-widget-3")));
        QVERIFY(QString::fromUtf8(mime->data(QStringLiteral("text/x-vnd.veusz-widget-3")))
                    .startsWith(QLatin1String("2\nxy\n'xy1'\n")));

        // moved into graph2, between its axes
        const QModelIndex graph2 = model->indexForPath(QStringLiteral("/page1/graph2"));
        const QModelIndex page = model->indexForPath(QStringLiteral("/page1"));
        QVERIFY(model->canDropMimeData(mime.get(), Qt::MoveAction, 1, 0, graph2));
        QVERIFY(!model->canDropMimeData(mime.get(), Qt::MoveAction, -1, 0, page));
        QVERIFY(model->dropMimeData(mime.get(), Qt::MoveAction, 1, 0, graph2));
        QTRY_COMPARE(children(QStringLiteral("/page1/graph2")),
                     QStringList({QStringLiteral("x"), QStringLiteral("xy1"),
                                  QStringLiteral("function1"), QStringLiteral("y")}));
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 2);
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("move"));
        w.document()->undo();
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 4);

        // copied
        QVERIFY(model->dropMimeData(mime.get(), Qt::CopyAction, -1, 0,
                                    model->indexForPath(QStringLiteral("/page1/graph2"))));
        QTRY_COMPARE(children(QStringLiteral("/page1/graph2")).size(), 4);
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 4);
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("paste widget"));

        // from another window: pasted, even when moved
        MainWindow other;
        QVERIFY(other.findChild<feusz::app::WidgetTreeModel*>()->dropMimeData(
            mime.get(), Qt::MoveAction, -1, 0,
            other.findChild<feusz::app::WidgetTreeModel*>()->indexForPath(
                QStringLiteral("/page1/graph1"))));
        QTRY_COMPARE(other.document()
                         ->resolveWidget(nullptr, QStringLiteral("/page1/graph1"))
                         ->children()
                         .size(),
                     size_t(4));
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 4); // (still here)
    }

    // Feusz (dataset_editor.md E9, E11, §7.4): renaming a dataset in the
    // Data pane changes what refers to it, if wanted; deleting one that
    // is used asks first
    void renameDatasetInDataPane() {
        MainWindow w;
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        ci.SetData(QStringLiteral("lonely"), QVariantList{3});
        ci.To(QStringLiteral("/page1"));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("a")}}); // (x, y)
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("b")},
                                      {QStringLiteral("xData"), QStringLiteral("zz")}});
        auto* browser = w.findChild<DataBrowser*>();
        QVERIFY(browser);
        const auto xData = [&] { return ci.Get(QStringLiteral("/page1/g/a/xData")).toString(); };

        // answered by a button of the next box shown
        QString shown, details;
        const auto answer = [&](const char* button) {
            auto* timer = new QTimer(&w);
            connect(timer, &QTimer::timeout, timer, [&, timer, button] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!box)
                    return;
                timer->deleteLater();
                timer->stop();
                shown = box->text();
                details = box->detailedText();
                if (auto* named = box->findChild<QAbstractButton*>(QLatin1String(button)))
                    named->click();
                else if (QAbstractButton* yes = box->button(QMessageBox::Yes);
                         yes && !qstrcmp(button, "yes"))
                    yes->click();
                else
                    box->button(QMessageBox::Cancel)->click();
            });
            timer->start(10);
        };
        answer("cancel");
        QVERIFY(!browser->renameDataset(QStringLiteral("x"), QStringLiteral("u")));
        QVERIFY(shown.contains(QLatin1String("used in 1 place")));
        QVERIFY(details.contains(QLatin1String("/page1/g/a/xData")));
        QVERIFY(doc.dataset(QStringLiteral("x")));
        answer("RenameUpdate");
        QVERIFY(browser->renameDataset(QStringLiteral("x"), QStringLiteral("u")));
        QCOMPARE(xData(), QStringLiteral("u"));
        QCOMPARE(browser->selectedNames(), QStringList{QStringLiteral("u")});
        doc.undo();
        QCOMPARE(xData(), QStringLiteral("x"));
        QVERIFY(doc.dataset(QStringLiteral("x")));
        answer("RenameOnly");
        QVERIFY(browser->renameDataset(QStringLiteral("x"), QStringLiteral("u")));
        QCOMPARE(xData(), QStringLiteral("x"));
        doc.undo();

        // nothing refers to it: no question; references to the new name
        // that find it now are told of
        QSignalSpy told(browser, &DataBrowser::message);
        QVERIFY(browser->renameDataset(QStringLiteral("lonely"), QStringLiteral("zz")));
        QCOMPARE(told.size(), 1);
        QVERIFY(told.front().front().toString().contains(QLatin1String("1 place")));
        // a name taken: an error, nothing changed
        QSignalSpy error(browser, &DataBrowser::errorMessage);
        QVERIFY(!browser->renameDataset(QStringLiteral("zz"), QStringLiteral("x")));
        QCOMPARE(error.size(), 1);

        // edited in its row (F2)
        QTreeWidgetItem* item = nullptr;
        for (QTreeWidgetItem* i : browser->datasetItems())
            if (i->text(0) == QLatin1String("zz"))
                item = i;
        QVERIFY(item);
        QVERIFY(item->flags() & Qt::ItemIsEditable);
        answer("RenameOnly"); // (b uses zz)
        item->setText(0, QStringLiteral("w"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("w")));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/b/xData")).toString(), QStringLiteral("zz"));

        // deleting a dataset that is used
        browser->select({QStringLiteral("x")});
        QAction* del = nullptr;
        for (QAction* a : browser->view()->actions())
            if (a->shortcut() == QKeySequence(QKeySequence::Delete))
                del = a;
        QVERIFY(del);
        answer("cancel");
        del->trigger();
        QVERIFY(shown.contains(QLatin1String("used in 1 place")));
        QVERIFY(doc.dataset(QStringLiteral("x")));
        answer("yes");
        del->trigger();
        QVERIFY(!doc.dataset(QStringLiteral("x")));
    }

    // Feusz (dataset_editor.md E1-E3, E10): the Plot and Data modes, from
    // the bar at the left or Ctrl+E; the Data pane in both, choosing what
    // the editor shows; the Plot mode's panes back as they were
    // a dataset edited in the table stays shown when the Data pane is
    // grouped (its rebuild after each change kept no selection there)
    // the header follows its text when the table's model changes with as
    // many columns (Feusz: one dataset or several, its name and type over
    // what the columns are, with room for descenders)
    void dataHeaderHeight() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("y"), QVariantList{3.0, 4.0}, {}, QVariantList{0.1, 0.2},
                   QVariantList{0.3, 0.4});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        QHeaderView* h = d.table()->horizontalHeader();
        d.selectDatasets({QStringLiteral("y")});
        const int columns = d.table()->model()->columnCount();
        QCoreApplication::processEvents();
        const int one = h->height();
        d.selectDatasets({QStringLiteral("x"), QStringLiteral("y")});
        QCOMPARE(d.table()->model()->columnCount(), columns); // (as many)
        QCoreApplication::processEvents();
        QCOMPARE(h->height(), h->sizeHint().height());
        QCOMPARE(h->height(), one);
        QVERIFY(h->height() >= 3 * QFontMetrics(h->font()).height());
        d.selectDatasets({QStringLiteral("y")});
        QCoreApplication::processEvents();
        QCOMPARE(h->height(), one);
    }

    void dataEditKeepsTable() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        DataBrowser* browser = w.dataEditor()->browser();
        const QString grouping = browser->grouping();
        for (const char* g : {"filename", "type", "none"}) {
            browser->setGrouping(QLatin1String(g));
            w.showDataEditor();
            // (the Dataset pane's New: a numerical dataset)
            w.findChild<QPushButton*>(QStringLiteral("NewButton"))
                ->menu()
                ->actions()
                .first()
                ->trigger();
            const QString name = browser->selectedNames().value(0);
            QVERIFY2(name.startsWith(QStringLiteral("new dataset")), g);
            // (its name to type first: left as it is)
            QTRY_VERIFY(QApplication::focusWidget() &&
                        QApplication::focusWidget()->objectName() ==
                            QLatin1String("HeaderNameEditor"));
            QTableView* t = w.dataEditor()->table();
            t->setFocus();
            t->setCurrentIndex(t->model()->index(0, 0));
            QTest::keyClicks(QApplication::focusWidget(), QStringLiteral("5"));
            QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
            QTRY_COMPARE(dynamic_cast<const feusz::Dataset1D&>(*w.document()->dataset(name)).data(),
                         (feusz::Column{5.0}));
            QCOMPARE(browser->selectedNames(), QStringList{name});
            QVERIFY2(t->model() && t->model()->rowCount() == 2, g);
            t->setCurrentIndex(t->model()->index(0, 0));
            QTest::keyClick(t, Qt::Key_Delete);
            QCoreApplication::processEvents();
            QVERIFY(std::isnan(
                dynamic_cast<const feusz::Dataset1D&>(*w.document()->dataset(name)).data()[0]));
            QCOMPARE(browser->selectedNames(), QStringList{name});
            QVERIFY2(t->model() && t->model()->rowCount() == 2, g);
        }
        browser->setGrouping(grouping);
    }

    // (Feusz) New in the Dataset pane: the editor shown, the new dataset's
    // name to type in its header
    void newDatasetShown() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(!w.dataMode());
        w.findChild<QPushButton*>(QStringLiteral("NewButton"))->menu()->actions().first()->trigger();
        QVERIFY(w.dataMode());
        QTRY_VERIFY(QApplication::focusWidget() &&
                    QApplication::focusWidget()->objectName() == QLatin1String("HeaderNameEditor"));
        auto* name = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QCOMPARE(name->text(), QStringLiteral("new dataset"));
        name->setText(QStringLiteral("temps"));
        QTest::keyClick(name, Qt::Key_Return);
        QTRY_VERIFY(w.document()->datasets().count(QStringLiteral("temps")));
    }

    // (plan §7.6) The Variables mode: values, errors and formats edited,
    // the old constants among them
    void variablesMode() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("y"), QVariantList{1.0, 2.0, 6.0});
        ci.AddCustom(QStringLiteral("constant"), QStringLiteral("k"), QStringLiteral("2*3"),
                     QStringLiteral("append"));
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("f(x)"), QStringLiteral("k*x"),
                     QStringLiteral("append"));
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("arr"), QStringLiteral("[1,2]"),
                     QStringLiteral("append"));
        w.findChild<QAction*>(QStringLiteral("ViewModeVariables"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        QVERIFY(w.findChild<QAction*>(QStringLiteral("ModeVariables"))->isChecked());
        QVERIFY(!w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"))->isVisible());
        auto* pane = w.variablesPane();
        QVERIFY(pane->isVisible());
        QCOMPARE(pane->names(), (QStringList{QStringLiteral("k"), QStringLiteral("arr")}));
        const auto line = [&](const char* n) { return pane->findChild<QLineEdit*>(QLatin1String(n)); };
        const auto shown = [&] {
            return pane->findChild<QLabel*>(QStringLiteral("VariableShown"))->text();
        };
        const auto type = [&](QLineEdit* e, const QString& text) {
            e->setFocus();
            e->selectAll();
            QTest::keyClicks(e, text);
            QTest::keyClick(e, Qt::Key_Return);
        };
        // a new one, given a name, a value and an error
        QTest::mouseClick(pane->findChild<QPushButton*>(QStringLiteral("NewPart")), Qt::LeftButton);
        QCOMPARE(pane->current(), QStringLiteral("a"));
        type(pane->nameEdit(), QStringLiteral("m"));
        QCOMPARE(pane->current(), QStringLiteral("m"));
        type(line("VariableValue"), QStringLiteral("mean(y)"));
        QCOMPARE(shown(), QStringLiteral("3"));
        type(line("VariableError"), QStringLiteral("0.5"));
        QCOMPARE(shown(), QStringLiteral("3.0 \u00b1 0.5"));
        QCOMPARE(doc.variable(QStringLiteral("m"))->error, QStringLiteral("0.5"));
        type(pane->findChild<QComboBox*>(QStringLiteral("VariableFormat"))->lineEdit(),
             QStringLiteral("%.2f"));
        QCOMPARE(shown(), QStringLiteral("3.00 \u00b1 0.50"));
        // what it uses, and where it is used; a click goes there
        QCOMPARE(pane->inputs()->count(), 1);
        QCOMPARE(pane->inputs()->item(0)->text(), QStringLiteral("y"));
        ci.Add(QStringLiteral("page"));
        ci.Add(QStringLiteral("label"), {{QStringLiteral("widget"), QStringLiteral("/page1")},
                                         {QStringLiteral("label"), QStringLiteral("%{{ m }}%")},
                                         {QStringLiteral("name"), QStringLiteral("note")}});
        QCOMPARE(pane->usages()->count(), 1);
        emit pane->usages()->itemClicked(pane->usages()->item(0));
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        QCOMPARE(tree->currentIndex().data().toString(), QStringLiteral("note"));
        w.showPart(QStringLiteral("m"));
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        emit pane->inputs()->itemClicked(pane->inputs()->item(0));
        QCOMPARE(w.mode(), MainWindow::Mode::Data);
        w.showPart(QStringLiteral("m"));
        // refused: said, and nothing changed
        type(pane->nameEdit(), QStringLiteral("y"));
        QVERIFY(pane->problem().contains(QLatin1String("used already")));
        QVERIFY(doc.variable(QStringLiteral("m")));
        type(line("VariableValue"), QStringLiteral("y"));
        QVERIFY(pane->problem().contains(QLatin1String("3 values")));
        doc.undo();
        QVERIFY(pane->problem().isEmpty());
        // an old constant stays one while it can
        QVERIFY(pane->select(QStringLiteral("k")));
        QCOMPARE(shown(), QStringLiteral("6"));
        type(line("VariableValue"), QStringLiteral("7"));
        QCOMPARE(doc.customs(feusz::CustomKind::Definition).at(0).second.toString(),
                 QStringLiteral("7"));
        // (f uses it, and can only use definitions as one: made a function)
        type(line("VariableError"), QStringLiteral("1"));
        QVERIFY(doc.variable(QStringLiteral("k")));
        QVERIFY(doc.function(QStringLiteral("f")));
        QCOMPARE(doc.customs(feusz::CustomKind::Definition).size(), size_t(1));
        doc.undo();
        QVERIFY(!doc.function(QStringLiteral("f")));
        QCOMPARE(doc.customs(feusz::CustomKind::Definition).size(), size_t(3));
        doc.redo();
        // one that is no single value is only shown
        QVERIFY(pane->select(QStringLiteral("arr")));
        QVERIFY(!line("VariableValue")->isVisible());
        QVERIFY(!pane->nameEdit()->isEnabled());
        // copied and deleted
        QVERIFY(pane->select(QStringLiteral("m")));
        pane->duplicateCurrent();
        QCOMPARE(pane->current(), QStringLiteral("m2"));
        pane->removeCurrent();
        QVERIFY(!doc.part(QStringLiteral("m2")));
        // a document opened in its place
        doc.setModified(false);
        w.findChild<QAction*>(QStringLiteral("FileNew.graph"))->trigger();
        QVERIFY(w.variablesPane()->names().isEmpty());
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
#endif
    }

    // (plan §7.6) The Functions mode: expressions with their parameters found,
    // the kinds, the preview, plotted, and made from what a plot has
    // (plan §7.6, step 5) fitting in the Analysis mode
    void fitMode() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("t"), QVariantList{0, 1, 2, 3, 4, 5});
        ci.SetData(QStringLiteral("v"), QVariantList{1.1, 2.9, 5.2, 6.8, 9.1, 11.0});
        const QString graph = QStringLiteral("/page1/graph1");
        ci.To(graph);
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("p")},
                                      {QStringLiteral("xData"), QStringLiteral("t")},
                                      {QStringLiteral("yData"), QStringLiteral("v")}});
        // the fit widget cannot be added any more; the action makes a fit
        // of the plot chosen
        for (const QAction* a : w.findChildren<QAction*>())
            QVERIFY(a->data().toString() != QLatin1String("fit"));
        w.selectWidget(graph + QStringLiteral("/p"), QStringLiteral("new"));
        w.findChild<QAction*>(QStringLiteral("InsertFit"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        auto* pane = w.analysisPane();
        const QString name = QStringLiteral("fit1");
        QCOMPARE(pane->current(), name);
        const auto setting = [&](const char* n) {
            return doc.analysis(name)->settings.value(QLatin1String(n));
        };
        QCOMPARE(setting("x").toString(), QStringLiteral("t"));
        QCOMPARE(setting("y").toString(), QStringLiteral("v"));
        auto* params = pane->findChild<QTableWidget*>(QStringLiteral("AnalysisParams"));
        QVERIFY(params->isVisibleTo(pane));
        QCOMPARE(params->rowCount(), 2);
        pane->calculate();
        QVERIFY(!doc.outOfDate(name));
        QVERIFY(std::abs(doc.variableValue(QStringLiteral("fit1/b"))->number - 1.99143) < 1e-4);
        QVERIFY(params->item(1, 5)->text().startsWith(QStringLiteral("1.99")));
        QVERIFY(!pane->preview().isNull());

        // another function: its parameters, with the starts there were
        params->item(0, 1)->setText(QStringLiteral("2.5"));
        QCOMPARE(setting("start").toMap().value(QStringLiteral("a")).toDouble(), 2.5);
        auto* model = pane->findChild<QWidget*>(QStringLiteral("AnalysisFields"))
                          ->findChild<QComboBox*>(QStringLiteral("model"));
        model->lineEdit()->setFocus();
        model->lineEdit()->selectAll();
        QTest::keyClicks(model->lineEdit(), QStringLiteral("a + b*x + c*x**2"));
        QTest::keyClick(model->lineEdit(), Qt::Key_Return);
        QTRY_COMPARE(params->rowCount(), 3);
        QCOMPARE(params->item(0, 1)->text(), QStringLiteral("2.5"));
        QVERIFY(doc.outOfDate(name));
        params->item(2, 2)->setCheckState(Qt::Checked);
        params->item(2, 1)->setText(QStringLiteral("0"));
        params->item(1, 3)->setText(QStringLiteral("0"));
        params->item(1, 4)->setText(QStringLiteral("1.5"));
        QCOMPARE(setting("fixed").toList(), QVariantList{QStringLiteral("c")});
        pane->calculate();
        QVERIFY(std::abs(doc.variableValue(QStringLiteral("fit1/b"))->number - 1.5) < 1e-3);

        // drawn, with a label of the results
        w.findChild<QAction*>(QStringLiteral("AnalysisPlot"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis); // (the page is beside it)
        QCOMPARE(doc.resolveSetting(nullptr, graph + QStringLiteral("/function1/function"))
                     ->value().toString(),
                 QStringLiteral("fit1.model"));

        // an old widget: converted by its button
        ci.To(graph);
        ci.Add(QStringLiteral("fit"), {{QStringLiteral("name"), QStringLiteral("old")},
                                       {QStringLiteral("xData"), QStringLiteral("t")},
                                       {QStringLiteral("yData"), QStringLiteral("v")}});
        w.selectWidget(graph + QStringLiteral("/old"), QStringLiteral("new"));
        QPushButton* convert = nullptr;
        for (QPushButton* b : w.findChildren<QPushButton*>())
            if (b->text() == QStringLiteral("Convert to analysis"))
                convert = b;
        QVERIFY(convert);
        convert->click();
        QTRY_VERIFY(doc.analysis(QStringLiteral("old")));
        QCOMPARE(doc.resolveWidget(nullptr, graph + QStringLiteral("/old"))->typeName(),
                 QStringLiteral("function"));
        QCOMPARE(doc.undoDescription(), QStringLiteral("convert to analysis"));

        // the dialogs of the Data menu lead to operations
        w.findChild<QAction*>(QStringLiteral("DataFilter"))->trigger();
        auto* filter = w.findChild<QDialog*>(QStringLiteral("FilterDialog"));
        QVERIFY(filter);
        filter->findChild<QComboBox*>(QStringLiteral("FilterExpr"))
            ->setEditText(QStringLiteral("v > 5"));
        filter->findChild<QPushButton*>(QStringLiteral("AsOperation"))->click();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        QCOMPARE(pane->current(), QStringLiteral("filter1"));
        QCOMPARE(doc.analysis(QStringLiteral("filter1"))->settings.value(QStringLiteral("expr")),
                 QVariant(QStringLiteral("v > 5")));
#endif
    }

    // (plan §7.6, step 4) the Analysis mode
    void analysisMode() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 3, 4});
        ci.FilterDatasets(QStringLiteral("y > 2"), {QStringLiteral("y")},
                          QStringLiteral("f_"));
        w.findChild<QAction*>(QStringLiteral("ViewModeAnalysis"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        auto* pane = w.analysisPane();
        // what older commands made is listed, and leads to its dialog
        QCOMPARE(pane->names(), QStringList{QStringLiteral("f_y")});
        QVERIFY(pane->select(QStringLiteral("f_y")));
        QVERIFY(pane->findChild<QPushButton*>(QStringLiteral("AnalysisEdit"))->isVisibleTo(pane));

        const QString name = pane->addOperation(
            QStringLiteral("Statistics"), {{QStringLiteral("data"), QStringLiteral("y")}});
        QCOMPARE(name, QStringLiteral("statistics1"));
        QCOMPARE(pane->current(), name);
        auto* outputs = pane->findChild<QTableWidget*>(QStringLiteral("AnalysisOutputs"));
        const auto rowOf = [&](const QString& what) {
            for (int r = 0; r < outputs->rowCount(); ++r)
                if (outputs->item(r, 0)->text() == what)
                    return r;
            return -1;
        };
        const int mean = rowOf(QStringLiteral("mean"));
        QVERIFY(mean >= 0);
        QVERIFY(outputs->item(mean, 1)->text().startsWith(QStringLiteral("2.5")));
        // the format of a variable it gives, here and in the Variables mode
        outputs->item(mean, 2)->setText(QStringLiteral("%.3f"));
        QCOMPARE(doc.variable(QStringLiteral("statistics1/mean"))->format, QStringLiteral("%.3f"));
        w.showPart(QStringLiteral("statistics1/mean"));
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        auto* made = w.variablesPane()->findChild<QPushButton*>(QStringLiteral("PartMadeBy"));
        QVERIFY(made->isVisibleTo(w.variablesPane()));
        QVERIFY(!w.variablesPane()
                     ->findChild<QLineEdit*>(QStringLiteral("VariableValue"))
                     ->isVisibleTo(w.variablesPane()));
        made->click();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        QCOMPARE(pane->current(), name);

        // calculated by the button only
        auto* automatic = pane->findChild<QCheckBox*>(QStringLiteral("AnalysisAuto"));
        auto* run = w.findChild<QAction*>(QStringLiteral("AnalysisRun"));
        QVERIFY(automatic->isChecked());
        QVERIFY(!run->isEnabled());
        automatic->click();
        QVERIFY(doc.analysis(name)->manual);
        QVERIFY(!doc.outOfDate(name));
        QVERIFY(run->isEnabled());
        w.findChild<QAction*>(QStringLiteral("AnalysisSummary"))->trigger();
        ci.SetData(QStringLiteral("y"), QVariantList{3, 4, 5, 6});
        QVERIFY(doc.outOfDate(name));
        QCOMPARE(doc.variableValue(QStringLiteral("statistics1/mean"))->number, 2.5);
        // the page says so, and so does an export
        const auto result = feusz::render::renderPage(doc, *feusz::render::pages(doc).front());
        QCOMPARE(result.outOfDate.size(), 1u);
        QCOMPARE(result.warnings.filter(QStringLiteral("statistics1")).size(), 1);
        w.setMode(MainWindow::Mode::Analysis);
        pane->select(name);
        pane->calculate();
        QVERIFY(!doc.outOfDate(name));
        QCOMPARE(doc.variableValue(QStringLiteral("statistics1/mean"))->number, 4.5);
        QVERIFY(feusz::render::renderPage(doc, *feusz::render::pages(doc).front()).outOfDate.empty());
        doc.undo();
        QVERIFY(doc.outOfDate(name));

        // the settings, in the controls of the plugins' dialog
        auto* fields = pane->findChild<QWidget*>(QStringLiteral("AnalysisFields"));
        auto* data = fields->findChild<QComboBox*>(QStringLiteral("data"));
        QVERIFY(data);
        QCOMPARE(data->currentText(), QStringLiteral("y"));
        data->lineEdit()->setFocus();
        data->lineEdit()->selectAll();
        QTest::keyClicks(data->lineEdit(), QStringLiteral("y*10"));
        QTest::keyClick(data->lineEdit(), Qt::Key_Return);
        QTRY_COMPARE(doc.analysis(name)->settings.value(QStringLiteral("data")).toString(),
                     QStringLiteral("y*10"));
        automatic->click();
        QVERIFY(!doc.analysis(name)->manual);
        QCOMPARE(doc.variableValue(QStringLiteral("statistics1/mean"))->number, 45.);
#endif
    }

    // (plan §7.6, step 6) settings that follow variables, in Properties
    void settingFollowsVariable() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetVariable(QStringLiteral("limit"), 10);
        ci.SetVariable(QStringLiteral("tone"), QStringLiteral("red"), {}, QStringLiteral("text"));
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("p")}});
        ci.To(QStringLiteral("/p"));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}});
        const QString max = QStringLiteral("/p/g/x/max");
        const QString color = QStringLiteral("/p/g/x/Line/color");
        const auto setting = [&](const QString& path) { return doc.resolveSetting(nullptr, path); };
        w.selectWidget(QStringLiteral("/p/g/x"), QStringLiteral("new"));
        QTRY_VERIFY(editorOf(w, max));
        const auto type = [&](const QString& path, const QString& text) {
            QWidget* e = editorOf(w, path);
            auto* line = qobject_cast<QLineEdit*>(e);
            if (!line)
                line = e->findChild<QLineEdit*>();
            line->setFocus();
            line->selectAll();
            QTest::keyClicks(line, text);
            QTest::keyClick(line, Qt::Key_Return);
        };
        const auto shown = [&](const QString& path) {
            QWidget* e = editorOf(w, path);
            auto* line = qobject_cast<QLineEdit*>(e);
            return line ? line->text() : QString();
        };
        // typed with "="; shown so, with its value in the tip
        type(max, QStringLiteral("= limit*2"));
        QTRY_COMPARE(setting(max)->value().toDouble(), 20.);
        QTRY_COMPARE(shown(max), QStringLiteral("= limit*2"));
        QVERIFY(editorOf(w, max)->toolTip().contains(QStringLiteral("20")));
        ci.SetVariable(QStringLiteral("limit"), 15);
        QTRY_VERIFY(editorOf(w, max)->toolTip().contains(QStringLiteral("30")));
        // (leaving it as it is changes nothing)
        doc.setModified(false);
        type(max, QStringLiteral("= limit*2"));
        QTest::qWait(20);
        QVERIFY(!doc.isModified());
        // from the menu: a colour offers texts only
        PropertyEditor* props = nullptr;
        for (PropertyEditor* e : w.findChildren<PropertyEditor*>())
            if (!w.findChild<feusz::app::FormattingTabs*>()->isAncestorOf(e))
                props = e;
        const auto offered = [&](const QString& path, QMenu& menu) {
            QStringList out;
            Q_UNUSED(path);
            for (QAction* a : menu.findChild<QMenu*>(QStringLiteral("FollowVariable"))->actions())
                if (a->data().isValid())
                    out << a->data().toString();
            return out;
        };
        std::unique_ptr<QMenu> menu(props->settingMenu(color));
        QCOMPARE(offered(color, *menu), QStringList{QStringLiteral("tone")});
        menu->findChild<QMenu*>(QStringLiteral("FollowVariable"))->actions().at(0)->trigger();
        QTRY_COMPARE(setting(color)->value().toString(), QStringLiteral("red"));
        menu.reset(props->settingMenu(color));
        menu->findChild<QAction*>(QStringLiteral("GoToVariable"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        QCOMPARE(w.variablesPane()->current(), QStringLiteral("tone"));
        // (used there, which a click goes to)
        QCOMPARE(w.variablesPane()->usages()->count(), 1);
        emit w.variablesPane()->usages()->itemClicked(w.variablesPane()->usages()->item(0));
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        // the value kept
        menu.reset(props->settingMenu(color));
        menu->findChild<QAction*>(QStringLiteral("StopFollowing"))->trigger();
        QVERIFY(!setting(color)->state().expression);
        QCOMPARE(setting(color)->value().toString(), QStringLiteral("red"));
        // a switch, a choice (texts only) and a list
        const QString hide = QStringLiteral("/p/g/x/hide");
        menu.reset(props->settingMenu(hide));
        QVERIFY(offered(hide, *menu).contains(QStringLiteral("limit")));
        const QString mode = QStringLiteral("/p/g/x/mode");
        menu.reset(props->settingMenu(mode));
        QCOMPARE(offered(mode, *menu), QStringList{QStringLiteral("tone")});
        // (typed in the dialog, which names the choices)
        const auto typed = [&](const QString& path, const char* expr) {
            QString asked;
            QTimer::singleShot(0, &w, [&] {
                auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
                if (!d)
                    return;
                asked = d->labelText();
                d->setTextValue(QString::fromUtf8(expr));
                d->accept();
            });
            menu.reset(props->settingMenu(path));
            menu->findChild<QAction*>(QStringLiteral("FollowExpression"))->trigger();
            return asked;
        };
        QVERIFY(typed(hide, "limit < 0").contains(QStringLiteral("true or false")));
        QTRY_COMPARE(setting(hide)->state().expression.value_or(QString()),
                     QStringLiteral("limit < 0"));
        QCOMPARE(setting(hide)->value(), QVariant(false));
        const QString asked = typed(mode, "'numeric' if limit > 0 else 'labels'");
        QVERIFY2(asked.contains(QStringLiteral("numeric, datetime, labels")), qPrintable(asked));
        QTRY_VERIFY(setting(mode)->state().expression);
        QCOMPARE(setting(mode)->value().toString(), QStringLiteral("numeric"));
        QTRY_VERIFY(editorOf(w, hide) && editorOf(w, hide)->toolTip().contains(QStringLiteral("False")));
        menu.reset(props->settingMenu(hide));
        menu->findChild<QAction*>(QStringLiteral("StopFollowing"))->trigger();
        QVERIFY(!setting(hide)->state().expression);
        doc.undo();
        doc.undo();
        doc.undo();
        QVERIFY(!setting(mode)->state().expression);
        // others have no such menu
        menu.reset(props->settingMenu(QStringLiteral("/p/g/x/label")));
        QVERIFY(!menu->findChild<QMenu*>(QStringLiteral("FollowVariable")));
        // drawn; without a value: a warning, and the default
        const auto drawn = [&] {
            return feusz::render::renderPage(doc, *doc.resolveWidget(nullptr, QStringLiteral("/p"))).warnings;
        };
        QVERIFY2(drawn().isEmpty(), qPrintable(drawn().join(QLatin1Char('|'))));
        ci.RemovePart(QStringLiteral("limit"));
        QVERIFY(drawn().join(QLatin1Char('|')).contains(QStringLiteral("limit")));
        QTRY_VERIFY(editorOf(w, max) && editorOf(w, max)->toolTip().contains(QStringLiteral("limit")));
        // a number typed over it
        type(max, QStringLiteral("7"));
        QTRY_COMPARE(setting(max)->value().toDouble(), 7.);
        QVERIFY(!setting(max)->state().expression);
        doc.setModified(false);
#endif
    }

    // the operations on curves: previewed, and drawn in the graph
    void curveOperationsShown() {
        MainWindow w;
        w.resize(1300, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("t"), QVariantList{1, 2, 3, 4, 5, 6, 7});
        ci.SetData(QStringLiteral("v"), QVariantList{0, 1, 5, 1, 0, 3, 0});
        w.setMode(MainWindow::Mode::Analysis);
        auto* pane = w.analysisPane();
        auto* plot = w.findChild<QAction*>(QStringLiteral("AnalysisPlot"));
        const QVariantMap xy{{QStringLiteral("x"), QStringLiteral("t")},
                             {QStringLiteral("y"), QStringLiteral("v")}};
        pane->addOperation(QStringLiteral("Statistics"), {{QStringLiteral("data"), QStringLiteral("v")}});
        QTRY_VERIFY(!plot->isEnabled());
        int drawn = 0;
        for (const char* kind : {"Smooth", "Derivative", "Integral", "Peaks"}) {
            const QString name = pane->addOperation(QLatin1String(kind), xy);
            QCOMPARE(name, QString::fromLatin1(kind).toLower() + QLatin1Char('1'));
            QVERIFY2(doc.analysisResult(name)->ok, qPrintable(doc.analysisResult(name)->problem()));
            QVERIFY(!pane->preview().isNull());
            QTRY_VERIFY(plot->isEnabled());
            plot->trigger();
            const QString path = QStringLiteral("/page1/graph1/xy%1").arg(++drawn);
            QCOMPARE(ci.Get(path + QStringLiteral("/yData")).toString(), name + QStringLiteral("/y"));
            const bool peaks = qstrcmp(kind, "Peaks") == 0;
            QCOMPARE(ci.Get(path + QStringLiteral("/PlotLine/hide")).toBool(), peaks);
            QCOMPARE(ci.Get(path + QStringLiteral("/marker")).toString() == QLatin1String("none"), !peaks);
            QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
            pane->select(name);
        }
        QCOMPARE(doc.variableValue(QStringLiteral("peaks1/n"))->number, 2.);
        QCOMPARE(doc.variableValue(QStringLiteral("integral1/area"))->number, 10.);
        const auto page = feusz::render::renderPage(doc, *feusz::render::pages(doc).front());
        QVERIFY2(page.warnings.isEmpty(), qPrintable(page.warnings.join(QLatin1Char('|'))));
        doc.setModified(false);
    }

    // several peaks fitted: from the plot chosen, with values to start from
    // found or given, and each drawn
    void peakFitsShown() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1300, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        QVariantList t, v;
        for (int i = 0; i <= 60; ++i) {
            const auto peak = [&](double at, double h, double width) {
                const double u = (i - at) / width;
                return h * std::exp(-4 * std::log(2.) * u * u);
            };
            t << i;
            v << 1 + peak(20, 5, 6) + peak(35, 3, 8) + 0.01 * std::sin(12.9898 * i * i);
        }
        ci.SetData(QStringLiteral("t"), t);
        ci.SetData(QStringLiteral("v"), v);
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("points")},
                                      {QStringLiteral("xData"), QStringLiteral("t")},
                                      {QStringLiteral("yData"), QStringLiteral("v")}});
        w.selectWidget(QStringLiteral("/page1/graph1/points"), QStringLiteral("new"));
        auto* menu = w.findChild<QAction*>(QStringLiteral("NewFit"))->menu();
        QVERIFY(menu);
        emit menu->aboutToShow();
        auto* make = menu->findChild<QAction*>(QStringLiteral("NewOperationFit peaks"));
        QVERIFY(make && menu->findChild<QAction*>(QStringLiteral("NewOperationFit")));
        w.setMode(MainWindow::Mode::Analysis);
        make->trigger();
        auto* pane = w.analysisPane();
        const QString name = pane->current();
        QCOMPARE(name, QStringLiteral("fitpeaks1"));
        const auto setting = [&](const char* key) {
            return doc.analysis(name)->settings.value(QLatin1String(key));
        };
        QCOMPARE(setting("y").toString(), QStringLiteral("v"));
        QCOMPARE(setting("peaks").toInt(), 2);
        // where they start is found, unless it is given
        auto* params = pane->findChild<QTableWidget*>(QStringLiteral("AnalysisParams"));
        QCOMPARE(params->rowCount(), 7);
        QCOMPARE(params->item(0, 0)->text(), QStringLiteral("x1"));
        QCOMPARE(params->item(6, 0)->text(), QStringLiteral("b0"));
        QCOMPARE(params->item(0, 1)->text(), QStringLiteral("Auto"));
        params->item(0, 1)->setText(QStringLiteral("19"));
        QCOMPARE(setting("start").toMap(), (QVariantMap{{QStringLiteral("x1"), 19.}}));
        params->item(0, 1)->setText(QString());
        QCOMPARE(setting("start").toMap(), QVariantMap());
        QCOMPARE(params->item(0, 1)->text(), QStringLiteral("Auto"));
        // (to be fixed it needs one)
        params->item(2, 2)->setCheckState(Qt::Checked);
        QVERIFY(setting("fixed").toList().isEmpty());
        QCOMPARE(params->item(2, 2)->checkState(), Qt::Unchecked);

        w.findChild<QAction*>(QStringLiteral("AnalysisRun"))->trigger();
        QTRY_VERIFY(doc.analysisResult(name)->ok);
        QVERIFY(std::abs(doc.variableValue(name + QStringLiteral("/x2"))->number - 35) < 0.05);
        QTRY_VERIFY(params->item(3, 5)->text().startsWith(QStringLiteral("35")) ||
                    params->item(3, 5)->text().startsWith(QStringLiteral("34.9")));
        QVERIFY(!pane->preview().isNull());
        QCOMPARE(pane->curve(), name + QStringLiteral("/model"));
        auto* each = w.findChild<QAction*>(QStringLiteral("AnalysisPeaks"));
        QTRY_VERIFY(each->isVisible());
        // (and in sight, with all the others)
        auto* bar = w.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
        QVERIFY(bar->sizeHint().width() <= w.width());
        QTRY_VERIFY(bar->widgetForAction(each)->isVisible());
        each->trigger();
        QCOMPARE(ci.Get(QStringLiteral("/page1/graph1/function1/function")).toString(),
                 QStringLiteral("fitpeaks1.peak1(x) + fitpeaks1.baseline(x)"));
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph1/function2")));
        doc.undo(); // (in one step)
        QVERIFY(!doc.findWidget(QStringLiteral("/page1/graph1/function1")));
        doc.redo();
        pane->select(name);
        w.findChild<QAction*>(QStringLiteral("AnalysisPlot"))->trigger();
        QCOMPARE(ci.Get(QStringLiteral("/page1/graph1/function3/function")).toString(),
                 QStringLiteral("fitpeaks1.model"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/graph1/function3/steps")).toInt(), 500);
        const auto page = feusz::render::renderPage(doc, *feusz::render::pages(doc).front());
        QVERIFY2(page.warnings.isEmpty(), qPrintable(page.warnings.join(QLatin1Char('|'))));
        // other operations have no peaks to draw
        pane->addOperation(QStringLiteral("Fit"), {});
        QTRY_VERIFY(!each->isVisible());
        doc.setModified(false);
#endif
    }

    void functionsMode() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("old(x)"),
                     QStringLiteral("x**2"), QStringLiteral("append"));
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("any(*x)"), QStringLiteral("1"),
                     QStringLiteral("append"));
        w.findChild<QAction*>(QStringLiteral("ViewModeFunctions"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Functions);
        auto* pane = w.functionsPane();
        QCOMPARE(pane->names(), (QStringList{QStringLiteral("old"), QStringLiteral("any")}));
        const auto line = [&](const char* n) { return pane->findChild<QLineEdit*>(QLatin1String(n)); };
        const auto type = [&](QLineEdit* e, const QString& text) {
            e->setFocus();
            e->selectAll();
            QTest::keyClicks(e, text);
            QTest::keyClick(e, Qt::Key_Return);
        };
        auto* params = pane->findChild<QTableWidget*>(QStringLiteral("FunctionParams"));
        auto* domain = pane->findChild<QTableWidget*>(QStringLiteral("FunctionDomain"));
        auto* kind = pane->findChild<QComboBox*>(QStringLiteral("FunctionKind"));
        const auto choose = [&](const QString& text) {
            kind->setCurrentIndex(kind->findText(text));
            emit kind->activated(kind->currentIndex());
        };
        // the names in the expression are its parameters
        pane->addNew();
        QCOMPARE(pane->current(), QStringLiteral("f"));
        type(line("FunctionExpr1"), QStringLiteral("a*exp(-x/tau)"));
        QCOMPARE(params->rowCount(), 2);
        QCOMPARE(params->item(1, 0)->text(), QStringLiteral("tau"));
        params->item(1, 1)->setText(QStringLiteral("2.5"));
        QCOMPARE(doc.function(QStringLiteral("f"))->params.at(QStringLiteral("tau")),
                 QStringLiteral("2.5"));
        type(line("FunctionExpr1"), QStringLiteral("b + x/tau"));
        QCOMPARE(params->item(0, 0)->text(), QStringLiteral("b"));
        QCOMPARE(params->item(1, 1)->text(), QStringLiteral("2.5"));
        QCOMPARE(params->rowCount(), 2);
        domain->item(0, 1)->setText(QStringLiteral("-3"));
        QCOMPARE(doc.function(QStringLiteral("f"))->domain.at(QStringLiteral("x")).min,
                 QStringLiteral("-3"));
        type(line("FunctionFormat"), QStringLiteral("y = {b}"));
        // drawn; and told if it cannot be
        QVERIFY(!pane->preview().isNull());
        QVERIFY2(pane->problem().isEmpty(), qPrintable(pane->problem()));
        type(line("FunctionExpr1"), QStringLiteral("b + x/tau*("));
        pane->preview();
        QVERIFY(!pane->problem().isEmpty());
        doc.undo();
        pane->preview();
        QVERIFY(pane->problem().isEmpty());
        // plotted in a new graph, in one step, and its equation written there
        while (!doc.root()->children().empty())
            ci.Remove(doc.root()->children().front()->path());
        w.findChild<QAction*>(QStringLiteral("FunctionPlot"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Functions); // (the page is beside it)
        const feusz::Widget* plotted = doc.findWidget(QStringLiteral("/page1/graph1/function1"));
        QVERIFY(plotted);
        QCOMPARE(plotted->settings().setting(QStringLiteral("function"))->value().toString(),
                 QStringLiteral("f"));
        w.showEquation(QStringLiteral("f"));
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph1/label1")));
        doc.undo();
        doc.undo();
        QVERIFY(doc.root()->children().empty());
        doc.redo();
        // the other kinds
        w.showPart(QStringLiteral("f"));
        QCOMPARE(w.mode(), MainWindow::Mode::Functions);
        choose(QStringLiteral("x(y)"));
        QCOMPARE(line("FunctionExpr1")->text(), QStringLiteral("b + y/tau"));
        QCOMPARE(domain->item(0, 1)->text(), QStringLiteral("-3"));
        choose(QStringLiteral("(x, y, z)(u, v)"));
        QCOMPARE(doc.function(QStringLiteral("f"))->exprs.size(), 3);
        QVERIFY(line("FunctionExpr3")->isVisible());
        QVERIFY(!pane->preview().isNull());
        QVERIFY2(pane->problem().isEmpty(), qPrintable(pane->problem()));
        w.plotFunction(QStringLiteral("f"));
        QVERIFY(doc.findWidget(QStringLiteral("/page1/scene3d1/graph3d1/function3d1")));
        w.showPart(QStringLiteral("f"));
        for (const char* k : {"z(x, y)", "F(x, y) = 0", "(x, y)(t)", "(x, y, z)(t)", "y(x)"}) {
            choose(QLatin1String(k));
            QCOMPARE(kind->currentText(), QLatin1String(k));
            QVERIFY2(!pane->preview().isNull() && pane->problem().isEmpty(),
                     qPrintable(QLatin1String(k) + pane->problem()));
        }
        // refused, and the fields as they were
        type(line("FunctionOver"), QStringLiteral("x, x"));
        QVERIFY(pane->problem().contains(QLatin1String("twice")));
        QCOMPARE(line("FunctionOver")->text(), QStringLiteral("x"));
        // an old one stays one while it can
        QVERIFY(pane->select(QStringLiteral("old")));
        QVERIFY(!pane->preview().isNull());
        type(line("FunctionExpr1"), QStringLiteral("x**3"));
        QVERIFY(!doc.function(QStringLiteral("old")));
        QCOMPARE(doc.customs(feusz::CustomKind::Definition).at(0).second.toString(),
                 QStringLiteral("x**3"));
        type(line("FunctionExpr1"), QStringLiteral("c*x**3"));
        QVERIFY(doc.function(QStringLiteral("old")));

        // an expression in a plot made a function, and a value put in a label
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("p")}});
        ci.To(QStringLiteral("/p"));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}});
        ci.To(QStringLiteral("g"));
        ci.Add(QStringLiteral("function"), {{QStringLiteral("name"), QStringLiteral("c")},
                                            {QStringLiteral("variable"), QStringLiteral("t")},
                                            {QStringLiteral("function"),
                                             QStringLiteral("cos(t), maximum(t, 0)")}});
        ci.Add(QStringLiteral("label"), {{QStringLiteral("name"), QStringLiteral("l")},
                                         {QStringLiteral("label"), QStringLiteral("Fit:")}});
        auto* props = w.findChild<PropertyEditor*>(QStringLiteral("PropertyEditor"));
        if (!props)
            props = w.findChildren<PropertyEditor*>().value(0);
        std::unique_ptr<QMenu> menu(props->settingMenu(QStringLiteral("/p/g/c/function")));
        auto* reg = menu->findChild<QAction*>(QStringLiteral("RegisterFunction"));
        QVERIFY(reg);
        reg->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Functions);
        QCOMPARE(pane->current(), QStringLiteral("f2"));
        QCOMPARE(doc.function(QStringLiteral("f2"))->exprs,
                 (QStringList{QStringLiteral("cos(t)"), QStringLiteral("maximum(t, 0)")}));
        const auto setting = [&](const char* path) {
            return doc.resolveSetting(nullptr, QLatin1String(path))->value().toString();
        };
        QCOMPARE(setting("/p/g/c/function"), QStringLiteral("f2"));
        menu.reset(props->settingMenu(QStringLiteral("/p/g/c/function")));
        QVERIFY(menu->findChild<QAction*>(QStringLiteral("EditFunction")));
        doc.undo();
        QCOMPARE(setting("/p/g/c/function"), QStringLiteral("cos(t), maximum(t, 0)"));
        props->setWidgetPath(QStringLiteral("/p/g/l"));
        menu.reset(props->settingMenu(QStringLiteral("/p/g/l/label")));
        auto* values = menu->findChild<QMenu*>(QStringLiteral("InsertValueMenu"));
        QVERIFY(values);
        for (QAction* a : values->actions())
            if (a->data().toString() == QLatin1String("EQ(f)"))
                a->trigger();
        QTRY_COMPARE(setting("/p/g/l/label"), QStringLiteral("Fit: %{{ EQ(f) }}%"));
        doc.setModified(false);
#endif
    }

    void dataMode() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.document()->applyOperation(feusz::OperationDatasetsSet::one(
            QStringLiteral("a"), std::make_shared<feusz::Dataset1D>(feusz::Column{1.0, 2.0})));
        auto dock = [&](const char* n) {
            return w.findChild<QDockWidget*>(QLatin1String(n), Qt::FindDirectChildrenOnly);
        };
        auto* modes = w.findChild<QStackedWidget*>(QStringLiteral("Modes"));
        QVERIFY(!w.dataMode());
        QVERIFY(dock("EditingDock")->isVisible());
        // (no Dataset pane: under the Data pane in both modes, where the
        // selected datasets are used and the buttons to add them)
        QVERIFY(!dock("DatasetDock"));
        auto* panel = dock("DataDock")->findChild<QWidget*>(QStringLiteral("DatasetPanel"));
        QVERIFY(panel && panel->isVisible());
        QVERIFY(panel->findChild<QListWidget*>(QStringLiteral("UsageList")));
        for (const char* b : {"DuplicateButton", "NewButton", "CreateButton", "ImportButton"})
            QVERIFY2(panel->findChild<QPushButton*>(QLatin1String(b)), b);
        for (const char* b : {"DeleteButton", "UnlinkButton", "EditButton"})
            QVERIFY2(!w.findChild<QPushButton*>(QLatin1String(b)), b);
        dock("FormattingDock")->hide(); // (hidden by the user)
        auto* data = w.findChild<QAction*>(QStringLiteral("DataEdit"));
        data->trigger();
        QVERIFY(w.dataMode());
        QCOMPARE(modes->currentWidget(), static_cast<QWidget*>(w.dataEditor()));
        QVERIFY(w.findChild<QAction*>(QStringLiteral("ModeData"))->isChecked());
        for (const char* n : {"EditingDock", "PropertiesDock", "FormattingDock"})
            QVERIFY2(!dock(n)->isVisible(), n);
        const auto onBar = [&](const char* n) {
            return w.findChild<QToolBar*>(QStringLiteral("MainToolbar"))
                ->actions()
                .contains(w.findChild<QAction*>(QLatin1String(n)));
        };
        QVERIFY(!onBar("InsertPlotMenu"));
        QVERIFY(onBar("BarImport"));
        QVERIFY(dock("DataDock")->isVisible());
        // (the lists of all the modes at the left)
        QCOMPARE(w.dockWidgetArea(dock("DataDock")), Qt::LeftDockWidgetArea);
        // (something to look at)
        QCOMPARE(w.dataEditor()->shownDatasets(), QStringList{QStringLiteral("a")});
        QVERIFY(panel->isVisible());
        // the Data pane chooses
        auto* browser = dock("DataDock")->findChild<DataBrowser*>();
        browser->select({QStringLiteral("a")});
        QVERIFY(w.dataEditor()->table()->model());
        QCOMPARE(w.dataEditor()->table()->model()->rowCount(), 3);
        // the table's keys, not the widgets' (off in this mode)
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        QVERIFY(!w.findChild<QAction*>(QStringLiteral("EditDuplicate"))->isEnabled());
        QAbstractItemView* table = w.dataEditor()->table();
        table->setFocus();
        table->setCurrentIndex(table->model()->index(1, 0));
        table->selectionModel()->select(table->currentIndex(), QItemSelectionModel::ClearAndSelect);
        QApplication::clipboard()->clear();
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("2.0\n"));
        // (E10) Ctrl+D fills down here, where it duplicates widgets
        // in the Plot mode
        const auto widgets = w.document()->root()->children().size();
        QTest::keyClick(table, Qt::Key_D, Qt::ControlModifier);
        // (QTest leaves Ctrl down after a shortcut that changes the document)
        QTest::keyRelease(table, Qt::Key_Control);
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*w.document()->dataset(QStringLiteral("a")))
                     .data(),
                 (feusz::Column{1.0, 1.0}));
        QCOMPARE(w.document()->root()->children().size(), widgets);
        w.document()->undo();
        // (§8.3) a table pasted in the Data pane: a draft of new datasets
        QApplication::clipboard()->setText(QStringLiteral("5\n6\n"));
        browser->view()->setFocus();
        QTest::keyClick(browser->view(), Qt::Key_V, Qt::ControlModifier);
        QTest::keyRelease(browser->view(), Qt::Key_Control);
        QVERIFY(w.dataEditor()->pasteDraft()->isVisible());
        w.dataEditor()
            ->pasteDraft()
            ->findChild<QPushButton*>(QStringLiteral("PasteCancel"))
            ->click();
        table->setFocus();
        // (§6.3) the selection's statistics in the status bar
        auto* summaryLabel = w.findChild<QLabel*>(QStringLiteral("SelectionSummary"));
        table->selectionModel()->select(
            QItemSelection(table->model()->index(0, 0), table->model()->index(1, 0)),
            QItemSelectionModel::ClearAndSelect);
        QVERIFY(summaryLabel->isVisible());
        QVERIFY(summaryLabel->text().startsWith(QStringLiteral("Sum: 3")));
        // back with the bar's Plot button
        w.findChild<QAction*>(QStringLiteral("ModePlot"))->trigger();
        QVERIFY(!w.dataMode());
        QCOMPARE(modes->currentWidget()->objectName(), QStringLiteral("PagePane"));
        QCOMPARE(w.dockWidgetArea(dock("DataDock")), Qt::RightDockWidgetArea);
        QVERIFY(dock("EditingDock")->isVisible());
        QVERIFY(!dock("FormattingDock")->isVisible()); // (as the user left it)
        QVERIFY(!summaryLabel->isVisible());
        QVERIFY(onBar("InsertPlotMenu"));
        QVERIFY(panel->isVisible());
        // a double click in the Data pane shows the values
        auto* tree = browser->findChild<QTreeWidget*>();
        QTreeWidgetItem* item = tree->findItems(QStringLiteral("a"), Qt::MatchRecursive)[0];
        emit tree->itemDoubleClicked(item, 0);
        QVERIFY(w.dataMode());
        // a new document keeps the mode
        answerNextBox(QMessageBox::Discard);
        w.findChild<QAction*>(QStringLiteral("FileNew.graph"))->trigger();
        QVERIFY(w.dataMode());
        QVERIFY(!w.findChild<QDockWidget*>(QStringLiteral("EditingDock"))->isVisible());
        QVERIFY(w.findChild<QWidget*>(QStringLiteral("DatasetPanel"))->isVisible());
        w.setDataMode(false);
        QVERIFY(w.findChild<QDockWidget*>(QStringLiteral("EditingDock"))->isVisible());
    }

    // (knowledge.md §3.1) one toolbar of one height, with each mode's
    // commands; Ctrl+E there and back; the Data pane out of the way
    void modeBars() {
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* bar = w.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
        auto* modes = w.findChild<QToolBar*>(QStringLiteral("ModeToolbar"));
        auto* dock = w.findChild<QDockWidget*>(QStringLiteral("DataDock"));
        const auto action = [&](const char* n) { return w.findChild<QAction*>(QLatin1String(n)); };
        const auto on = [&](const char* n) { return bar->actions().contains(action(n)); };
        const int height = bar->height();
        const std::pair<MainWindow::Mode, const char*> own[] = {
            {MainWindow::Mode::Plot, "InsertXY"},
            {MainWindow::Mode::Data, "DataPlot"},
            {MainWindow::Mode::Variables, "VariableLabel"},
            {MainWindow::Mode::Functions, "FunctionPlot"},
            {MainWindow::Mode::Analysis, "AnalysisRun"}};
        for (const auto& [mode, command] : own) {
            w.setMode(mode);
            QCoreApplication::processEvents();
            QCOMPARE(bar->height(), height);
            for (const auto& [other, name] : own)
                QCOMPARE(on(name), other == mode);
            for (const char* n : {"BarNew", "FileOpen", "FileSave", "BarUndo", "BarRedo", "BarExport"})
                QVERIFY2(on(n), n);
            // (every button in sight, none behind the bar's arrow)
            for (QAction* a : bar->actions())
                if (a->isVisible()) // (else it is not for what is chosen)
                    QVERIFY2(bar->widgetForAction(a)->isVisible(), qPrintable(a->text()));
            QCOMPARE(dock->isVisible(),
                     mode == MainWindow::Mode::Plot || mode == MainWindow::Mode::Data);
            QCOMPARE(w.findChild<QLabel*>(QStringLiteral("AxisValuesLabel"))->isVisible(),
                     mode == MainWindow::Mode::Plot);
        }
        // (named)
        for (QAction* a : modes->actions())
            if (auto* b = qobject_cast<QToolButton*>(modes->widgetForAction(a)))
                QCOMPARE(b->toolButtonStyle(), Qt::ToolButtonTextUnderIcon);
        // the Data pane shown in a mode stays with it
        dock->show();
        w.setMode(MainWindow::Mode::Variables);
        QVERIFY(!dock->isVisible());
        w.setMode(MainWindow::Mode::Analysis);
        QVERIFY(dock->isVisible());
        // Ctrl+E: the Plot mode and the last other one
        QAction* back = action("ViewModeSwitch");
        QCOMPARE(back->shortcut(), QKeySequence(QStringLiteral("Ctrl+E")));
        back->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        back->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        w.setMode(MainWindow::Mode::Plot);
        // narrow: icons only, none lost
        w.resize(900, 700);
        QCoreApplication::processEvents();
        QCOMPARE(bar->toolButtonStyle(), Qt::ToolButtonIconOnly);
        QCOMPARE(bar->height(), height);
        w.resize(1366, 768);
        // what can be added where the selection is
        const auto offered = [&](const char* n) {
            QStringList out;
            emit action(n)->menu()->aboutToShow();
            for (const QAction* a : action(n)->menu()->actions())
                if (a->isEnabled() && !a->isSeparator())
                    out << a->data().toString();
            return out;
        };
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        QVERIFY(offered("InsertPlotMenu").isEmpty());
        QCOMPARE(action("InsertPlotMenu")->menu()->actions().size(), 1); // (why)
        QVERIFY(!action("InsertXY")->isEnabled());
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        QVERIFY(offered("InsertPlotMenu").contains(QStringLiteral("implicit")));
        QVERIFY(!offered("InsertPlotMenu").contains(QStringLiteral("function3d")));
        QVERIFY(!offered("InsertGraphMenu").contains(QStringLiteral("binding")));
        action("InsertXY")->trigger();
        QCOMPARE(w.selectedWidgetPath(), QStringLiteral("/page1/graph1/xy1"));
        // undone by its button; what is typed first, as the key does
        QMenu* steps = action("BarUndo")->menu();
        emit steps->aboutToShow();
        QVERIFY(steps->actions().size() >= 2);
        action("BarUndo")->trigger();
        QVERIFY(!w.document()->findWidget(QStringLiteral("/page1/graph1/xy1")));
        action("BarRedo")->trigger();
        QVERIFY(w.document()->findWidget(QStringLiteral("/page1/graph1/xy1")));
        auto* filter = w.findChild<QLineEdit*>(QStringLiteral("DatasetFilter"));
        filter->setFocus();
        QTest::keyClicks(filter, QStringLiteral("abc"));
        action("BarUndo")->trigger();
        QVERIFY(filter->text() != QLatin1String("abc"));
        QVERIFY(w.document()->findWidget(QStringLiteral("/page1/graph1/xy1")));
        filter->clear();
        w.document()->setModified(false);
    }

    // (trial feedback) what can be added, from the large to the small; each
    // with an icon of its own; the keys told on hover; the mouse's own
    // Back and Forward buttons
    void barOrderAndIcons() {
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* bar = w.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
        const auto action = [&](const char* n) { return w.findChild<QAction*>(QLatin1String(n)); };
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        qsizetype last = -1;
        for (const char* n : {"BarClickModes", "InsertPage", "InsertGraphMenu", "InsertAxisMenu",
                              "InsertXY", "InsertPlotMenu", "InsertNoteMenu", "InsertShapeMenu",
                              "InsertPictureMenu", "BarArrange"}) {
            const qsizetype at = bar->actions().indexOf(action(n));
            QVERIFY2(at > last, n);
            last = at;
        }
        const auto shown = [&](const char* n) {
            QStringList out;
            emit action(n)->menu()->aboutToShow();
            for (const QAction* a : action(n)->menu()->actions())
                if (!a->isSeparator())
                    out << (a->isEnabled() ? a->data().toString() : a->text());
            return out;
        };
        QCOMPARE(shown("InsertGraphMenu"),
                 QStringList({QStringLiteral("2D"), QStringLiteral("graph"), QStringLiteral("polar"),
                              QStringLiteral("ternary"), QStringLiteral("grid"),
                              QStringLiteral("3D"), QStringLiteral("scene3d")}));
        QCOMPARE(shown("InsertNoteMenu"),
                 QStringList({QStringLiteral("label"), QStringLiteral("key"),
                              QStringLiteral("colorbar")}));
        QCOMPARE(shown("InsertPictureMenu"),
                 QStringList({QStringLiteral("imagefile"), QStringLiteral("svgfile")}));
        const auto pages = w.document()->root()->children().size();
        action("InsertPage")->trigger();
        QCOMPARE(w.document()->root()->children().size(), pages + 1);
        w.document()->undo();

        // no icon missing, none of two things
        const auto picture = [](const QIcon& i) { return i.pixmap(32, 32).toImage(); };
        std::map<QString, QImage> seen;
        const auto own = [&](const QString& what, const QIcon& i) {
            if (i.isNull())
                return what + QStringLiteral(" has none");
            const QImage image = picture(i);
            for (const auto& [other, it] : seen)
                if (it == image)
                    return what + QStringLiteral(" has that of ") + other;
            seen[what] = image;
            return QString();
        };
        int types = 0;
        for (const QAction* a : w.findChildren<QAction*>())
            if (const QString type = a->data().toString();
                !type.isEmpty() && a->text() == QStringLiteral("Add ") + type) {
                ++types;
                QCOMPARE(own(type, a->icon()), QString());
            }
        QVERIFY2(types > 30, qPrintable(QString::number(types)));
        for (const auto mode : {MainWindow::Mode::Plot, MainWindow::Mode::Data,
                                MainWindow::Mode::Variables, MainWindow::Mode::Functions,
                                MainWindow::Mode::Analysis}) {
            seen.clear();
            w.setMode(mode);
            for (const QAction* a : bar->actions())
                if (!a->isSeparator() && !qobject_cast<const QWidgetAction*>(a))
                    QCOMPARE(own(a->objectName(), a->icon()), QString());
        }

        // the key of a command, as it is now
        w.setMode(MainWindow::Mode::Plot);
        const auto key = [&](const char* n) {
            return QStringLiteral("(%1)").arg(
                action(n)->shortcut().toString(QKeySequence::NativeText));
        };
        QVERIFY(action("ViewBack")->statusTip().endsWith(key("ViewBack")));
        QVERIFY(action("FileSave")->statusTip().endsWith(key("FileSave")));
        QVERIFY(action("BarNew")->statusTip().endsWith(key("FileNew.graph")));
        QVERIFY(action("ModeData")->statusTip().endsWith(key("ViewModeData")));
        const QKeySequence was = action("ViewBack")->shortcut();
        action("ViewBack")->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+9")));
        QVERIFY(action("ViewBack")->statusTip().endsWith(QStringLiteral("9)")));
        QCOMPARE(action("ViewBack")->statusTip().count(QLatin1Char('(')), 2); // (its own, one key)
        action("ViewBack")->setShortcut(was);

        // the mouse: anywhere in the window
        w.setMode(MainWindow::Mode::Data);
        QTest::mouseClick(w.dataEditor(), Qt::BackButton);
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        QTest::mouseClick(w.findChild<PageView*>(), Qt::ForwardButton);
        QCOMPARE(w.mode(), MainWindow::Mode::Data);
        QTest::mouseClick(bar, Qt::BackButton);
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        w.document()->setModified(false);
    }

    // (trial feedback) what a click on the page does: one of three, left
    // with Esc
    void clickModeButtons() {
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* frame = w.findChild<QWidget*>(QStringLiteral("ClickModes"));
        QVERIFY(frame->isVisible());
        const QList<QToolButton*> buttons = frame->findChildren<QToolButton*>();
        QCOMPARE(buttons.size(), 3);
        const auto down = [&] {
            QList<int> out;
            for (int i = 0; i < 3; ++i)
                if (buttons[i]->isChecked())
                    out << i;
            return out;
        };
        QCOMPARE(down(), QList<int>{0});
        buttons[1]->click();
        QCOMPARE(down(), QList<int>{1});
        buttons[2]->click(); // (zooms at once, without a menu)
        QCOMPARE(down(), QList<int>{2});
        QVERIFY(w.findChild<QAction*>(QStringLiteral("ViewGraphZoom"))->isChecked());
        buttons[2]->click();
        QCOMPARE(down(), QList<int>{2});
        // another tool for the axes: named, and used by the next click
        w.findChild<QAction*>(QStringLiteral("ViewGraphReset"))->trigger();
        QCOMPARE(down(), QList<int>{2});
        QCOMPARE(buttons[2]->text(), QStringLiteral("Reset axes"));
        QTest::keyClick(w.findChild<PageView*>(), Qt::Key_Escape);
        QCOMPARE(down(), QList<int>{0});
        buttons[2]->click();
        QVERIFY(w.findChild<QAction*>(QStringLiteral("ViewGraphReset"))->isChecked());
        w.document()->setModified(false);
    }

    // (trial feedback) with a grey accent colour, as Windows may give it,
    // the main buttons looked as if they could not be pressed
    void mainButtonColour() {
        const QPalette was = QApplication::palette();
        const auto restore = qScopeGuard([&] { QApplication::setPalette(was); });
        QPalette grey = was;
        grey.setColor(QPalette::Highlight, QColor(0x50, 0x67, 0x73));
        QApplication::setPalette(grey);
        QVERIFY(feusz::app::accentColor().hsvSaturationF() > 0.5f);
        // (Windows' colour of what is disabled is black, let through: its
        // icons were as black as the others)
        QPalette faint = grey;
        faint.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0, 0, 0, 90));
        QApplication::setPalette(faint);
        const QImage off = feusz::app::icon(QStringLiteral("feusz-add"))
                               .pixmap(QSize(48, 48), QIcon::Disabled).toImage();
        QCOMPARE_LE(off.pixelColor(off.width() / 2, off.height() / 2).alpha(), 100);
        QApplication::setPalette(grey);
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("y"), QVariantList{1.0, 2.0});
        w.setMode(MainWindow::Mode::Data);
        QAction* plot = w.findChild<QAction*>(QStringLiteral("DataPlot"));
        QVERIFY(plot->isEnabled());
        QTRY_VERIFY(w.findChild<QToolBar*>(QStringLiteral("MainToolbar"))->widgetForAction(plot)->isVisible());
        const QImage image = w.findChild<QToolBar*>(QStringLiteral("MainToolbar"))
                                 ->widgetForAction(plot)->grab().toImage();
        QVERIFY(image.pixelColor(4, image.height() / 2).hsvSaturationF() > 0.5f);
        // (its icon as its text: light on it)
        bool light = false;
        for (int x = 4; x < 30; ++x)
            for (int y = 4; y < image.height() - 4; ++y)
                light = light || image.pixelColor(x, y).lightnessF() > 0.9f;
        QVERIFY(light);
        w.document()->setModified(false);
    }

    // (trial feedback) the functions of the Functions mode chosen from a
    // list, with what else the widget needs
    void functionPicker() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        const QString x = QStringLiteral("x"), y = QStringLiteral("y");
        ci.SetFunction(QStringLiteral("line"), QStringLiteral("2*x"), {x});
        ci.SetFunction(QStringLiteral("side"), QStringLiteral("y**2"), {y});
        ci.SetFunction(QStringLiteral("my/circle"), QStringLiteral("x**2 + y**2 - 4"), QStringList{x, y}, {}, {},
                       true);
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("function"), {{QStringLiteral("name"), QStringLiteral("f")}});
        ci.Add(QStringLiteral("implicit"), {{QStringLiteral("name"), QStringLiteral("i")}});
        auto* dock = w.findChild<QDockWidget*>(QStringLiteral("PropertiesDock"));
        const auto picker = [&] {
            return dock->findChild<QComboBox*>(QStringLiteral("FunctionPicker"));
        };
        const auto names = [&] {
            QStringList out;
            for (int i = 0; i < picker()->count(); ++i)
                out << picker()->itemText(i);
            return out;
        };
        const auto value = [&](const char* path) {
            return doc.findSetting(QLatin1String(path))->value().toString();
        };
        w.selectWidget(QStringLiteral("/page1/graph1/f"), QStringLiteral("new"));
        QTRY_VERIFY(picker());
        QCOMPARE(names(), QStringList({QStringLiteral("line"), QStringLiteral("side")}));
        QCOMPARE(picker()->currentText(), QStringLiteral("x")); // (the expression it had)
        emit picker()->activated(1);
        QTRY_COMPARE(value("/page1/graph1/f/function"), QStringLiteral("side"));
        QCOMPARE(value("/page1/graph1/f/variable"), y);
        doc.undo(); // (one step)
        QCOMPARE(value("/page1/graph1/f/function"), x);
        QCOMPARE(value("/page1/graph1/f/variable"), x);
        // typed as before
        QTRY_VERIFY(picker() && picker()->currentText() == x);
        picker()->lineEdit()->selectAll();
        QTest::keyClicks(picker()->lineEdit(), QStringLiteral("line(x) + 1"));
        QTest::keyClick(picker()->lineEdit(), Qt::Key_Return);
        QTRY_COMPARE(value("/page1/graph1/f/function"), QStringLiteral("line(x) + 1"));
        w.selectWidget(QStringLiteral("/page1/graph1/i"), QStringLiteral("new"));
        QTRY_VERIFY(picker() && names() == QStringList{QStringLiteral("my.circle")});
        emit picker()->activated(0);
        QTRY_COMPARE(value("/page1/graph1/i/function"), QStringLiteral("my.circle"));
        doc.setModified(false);
    }

    // (trial feedback) the preview of a function: first, and to one scale
    void functionPreviewScales() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        const QString x = QStringLiteral("x"), y = QStringLiteral("y"), t = QStringLiteral("t");
        ci.SetFunction(QStringLiteral("circle"), QStringLiteral("x**2 + y**2 - 9"), QStringList{x, y}, {}, {},
                       true);
        ci.SetFunction(QStringLiteral("ring"),
                       QStringList{QStringLiteral("2*cos(2*pi*t)"), QStringLiteral("2*sin(2*pi*t)")},
                       {t});
        ci.SetFunction(QStringLiteral("line"), QStringLiteral("x + 1000"), {x});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("implicit"), {{QStringLiteral("function"), QStringLiteral("circle")}});
        auto* pane = w.functionsPane();
        // the size of what is drawn inside the frame of the graph
        const auto drawn = [&] {
            const QImage& i = pane->preview();
            QRect out;
            const QRect in = i.rect().adjusted(i.width() / 5, i.height() / 40, -i.width() / 40,
                                               -i.height() / 5);
            for (int py = in.top(); py <= in.bottom(); ++py)
                for (int px = in.left(); px <= in.right(); ++px)
                    if (i.pixelColor(px, py).lightnessF() < 0.6f)
                        out |= QRect(px, py, 1, 1);
            return out;
        };
        w.showPart(QStringLiteral("circle"));
        QVERIFY(!pane->showsPage()); // (used on the page all the same)
        auto* equal = pane->findChild<QToolButton*>(QStringLiteral("PreviewEqual"));
        QTRY_VERIFY(equal->isVisible());
        QVERIFY(equal->isChecked());
        for (const char* n : {"circle", "ring"}) {
            QVERIFY(pane->select(QLatin1String(n)));
            QCoreApplication::processEvents();
            equal->setChecked(true);
            const double ratio = pane->previewScales();
            QVERIFY2(std::abs(ratio - 1) < 0.02, qPrintable(QString::number(ratio)));
            equal->setChecked(false);
            QVERIFY(std::abs(pane->previewScales() - 1) > 0.05);
            equal->setChecked(true);
        }
        // a line far from y = 0 is in sight
        QVERIFY(pane->select(QStringLiteral("line")));
        QVERIFY(std::abs(pane->previewScales() - 1) < 0.02);
        QVERIFY(!drawn().isEmpty());
        doc.setModified(false);
#endif
    }

    // (trial feedback) operations made with the bar's buttons; a histogram
    // seen and drawn
    void histogramDrawn() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("d"), QVariantList{1.0, 2.0, 2.0, 3.0, 3.0, 3.0, 4.0, 4.0, 8.0});
        w.setMode(MainWindow::Mode::Analysis);
        QAction* group = w.findChild<QAction*>(QStringLiteral("NewStatistics"));
        emit group->menu()->aboutToShow();
        emit group->menu()->aboutToShow(); // (filled once)
        QCOMPARE(group->menu()->actions().size(), 2);
        QVERIFY(!group->menu()->actions()[1]->icon().isNull());
        group->menu()->actions()[1]->trigger();
        auto* pane = w.analysisPane();
        const QString name = pane->current();
        QCOMPARE(doc.analysis(name)->kind, QStringLiteral("Histogram"));
        QVariantMap settings = doc.analysis(name)->settings;
        settings[QStringLiteral("expr")] = QStringLiteral("d");
        ci.AddOperation(name, QStringLiteral("Histogram"), settings);
        QTRY_VERIFY(doc.analysisResult(name)->ok);
        QVERIFY(pane->select(name));
        QVERIFY(!pane->showsPage());
        QVERIFY(!pane->preview().isNull());
        QAction* add = w.findChild<QAction*>(QStringLiteral("AnalysisPlot"));
        QTRY_VERIFY(add->isEnabled());
        add->trigger();
        const feusz::Widget* bars = doc.findWidget(QStringLiteral("/page1/graph1/bar1"));
        QVERIFY(bars);
        QCOMPARE(bars->settings().setting(QStringLiteral("posn"))->value().toString(),
                 name + QStringLiteral("/bins"));
        QVERIFY(pane->showsPage()); // (where it went)
        // bins of several widths: not as bars, which are all as wide
        settings[QStringLiteral("edges")] = QVariantList{QStringLiteral("0"), QStringLiteral("2.5"),
                                                         QStringLiteral("9")};
        ci.AddOperation(name, QStringLiteral("Histogram"), settings);
        QCOMPARE(pane->plotted()->widget, QStringLiteral("xy"));
        // Fit from the bar: at once
        w.findChild<QAction*>(QStringLiteral("NewFit"))->trigger();
        QCOMPARE(doc.analysis(pane->current())->kind, QStringLiteral("Fit"));
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) with two graphs, functions and results go into the
    // one chosen, which is told
    void targetGraph() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"));
        ci.SetFunction(QStringLiteral("f"), QStringLiteral("a*x"), {QStringLiteral("x")},
                       {{QStringLiteral("a"), QStringLiteral("2")}});
        ci.SetVariable(QStringLiteral("k"), QStringLiteral("3"));
        w.showPart(QStringLiteral("f"));
        auto* button = w.findChild<QToolButton*>(QStringLiteral("TargetButton"));
        QTRY_VERIFY(button->isVisible());
        QVERIFY(button->text().contains(QStringLiteral("page1 / graph1")));
        emit button->menu()->aboutToShow();
        QAction* second = nullptr;
        for (QAction* a : button->menu()->actions())
            if (a->data().toString() == QLatin1String("/page1/graph2"))
                second = a;
        QVERIFY(second);
        second->trigger();
        QVERIFY(button->text().contains(QStringLiteral("page1 / graph2")));
        w.findChild<QAction*>(QStringLiteral("FunctionPlot"))->trigger();
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph2/function1")));
        w.showPart(QStringLiteral("f"));
        w.findChild<QAction*>(QStringLiteral("FunctionEquation"))->trigger();
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph2/label1")));
        w.showPart(QStringLiteral("k"));
        w.findChild<QAction*>(QStringLiteral("VariableLabel"))->trigger();
        QCOMPARE(doc.findSetting(QStringLiteral("/page1/graph2/label2/label"))->value().toString(),
                 QStringLiteral("k = %{{ k }}%"));
        // deleted: another, and told
        ci.Remove(QStringLiteral("/page1/graph2"));
        w.showPart(QStringLiteral("f"));
        QVERIFY(button->text().contains(QStringLiteral("page1 / graph1")));
        // a new page
        w.setTarget(QStringLiteral("+"));
        w.findChild<QAction*>(QStringLiteral("FunctionPlot"))->trigger();
        QVERIFY(doc.findWidget(QStringLiteral("/page2/graph1/function1")));
        // fitted: the function already given
        w.showPart(QStringLiteral("f"));
        w.findChild<QAction*>(QStringLiteral("FunctionFit"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        QCOMPARE(doc.analysis(QStringLiteral("fit1"))->settings.value(QStringLiteral("model")).toString(),
                 QStringLiteral("f"));
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) the datasets chosen plotted: which is x is asked
    void plotDataDialog() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("b"), QVariantList{3.0, 4.0});
        ci.SetData(QStringLiteral("c"), QVariantList{5.0, 6.0});
        ci.SetData2D(QStringLiteral("g"), QVariantList{QVariantList{1.0, 2.0}, QVariantList{3.0, 4.0}});
        const QStringList graphs{QStringLiteral("/page1/graph1")};
        {
            feusz::app::PlotDataDialog d(&doc, {QStringLiteral("a"), QStringLiteral("c")}, graphs,
                                         graphs[0]);
            QCOMPARE(d.x(), QStringLiteral("a"));
            QCOMPARE(d.y(), QStringList{QStringLiteral("c")});
            QCOMPARE(d.graph(), graphs[0]);
        }
        {
            feusz::app::PlotDataDialog d(&doc, {QStringLiteral("b")}, graphs, {});
            QCOMPARE(d.x(), QString()); // (against the rows)
            QCOMPARE(d.y(), QStringList{QStringLiteral("b")});
            QVERIFY(d.graph().isEmpty());
        }
        const auto steps = doc.undoDescriptions().size();
        w.plotDatasets(QStringLiteral("a"), {QStringLiteral("b"), QStringLiteral("c")}, graphs[0]);
        QCOMPARE(doc.undoDescriptions().size(), steps + 1);
        QCOMPARE(doc.findSetting(QStringLiteral("/page1/graph1/xy2/yData"))->value().toString(),
                 QStringLiteral("c"));
        QCOMPARE(w.selectedWidgets().size(), size_t(2));
        w.plotDatasets({}, {QStringLiteral("b"), QStringLiteral("g")}, {});
        QVERIFY(doc.findWidget(QStringLiteral("/page2/graph1/image1")));
        const auto r = feusz::render::renderPage(doc, *feusz::render::pages(doc)[1]);
        QVERIFY2(r.warnings.isEmpty() && r.error.isEmpty(), qPrintable(r.warnings.join(u'\n')));
        w.document()->setModified(false);
    }

    // (knowledge.md §3.1) results out of date are told in every mode, and all
    // calculated at once, each after what it uses
    void outOfDateTold() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 3, 4});
        // (b uses what c gives: the order of the names is not theirs)
        ci.AddOperation(QStringLiteral("c"), QStringLiteral("Statistics"),
                        {{QStringLiteral("data"), QStringLiteral("y")}}, QStringLiteral("manual"));
        ci.AddOperation(QStringLiteral("b"), QStringLiteral("Statistics"),
                        {{QStringLiteral("data"), QStringLiteral("y*c.mean")}},
                        QStringLiteral("manual"));
        auto* told = w.findChild<QToolButton*>(QStringLiteral("OutOfDate"));
        auto* badge = w.findChild<QLabel*>(QStringLiteral("AnalysisBadge"));
        QTRY_VERIFY(told->isVisible());
        QVERIFY(told->text().startsWith(QLatin1Char('2')));
        QVERIFY(badge->isVisible());
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        w.findChild<QAction*>(QStringLiteral("AnalysisRunAll"))->trigger();
        QVERIFY(w.outOfDateOperations().isEmpty());
        QCOMPARE(doc.variableValue(QStringLiteral("b/mean"))->number, 6.25);
        QTRY_VERIFY(!told->isVisible());
        QVERIFY(!badge->isVisible());
        ci.SetData(QStringLiteral("y"), QVariantList{2, 4, 6, 8});
        QTRY_VERIFY(told->isVisible());
        told->click();
        QCOMPARE(w.mode(), MainWindow::Mode::Analysis);
        // one that cannot be: said, and the others done
        ci.AddOperation(QStringLiteral("a"), QStringLiteral("Statistics"),
                        {{QStringLiteral("data"), QStringLiteral("nothere")}},
                        QStringLiteral("manual"));
        w.calculateAll();
        QCOMPARE(w.outOfDateOperations(), QStringList{QStringLiteral("a")});
        QCOMPARE(w.analysisPane()->current(), QStringLiteral("a"));
        QVERIFY(!w.analysisPane()->problem().isEmpty());
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) the page beside the editor of a part follows it; what
    // is added is seen there, the mode staying
    void pageBesideParts() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        doc.setTrusted(true);
        feusz::CommandInterface ci(doc);
        ci.SetFunction(QStringLiteral("f"), QStringLiteral("a*x"), {QStringLiteral("x")},
                       {{QStringLiteral("a"), QStringLiteral("2")}});
        ci.SetVariable(QStringLiteral("k"), QStringLiteral("3"));
        auto* main = w.findChild<PageView*>();
        // not on the page yet: it alone
        w.showPart(QStringLiteral("f"));
        auto* pane = w.functionsPane();
        QVERIFY(!pane->showsPage());
        // added: the mode stays, and the page shows it
        w.findChild<QAction*>(QStringLiteral("FunctionPlot"))->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Functions);
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph1/function1")));
        QVERIFY(pane->showsPage());
        QVERIFY(pane->pageView() && pane->pageView()->isVisible());
        QCOMPARE(pane->pageView()->pagePath(), QStringLiteral("/page1"));
        pane->pageView()->finishDrawing();
        const auto drawn = [](PageView* v, const char* path) {
            return feusz::render::drawnBounds(v->displayList(), QLatin1String(path));
        };
        const QRectF before = drawn(pane->pageView(), "/page1/graph1/function1");
        QVERIFY(!before.isNull());
        // it follows a change; the page behind is not drawn meanwhile, and
        // is when it is seen
        ci.Set(QStringLiteral("/page1/graph1/y/max"), 10.0);
        ci.Set(QStringLiteral("/page1/graph1/y/min"), 0.0);
        pane->pageView()->finishDrawing();
        const QRectF after = drawn(pane->pageView(), "/page1/graph1/function1");
        QVERIFY(after != before);
        QVERIFY(drawn(main, "/page1/graph1/function1") != after);
        w.setMode(MainWindow::Mode::Plot);
        main->finishDrawing();
        QCOMPARE(drawn(main, "/page1/graph1/function1"), after);
        // chosen by the user: it stays so
        w.setMode(MainWindow::Mode::Functions);
        pane->findChild<QToolButton*>(QStringLiteral("ShowPreview"))->click();
        QVERIFY(!pane->showsPage());
        QVERIFY(!pane->pageView()->isVisible());
        QVERIFY(!pane->preview().isNull());
        pane->findChild<QToolButton*>(QStringLiteral("ShowPage"))->click();
        // a click on it: that widget, in the Plot mode
        const QPointF at = pane->pageView()->viewPos(after.center());
        const QString there = pane->pageView()->widgetAtPos(at);
        QTest::mouseClick(pane->pageView(), Qt::LeftButton, {}, at.toPoint());
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        QCOMPARE(w.selectedWidgetPath(), there);
        // a part only another page shows: that one
        ci.To(QStringLiteral("/"));
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("/page2"));
        ci.Add(QStringLiteral("label"), {{QStringLiteral("label"), QStringLiteral("%{{ k }}%")}});
        w.showPart(QStringLiteral("k"));
        QCOMPARE(w.variablesPane()->pageView()->pagePath(), QStringLiteral("/page2"));
        // the page is not squeezed by many results, with the console shown
        ci.SetData(QStringLiteral("d"), QVariantList{1.0, 2.0, 4.0});
        w.addOperation(QStringLiteral("Statistics"),
                       {{QStringLiteral("data"), QStringLiteral("d")}});
        w.setMode(MainWindow::Mode::Analysis);
        w.showConsole(true);
        w.analysisPane()->setShowsPage(true);
        QTest::qWait(50);
        auto* area = w.analysisPane()->findChild<QWidget*>(QStringLiteral("PartPageArea"));
        QVERIFY2(area->height() >= 150, qPrintable(QString::number(area->height())));
        QVERIFY(area->height() >= w.analysisPane()->pageView()->height());
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) the Data mode without data says how to begin
    void dataBegin() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.setMode(MainWindow::Mode::Data);
        auto* begin = w.dataEditor()->findChild<QLabel*>(QStringLiteral("BeginHere"));
        QVERIFY(begin && begin->isVisible());
        emit begin->linkActivated(QStringLiteral("import"));
        QVERIFY(w.findChild<feusz::app::ImportDialog*>());
        w.findChild<feusz::app::ImportDialog*>()->close();
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        QVERIFY(!begin->isVisible());
        w.document()->setModified(false);
    }

    // (knowledge.md §3.1) Back and Forward: where the user was, the document as
    // it is
    void backAndForward() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        feusz::CommandInterface ci(doc);
        ci.SetVariable(QStringLiteral("k"), QStringLiteral("3"));
        ci.SetVariable(QStringLiteral("m"), QStringLiteral("4"));
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        auto* back = w.findChild<QAction*>(QStringLiteral("ViewBack"));
        auto* on = w.findChild<QAction*>(QStringLiteral("ViewForward"));
        QVERIFY(!back->isEnabled() && !on->isEnabled());
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        QVERIFY(!back->isEnabled()); // (widgets of the same page: one place)
        w.showPart(QStringLiteral("k"));
        w.showPart(QStringLiteral("m"));
        w.showPart(QStringLiteral("a"));
        QCOMPARE(w.mode(), MainWindow::Mode::Data);
        const quint64 changes = doc.changeset();
        back->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        QCOMPARE(w.variablesPane()->current(), QStringLiteral("m"));
        back->trigger();
        QCOMPARE(w.variablesPane()->current(), QStringLiteral("k"));
        back->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Plot);
        QCOMPARE(w.selectedWidgetPath(), QStringLiteral("/page1/graph1/x"));
        QVERIFY(!back->isEnabled());
        on->trigger();
        on->trigger();
        QCOMPARE(w.variablesPane()->current(), QStringLiteral("m"));
        on->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Data);
        QVERIFY(!on->isEnabled());
        QCOMPARE(doc.changeset(), changes);
        // gone since: the mode at least
        ci.RemovePart(QStringLiteral("m"));
        back->trigger();
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        // elsewhere from there: what was ahead is forgotten
        w.setMode(MainWindow::Mode::Functions);
        QVERIFY(!on->isEnabled());
        w.document()->setModified(false);
    }

    // (knowledge.md §3.1) what is entered in the console has several lines,
    // is one step to undo, and is completed
    void consoleBlocks() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        auto* c = w.findChild<feusz::app::ConsoleWindow*>();
        w.showConsole(true);
        auto* in = c->input();
        const auto key = [&](int k, Qt::KeyboardModifiers m = Qt::NoModifier) {
            QTest::keyClick(in, Qt::Key(k), m);
        };
        const int one = in->height();
        // typed: a new line until it is whole, as far in as it should be
        QTest::keyClicks(in, QStringLiteral("for i in range(3):"));
        key(Qt::Key_Return);
        QCOMPARE(in->text(), QStringLiteral("for i in range(3):\n    "));
        QVERIFY(in->height() > one);
        QTest::keyClicks(in, QStringLiteral("SetData('d%i' % i, [i])"));
        key(Qt::Key_Return);
        QVERIFY(!in->text().isEmpty()); // (the block may go on)
        QVERIFY(doc.datasets().empty());
        key(Qt::Key_Return);
        QVERIFY(in->text().isEmpty());
        QCOMPARE(in->height(), one);
        QCOMPARE(doc.datasets().size(), size_t(3));
        // one step
        QCOMPARE(doc.undoDescriptions().size(), 1);
        QVERIFY(doc.undoDescription().contains(QStringLiteral("for i in range(3):")));
        doc.undo();
        QVERIFY(doc.datasets().empty());
        doc.redo();
        QCOMPARE(doc.datasets().size(), size_t(3));
        // pasted: not run; brought back whole, changed and run again
        const QString block = QStringLiteral("a = 1\nfor i in range(2):\n    a += 1\n"
                                             "    SetData('p%i' % i, [a])\n");
        QApplication::clipboard()->setText(block);
        in->paste();
        QCOMPARE(in->text(), block);
        QCOMPARE(doc.datasets().size(), size_t(3));
        key(Qt::Key_Return);
        QCOMPARE(doc.datasets().size(), size_t(5));
        QTest::keyClicks(in, QStringLiteral("a"));
        key(Qt::Key_Up);
        QCOMPARE(in->text(), block);
        key(Qt::Key_Up); // (nothing older begins so)
        QCOMPARE(in->text(), block);
        in->clear();
        key(Qt::Key_Up);
        key(Qt::Key_Up);
        QVERIFY(in->text().startsWith(QStringLiteral("for i in range(3)")));
        // Shift+Return and Ctrl+Return
        in->clear();
        QTest::keyClicks(in, QStringLiteral("x = 1"));
        key(Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(in->text(), QStringLiteral("x = 1\n"));
        QTest::keyClicks(in, QStringLiteral("x"));
        key(Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(c->output()->toPlainText().endsWith(QStringLiteral("\n1\n")));
        // an error: what was done before it stays, in one step
        const auto steps = doc.undoDescriptions().size();
        c->enter(QStringLiteral("SetData('e', [1])\nSetData('f', [2])\n1/0\nSetData('g', [3])"));
        QVERIFY(doc.dataset(QStringLiteral("e")) && doc.dataset(QStringLiteral("f")) &&
                !doc.dataset(QStringLiteral("g")));
        QCOMPARE(doc.undoDescriptions().size(), steps + 1);
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("e")) && !doc.dataset(QStringLiteral("f")));
        // commands that are batches of their own
        c->enter(QStringLiteral("SetData('run/a', [1])\nRenameFolder('run', 'day')\n"
                                "To('/page1')\nAdd('graph')"));
        QVERIFY(doc.dataset(QStringLiteral("day/a")));
        QCOMPARE(doc.undoDescriptions().size(), steps + 1);
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("day/a")));
        QVERIFY(!doc.findWidget(QStringLiteral("/page1/graph2")));
        // nothing changed: no step
        c->enter(QStringLiteral("1+1"));
        QCOMPARE(doc.undoDescriptions().size(), steps);
        // completed
        const auto names = [&](const char* before) {
            return c->completions(QLatin1String(before)).names;
        };
        QVERIFY(names("SetDa").contains(QStringLiteral("SetDataText")));
        QVERIFY(names("y = random.nor").contains(QStringLiteral("random.normal")));
        QCOMPARE(names("To('/pa"), QStringList{QStringLiteral("/page1")});
        QVERIFY(names("Set('/page1/graph1/").contains(QStringLiteral("/page1/graph1/x")));
        QCOMPARE(names("Set('/page1/graph1/x/mat"), QStringList{QStringLiteral("/page1/graph1/x/match")});
        QVERIFY(names("GetData('d").contains(QStringLiteral("d1")));
        c->enter(QStringLiteral("To('/page1/graph1')"));
        QCOMPARE(names("Set('x/MajorTicks/wi"), QStringList{QStringLiteral("x/MajorTicks/width")});
        QVERIFY(names("# SetDa").isEmpty());
        QVERIFY(names("nosuch.a").isEmpty());
        in->clear();
        QTest::keyClicks(in, QStringLiteral("Set('x/mat"));
        key(Qt::Key_Tab);
        QCOMPARE(in->text(), QStringLiteral("Set('x/match"));
        // kept as a script
        c->enter(QStringLiteral("SetData 's' [1,2]"));
        const QString script = c->script();
        QVERIFY(script.contains(QStringLiteral("\nSetData('s',[1,2])\n")));
        QVERIFY(script.contains(QStringLiteral("\n# 1/0\n")));
        // a window of its own, not above the main one, with the document's name
        c->setDetached(true);
        QVERIFY(c->isFloating() && c->isVisible());
        QCOMPARE(c->windowFlags() & Qt::WindowType_Mask, Qt::WindowFlags(Qt::Window));
        QVERIFY(!c->windowHandle()->transientParent());
        QVERIFY(c->windowTitle().contains(QStringLiteral("Untitled")));
        c->setDetached(false);
        QVERIFY(!c->isFloating() && c->isVisible());
        QCOMPARE(c->windowTitle(), QStringLiteral("Console"));
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) what the console runs goes on by itself and can be
    // stopped; the document meanwhile is the user's to change too
    void consoleStop() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        using feusz::app::ConsoleWindow;
        ConsoleWindow::setWait(20);
        const auto restore = qScopeGuard([] { ConsoleWindow::setWait(-1); });
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        auto* c = w.findChild<ConsoleWindow*>();
        w.showConsole(true);
        auto* stop = c->findChild<QToolButton*>(QStringLiteral("ConsoleStop"));
        const auto text = [&] { return c->output()->toPlainText(); };
        // one that never ends, without a command
        c->enter(QStringLiteral("while True:\n    pass"));
        QVERIFY(c->isRunning());
        QVERIFY(stop->isVisible());
        QTRY_VERIFY(w.findChild<QToolButton*>(QStringLiteral("PythonRunning"))->isVisible());
        // (the window works: the document, and Python for its expressions)
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("mine"), QVariantList{1.0});
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("sqrt(16)"));
        QCOMPARE(doc.variableValue(QStringLiteral("v"))->number, 4.0);
        // (another is not begun)
        c->enter(QStringLiteral("SetData('no', [1])"));
        QVERIFY(!doc.dataset(QStringLiteral("no")));
        QVERIFY(c->isRunning());
        stop->click();
        QVERIFY(c->waitDone(5000));
        QVERIFY(text().contains(QStringLiteral("KeyboardInterrupt")));
        QVERIFY(!stop->isVisible());
        QVERIFY(!c->input()->isReadOnly());
        // one always at commands; what it did stays, and is undone apart
        // from what the user did meanwhile
        const auto steps = doc.undoDescriptions().size();
        c->enter(QStringLiteral("i = 0\nwhile True:\n    i += 1\n    SetData('n', [i])"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("n")));
        ci.SetData(QStringLiteral("between"), QVariantList{1.0});
        const quint64 then = doc.changeset();
        QTRY_VERIFY(doc.changeset() > then + 5);
        QTest::keyClick(c->input(), Qt::Key_Escape);
        QVERIFY(c->waitDone(5000));
        QCOMPARE(doc.undoDescriptions().size(), steps + 3);
        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("n")) && doc.dataset(QStringLiteral("between")));
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("between")));
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("n")));
        // one always writing: shown as it goes, and stopped
        c->enter(QStringLiteral("while True: print('x' * 50)"));
        c->input()->clear();
        QTest::qWait(100);
        stop->click();
        QVERIFY(c->waitDone(5000));
        // the console is as before
        c->enter(QStringLiteral("i > 5"));
        QVERIFY(c->waitDone(5000));
        QVERIFY(text().endsWith(QStringLiteral("True\n")));
        // another document opened meanwhile: not touched by it
        c->enter(QStringLiteral("while True: SetData('late', [1])"));
        w.document()->setModified(false);
        QVERIFY(w.openFile(QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"), false));
        QVERIFY(c->waitDone(5000));
        QTest::qWait(20);
        QVERIFY(!w.document()->dataset(QStringLiteral("late")));
        c->enter(QStringLiteral("SetData('ok', [1])"));
        QVERIFY(c->waitDone(5000));
        QVERIFY(w.document()->dataset(QStringLiteral("ok")));
        // the window closed meanwhile
        {
            MainWindow other;
            auto* oc = other.findChild<ConsoleWindow*>();
            oc->enter(QStringLiteral("while True: SetData('a', [1])"));
            QVERIFY(oc->isRunning());
            // (one at a time in the program)
            c->enter(QStringLiteral("1+1"));
            QVERIFY(text().contains(QStringLiteral("still running")));
        }
        c->enter(QStringLiteral("40+2"));
        QVERIFY(c->waitDone(5000));
        QVERIFY(text().endsWith(QStringLiteral("42\n")));
        w.document()->setModified(false);
#endif
    }

    // (knowledge.md §3.1) what is done in the window is told as commands; run
    // on another document they make the same one
    void consoleTells() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        using feusz::app::ConsoleWindow;
        QString script, made;
        {
            MainWindow w;
            w.show();
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            feusz::Document& doc = *w.document();
            auto* c = w.findChild<ConsoleWindow*>();
            const auto action = [&](const char* n) { return w.findChild<QAction*>(QLatin1String(n)); };
            feusz::CommandInterface gui(doc); // (as the panes do)
            // not told unless it is asked for
            gui.SetVariable(QStringLiteral("quiet"), QStringLiteral("1"));
            QVERIFY(!c->script().contains(QStringLiteral("quiet")));
            doc.undo();
            action("ConsoleTells")->setChecked(true);
            gui.SetData(QStringLiteral("t"), QVariantList{1.0, 2.0, 3.0, 4.0});
            gui.SetData(QStringLiteral("v"), QVariantList{2.1, 3.9, 6.2, 7.8},
                        QVariantList{0.1, 0.1, 0.1, 0.1});
            w.plotDatasets(QStringLiteral("t"), {QStringLiteral("v")},
                           QStringLiteral("/page1/graph1"));
            QVERIFY(c->output()->toPlainText().contains(
                QStringLiteral("Add('xy', widget='/page1/graph1', name='xy1'")));
            // (typed between: it goes on from its own place)
            c->enter(QStringLiteral("To('/page1/graph1/x')"));
            w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
            emit action("InsertGraphMenu")->menu()->aboutToShow();
            for (QAction* a : action("InsertGraphMenu")->menu()->actions())
                if (a->data().toString() == QLatin1String("graph"))
                    a->trigger();
            c->enter(QStringLiteral("Set('label', 'time')"));
            // variables, functions, settings that follow them, a fit
            gui.SetVariable(QStringLiteral("limit"), QStringLiteral("5"));
            gui.SetToExpression(QStringLiteral("/page1/graph1/x/max"), QStringLiteral("limit"));
            gui.SetFunction(QStringLiteral("line"), QStringLiteral("a*x+b"), {QStringLiteral("x")},
                            {{QStringLiteral("a"), QStringLiteral("1")},
                             {QStringLiteral("b"), QStringLiteral("0")}});
            w.addOperation(QStringLiteral("Fit"),
                           {{QStringLiteral("x"), QStringLiteral("t")},
                            {QStringLiteral("y"), QStringLiteral("v")},
                            {QStringLiteral("model"), QStringLiteral("line")}});
            action("AnalysisRun")->trigger();
            QVERIFY(c->script().contains(QStringLiteral("RunOperation('fit1')")));
            action("AnalysisPlot")->trigger();
            action("AnalysisSummary")->trigger();
            // a link followed as the widget it reaches is given another name
            gui.SetToReference(QStringLiteral("/page1/graph1/y/label"),
                               QStringLiteral("../x/label"));
            c->enter(QStringLiteral("SetVariable('late', '7')"));
            w.setMode(MainWindow::Mode::Plot);
            // undone: not in the script; undone and done again: in it
            gui.Set(QStringLiteral("/page1/graph1/y/max"), 99.0);
            doc.undo();
            gui.Set(QStringLiteral("/page1/graph1/y/min"), -1.0);
            doc.undo();
            doc.redo();
            c->enter(QStringLiteral("Set('/page1/graph1/y/log', True)"));
            doc.undo();
            gui.Remove(QStringLiteral("/page1/graph2/x"));
            script = c->script();
            made = feusz::documentSaveText(doc).section(u'\n', 2);
            QVERIFY(!script.contains(QStringLiteral("\nSet('/page1/graph1/y/max', 99")));
            QVERIFY(script.contains(QStringLiteral("\nSet('/page1/graph1/y/min', -1")));
            QVERIFY(!script.contains(QStringLiteral("\nSet('/page1/graph1/y/log'")));
            // what has no command is a comment
            gui.AddCustom(QStringLiteral("constant"), QStringLiteral("zz"), QStringLiteral("3"));
            QVERIFY(c->script().endsWith(QStringLiteral("# set a custom definition\n")));
            action("ConsoleTells")->setChecked(false);
            doc.setModified(false);
        }
        MainWindow other;
        auto* c = other.findChild<ConsoleWindow*>();
        c->enter(script);
        QVERIFY2(!c->output()->toPlainText().contains(QStringLiteral("Traceback")),
                 qPrintable(c->output()->toPlainText()));
        const QStringList a = feusz::documentSaveText(*other.document()).section(u'\n', 2).split(u'\n');
        QCOMPARE(a, made.split(QLatin1Char('\n')));
        other.document()->setModified(false);
#endif
    }

    // (knowledge.md §3.1) a Python file run on the document shown, and again
    void consoleRunFile() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::Document& doc = *w.document();
        auto* c = w.findChild<feusz::app::ConsoleWindow*>();
        auto* again = w.findChild<QAction*>(QStringLiteral("ToolsRunAgain"));
        QVERIFY(!again->isEnabled());
        QTemporaryDir tmp;
        const auto write = [&](const char* name, const char* text) {
            QFile f(tmp.filePath(QLatin1String(name)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        write("helper_feusz.py", "value = 7\n");
        write("s.py", "import helper_feusz\r\nif __name__ == '__main__':\r\n"
                      "    SetData('a', [helper_feusz.value])\r\nTo('/page1')\r\nAdd('graph')\r\n");
        const auto steps = doc.undoDescriptions().size();
        c->runFile(tmp.filePath(QStringLiteral("s.py")));
        QVERIFY(doc.dataset(QStringLiteral("a")));
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph2")));
        QCOMPARE(doc.undoDescriptions().size(), steps + 1);
        QVERIFY(doc.undoDescription().contains(QStringLiteral("s.py")));
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("a")));
        QVERIFY(again->isEnabled() && again->text().contains(QStringLiteral("s.py")));
        // changed outside, run again; an error is told with the console
        // hidden, which does not come by itself
        write("s.py", "SetData('b', [1])\n1/0\n");
        again->trigger();
        QVERIFY(doc.dataset(QStringLiteral("b")));
        QVERIFY(c->isHidden());
        auto* badge = w.findChild<QLabel*>(QStringLiteral("ConsoleBadge"));
        QVERIFY(badge->isVisible());
        QVERIFY(c->output()->toPlainText().contains(QStringLiteral("s.py\", line 2")));
        w.showConsole(true);
        QVERIFY(!badge->isVisible());
        doc.setModified(false);
#endif
    }

    // (knowledge.md §3.1) commands, widgets and data found by their names
    void commandSearch() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("run/speed"), QVariantList{1.0, 2.0});
        ci.SetVariable(QStringLiteral("limit"), QStringLiteral("3"));
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        const auto list = [](feusz::app::CommandSearch* s) { return s->findChild<QListWidget*>(); };
        const auto type = [&](const char* text) {
            QPointer<feusz::app::CommandSearch> s = w.findCommand();
            QTest::keyClicks(s->findChild<QLineEdit*>(), QLatin1String(text));
            return s;
        };
        const auto done = [&](QPointer<feusz::app::CommandSearch> s) {
            QTest::keyClick(s->findChild<QLineEdit*>(), Qt::Key_Return);
            QTest::qWait(20);
        };
        QCOMPARE(w.findChild<QAction*>(QStringLiteral("ViewFindCommand"))->shortcut(),
                 QKeySequence(QStringLiteral("Ctrl+Shift+P")));
        auto s = type("add grid");
        QVERIFY(list(s)->count() >= 1);
        done(s);
        QVERIFY(w.document()->findWidget(QStringLiteral("/page1/grid1")));
        // the ones that cannot be done say so, and are not
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        s = type("add function3d");
        QVERIFY(list(s)->count() >= 1);
        QVERIFY(list(s)->item(0)->text().contains(QLatin1Char('[')));
        const auto steps = w.document()->undoDescriptions().size();
        done(s);
        QCOMPARE(w.document()->undoDescriptions().size(), steps);
        QVERIFY(s && s->isVisible());
        s->reject();
        // a widget, a dataset, a variable
        s = type("graph1/x");
        done(s);
        QCOMPARE(w.selectedWidgetPath(), QStringLiteral("/page1/graph1/x"));
        s = type("speed");
        done(s);
        QCOMPARE(w.mode(), MainWindow::Mode::Data);
        QCOMPARE(w.dataEditor()->shownDatasets(), QStringList{QStringLiteral("run/speed")});
        s = type("limit");
        done(s);
        QCOMPARE(w.mode(), MainWindow::Mode::Variables);
        // Python is not run
        s = type("Remove('/page1')");
        QCOMPARE(list(s)->count(), 0);
        done(s);
        QVERIFY(w.document()->findWidget(QStringLiteral("/page1")));
        w.document()->setModified(false);
    }

    // (knowledge.md §3.1) the console from its button or key: under the page
    // only, the panes at the sides as high as before; the focus there and
    // back
    void consoleShown() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        MainWindow w;
        w.resize(1366, 768);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* console = w.findChild<QDockWidget*>(QStringLiteral("ConsoleDock"));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        QAction* a = w.findChild<QAction*>(QStringLiteral("ViewConsole"));
        QCOMPARE(a->shortcut(), QKeySequence(QStringLiteral("Ctrl+J")));
        QVERIFY(w.findChild<QToolBar*>(QStringLiteral("ModeToolbar"))->actions().contains(a));
        const int height = tree->height();
        tree->setFocus();
        a->trigger();
        QCoreApplication::processEvents();
        QVERIFY(console->isVisible());
        QVERIFY(a->isChecked());
        QVERIFY(console->isAncestorOf(QApplication::focusWidget()));
        QCOMPARE(tree->height(), height);
        QVERIFY(console->width() < w.width() / 1.3);
        // (kept from mode to mode)
        w.setMode(MainWindow::Mode::Variables);
        QVERIFY(console->isVisible());
        w.setMode(MainWindow::Mode::Plot);
        a->trigger();
        QVERIFY(console->isHidden());
        // closed by its own button: the action follows
        a->trigger();
        console->close();
        QVERIFY(!a->isChecked());
#endif
    }

    // Feusz (dataset_editor.md E5): tables of cells on the clipboard
    void tableText() {
        using feusz::app::TableCells;
        using feusz::app::tableFromText;
        QCOMPARE(tableFromText(QStringLiteral("1\t2\r\n3\t\r\n")),
                 (TableCells{{QStringLiteral("1"), QStringLiteral("2")},
                             {QStringLiteral("3"), QString()}}));
        // without tabs: CSV if each line has as many commas
        QCOMPARE(tableFromText(QStringLiteral("a, b\n1,2\n")),
                 (TableCells{{QStringLiteral("a"), QStringLiteral("b")},
                             {QStringLiteral("1"), QStringLiteral("2")}}));
        QCOMPARE(tableFromText(QStringLiteral("1,5\n2,5\n"), QLatin1Char(',')),
                 (TableCells{{QStringLiteral("1,5")}, {QStringLiteral("2,5")}}));
        QCOMPARE(tableFromText(QStringLiteral("a,b\nc\n")),
                 (TableCells{{QStringLiteral("a,b")}, {QStringLiteral("c")}}));
        QVERIFY(tableFromText(QString()).isEmpty());
        QCOMPARE(feusz::app::tableToHtml({{QStringLiteral("<a&b>")}}),
                 QStringLiteral("<table><tr><td>&lt;a&amp;b&gt;</td></tr></table>"));

        // (dataset_editor.md §8.1) copy as CSV, Markdown, LaTeX
        const TableCells t{{QStringLiteral("x"), QStringLiteral("a_b")},
                           {QStringLiteral("1.5"), QStringLiteral("p,\"q\"")},
                           {QStringLiteral("2.0")}};
        QCOMPARE(feusz::app::tableToCsv(t),
                 QStringLiteral("x,a_b\r\n1.5,\"p,\"\"q\"\"\"\r\n2.0\r\n"));
        QCOMPARE(feusz::app::tableToMarkdown(t, true),
                 QStringLiteral("| x | a_b |\n| --- | --- |\n| 1.5 | p,\"q\" |\n| 2.0 |  |\n"));
        QCOMPARE(feusz::app::tableToMarkdown({{QStringLiteral("a|b")}}, false),
                 QStringLiteral("|  |\n| --- |\n| a\\|b |\n"));
        QCOMPARE(feusz::app::tableToLatex(t, true),
                 QStringLiteral("\\begin{tabular}{rr}\n\\hline\nx & a\\_b \\\\\n\\hline\n"
                                "1.5 & p,\"q\" \\\\\n2.0 &  \\\\\n\\hline\n\\end{tabular}\n"));
        QVERIFY(feusz::app::tableToLatex({}, true).isEmpty());
    }

    // Veusz' import from the clipboard ("{clipboard}" as the file):
    // never linked; read only while the dialog imports (Feusz)
    void importFromClipboard() {
        MainWindow w;
        w.findChild<QAction*>(QStringLiteral("DataImport"))->trigger();
        auto* d = w.findChild<ImportDialog*>();
        QVERIFY(d);
        d->setFolder(QString()); // (the top level, as before folders)
        QApplication::clipboard()->setText(QStringLiteral("1 2\n3 4\n"));
        d->findChild<QToolButton*>(QStringLiteral("ClipboardButton"))->click();
        QCOMPARE(d->fileName(), QStringLiteral("{clipboard}"));
        QVERIFY(!d->findChild<QCheckBox*>(QStringLiteral("Linked"))->isEnabled());
        auto* preview = d->findChild<QWidget*>(QStringLiteral("StandardTab"))
                            ->findChild<QPlainTextEdit*>(QStringLiteral("Preview"));
        QVERIFY(preview->toPlainText().startsWith(QLatin1String("1 2\n3 4")));
        // (a new clipboard: previewed again)
        QApplication::clipboard()->setText(QStringLiteral("5 6\n7 8\n"));
        QTRY_VERIFY(preview->toPlainText().startsWith(QLatin1String("5 6")));
        d->findChild<QComboBox*>(QStringLiteral("Descriptor"))->setEditText(QStringLiteral("p q"));
        d->doImport();
        feusz::Document& doc = *w.document();
        const auto& p = dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("p")));
        QCOMPARE(p.data(), (feusz::Column{5.0, 7.0}));
        QVERIFY(!doc.datasets().at(QStringLiteral("p")).link);
        // a document's command cannot read the clipboard
        feusz::CommandInterface ci(doc);
        QVERIFY_THROWS_EXCEPTION(feusz::Error,
                                 ci.ImportFile(QStringLiteral("{clipboard}"), QStringLiteral("z")));
        QVERIFY(!doc.dataset(QStringLiteral("z")));
    }

    // Owner decision (D13 withdrawn): no Δ button beside the numbers;
    // shapes are moved on the page instead
    void noDeltaButton() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r1")}});
        w.selectWidget(QStringLiteral("/page1/r1"), QStringLiteral("new"));
        QWidget* cell = nullptr;
        for (PropertyEditor* p : allEditors(w))
            for (QTreeWidgetItemIterator it(p); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() == QLatin1String("/page1/r1/xPos"))
                    cell = p->itemWidget(*it, 1);
        QVERIFY(cell);
        QVERIFY(!cell->findChild<QToolButton*>(QStringLiteral("DeltaButton")));
        QVERIFY(qobject_cast<QComboBox*>(PropertyEditor::valueEditor(cell)));
    }

    // Veusz' trust: new documents trusted, opened ones not unless in a
    // trusted folder (Preferences > Security); File > Trust… and the
    // "Untrusted mode" label while not
    void trustDocument() {
        auto& prefs = feusz::Preferences::instance();
        QTemporaryDir tmp;
        QDir(tmp.path()).mkdir(QStringLiteral("sub"));
        const QString file = tmp.filePath(QStringLiteral("sub/a.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1')\n");
        }
        MainWindow w;
        auto* trust = w.findChild<QAction*>(QStringLiteral("FileTrust"));
        auto* label = w.findChild<QToolButton*>(QStringLiteral("SecurityLabel"));
        QVERIFY(trust && label);
        QVERIFY(w.document()->isTrusted());
        QVERIFY(!trust->isVisible());
        QVERIFY(label->isHidden());

        QVERIFY(w.openFile(file, false));
        QVERIFY(!w.document()->isTrusted());
#ifdef FEUSZ_WITH_PYTHON
        QVERIFY(trust->isVisible());
        QVERIFY(!label->isHidden());
#else
        QVERIFY(!trust->isVisible()); // (nothing is run in this build)
#endif
        w.trustDocument();
        QVERIFY(w.document()->isTrusted());
        QVERIFY(!trust->isVisible());
        QVERIFY(label->isHidden());

        // trusted folders: the folder and those in it, not a neighbour
        // whose name starts the same
        QVERIFY(!MainWindow::isTrustedLocation(file));
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList{tmp.path()});
        QVERIFY(MainWindow::isTrustedLocation(file));
        QVERIFY(!MainWindow::isTrustedLocation(tmp.path() + QStringLiteral("x/a.vsz")));
        QVERIFY(w.openFile(file, false));
        QVERIFY(w.document()->isTrusted());
#ifdef FEUSZ_WITH_PYTHON
        // expressions computed while loading are trusted there too
        const QString mean = tmp.filePath(QStringLiteral("m.vsz"));
        {
            QFile f(mean);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('b', [1, 2, 3])\nSetDataExpression('m', 'b.mean() + b')\n");
        }
        const auto meanSize = [&] {
            const auto d = std::dynamic_pointer_cast<const feusz::Dataset1D>(
                w.document()->evaluated(QStringLiteral("m")));
            return d ? int(d->data().size()) : -1;
        };
        QVERIFY(w.openFile(mean, false));
        QCOMPARE(meanSize(), 3);
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList());
        QVERIFY(w.openFile(mean, false));
        QVERIFY(!w.document()->isTrusted());
        QCOMPARE(meanSize(), 0);
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList{tmp.path()});
        // a Python program in a trusted folder runs without asking
        const QString program = tmp.filePath(QStringLiteral("p.vsz"));
        {
            QFile f(program);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("for i in range(2):\n    Add('page')\n");
        }
        QVERIFY(w.openFile(program, false));
        QCOMPARE(w.document()->root()->children().size(), size_t(2));
        // (plan §6) ... but not from an image, even there
        const auto pngWith = [&](const char* name, const QString& document) {
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            QImage(4, 4, QImage::Format_RGB32).save(&buffer, "PNG");
            const QString path = tmp.filePath(QLatin1String(name));
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                qFatal("cannot write %s", qPrintable(path));
            f.write(feusz::embedDocumentInPng(png, document));
            return path;
        };
        QVERIFY(!w.openFile(
            pngWith("p.png", QStringLiteral("for i in range(2):\n    Add('page')\n")), false));
        QVERIFY(w.openFile(pngWith("c.png", QStringLiteral("Add('page')\n")), false));
        QVERIFY(!w.document()->isTrusted());
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList());
        QVERIFY(!w.openFile(program, false));
#endif
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList());

        // folders that may not be trusted
        QVERIFY(MainWindow::isUnsuitableTrustLocation(QString()));
        QVERIFY(MainWindow::isUnsuitableTrustLocation(QDir::homePath()));
        QVERIFY(MainWindow::isUnsuitableTrustLocation(QDir::rootPath()));
        QVERIFY(MainWindow::isUnsuitableTrustLocation(tmp.path())); // (temporary)
        QVERIFY(MainWindow::isUnsuitableTrustLocation(QDir::tempPath()));
        QVERIFY(!MainWindow::isUnsuitableTrustLocation(QDir::homePath() +
                                                       QStringLiteral("/feusz-documents")));

        // the preferences' list
        prefs.setValue(QStringLiteral("secure_dirs"),
                       QStringList{QStringLiteral("/a"), QStringLiteral("/b")});
        {
            feusz::app::PreferencesDialog d;
            auto* list = d.findChild<QListWidget*>(QStringLiteral("SecurityDirList"));
            auto* remove = d.findChild<QPushButton*>(QStringLiteral("SecurityDirRemove"));
            QCOMPARE(list->count(), 2);
            QVERIFY(!remove->isEnabled());
            // (the home folder only after a question)
            const auto answer = [](QMessageBox::StandardButton b) {
                QTimer::singleShot(0, [b] {
                    auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                    QVERIFY(box);
                    box->button(b)->click();
                });
            };
            answer(QMessageBox::No);
            QVERIFY(!d.addSecureDirectory(QDir::homePath()));
            QCOMPARE(list->count(), 2);
            answer(QMessageBox::Yes);
            QVERIFY(d.addSecureDirectory(QDir::homePath()));
            QCOMPARE(list->count(), 3);
            delete list->takeItem(2);
            list->item(0)->setSelected(true);
            QVERIFY(remove->isEnabled());
            remove->click();
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("secure_dirs")).toStringList(),
                 QStringList{QStringLiteral("/b")});
        prefs.setValue(QStringLiteral("secure_dirs"), QStringList());
    }

    // while background work runs, its window stays and takes no input, also
    // before the progress dialog is shown and after Cancel
    void backgroundWorkKeepsWindow() {
        QPointer<QWidget> window = new QWidget;
        window->setAttribute(Qt::WA_DeleteOnClose);
        auto* button = new QPushButton(QStringLiteral("change"), window);
        int clicks = 0;
        connect(button, &QPushButton::clicked, this, [&] { ++clicks; });
        window->show();
        QWidget other; // (another window is free)
        auto* free = new QPushButton(QStringLiteral("free"), &other);
        int freeClicks = 0;
        connect(free, &QPushButton::clicked, this, [&] { ++freeClicks; });
        other.show();
        std::atomic<bool> finish{false};
        std::atomic<bool> sawCancel{false};
        QStringList wrong;
        const auto poke = [&](const char* when) {
            QTest::mouseClick(button, Qt::LeftButton);
            QTest::keyClick(button, Qt::Key_Space);
            window->close();
            if (clicks || !window || !window->isVisible())
                wrong << QLatin1String(when);
        };
        QTimer::singleShot(50, this, [&] {
            poke("before the dialog");
            QTest::mouseClick(free, Qt::LeftButton);
        });
        QTimer::singleShot(900, this, [&] {
            poke("with the dialog");
            auto* progress = window->findChild<QProgressDialog*>();
            if (!progress || !progress->isVisible()) {
                wrong << QStringLiteral("no dialog");
                finish = true;
                return;
            }
            QTest::keyClick(progress, Qt::Key_Escape);
            progress->close();
            if (!progress->isVisible())
                wrong << QStringLiteral("the dialog closed before the work ended");
            poke("after Cancel");
            finish = true;
        });
        const bool done = feusz::app::runInBackground(
            window, QStringLiteral("Working"), 1,
            [&](const std::atomic<bool>& cancel, std::atomic<int>&) {
                while (!finish)
                    QThread::msleep(5);
                sawCancel = bool(cancel);
            });
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
        QVERIFY(!done);
        QVERIFY(sawCancel);
        QCOMPARE(freeClicks, 1);
        // and then it works again
        QTest::mouseClick(button, Qt::LeftButton);
        QCOMPARE(clicks, 1);
        window->close();
        QTRY_VERIFY(!window);
    }

    // (plan 5.3) what the user saved or allowed is trusted afterwards, by
    // its contents
    void trustedContents() {
#ifdef FEUSZ_WITH_PYTHON
        auto& prefs = feusz::Preferences::instance();
        const auto reset = qScopeGuard([&] {
            prefs.setValue(QStringLiteral("secure_dirs"), QStringList());
            prefs.setValue(QStringLiteral("trusted_documents"), QStringList());
        });
        prefs.setValue(QStringLiteral("trusted_documents"), QStringList());
        QTemporaryDir tmp;
        const auto write = [&](const char* name, const QByteArray& text) {
            const QString path = tmp.filePath(QLatin1String(name));
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
                qFatal("cannot write %s", name);
            return path;
        };
        MainWindow w;
        // the user's own document
        const QString mine = tmp.filePath(QStringLiteral("mine.fsz"));
        QVERIFY(w.document()->isTrusted());
        QVERIFY(w.saveFile(mine));
        // (saved again: the entry of the version just before is replaced)
        w.document()->applyOperation(
            std::make_unique<feusz::OperationWidgetAdd>(QStringLiteral("/"), QStringLiteral("page")));
        QVERIFY(w.saveFile(mine));
        QVERIFY(w.openFile(mine, false));
        QVERIFY(w.document()->isTrusted());
        QCOMPARE(prefs.value(QStringLiteral("trusted_documents")).toStringList().size(), 1);
        // changed by something else
        {
            QFile f(mine);
            QVERIFY(f.open(QIODevice::Append));
            f.write("SetDataExpression('m', 'b.mean()')\n");
        }
        QVERIFY(w.openFile(mine, false));
        QVERIFY(!w.document()->isTrusted());
        // someone else's: saving it does not make it trusted
        const QString other = write("other.fsz", "Add('page')\n");
        QVERIFY(w.openFile(other, false));
        QVERIFY(!w.document()->isTrusted());
        const QString copy = tmp.filePath(QStringLiteral("copy.fsz"));
        QVERIFY(w.saveFile(copy));
        QVERIFY(w.openFile(copy, false));
        QVERIFY(!w.document()->isTrusted());
        // ... but the user can
        QVERIFY(w.openFile(other, false));
        w.trustDocument();
        QVERIFY(w.openFile(copy, false));
        QVERIFY(!w.document()->isTrusted());
        QVERIFY(w.openFile(other, false));
        QVERIFY(w.document()->isTrusted());
        QVERIFY(MainWindow::isTrustedFile(other));
        // with --unsafe-mode nothing is recorded
        prefs.setValue(QStringLiteral("trusted_documents"), QStringList());
        MainWindow::setUnsafeMode(true);
        QVERIFY(w.openFile(copy, false));
        QVERIFY(w.saveFile(copy));
        MainWindow::setUnsafeMode(false);
        QVERIFY(prefs.value(QStringLiteral("trusted_documents")).toStringList().isEmpty());

        // a program: allowed once, it is not asked about again
        const QString program = write("p.vsz", "for i in range(2):\n    Add('page')\n");
        QString buttons;
        const auto answer = [&](const char* press) {
            QTimer::singleShot(0, this, [&buttons, press] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                QVERIFY(box);
                buttons.clear();
                QAbstractButton* chosen = box->button(QMessageBox::Cancel);
                for (QAbstractButton* b : box->buttons()) {
                    buttons += b->text() + (b->isVisibleTo(box) && b->isEnabled() ? "+" : "-");
                    if (b->text() == QLatin1String(press))
                        chosen = b;
                }
                chosen->click();
            });
        };
        answer("Run");
        QVERIFY(w.openFile(program));
        QCOMPARE(w.document()->root()->children().size(), size_t(2));
        QVERIFY(w.openFile(program, false));
        QCOMPARE(w.document()->root()->children().size(), size_t(2));

        // an image's folder cannot be trusted for it
        const QString home = QDir::homePath();
        QTemporaryDir outside(home + QStringLiteral("/feusz-test-XXXXXX"));
        QVERIFY(outside.isValid());
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QImage(4, 4, QImage::Format_RGB32).save(&buffer, "PNG");
        const QByteArray other2 = "for i in range(3):\n    Add('page')\n";
        {
            QFile a(outside.filePath(QStringLiteral("a.png")));
            QVERIFY(a.open(QIODevice::WriteOnly));
            a.write(feusz::embedDocumentInPng(png, QString::fromLatin1(other2)));
            QFile b(outside.filePath(QStringLiteral("b.vsz")));
            QVERIFY(b.open(QIODevice::WriteOnly));
            b.write(other2);
        }
        answer("Cancel");
        QVERIFY(!w.openFile(outside.filePath(QStringLiteral("a.png"))));
        QVERIFY2(buttons.contains(QLatin1String("Add to trusted locations-")), qPrintable(buttons));
        answer("Cancel");
        QVERIFY(!w.openFile(outside.filePath(QStringLiteral("b.vsz"))));
        QVERIFY2(buttons.contains(QLatin1String("Add to trusted locations+")), qPrintable(buttons));

        // links to folders are followed
        QVERIFY(QDir(outside.path()).mkpath(QStringLiteral("real/deep")));
        QFile inside(outside.filePath(QStringLiteral("real/deep/x.vsz")));
        QVERIFY(inside.open(QIODevice::WriteOnly));
        inside.close();
        prefs.setValue(QStringLiteral("secure_dirs"),
                       QStringList{outside.filePath(QStringLiteral("real/deep/../deep"))});
        QVERIFY(MainWindow::isTrustedLocation(inside.fileName()));
#ifndef Q_OS_WIN
        QVERIFY(QFile::link(outside.filePath(QStringLiteral("real")),
                            outside.filePath(QStringLiteral("way"))));
        QVERIFY(MainWindow::isTrustedLocation(outside.filePath(QStringLiteral("way/deep/x.vsz"))));
        // ... out of a trusted folder too
        QVERIFY(QFile::link(outside.filePath(QStringLiteral("b.vsz")),
                            outside.filePath(QStringLiteral("real/deep/out.vsz"))));
        QVERIFY(!MainWindow::isTrustedLocation(outside.filePath(QStringLiteral("real/deep/out.vsz"))));
#endif
#endif
    }

    // Veusz DatasetBrowser: datasets grouped by file (the default), type,
    // size or tags, and filtered by text; a file's menu reloads, unlinks
    // or deletes its datasets
    void dataNavigatorGroups() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("d.dat"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2\n3 4\n");
        }
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.ImportFile(file, QStringLiteral("p q"), false, true);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        // (a range: computed without Python too)
        ci.SetDataRange(QStringLiteral("e"), 3, QVariantList{0.0, 1.0}, {}, {}, {}, true);
        w.document()->applyOperation(std::make_unique<feusz::OperationDataTag>(
            QStringLiteral("special"), QStringList{QStringLiteral("a"), QStringLiteral("p")}));
        auto* browser = w.findChild<DataBrowser*>();
        auto* view = browser->view();
        auto tree = [&] {
            QStringList out;
            for (int i = 0; i < view->topLevelItemCount(); ++i) {
                QTreeWidgetItem* g = view->topLevelItem(i);
                QStringList kids;
                for (int j = 0; j < g->childCount(); ++j)
                    kids << g->child(j)->text(0);
                out << (kids.isEmpty() ? g->text(0)
                                       : g->text(0) + QLatin1Char(':') + kids.join(u','));
            }
            return out.join(u' ');
        };
        QCOMPARE(tree(), QStringLiteral("a e p q"));
        // (dataset_editor.md §5) icons; nothing uses these, so all dimmed
        // until a plot does
        const QColor dim = view->palette().color(QPalette::Disabled, QPalette::Text);
        for (QTreeWidgetItem* item : browser->datasetItems()) {
            QVERIFY(!item->icon(0).isNull());
            QCOMPARE(item->foreground(0).color(), dim);
        }
        QVERIFY(view->topLevelItem(2)->toolTip(0).contains(QStringLiteral("Linked file")));
        QVERIFY(view->topLevelItem(1)->toolTip(0).contains(QStringLiteral("Derived")));
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("xData"), QStringLiteral("a")},
                                      {QStringLiteral("yData"), QStringLiteral("p")}});
        QVERIFY(view->topLevelItem(0)->foreground(0).color() != dim);
        QCOMPARE(view->topLevelItem(1)->foreground(0).color(), dim);
        QVERIFY(view->topLevelItem(2)->foreground(0).color() != dim);
        QVERIFY(!view->topLevelItem(2)->toolTip(0).contains(QStringLiteral("Not used")));
        w.document()->undo();
        w.document()->undo();
        w.document()->undo();
        QCOMPARE(view->topLevelItem(0)->foreground(0).color(), dim);
        browser->setGrouping(QStringLiteral("filename"));
        QCOMPARE(tree(), QStringLiteral("/:a,e d.dat:p,q"));
        browser->setGrouping(QStringLiteral("type"));
        QCOMPARE(tree(), QStringLiteral("1D:a,p,q Range:e"));
        browser->setGrouping(QStringLiteral("size"));
        QCOMPARE(tree(), QStringLiteral("2:p,q 3:a,e"));
        browser->setGrouping(QStringLiteral("tags"));
        QCOMPARE(tree(), QStringLiteral("None:e,q special:a,p"));
        QCOMPARE(browser->datasetItems().size(), 4);
        // the filter: names, types, files and tags
        browser->setFilterText(QStringLiteral("Rang"));
        QCOMPARE(tree(), QStringLiteral("None:e"));
        browser->setFilterText(QStringLiteral("spec"));
        QCOMPARE(tree(), QStringLiteral("special:a,p"));
        browser->setFilterText(QString());

        // a file's menu (with nothing to paste)
        QApplication::clipboard()->clear();
        browser->setGrouping(QStringLiteral("filename"));
        view->clearSelection();
        view->topLevelItem(1)->setSelected(true);
        std::unique_ptr<QMenu> menu(browser->createContextMenu());
        QStringList texts;
        for (QAction* a : menu->actions())
            texts << a->text();
        QCOMPARE(texts, QStringList({QStringLiteral("Reload"), QStringLiteral("Unlink all"),
                                     QStringLiteral("Delete all")}));
        // (dataset_editor.md §8.3) a table on the clipboard: pasted as new
        QApplication::clipboard()->setText(QStringLiteral("1"));
        {
            std::unique_ptr<QMenu> withText(browser->createContextMenu());
            QCOMPARE(withText->actions().last()->text(), QStringLiteral("Paste as new datasets…"));
            QSignalSpy pasteText(browser, &DataBrowser::pasteTextRequested);
            withText->actions().last()->trigger();
            QCOMPARE(pasteText.count(), 1);
        }
        QApplication::clipboard()->clear();
        QSignalSpy reload(browser, &DataBrowser::reloadRequested);
        menu->actions()[0]->trigger();
        QCOMPARE(reload.size(), 1);
        QCOMPARE(reload[0][0].toStringList().size(), 1);
        QVERIFY(w.findChild<feusz::app::ReloadDialog*>());
        menu->actions()[1]->trigger();
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("unlink by file"));
        QVERIFY(!w.document()->datasets().at(QStringLiteral("p")).link);
        w.document()->undo();
        menu->actions()[2]->trigger();
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("delete by file"));
        QVERIFY(!w.document()->datasets().count(QStringLiteral("q")));
        QCOMPARE(w.document()->datasets().size(), size_t(2));
        // (the "/" group, of datasets in no file, has no menu)
        view->clearSelection();
        view->topLevelItem(0)->setSelected(true);
        QVERIFY(!browser->createContextMenu());

        // the choice kept
        auto* group = browser->findChild<QPushButton*>(QStringLiteral("GroupButton"));
        for (QAction* a : group->menu()->actions())
            if (a->data() == QStringLiteral("type"))
                a->trigger();
        QCOMPARE(feusz::Preferences::instance().value(QStringLiteral("navtree_grouping")),
                 QVariant(QStringLiteral("type")));
        feusz::Preferences::instance().setValue(QStringLiteral("navtree_grouping"),
                                                QStringLiteral("none"));
    }

    // (Feusz, dataset hierarchy H2) the Folder grouping, the default: the
    // folders of the names as a tree, renamed and moved in the list; the
    // data editor's sheets by folder
    void dataFolders() {
        feusz::Preferences::instance().resetAll();
        QCOMPARE(feusz::Preferences::instance().value(QStringLiteral("navtree_grouping")),
                 QVariant(QStringLiteral("folder")));
        QCOMPARE(feusz::Preferences::instance().value(QStringLiteral("dataeditor_sheets")),
                 QVariant(QStringLiteral("folder")));
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        for (const char* n : {"run1/x", "run1/y", "run1/sub/z", "run2/x", "t"})
            ci.SetData(QLatin1String(n), QVariantList{1.0, 2.0});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("p")},
                                      {QStringLiteral("xData"), QStringLiteral("run2/x")}});
        DataBrowser browser(&doc);
        browser.show();
        QVERIFY(QTest::qWaitForWindowExposed(&browser));
        QCOMPARE(browser.grouping(), QStringLiteral("folder"));
        QTreeWidget* view = browser.view();
        std::function<QString(QTreeWidgetItem*)> rows = [&](QTreeWidgetItem* parent) {
            QStringList out;
            for (int i = 0; i < parent->childCount(); ++i) {
                QTreeWidgetItem* c = parent->child(i);
                out << (c->childCount() ? c->text(0) + u'[' + rows(c) + u']' : c->text(0));
            }
            return out.join(u',');
        };
        auto tree = [&] { return rows(view->invisibleRootItem()); };
        auto item = [&](const QString& path) -> QTreeWidgetItem* {
            for (QTreeWidgetItemIterator it(view); *it; ++it)
                if ((*it)->toolTip(0).section(u'\n', 0, 0) == path)
                    return *it;
            return nullptr;
        };
        auto names = [&] {
            QStringList out;
            for (const auto& kv : doc.datasets())
                out << kv.first;
            return out.join(u' ');
        };
        // (folders before datasets; rows show the last names, tips all)
        QCOMPARE(tree(), QStringLiteral("run1[sub[z],x,y],run2[x],t"));
        QVERIFY(item(QStringLiteral("run1/sub/z")));
        QCOMPARE(item(QStringLiteral("run1"))->text(3), QStringLiteral("3 dataset(s)"));

        // a folder's menu
        view->clearSelection();
        item(QStringLiteral("run1"))->setSelected(true);
        QCOMPARE(browser.selectedFolders(), QStringList{QStringLiteral("run1")});
        QVERIFY(browser.selectedNames().isEmpty());
        {
            std::unique_ptr<QMenu> menu(browser.createContextMenu());
            QVERIFY(menu);
            for (const char* a : {"FolderRename", "FolderMove", "FolderDelete", "FolderSelect"})
                QVERIFY2(menu->findChild<QAction*>(QLatin1String(a)), a);
            menu->findChild<QAction*>(QStringLiteral("FolderSelect"))->trigger();
            QCOMPARE(browser.selectedNames(),
                     (QStringList{QStringLiteral("run1/sub/z"), QStringLiteral("run1/x"),
                                  QStringLiteral("run1/y")}));
        }

        // renamed in its row: from its folder, "/" from the top, ".." up
        item(QStringLiteral("run1/x"))->setText(0, QStringLiteral("w"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("run1/w")));
        item(QStringLiteral("run1/y"))->setText(0, QStringLiteral("../q"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("q")));
        item(QStringLiteral("run1/sub/z"))->setText(0, QStringLiteral("/other/z"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("other/z")));
        QCOMPARE(names(), QStringLiteral("other/z q run1/w run2/x t"));
        // a folder: its datasets, the references following
        item(QStringLiteral("run2"))->setText(0, QStringLiteral("runB"));
        QTRY_VERIFY(doc.dataset(QStringLiteral("runB/x")));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p/xData")), QVariant(QStringLiteral("runB/x")));
        QCOMPARE(doc.undoDescription(), QStringLiteral("rename folder"));
        // (refused, into itself: nothing, the row as it was)
        item(QStringLiteral("runB"))->setText(0, QStringLiteral("runB/in"));
        QTest::qWait(50);
        QVERIFY(doc.dataset(QStringLiteral("runB/x")));
        QVERIFY(item(QStringLiteral("runB")));

        // moved: datasets by their last names, folders with what is in them
        QVERIFY(browser.moveToFolder({QStringLiteral("t"), QStringLiteral("q")},
                                     {QStringLiteral("other")}, QStringLiteral("run1")));
        QCOMPARE(names(), QStringLiteral("run1/other/z run1/q run1/t run1/w runB/x"));
        QCOMPARE(doc.undoDescription(), QStringLiteral("move datasets"));
        doc.undo();
        QCOMPARE(names(), QStringLiteral("other/z q run1/w runB/x t"));
        // (into itself: refused)
        QVERIFY(!browser.moveToFolder({}, {QStringLiteral("run1")}, QStringLiteral("run1/in")));

        // a folder closed stays closed
        item(QStringLiteral("run1"))->setExpanded(false);
        ci.SetData(QStringLiteral("run1/n"), QVariantList{1.0});
        QVERIFY(!item(QStringLiteral("run1"))->isExpanded());
        QVERIFY(item(QStringLiteral("runB"))->isExpanded());

        // deleted: the folder's datasets
        view->clearSelection();
        item(QStringLiteral("run1"))->setSelected(true);
        browser.deleteSelected();
        QCOMPARE(names(), QStringLiteral("other/z q runB/x t"));
        doc.undo();

        // the data editor's sheets: one for each folder with datasets;
        // new datasets made in the folder shown
        DataEditor d(&doc, &browser);
        QVERIFY(d.sheetsByFolder());
        QTabBar* sheets = d.sheets();
        QStringList tabs;
        for (int i = 0; i < sheets->count(); ++i)
            tabs << sheets->tabText(i);
        QCOMPARE(tabs, (QStringList{QStringLiteral("Selection"), QStringLiteral("other"),
                                    QStringLiteral("run1"), QStringLiteral("runB")}));
        sheets->setCurrentIndex(2);
        QCOMPARE(d.shownDatasets(), (QStringList{QStringLiteral("run1/n"), QStringLiteral("run1/w")}));
        QCOMPARE(d.sheetFolder(), QStringLiteral("run1"));
        QVERIFY(d.newColumn(QStringLiteral("k"), QStringLiteral("5")));
        QVERIFY(doc.dataset(QStringLiteral("run1/k")));
        QCOMPARE(d.addDataset(0), QStringLiteral("run1/new dataset"));
        // by tag, kept
        ci.TagDatasets(QStringLiteral("special"), QVariantList{QStringLiteral("q")});
        d.setSheetsByFolder(false);
        QCOMPARE(feusz::Preferences::instance().value(QStringLiteral("dataeditor_sheets")),
                 QVariant(QStringLiteral("tag")));
        QCOMPARE(sheets->count(), 2);
        QCOMPARE(sheets->tabText(1), QStringLiteral("special"));
    }

    // Veusz AboutDialog: the version and authors, the licence and the
    // software versions
    void aboutDialog() {
        QCoreApplication::setApplicationVersion(QStringLiteral("0.0.1"));
        feusz::app::AboutDialog d;
        const QString text = d.findChild<QLabel*>(QStringLiteral("AboutText"))->text();
        QVERIFY(text.contains(QLatin1String("Feusz 0.0.1")));
        QVERIFY(text.contains(QLatin1String("Jeremy Sanders")));
        // Feusz' (provisional) icon, drawn
        const QPixmap logo = d.findChild<QLabel*>(QStringLiteral("AboutLogo"))->pixmap();
        QCOMPARE(logo.size(), QSize(64, 64));
        const QImage image = logo.toImage();
        int painted = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                painted += qAlpha(image.pixel(x, y)) > 0;
        QVERIFY(painted > 64 * 64 / 2);
        QVERIFY(!feusz::app::appIcon().isNull());
        QVERIFY(feusz::app::AboutDialog::licenseText().contains(
            QLatin1String("GNU GENERAL PUBLIC LICENSE")));
        QVERIFY(text.contains(QLatin1String("the Feusz contributors")));
        // and the licences of what Feusz includes
        const QString others = feusz::app::AboutDialog::thirdPartyText();
        for (const char* part : {"Third-party components", "The HDF Group", "Mathis Rosenhauer",
                                 "Wenzel Jakob", "Danny Allen", "GNU LESSER GENERAL PUBLIC LICENSE"})
            QVERIFY2(others.contains(QLatin1String(part)), part);
        QVERIFY(d.findChild<QPushButton*>(QStringLiteral("ShowThirdParty")));
        const QString versions = feusz::app::AboutDialog::softwareVersions();
        QVERIFY(versions.startsWith(QLatin1String("Feusz version: 0.0.1\nQt version: ")));
        QVERIFY(versions.contains(QLatin1String("Python")));
        // the licence in its own window
        QTimer::singleShot(0, [] {
            for (QWidget* top : QApplication::topLevelWidgets())
                if (auto* e = top->findChild<QPlainTextEdit*>(QStringLiteral("LicenseText"))) {
                    QVERIFY(e->toPlainText().contains(QLatin1String("Version 3")));
                    top->close();
                }
        });
        d.findChild<QPushButton*>(QStringLiteral("ShowLicense"))->click();
        QCoreApplication::setApplicationVersion(QString());
    }

    // Veusz dropEvent(): a document dropped on the window is opened
    void dropDocument() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("dropped.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='dropped', autoadd=False)\n");
        }
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(tmp.filePath(QStringLiteral("data.csv"))),
                      QUrl::fromLocalFile(file)});
        QCOMPARE(MainWindow::droppedDocuments(&mime), QStringList{file});
        QMimeData text;
        text.setText(QStringLiteral("hello"));
        QVERIFY(MainWindow::droppedDocuments(&text).isEmpty());

        MainWindow w;
        QVERIFY(w.acceptDrops());
        QDragEnterEvent enter(DragPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(&w, &enter);
        QVERIFY(enter.isAccepted());
        QDragEnterEvent refused(DragPoint(10, 10), Qt::CopyAction, &text, Qt::LeftButton, {});
        refused.ignore();
        QApplication::sendEvent(&w, &refused);
        QVERIFY(!refused.isAccepted());
        QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(&w, &drop);
        QCOMPARE(QFileInfo(w.fileName()).fileName(), QStringLiteral("dropped.vsz"));
        QVERIFY(w.document()->resolveWidget(nullptr, QStringLiteral("/dropped")));
    }

    // Veusz' multiple selection: Edit > Select and Ctrl-click; the
    // settings all have edited together (one undo step); copy, hide, show
    // and delete act on all
    // Veusz TabbedFormatting, PropertyList and SettingLabel: formatting
    // in tabs by icon (made when shown, greyed while hidden) under a title
    // with an eye; names bold when changed, bold italic when the widgets
    // differ, with the setting's menu; a grouped setting among properties
    void formattingTabs() {
        using feusz::app::FormattingTabs;
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        const QString xy = QStringLiteral("/page1/graph1/xy1/");
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        auto* tabs = w.findChild<feusz::app::FormattingTabs*>();
        QVERIFY(tabs);
        const QStringList groups = tabs->groups();
        QCOMPARE(groups.value(0), QString()); // (Main)
        QVERIFY(groups.contains(QStringLiteral("PlotLine")));
        QVERIFY(!groups.contains(QStringLiteral("Color"))); // (a property)
        const int line = int(groups.indexOf(QStringLiteral("PlotLine")));
        QVERIFY(!tabs->tabIcon(line).isNull());
        QVERIFY(tabs->tabText(line).isEmpty());
        QCOMPARE(tabs->tabToolTip(line), QStringLiteral("Plot line"));
        // (only the tab shown has its editor)
        QCOMPARE(tabs->findChildren<PropertyEditor*>().size(), 1);
        PropertyEditor* main = tabs->currentEditor();
        QVERIFY(main->findChild<QToolButton*>(QStringLiteral("VisibilityButton")));
        const auto paths = [](PropertyEditor* e) {
            QStringList out;
            for (QTreeWidgetItemIterator it(e); *it; ++it)
                if (const QString p = (*it)->data(0, Qt::UserRole + 1).toString(); !p.isEmpty())
                    out << p;
            return out;
        };
        QCOMPARE(paths(main).constLast(), xy + QStringLiteral("hide")); // (last)
        QVERIFY(!paths(main).contains(xy + QStringLiteral("PlotLine/color")));
        QVERIFY(tabs->showGroup(QStringLiteral("PlotLine")));
        PropertyEditor* plotLine = tabs->currentEditor();
        QVERIFY(paths(plotLine).contains(xy + QStringLiteral("PlotLine/color")));
        QCOMPARE(paths(plotLine).constLast(), xy + QStringLiteral("PlotLine/hide"));
        // the eye hides the group; its tab says so
        plotLine->findChild<QToolButton*>(QStringLiteral("VisibilityButton"))->click();
        QTRY_VERIFY(w.document()
                        ->resolveSetting(nullptr, xy + QStringLiteral("PlotLine/hide"))
                        ->value()
                        .toBool());
        QVERIFY(tabs->tabToolTip(line).contains(QStringLiteral("hidden")));
        // another widget: the same tab
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("new"));
        QCOMPARE(tabs->currentIndex(), line);

        // labels: bold when changed, bold italic when the widgets differ;
        // what a setting is linked to in its tip
        ci.Set(xy + QStringLiteral("markerSize"), QStringLiteral("5pt"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("add"));
        QVERIFY(tabs->showGroup(QString()));
        const auto item = [&](PropertyEditor* e, const QString& path) -> QTreeWidgetItem* {
            for (QTreeWidgetItemIterator it(e); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toString() == path)
                    return *it;
            return nullptr;
        };
        QTreeWidgetItem* size = item(tabs->currentEditor(), xy + QStringLiteral("markerSize"));
        QVERIFY(size && size->font(0).bold() && size->font(0).italic());
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        size = item(tabs->currentEditor(), xy + QStringLiteral("markerSize"));
        QVERIFY(size->font(0).bold() && !size->font(0).italic());
        QVERIFY(!item(tabs->currentEditor(), xy + QStringLiteral("marker"))->font(0).bold());
        QVERIFY(tabs->showGroup(QStringLiteral("PlotLine")));
        QVERIFY(item(tabs->currentEditor(), xy + QStringLiteral("PlotLine/width"))
                    ->toolTip(0)
                    .contains(QStringLiteral("Linked to: /StyleSheet/Line/width")));

        // the menu: copied to the other xy, made the default style,
        // unlinked
        std::unique_ptr<QMenu> menu(
            tabs->currentEditor()->settingMenu(xy + QStringLiteral("PlotLine/width")));
        QVERIFY(menu->findChild<QAction*>(QStringLiteral("UnlinkSetting")));
        menu->findChild<QAction*>(QStringLiteral("UnlinkSetting"))->trigger();
        QVERIFY(w.document()
                    ->resolveSetting(nullptr, xy + QStringLiteral("PlotLine/width"))
                    ->state()
                    .value.has_value());
        QVERIFY(tabs->showGroup(QString()));
        menu.reset(tabs->currentEditor()->settingMenu(xy + QStringLiteral("markerSize")));
        QVERIFY(menu->findChild<QAction*>(QStringLiteral("ResetDefault")));
        QVERIFY(!menu->findChild<QAction*>(QStringLiteral("UnlinkSetting")));
        menu->findChild<QAction*>(QStringLiteral("CopyTypedWidgets"))->trigger();
        const auto text = [&](const QString& path) {
            return w.document()->resolveSetting(nullptr, path)->toUIText();
        };
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy2/markerSize")), QStringLiteral("5pt"));
        w.document()->undo();
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy2/markerSize")), QStringLiteral("3pt"));
        menu.reset(tabs->currentEditor()->settingMenu(xy + QStringLiteral("markerSize")));
        menu->findChild<QAction*>(QStringLiteral("UseAsDefaultStyle"))->trigger();
        QCOMPARE(text(QStringLiteral("/StyleSheet/xy/markerSize")), QStringLiteral("5pt"));
        QVERIFY(!w.document()
                     ->resolveSetting(nullptr, xy + QStringLiteral("markerSize"))
                     ->hasExplicitState());
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy2/markerSize")), QStringLiteral("5pt"));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("make default style"));

        menu.reset();
        // Veusz DataColor, among the properties: (Feusz, colour design §2)
        // a heading, Color mapping, closed, with all its fields whatever the
        // parts' modes: Series value, then Point values
        PropertyEditor* props = nullptr;
        for (PropertyEditor* e : w.findChildren<PropertyEditor*>())
            if (!tabs->isAncestorOf(e))
                props = e;
        QVERIFY(props);
        QTreeWidgetItem* mapping = nullptr;
        const auto findMapping = [&] {
            mapping = nullptr;
            for (int i = 0; i < props->topLevelItemCount(); ++i)
                if (props->topLevelItem(i)->text(0) == QLatin1String("Color mapping"))
                    mapping = props->topLevelItem(i);
            return mapping != nullptr;
        };
        const auto checkMapping = [&] {
            QVERIFY(findMapping());
            QVERIFY(!mapping->isExpanded());
            QVERIFY(mapping->data(0, Qt::UserRole + 1).toString().isEmpty()); // (no field)
            QCOMPARE(mapping->child(0)->data(0, Qt::UserRole + 1).toString(),
                     xy + QStringLiteral("Color/value"));
            QCOMPARE(mapping->child(0)->text(0), QStringLiteral("Series value"));
            QCOMPARE(mapping->child(1)->data(0, Qt::UserRole + 1).toString(),
                     xy + QStringLiteral("Color/points"));
            QCOMPARE(mapping->child(1)->text(0), QStringLiteral("Point values"));
            QVERIFY(item(props, xy + QStringLiteral("Color/min")));
        };
        checkMapping(); // (Fixed: "auto")
        QVERIFY(props->rootIsDecorated());
        ci.Set(xy + QStringLiteral("MarkerFill/color"), QStringLiteral("auto:viridis"));
        checkMapping(); // (Series)
        ci.Set(xy + QStringLiteral("MarkerFill/colorMap"), QStringLiteral("viridis"));
        checkMapping(); // (Points)
        ci.Set(xy + QStringLiteral("MarkerFill/colorMap"), QStringLiteral("none"));
        for (const char* part : {"PlotLine", "MarkerFill", "ErrorBarLine"})
            ci.Set(xy + QLatin1String(part) + QStringLiteral("/color"), QStringLiteral("red"));
        checkMapping(); // (Fixed)

        // (3B) Apply to the other parts, with both widgets selected: in
        // each, from its own setting
        ci.Set(QStringLiteral("/page1/graph1/xy2/PlotLine/color"), QStringLiteral("blue"));
        // (xy1's marker fill in Points: from the line, no colour map, Fixed)
        ci.Set(QStringLiteral("/page1/graph1/xy1/MarkerFill/colorMap"), QStringLiteral("viridis"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("add"));
        QVERIFY(tabs->showGroup(QStringLiteral("PlotLine")));
        {
            std::unique_ptr<QMenu> apply(
                tabs->currentEditor()->settingMenu(xy + QStringLiteral("PlotLine/color")));
            apply->findChild<QAction*>(QStringLiteral("ApplyToOtherParts"))->trigger();
        }
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy1/MarkerLine/color")), QStringLiteral("red"));
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy2/MarkerLine/color")), QStringLiteral("blue"));
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy1/MarkerFill/color")), QStringLiteral("red"));
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy1/MarkerFill/colorMap")), QStringLiteral("none"));
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy2/ErrorBarLine/color")),
                 QStringLiteral("blue"));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("apply to the other parts"));
        // (no column titles, as Veusz)
        QVERIFY(props->isHeaderHidden());
        QVERIFY(tabs->currentEditor()->isHeaderHidden());
    }

    // (Feusz) with several widgets selected, an editor shows the first
    // one's value: leaving it sets nothing, typing or choosing sets all
    void multipleSelectionLeaving() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        const auto text = [&](const QString& path) {
            return w.document()->resolveSetting(nullptr, path)->toUIText();
        };
        const auto lineEdit = [&](const QString& path) -> QLineEdit* {
            QWidget* e = editorOf(w, path);
            if (auto* combo = qobject_cast<QComboBox*>(e))
                return combo->lineEdit();
            return e ? e->findChild<QLineEdit*>() : nullptr;
        };
        const auto settle = [] {
            for (int i = 0; i < 3; ++i)
                QApplication::processEvents();
        };

        // an editable choice (AxisBound): the axes' min
        const QString xmin = QStringLiteral("/page1/graph1/x/min");
        const QString ymin = QStringLiteral("/page1/graph1/y/min");
        ci.Set(ymin, 5.0);
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/y"), QStringLiteral("add"));
        QCOMPARE(w.selectedWidgets().size(), size_t(2));
        QLineEdit* box = lineEdit(xmin);
        QVERIFY(box);
        QCOMPARE(box->text(), QStringLiteral("Auto"));
        const QString undo = w.document()->undoDescription();
        emit box->editingFinished();
        settle();
        QCOMPARE(text(ymin), QStringLiteral("5"));
        QCOMPARE(w.document()->undoDescription(), undo);
        box->setText(QStringLiteral("2"));
        box->setModified(true);
        emit box->editingFinished();
        QTRY_COMPARE(text(ymin), QStringLiteral("2"));
        QCOMPARE(text(xmin), QStringLiteral("2"));

        // choosing from a dataset list sets all
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("/page1/graph1/xy2/xData"), QStringLiteral("[1, 2]"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/graph1/xy2"), QStringLiteral("add"));
        auto* combo = qobject_cast<QComboBox*>(editorOf(w, QStringLiteral("/page1/graph1/xy1/xData")));
        if (!combo)
            combo = editorOf(w, QStringLiteral("/page1/graph1/xy1/xData"))->findChild<QComboBox*>();
        QVERIFY(combo);
        const int a = combo->findText(QStringLiteral("a"));
        QVERIFY(a >= 0);
        combo->setCurrentIndex(a);
        emit combo->activated(a);
        QTRY_COMPARE(text(QStringLiteral("/page1/graph1/xy2/xData")), QStringLiteral("a"));
        QCOMPARE(text(QStringLiteral("/page1/graph1/xy1/xData")), QStringLiteral("a"));

        // a multi-line box: the pages' notes
        ci.To(QStringLiteral("/"));
        ci.Add(QStringLiteral("page"));
        ci.Set(QStringLiteral("/page1/notes"), QStringLiteral("one"));
        ci.Set(QStringLiteral("/page2/notes"), QStringLiteral("two"));
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page2"), QStringLiteral("add"));
        QTRY_VERIFY(qobject_cast<feusz::app::MultiLineEdit*>(
            editorOf(w, QStringLiteral("/page1/notes"))));
        auto* notes = qobject_cast<feusz::app::MultiLineEdit*>(
            editorOf(w, QStringLiteral("/page1/notes")));
        QCOMPARE(notes->toPlainText(), QStringLiteral("one"));
        emit notes->focusLost();
        settle();
        QCOMPARE(text(QStringLiteral("/page2/notes")), QStringLiteral("two"));
        notes->setPlainText(QStringLiteral("both"));
        notes->document()->setModified(true); // (as typing does)
        emit notes->focusLost();
        QTRY_COMPARE(text(QStringLiteral("/page2/notes")), QStringLiteral("both"));
        QCOMPARE(text(QStringLiteral("/page1/notes")), QStringLiteral("both"));
    }

    void multipleSelection() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("function"));
        auto paths = [&] {
            QStringList out;
            for (const feusz::Widget* s : w.selectedWidgets())
                out << s->path();
            return out;
        };
        auto propertyNames = [&](const char* dock) {
            QStringList out;
            auto* p = w.findChild<QDockWidget*>(QLatin1String(dock))->findChild<PropertyEditor*>();
            for (QTreeWidgetItemIterator it(p); *it; ++it)
                out << (*it)->data(0, Qt::UserRole + 1).toString().section(u'/', -2);
            return out;
        };
        auto editor = [&](const QString& settingPath) -> QWidget* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == settingPath)
                        return feusz::app::PropertyEditor::valueEditor(p->itemWidget(*it, 1));
            return nullptr;
        };
        auto hidden = [&](const char* path) {
            return w.document()
                ->resolveSetting(nullptr, QLatin1String(path) + QStringLiteral("/hide"))
                ->value()
                .toBool();
        };

        // Edit > Select > All 'xy' widgets
        w.selectWidget(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("new"));
        auto* select = w.findChild<QMenu*>(QStringLiteral("EditSelect"));
        w.updateSelectMenu(select);
        QCOMPARE(select->actions().size(), 5);
        QCOMPARE(select->actions()[0]->text(), QStringLiteral("All 'xy' widgets"));
        QCOMPARE(select->actions()[4]->text(),
                 QStringLiteral("All widgets called 'xy1' on page 'page1'"));
        select->actions()[0]->trigger();
        QCOMPARE(paths(), QStringList({QStringLiteral("/page1/graph1/xy1"),
                                       QStringLiteral("/page1/graph1/xy2")}));

        // the settings of both, edited together
        QVERIFY(propertyNames("PropertiesDock").contains(QStringLiteral("xy1/xData")));
        auto* hide = qobject_cast<QCheckBox*>(editor(QStringLiteral("/page1/graph1/xy1/hide")));
        QVERIFY(hide);
        hide->setChecked(true);
        QTRY_VERIFY(hidden("/page1/graph1/xy1") && hidden("/page1/graph1/xy2"));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("change settings"));
        QCOMPARE(paths().size(), 2); // (kept as the tree is rebuilt)
        w.findChild<QAction*>(QStringLiteral("EditShow"))->trigger();
        QVERIFY(!hidden("/page1/graph1/xy1") && !hidden("/page1/graph1/xy2"));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("show widgets"));

        // leaving a box that shows the first widget's value sets nothing;
        // what is typed into it is set to both
        const auto setting = [&](const char* path) {
            return w.document()->resolveSetting(nullptr, QLatin1String(path))->toUIText();
        };
        ci.Set(QStringLiteral("/page1/graph1/xy2/xData"), QStringLiteral("[1, 2]"));
        QTRY_VERIFY(editor(QStringLiteral("/page1/graph1/xy1/xData")));
        const auto xData = [&] {
            QWidget* e = editor(QStringLiteral("/page1/graph1/xy1/xData"));
            auto* combo = qobject_cast<QComboBox*>(e);
            return combo ? combo->lineEdit() : e->findChild<QLineEdit*>();
        };
        QLineEdit* box = xData();
        QVERIFY(box);
        const QString undo = w.document()->undoDescription();
        emit box->editingFinished();
        QApplication::processEvents();
        QCOMPARE(setting("/page1/graph1/xy2/xData"), QStringLiteral("[1, 2]"));
        QCOMPARE(w.document()->undoDescription(), undo);
        box->setText(QStringLiteral("[3, 4]"));
        box->setModified(true);
        emit box->editingFinished();
        QTRY_COMPARE(setting("/page1/graph1/xy2/xData"), QStringLiteral("[3, 4]"));
        QCOMPARE(setting("/page1/graph1/xy1/xData"), QStringLiteral("[3, 4]"));
        QCOMPARE(paths().size(), 2);

        // with a function: only what both have
        auto* view = w.findChild<PageView*>();
        emit view->widgetClicked(QStringLiteral("/page1/graph1/function1"), Qt::ControlModifier);
        QCOMPARE(paths().size(), 3);
        QVERIFY(!propertyNames("PropertiesDock").contains(QStringLiteral("xy1/xData")));
        QVERIFY(propertyNames("PropertiesDock").contains(QStringLiteral("xy1/key")));
        // (a formatting tab for each group they all have)
        const QStringList tabs = w.findChild<feusz::app::FormattingTabs*>()->groups();
        QVERIFY(tabs.contains(QStringLiteral("FillBelow")));
        QVERIFY(!tabs.contains(QStringLiteral("MarkerFill")));
        // Ctrl-click again: left out
        emit view->widgetClicked(QStringLiteral("/page1/graph1/function1"), Qt::ControlModifier);
        QCOMPARE(paths().size(), 2);

        // copied together; deleted together, in one step
        w.findChild<QAction*>(QStringLiteral("EditCopy"))->trigger();
        const QByteArray copied = QApplication::clipboard()->mimeData()->data(
            QStringLiteral("text/x-vnd.veusz-widget-3"));
        QVERIFY2(copied.startsWith("2\n") && copied.contains("'/page1/graph1/xy2'"),
                 copied.constData());
        w.findChild<QAction*>(QStringLiteral("EditDelete"))->trigger();
        QCOMPARE(w.document()->root()->children().front()->children().front()->children().size(),
                 size_t(3)); // (x, y and the function left)
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("delete widgets"));
        w.document()->undo();
        QVERIFY(w.document()->resolveWidget(nullptr, QStringLiteral("/page1/graph1/xy2")));

        // a click alone selects just that one
        emit view->widgetClicked(QStringLiteral("/page1/graph1/xy2"), {});
        QCOMPARE(paths(), QStringList{QStringLiteral("/page1/graph1/xy2")});
    }

    // Veusz VersionCheckThread: the latest release read from GitHub's
    // reply (a local server here), at most once a day, kept, and offered in
    // the Help menu when newer; off if the preference says so
    void updateCheck() {
        using feusz::app::UpdateCheck;
        QCOMPARE(UpdateCheck::parseLatest(R"({"tag_name": "v1.2.3"})"), QStringLiteral("1.2.3"));
        QCOMPARE(UpdateCheck::parseLatest(R"({"tag_name": "2.0"})"), QStringLiteral("2.0"));
        QCOMPARE(UpdateCheck::parseLatest(R"({"tag_name": "v2.0", "prerelease": true})"),
                 QString());
        QCOMPARE(UpdateCheck::parseLatest(R"({"tag_name": "v2.0-rc1"})"), QString());
        QCOMPARE(UpdateCheck::parseLatest(R"({"message": "Not Found"})"), QString());
        QCOMPARE(UpdateCheck::parseLatest("<html>"), QString());
        QVERIFY(UpdateCheck::isNewer(QStringLiteral("1.10"), QStringLiteral("1.9")));
        QVERIFY(!UpdateCheck::isNewer(QStringLiteral("0.0.1"), QStringLiteral("0.0.1")));
        QVERIFY(!UpdateCheck::isNewer(QString(), QStringLiteral("0.0.1")));
        QVERIFY(UpdateCheck::defaultUrl().toString().endsWith(QLatin1String("/releases/latest")));

        auto& prefs = feusz::Preferences::instance();
        const QDate today = QDate::currentDate();
        QVERIFY(UpdateCheck::shouldFetch(today));

        // a server answering as GitHub does, counting the requests
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        QByteArray body = R"({"tag_name": "v99.0", "draft": false})";
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                if (!socket->peek(4096).contains("\r\n\r\n"))
                    return;
                socket->readAll();
                ++requests;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                              "Connection: close\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        const QUrl url(QStringLiteral("http://127.0.0.1:%1/latest").arg(server.serverPort()));
        QCoreApplication::setApplicationVersion(QStringLiteral("0.0.1"));

        {
            MainWindow w;
            auto* update = w.findChild<QAction*>(QStringLiteral("HelpUpdate"));
            QVERIFY(!update->isVisible());
            w.startUpdateCheck(url);
            QTRY_VERIFY(update->isVisible());
            QCOMPARE(update->text(), QStringLiteral("Download new Feusz 99.0"));
            QCOMPARE(requests, 1);
            QCOMPARE(prefs.value(QStringLiteral("vercheck_latest")).toString(),
                     QStringLiteral("99.0"));
            QCOMPARE(prefs.value(QStringLiteral("vercheck_last_done")).toString(),
                     today.toString(Qt::ISODate));
            QVERIFY(!UpdateCheck::shouldFetch(today));
            QVERIFY(UpdateCheck::shouldFetch(today.addDays(1)));
        }
        {
            // the same day: offered from what was kept, without asking
            MainWindow w;
            auto* update = w.findChild<QAction*>(QStringLiteral("HelpUpdate"));
            w.startUpdateCheck(url);
            QTRY_VERIFY(update->isVisible());
            QCOMPARE(requests, 1);
        }
        {
            // a failed reply changes nothing; an older release offers none
            prefs.reset(QStringLiteral("vercheck_last_done"));
            prefs.reset(QStringLiteral("vercheck_latest"));
            body = R"({"tag_name": "v0.0.1"})";
            MainWindow w;
            auto* update = w.findChild<QAction*>(QStringLiteral("HelpUpdate"));
            w.startUpdateCheck(url);
            QTRY_COMPARE(requests, 2);
            QTest::qWait(100);
            QVERIFY(!update->isVisible());
            prefs.reset(QStringLiteral("vercheck_last_done"));
            w.startUpdateCheck(QUrl(QStringLiteral("http://127.0.0.1:1/none")));
            QTest::qWait(300);
            QVERIFY(!update->isVisible());
        }
        {
            // turned off in the preferences: not asked
            feusz::app::PreferencesDialog d;
            auto* off = d.findChild<QCheckBox*>(QStringLiteral("NoVersionCheck"));
            QVERIFY(!off->isChecked());
            off->setChecked(true);
            d.accept();
        }
        QVERIFY(!UpdateCheck::shouldFetch(today.addDays(5)));
        prefs.setValue(QStringLiteral("vercheck_latest"), QStringLiteral("99.0"));
        prefs.reset(QStringLiteral("vercheck_last_done"));
        MainWindow w;
        w.startUpdateCheck(url);
        QTest::qWait(300);
        QCOMPARE(requests, 2);
        QVERIFY(!w.findChild<QAction*>(QStringLiteral("HelpUpdate"))->isVisible());

        QCoreApplication::setApplicationVersion(QString());
        for (const char* k : {"vercheck_disabled", "vercheck_last_done", "vercheck_latest"})
            prefs.reset(QLatin1String(k));
    }

    // Veusz' toolbars and icons: the main, data, view, insert and edit
    // toolbars; the New and Zoom buttons run what was last chosen from
    // their menus; the icon size and the window's state kept
    void toolbars() {
        auto& prefs = feusz::Preferences::instance();
        QVERIFY(!feusz::app::icon(QStringLiteral("kde-document-open")).isNull());
        QVERIFY(feusz::app::icon(QStringLiteral("no-such-icon")).isNull());
        // (drawn from the SVG)
        const QImage drawn =
            feusz::app::icon(QStringLiteral("button_graph")).pixmap(32, 32).toImage();
        QCOMPARE(drawn.size(), QSize(32, 32));
        int painted = 0;
        for (int y = 0; y < drawn.height(); ++y)
            for (int x = 0; x < drawn.width(); ++x)
                painted += drawn.pixelColor(x, y).alpha() > 0;
        QVERIFY2(painted > 50, qPrintable(QString::number(painted)));

        QStringList saved;
        {
            MainWindow w;
            QStringList names;
            for (QToolBar* t : w.findChildren<QToolBar*>(Qt::FindDirectChildrenOnly)) {
                names << t->objectName();
                QCOMPARE(t->iconSize(), QSize(24, 24));
            }
            QCOMPARE(names, (QStringList{QStringLiteral("MainToolbar"), QStringLiteral("ModeToolbar")}));
            auto* bar = w.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
            for (QAction* a : bar->actions())
                QVERIFY2(a->isSeparator() || qobject_cast<QWidgetAction*>(a) || !a->icon().isNull(),
                         qPrintable(a->text()));
            for (QToolButton* b :
                 bar->findChild<QWidget*>(QStringLiteral("ClickModes"))->findChildren<QToolButton*>())
                QVERIFY(!b->icon().isNull());
            QVERIFY(!w.findChild<QAction*>(QStringLiteral("FileOpen"))->icon().isNull());
            // the axis button's menu adds one
            QMenu* axes = w.findChild<QAction*>(QStringLiteral("InsertAxisMenu"))->menu();
            emit axes->aboutToShow();
            axes->actions().first()->trigger();
            QVERIFY2(w.selectedWidgetPath().endsWith(QLatin1String("/axis1")),
                     qPrintable(w.selectedWidgetPath()));

            // smaller icons, and a toolbar hidden, kept for the next window
            {
                feusz::app::PreferencesDialog d;
                auto* size = d.findChild<QComboBox*>(QStringLiteral("ToolbarIconSize"));
                QCOMPARE(size->currentText(), QStringLiteral("24"));
                size->setCurrentIndex(size->findText(QStringLiteral("16")));
                d.accept();
            }
            w.setToolbarIconSize(prefs.value(QStringLiteral("toolbar_size")).toInt());
            QCOMPARE(bar->iconSize(), QSize(16, 16));
            w.show();
            QVERIFY(QTest::qWaitForWindowExposed(&w));
            bar->hide();
            // (what closing does, once the changes are saved or not)
            w.saveWindowState();
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.findChild<QToolBar*>(QStringLiteral("MainToolbar"))->isHidden());
        QVERIFY(!w.findChild<QToolBar*>(QStringLiteral("ModeToolbar"))->isHidden());
        QCOMPARE(w.findChild<QToolBar*>(QStringLiteral("MainToolbar"))->iconSize(), QSize(16, 16));
        for (const char* k : {"toolbar_size", "geometry_mainwindow", "geometry_mainwindowstate"})
            prefs.reset(QLatin1String(k));
    }

    // Plan §7.5 stage 3: copied, the part copied also goes as a plot for
    // OLE containers (Word): one page of it, drawn as its picture; none
    // for widgets of several pages
    void copyOlePlot() {
#ifndef Q_OS_WIN
        QSKIP("OLE containers are on Windows");
#else
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("copied.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('x', [1.0, 2.0, 3.0])\nSetData('y', [3.0, 1.0, 2.0])\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1')\nTo('graph1')\n"
                    "Add('xy', name='xy1', autoadd=False)\nTo('..')\nTo('..')\n"
                    "Add('page', name='page2', autoadd=False)\nTo('page2')\n"
                    "Add('graph', name='graph1')\nTo('graph1')\n"
                    "Set('leftMargin', '3cm')\n"
                    "Add('xy', name='xy1', autoadd=False)\nTo('..')\n"
                    "Add('label', name='label1', autoadd=False)\n"
                    "Set('label1/label', 'not copied')\nTo('..')\n");
        }
        MainWindow w;
        QVERIFY(w.openFile(file, false));
        auto* copy = w.findChild<QAction*>(QStringLiteral("EditCopy"));
        const auto copied = [&](QString& document, QByteArray& presentation) {
            const QMimeData* mime = QApplication::clipboard()->mimeData();
            if (!mime || !mime->hasFormat(QStringLiteral("text/x-vnd.veusz-widget-3")))
                return false;
            const QByteArray bytes = mime->data(QLatin1String(feusz::app::kOlePlotMimeType));
            if (bytes.isEmpty())
                return false;
            QDataStream input(bytes);
            input.setVersion(QDataStream::Qt_6_8);
            input >> document >> presentation;
            return mime->data(QStringLiteral("image/x-emf")) == presentation;
        };

        // the graph of the second page: a page as large as what it draws
        w.selectWidget(QStringLiteral("/page2/graph1"), QStringLiteral("new"));
        copy->trigger();
        QString document;
        QByteArray presentation;
        QVERIFY(copied(document, presentation));
        feusz::Document plot;
        QVERIFY(feusz::loadCommandScript(plot, document).ok);
        const auto pages = feusz::render::pages(plot);
        QCOMPARE(pages.size(), size_t(1));
        QCOMPARE(pages.front()->name(), QStringLiteral("page2"));
        const QSizeF size = feusz::render::pageSize(plot, *pages.front());
        const QSizeF whole = feusz::render::pageSize(
            *w.document(), *w.document()->resolveWidget(nullptr, QStringLiteral("/page2")));
        QVERIFY(size.width() < whole.width() && size.height() < whole.height());
        // (what was not copied hidden)
        QVERIFY(plot.resolveWidget(nullptr, QStringLiteral("/page2/label1"))
                    ->settings()
                    .setting(QStringLiteral("hide"))
                    ->value()
                    .toBool());
        // (titled as by Copy as Image: the file's name)
        QCOMPARE(presentation,
                 feusz::render::writeEmf(feusz::render::renderPage(plot, *pages.front()).list,
                                         feusz::render::EmfOptions{QStringLiteral("copied")}));

        // and pictures for other programs, made when pasted: PNG, a bitmap
        // (not SVG, nor PNG by Office's name: Word pastes those, not the plot)
        {
            const QMimeData* mime = QApplication::clipboard()->mimeData();
            // (the plot offered first, or Word pastes a picture)
            QCOMPARE(mime->formats().value(0), QLatin1String(feusz::app::kOlePlotMimeType));
            QVERIFY(!mime->hasFormat(QStringLiteral("image/svg+xml")));
            QVERIFY(!mime->hasFormat(QStringLiteral("PNG")));
            QVERIFY(mime->data(QStringLiteral("image/svg+xml")).isEmpty());
            QImage png;
            QVERIFY(png.loadFromData(mime->data(QStringLiteral("image/png")), "PNG"));
            QCOMPARE(qvariant_cast<QImage>(mime->imageData()).size(), png.size());
            // (as large as the part copied, at the export resolution)
            const double dpi =
                feusz::Preferences::instance().value(QStringLiteral("export_DPI")).toDouble();
            QVERIFY(std::abs(png.width() - size.width() / 72 * dpi) <= 1);
        }

        // a page: as it is
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        copy->trigger();
        QVERIFY(copied(document, presentation));
        feusz::Document page;
        QVERIFY(feusz::loadCommandScript(page, document).ok);
        QCOMPARE(page.root()->childNames(), QStringList{QStringLiteral("page1")});

        // widgets of two pages: copied, but not as a plot
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page2/graph1"), QStringLiteral("add"));
        QCOMPARE(w.selectedWidgets().size(), size_t(2));
        copy->trigger();
        QVERIFY(!copied(document, presentation));
        QVERIFY(QApplication::clipboard()
                    ->mimeData()
                    ->data(QStringLiteral("text/x-vnd.veusz-widget-3"))
                    .startsWith("2\n"));
        // (said so: nothing for other programs)
        QVERIFY(!QApplication::clipboard()->mimeData()->hasFormat(QStringLiteral("image/png")));
        QVERIFY(w.statusBar()->currentMessage().contains(QLatin1String("more than one page")));
#endif
    }

    // Veusz edit.copy_as_image (with PR #842): the page as SVG, PNG, a
    // bitmap and EMF on the clipboard, the bitmaps at the export DPI
    void copyAsImage() {
        auto& prefs = feusz::Preferences::instance();
        prefs.setValue(QStringLiteral("export_DPI"), 50);
        MainWindow w;
        w.findChild<QAction*>(QStringLiteral("EditCopyAsImage"))->trigger();
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        QVERIFY(mime);
        QVERIFY(mime->data(QStringLiteral("image/svg+xml")).contains("<svg"));
        QImage png;
        QVERIFY(png.loadFromData(mime->data(QStringLiteral("image/png")), "PNG"));
        QCOMPARE(png.width(), 295); // (15 cm at 50 dpi)
        // (PR #842) a bitmap, CF_DIB on Windows, and EMF
        QCOMPARE(qvariant_cast<QImage>(mime->imageData()).size(), png.size());
        const QByteArray emf = mime->data(QStringLiteral("image/x-emf"));
        QVERIFY(emf.size() > 108);
        QCOMPARE(emf.mid(40, 4), QByteArray(" EMF"));
        QCOMPARE(w.findChild<QAction*>(QStringLiteral("EditCopyAsImage"))->shortcut(),
                 QKeySequence(QStringLiteral("Ctrl+Shift+C")));
        // (plan §7.5 stage 2) pasted into Feusz: the page, as widgets
        QVERIFY(mime->data(QStringLiteral("text/x-vnd.veusz-widget-3")).startsWith("1\npage\n"));
        const size_t pages = w.document()->root()->children().size();
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        tree->setCurrentIndex(tree->model()->index(0, 0));
        w.findChild<QAction*>(QStringLiteral("EditPaste"))->trigger();
        QCOMPARE(w.document()->root()->children().size(), pages + 1);
        // a huge resolution: bitmaps limited to 64 million pixels
        prefs.setValue(QStringLiteral("export_DPI"), 10000);
        w.findChild<QAction*>(QStringLiteral("EditCopyAsImage"))->trigger();
        const auto* page =
            qobject_cast<const feusz::app::PageImageMime*>(QApplication::clipboard()->mimeData());
        QVERIFY(page);
        const double dpi = page->bitmapDpi();
        QVERIFY(dpi < 10000);
        const QSizeF inches = w.findChild<PageView*>()->displayList().pageSize() / 72.0;
        QVERIFY(qAbs(inches.width() * inches.height() * dpi * dpi - 64e6) < 1e3);
        prefs.reset(QStringLiteral("export_DPI"));
    }

    // plan §8.2 (as PowerPoint): a label double-clicked is edited where it
    // is drawn; Enter sets the text as one step, Esc leaves it
    void editLabelInPlace() {
        MainWindow w;
        w.resize(1000, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("label"), {{QStringLiteral("name"), QStringLiteral("l")}});
        ci.Set(QStringLiteral("l/label"), QStringLiteral("Hello"));
        ci.Set(QStringLiteral("l/xPos"), QVariantList{0.2});
        ci.Set(QStringLiteral("l/yPos"), QVariantList{0.9});
        auto* view = w.findChild<PageView*>();
        w.selectWidget(QStringLiteral("/page1/l"), QStringLiteral("new"));
        QTRY_COMPARE(view->labelBoxes().size(), size_t(1));
        const QRectF r = view->labelBoxes()[0];
        const QPoint at = view->viewPos(r.center()).toPoint();
        const auto label = [&] { return ci.Get(QStringLiteral("/page1/l/label")).toString(); };

        QTest::mouseDClick(view, Qt::LeftButton, {}, at);
        QLineEdit* editor = view->labelEditor();
        QVERIFY(editor);
        QCOMPARE(editor->text(), QStringLiteral("Hello"));
        QCOMPARE(editor->selectedText(), QStringLiteral("Hello"));
        editor->setText(QStringLiteral("Hello world"));
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(label(), QStringLiteral("Hello world"));
        QVERIFY(!view->labelEditor());
        QCOMPARE(ci.Get(QStringLiteral("/page1/l/xPos")).toList()[0].toDouble(), 0.2);
        w.document()->undo();
        QCOMPARE(label(), QStringLiteral("Hello"));

        // Esc: left as it was
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1/l"));
        QVERIFY(view->editLabelAt(at));
        view->labelEditor()->setText(QStringLiteral("Bye"));
        QTest::keyClick(view->labelEditor(), Qt::Key_Escape);
        QVERIFY(!view->labelEditor());
        QCOMPARE(label(), QStringLiteral("Hello"));
        // (nothing else there)
        QVERIFY(!view->editLabelAt(view->viewPos(QPointF(1, 1))));
    }

    // plan §8.2 (as PowerPoint): Bring to Front and Send to Back, and the
    // page's menu for the widgets selected
    void pageOrder() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r1")}});
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r2")}});
        const auto order = [&] {
            QStringList names;
            for (const auto& c :
                 w.document()->resolveWidget(nullptr, QStringLiteral("/page1"))->children())
                names << c->name();
            return names.join(u',');
        };
        QCOMPARE(order(), QStringLiteral("graph1,r1,r2"));
        // (the first drawn last, on top: the two keep their order)
        w.selectWidget(QStringLiteral("/page1/r1"), QStringLiteral("new"));
        w.selectWidget(QStringLiteral("/page1/r2"), QStringLiteral("add"));
        auto* front = w.findChild<QAction*>(QStringLiteral("EditToFront"));
        auto* back = w.findChild<QAction*>(QStringLiteral("EditToBack"));
        QVERIFY(front && back && front->isEnabled());
        front->trigger();
        QCOMPARE(order(), QStringLiteral("r1,r2,graph1"));
        QCOMPARE(w.document()->undoDescription(), QStringLiteral("bring to front"));
        back->trigger();
        QCOMPARE(order(), QStringLiteral("graph1,r1,r2"));
        w.document()->undo();
        QCOMPARE(order(), QStringLiteral("r1,r2,graph1"));

        // the page's menu: the commands for them first, then the page's
        std::unique_ptr<QMenu> menu(w.createPageMenu(true));
        QStringList texts;
        for (QAction* a : menu->actions())
            texts << a->text();
        QCOMPARE(menu->actions().first(), w.findChild<QAction*>(QStringLiteral("EditCut")));
        QVERIFY(texts.contains(QStringLiteral("D&uplicate")));
        QVERIFY(texts.contains(QStringLiteral("Zoom")));
        auto* orderMenu = menu->findChild<QMenu*>(QStringLiteral("PageOrder"));
        QVERIFY(orderMenu);
        QCOMPARE(orderMenu->actions().first(), front);
        QCOMPARE(orderMenu->actions().last(), back);
        // ... none with only the page chosen
        w.selectWidget(QStringLiteral("/page1"), QStringLiteral("new"));
        menu.reset(w.createPageMenu(true));
        QVERIFY(!menu->findChild<QMenu*>(QStringLiteral("PageOrder")));
    }

    // Veusz PlotWindow.contextMenuEvent(): zoom, pages, drawing again,
    // full screen and antialiasing
    void pageMenu() {
        MainWindow w;
        std::unique_ptr<QMenu> menu(w.createPageMenu());
        QStringList texts;
        QAction* antialias = nullptr;
        for (QAction* a : menu->actions()) {
            texts << a->text();
            if (a->text() == QLatin1String("Antialias"))
                antialias = a;
            if (a->text() == QLatin1String("Zoom"))
                QCOMPARE(a->menu()->actions().size(), 6);
        }
        QVERIFY2(texts.contains(QStringLiteral("Zoom")), qPrintable(texts.join(u',')));
        QVERIFY(texts.contains(QStringLiteral("&Next page")));
        QVERIFY(texts.contains(QStringLiteral("Force update")));
        QVERIFY(texts.contains(QStringLiteral("Full screen")));
        QVERIFY(antialias && antialias->isChecked());
        antialias->trigger();
        auto& prefs = feusz::Preferences::instance();
        QCOMPARE(prefs.value(QStringLiteral("plot_antialias")), QVariant(false));
        for (QAction* a : menu->actions())
            if (a->text() == QLatin1String("Force update"))
                a->trigger();
        QVERIFY(!w.findChild<PageView*>()->displayList().items().empty());
        prefs.reset(QStringLiteral("plot_antialias"));
    }

    // Veusz PlotWindow updateintervals ("Updates" in the page menu, and
    // Preferences): the page drawn at once, every so often, or only when
    // forced
    void pageUpdates() {
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* view = w.findChild<PageView*>();
        QCOMPARE(view->updateInterval(), -1);
        auto& prefs = feusz::Preferences::instance();
        std::unique_ptr<QMenu> menu(w.createPageMenu());
        auto* updates = menu->findChild<QMenu*>(QStringLiteral("ViewUpdates"));
        QVERIFY(updates);
        QCOMPARE(updates->actions().size(), 9);
        QAction* disable = updates->actions().at(0);
        QCOMPARE(disable->text(), QStringLiteral("Disable"));
        QVERIFY(updates->actions().at(1)->isChecked()); // On document change

        feusz::CommandInterface ci(*w.document());
        auto items = [&] { return view->displayList().items().size(); };
        const size_t before = items();
        // disabled: not drawn again until forced
        disable->trigger();
        QCOMPARE(view->updateInterval(), 0);
        QCOMPARE(prefs.value(QStringLiteral("plot_updatepolicy")), QVariant(0));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r")}});
        QTest::qWait(150);
        QCOMPARE(items(), before);
        view->refresh();
        QVERIFY(items() > before);
        const size_t withRect = items();
        // every 0.1s: drawn again by the timer
        updates->actions().at(2)->trigger();
        QCOMPARE(view->updateInterval(), 100);
        ci.Remove(QStringLiteral("/page1/r"));
        QCOMPARE(items(), withRect);
        QTRY_COMPARE(items(), before);
        // on document change: at once
        updates->actions().at(1)->trigger();
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r")}});
        QCOMPARE(items(), withRect);
        prefs.reset(QStringLiteral("plot_updatepolicy"));

        // the preference, in the Preferences dialog
        feusz::app::PreferencesDialog d;
        auto* combo = d.findChild<QComboBox*>(QStringLiteral("UpdateInterval"));
        QVERIFY(combo);
        QCOMPARE(combo->count(), 9);
        QCOMPARE(combo->currentData(), QVariant(-1));
        combo->setCurrentIndex(combo->findData(500));
        d.accept();
        QCOMPARE(prefs.value(QStringLiteral("plot_updatepolicy")), QVariant(500));
        prefs.reset(QStringLiteral("plot_updatepolicy"));
    }

    // Veusz file.export: the page shown, all pages in one PDF or a file
    // each, a list of pages, bitmaps at a DPI; hidden pages left out; the
    // choices kept for next time
    void exportDialog() {
        auto& prefs = feusz::Preferences::instance();
        QTemporaryDir tmp;
        prefs.setValue(QStringLiteral("dirname_export"), tmp.path());
        {
            // (Veusz' File tab of the preferences)
            feusz::app::PreferencesDialog p;
            auto* single = p.findChild<QLineEdit*>(QStringLiteral("ExportTemplateSingle"));
            QCOMPARE(single->text(), QStringLiteral("%DOCNAME%"));
            QCOMPARE(p.findChild<QLineEdit*>(QStringLiteral("ExportTemplateMulti"))->text(),
                     QStringLiteral("%DOCNAME%_%PAGE00%"));
            QVERIFY(p.findChild<QRadioButton*>(QStringLiteral("ExportDirDoc"))->isChecked());
            single->setText(QStringLiteral(" %DOCNAME%-out "));
            p.findChild<QRadioButton*>(QStringLiteral("ExportDirPrev"))->setChecked(true);
            p.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("dirname_export_location")).toString(),
                 QStringLiteral("prev"));
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.To(QStringLiteral("/"));
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("second")}});
        w.findChild<QAction*>(QStringLiteral("FileExport"))->trigger();
        auto* d = w.findChild<feusz::app::ExportDialog*>();
        QVERIFY(d);
        auto* name = d->findChild<QLineEdit*>(QStringLiteral("FileName"));
        auto click = [&](const char* button) {
            d->findChild<QAbstractButton*>(QLatin1String(button))->click();
        };
        auto exists = [&](const char* file) {
            return QFileInfo::exists(tmp.filePath(QLatin1String(file)));
        };
        QCOMPARE(name->text(), tmp.filePath(QStringLiteral("export-out.pdf")));
        QCOMPARE(d->findChild<QLineEdit*>(QStringLiteral("PageList"))->text(),
                 QStringLiteral("1-2"));
        // (a list typed in is kept when the document changes)
        d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("2"));
        ci.SetData(QStringLiteral("other"), QVariantList{1.0});
        QCOMPARE(d->findChild<QLineEdit*>(QStringLiteral("PageList"))->text(), QStringLiteral("2"));
        d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("1-2"));
        // (the options of PNG and other bitmaps, when these are written also)
        auto* dpiBox = d->findChild<QWidget*>(QStringLiteral("DPI"));
        QVERIFY(dpiBox->isHidden());
        for (QAction* a : d->findChild<QToolButton*>(QStringLiteral("AlsoFormats"))->menu()->actions())
            if (a->data().toString() == QLatin1String("png")) {
                a->setChecked(true);
                QVERIFY(!dpiBox->isHidden());
                a->setChecked(false);
                QVERIFY(dpiBox->isHidden());
            }
        d->findChild<QCheckBox*>(QStringLiteral("Overwrite"))->setChecked(true);
        QVERIFY(d->exportPages());
        QCOMPARE(d->status(), QStringLiteral("Exported 1 page(s)"));
        QVERIFY(exists("export-out.pdf"));

        // all pages: one PDF, or one file a page
        click("PageAll");
        QVERIFY(d->exportPages());
        QFile pdf(tmp.filePath(QStringLiteral("export-out.pdf")));
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QVERIFY(pdf.readAll().contains("/Count 2"));
        pdf.close();
        click("MultiPage");
        QCOMPARE(name->text(), tmp.filePath(QStringLiteral("export_%PAGE00%.pdf")));
        QVERIFY(d->exportPages());
        QVERIFY(exists("export_01.pdf") && exists("export_02.pdf"));

        // bitmaps at a DPI (the page is 15 cm square by default)
        click("FormatPNG");
        QCOMPARE(name->text(), tmp.filePath(QStringLiteral("export_%PAGE00%.png")));
        auto* dpi = d->findChild<QComboBox*>(QStringLiteral("DPI"));
        QVERIFY(!dpiBox->isHidden());
        QVERIFY(d->findChild<QSpinBox*>(QStringLiteral("Quality"))->isHidden());
        dpi->setEditText(QStringLiteral("72"));
        click("PagePages");
        // Overwrite applies to existing files, not collisions within this export.
        d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("1-2,1"));
        QVERIFY(!d->exportPages());
        QVERIFY(d->status().contains(QStringLiteral("same file")));
        QVERIFY(!exists("export_01.png") && !exists("export_02.png"));
        d->findChild<QLineEdit*>(QStringLiteral("PageList"))->setText(QStringLiteral("2"));
        QVERIFY(d->exportPages());
        QVERIFY(exists("export_02.png") && !exists("export_01.png"));
        QCOMPARE(QImage(tmp.filePath(QStringLiteral("export_02.png"))).width(), 425);

        // one file a page needs the page in its name; hidden pages are
        // left out
        name->setText(tmp.filePath(QStringLiteral("x.png")));
        QVERIFY(!d->exportPages());
        QCOMPARE(d->status(), QStringLiteral("Error: page name or number must be in filename"));
        ci.Set(QStringLiteral("/page1/hide"), true);
        name->setText(tmp.filePath(QStringLiteral("p_%PAGENAME%.png")));
        click("PageAll");
        QVERIFY(d->exportPages());
        QCOMPARE(d->status(), QStringLiteral("Exported 1 page(s)"));
        QVERIFY(exists("p_second.png") && !exists("p_page1.png"));

        // (plan §7.4) the document embedded in PNG files, opened from them
        // as a new document (saved elsewhere, not into the image)
        auto* embed = d->findChild<QCheckBox*>(QStringLiteral("EmbedDocument"));
        QVERIFY(embed && !embed->isHidden() && !embed->isChecked());
        embed->setChecked(true);
        QVERIFY(d->exportPages());
        {
            MainWindow w2;
            QVERIFY(w2.openFile(tmp.filePath(QStringLiteral("p_second.png")), false));
            QVERIFY(w2.fileName().isEmpty());
            // (as it was: page1 hidden)
            QCOMPARE(feusz::CommandInterface(*w2.document()).Get(QStringLiteral("/page1/hide")),
                     QVariant(true));
            QVERIFY(w2.document()->root()->children().size() == 2);
        }
        // TIFF and WebP, where Qt can write them
        for (const char* ext : {"tiff", "webp"}) {
            const QByteArray button = "Format" + QByteArray(ext).toUpper();
            auto* r = d->findChild<QRadioButton*>(QLatin1String(button));
            QVERIFY(r);
            QCOMPARE(r->isEnabled(),
                     feusz::render::exportFormats().contains(QLatin1String(ext)));
            if (!r->isEnabled())
                continue;
            click(button.constData());
            QCOMPARE(d->findChild<QSpinBox*>(QStringLiteral("Quality"))->isHidden(),
                     qstrcmp(ext, "tiff") == 0);
            QVERIFY(!dpi->isHidden() && embed->isHidden());
            QVERIFY(d->exportPages());
            const QImage image(tmp.filePath(QStringLiteral("p_second.") + QLatin1String(ext)));
            QCOMPARE(image.width(), 425);
        }
        QCOMPARE(d->findChild<QRadioButton*>(QStringLiteral("FormatAVIF")) != nullptr,
                 feusz::render::exportFormats().contains(QStringLiteral("avif")));
        // EMF: a vector format, without the bitmap options
        click("FormatEMF");
        QVERIFY(embed->isHidden() && dpi->isHidden());
        QVERIFY(name->text().endsWith(QLatin1String(".emf")));
        QVERIFY(d->exportPages());
        QVERIFY(exists("p_second.emf"));
        // (Veusz #113) other formats at the same time
        auto* also = d->findChild<QToolButton*>(QStringLiteral("AlsoFormats"));
        QVERIFY(also && also->menu());
        QCOMPARE(also->text(), QStringLiteral("None"));
        const auto alsoAction = [&](const char* ext) -> QAction* {
            for (QAction* a : also->menu()->actions())
                if (a->data().toString() == QLatin1String(ext))
                    return a;
            return nullptr;
        };
        QVERIFY(!alsoAction("emf")->isEnabled()); // (the one chosen)
        alsoAction("svg")->setChecked(true);
        alsoAction("pdf")->setChecked(true);
        QCOMPARE(also->text(), QStringLiteral("PDF, SVG"));
        QFile::remove(tmp.filePath(QStringLiteral("p_second.emf")));
        QVERIFY(d->exportPages());
        QCOMPARE(d->status(), QStringLiteral("Exported 1 page(s)"));
        QVERIFY(exists("p_second.emf") && exists("p_second.svg") && exists("p_second.pdf"));
        QCOMPARE(prefs.value(QStringLiteral("export_also")).toString(), QStringLiteral("pdf,svg"));
        alsoAction("svg")->setChecked(false);
        alsoAction("pdf")->setChecked(false);
        click("FormatPNG");

        // kept for next time
        QCOMPARE(prefs.value(QStringLiteral("export_format")).toString(), QStringLiteral("png"));
        QCOMPARE(prefs.value(QStringLiteral("export_page")).toString(), QStringLiteral("all"));
        QCOMPARE(prefs.value(QStringLiteral("export_DPI")).toInt(), 72);
        QCOMPARE(prefs.value(QStringLiteral("dirname_export")).toString(), tmp.path());
        for (const char* k :
             {"export_format", "export_page", "export_multipage", "export_overwrite", "export_DPI",
              "dirname_export", "dirname_export_location", "export_template_single",
              "export_embed_document", "export_also"})
            prefs.reset(QLatin1String(k));
    }

    // Veusz data.capture: from a file (stopping after a number of lines),
    // with the document updated while capturing (and cancelled), and from
    // a command's output
    void dataCapture() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("data.txt"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2\n3 4\n5 6\n");
        }
        MainWindow w;
        auto* doc = w.document();
        w.findChild<QAction*>(QStringLiteral("DataCapture"))->trigger();
        auto* d = w.findChild<feusz::app::CaptureDialog*>();
        QVERIFY(d);
        auto field = [&](const char* name) {
            return d->findChild<QLineEdit*>(QLatin1String(name));
        };
        auto button = [&](const char* name) {
            return d->findChild<QAbstractButton*>(QLatin1String(name));
        };
        QVERIFY(field("Filename")->isEnabled() && !field("Host")->isEnabled());
        field("Descriptor")->setText(QStringLiteral("x y"));
        field("Filename")->setText(file);
        button("StopLines")->click();
        QVERIFY(field("Lines")->isEnabled());
        field("Lines")->setText(QStringLiteral("2"));
        feusz::app::CapturingDialog* c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY(!c->isReading());
        QCOMPARE(c->findChild<QLabel*>(QStringLiteral("StatusLabel"))->text(),
                 QStringLiteral("Maximum number of lines read"));
        auto* tree = c->findChild<QTreeWidget*>(QStringLiteral("DatasetTree"));
        QCOMPARE(tree->topLevelItemCount(), 2);
        QCOMPARE(tree->topLevelItem(0)->text(1), QStringLiteral("2"));
        c->finish();
        auto values = [&](const QString& name) {
            return std::dynamic_pointer_cast<const feusz::Dataset1D>(doc->dataset(name))->data();
        };
        QCOMPARE(values(QStringLiteral("x")), (feusz::Column{1, 3}));
        QCOMPARE(doc->undoDescription(), QStringLiteral("data capture"));

        // updated as it goes; cancelling takes the update back
        field("Descriptor")->setText(QStringLiteral("u"));
        button("StopClicking")->click();
        d->findChild<QCheckBox*>(QStringLiteral("UpdateCheck"))->setChecked(true);
        field("UpdateInterval")->setText(QStringLiteral("0.05"));
        c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY(doc->dataset(QStringLiteral("u")));
        QCOMPARE(values(QStringLiteral("u")), (feusz::Column{1, 3, 5}));
        QVERIFY(c->isReading()); // (a file is read on as it grows)
        c->cancel();
        QVERIFY(!doc->dataset(QStringLiteral("u")));
        QCOMPARE(doc->undoDescription(), QStringLiteral("data capture"));
        QVERIFY(doc->dataset(QStringLiteral("x")));
        d->findChild<QCheckBox*>(QStringLiteral("UpdateCheck"))->setChecked(false);

        // a command run by the shell, until it ends
        button("CaptureProgram")->click();
        QVERIFY(field("CommandLine")->isEnabled() && !field("Filename")->isEnabled());
        field("CommandLine")->setText(QStringLiteral("echo 7 8"));
        field("Descriptor")->setText(QStringLiteral("a b"));
        c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY_WITH_TIMEOUT(!c->isReading(), 10000);
        QCOMPARE(c->findChild<QLabel*>(QStringLiteral("StatusLabel"))->text(),
                 QStringLiteral("Process ended (status code 0)"));
        c->finish();
        QCOMPARE(values(QStringLiteral("a")), (feusz::Column{7}));
        QCOMPARE(values(QStringLiteral("b")), (feusz::Column{8}));

        // a socket (on this computer), until the other end closes it
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&server] {
            QTcpSocket* s = server.nextPendingConnection();
            s->write("9\n10\n");
            s->disconnectFromHost();
        });
        button("CaptureSocket")->click();
        field("Host")->setText(QStringLiteral("127.0.0.1"));
        field("Port")->setText(QString::number(server.serverPort()));
        field("Descriptor")->setText(QStringLiteral("s"));
        c = d->startCapture();
        QVERIFY(c);
        QTRY_VERIFY(!c->isReading());
        QCOMPARE(c->findChild<QLabel*>(QStringLiteral("StatusLabel"))->text(),
                 QStringLiteral("Remote socket closed"));
        c->finish();
        QCOMPARE(values(QStringLiteral("s")), (feusz::Column{9, 10}));
    }

    // plan §8.2: the menus' shortcuts changed in a dialog, clashes shown,
    // kept in the preferences for later windows, and reset
    void keyboardShortcuts() {
        auto& prefs = feusz::Preferences::instance();
        MainWindow w;
        QAction* rename = w.findChild<QAction*>(QStringLiteral("EditRename"));
        QAction* hide = w.findChild<QAction*>(QStringLiteral("EditHide"));
        QVERIFY(rename && hide);
        QCOMPARE(rename->shortcut(), QKeySequence(Qt::Key_F2));
        const auto itemFor = [](feusz::app::ShortcutsDialog& d, const QString& name) {
            auto* tree = d.findChild<QTreeWidget*>(QStringLiteral("ShortcutTree"));
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
                if ((*it)->data(0, Qt::UserRole).toString() == name)
                    return *it;
            return static_cast<QTreeWidgetItem*>(nullptr);
        };
        const QKeySequence keys(QStringLiteral("Ctrl+Shift+K"));
        {
            feusz::app::ShortcutsDialog d(w.menuBar(), &w);
            auto* tree = d.findChild<QTreeWidget*>(QStringLiteral("ShortcutTree"));
            auto* edit = d.findChild<QKeySequenceEdit*>(QStringLiteral("ShortcutEdit"));
            QTreeWidgetItem* item = itemFor(d, QStringLiteral("EditRename"));
            QVERIFY(item);
            tree->setCurrentItem(item);
            QCOMPARE(edit->keySequence(), QKeySequence(Qt::Key_F2));
            edit->setKeySequence(keys);
            emit edit->keySequenceChanged(keys);
            QCOMPARE(item->text(1), keys.toString(QKeySequence::NativeText));
            // the same for Hide: a clash shown
            tree->setCurrentItem(itemFor(d, QStringLiteral("EditHide")));
            emit edit->keySequenceChanged(keys);
            auto* conflict = d.findChild<QLabel*>(QStringLiteral("ShortcutConflict"));
            QVERIFY(conflict->text().contains(QStringLiteral("Rename")));
            // Hide back to its default: no clash
            d.findChild<QPushButton*>(QStringLiteral("ShortcutDefault"))->click();
            QCOMPARE(conflict->text(), QString());
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("shortcuts")).toStringList(),
                 QStringList{QStringLiteral("EditRename=Ctrl+Shift+K")});
        feusz::app::ShortcutsDialog::applyShortcuts(&w);
        QCOMPARE(rename->shortcut(), keys);
        QCOMPARE(hide->shortcut(), QKeySequence(QStringLiteral("Ctrl+[")));
        {
            MainWindow w2; // (a later window)
            QCOMPARE(w2.findChild<QAction*>(QStringLiteral("EditRename"))->shortcut(), keys);
        }
        {
            feusz::app::ShortcutsDialog d(w.menuBar(), &w);
            d.findChild<QPushButton*>(QStringLiteral("ShortcutDefaultAll"))->click();
            d.accept();
        }
        QVERIFY(prefs.value(QStringLiteral("shortcuts")).toStringList().isEmpty());
        feusz::app::ShortcutsDialog::applyShortcuts(&w);
        QCOMPARE(rename->shortcut(), QKeySequence(Qt::Key_F2));
    }

    // Veusz' Colors preferences: the interface's colour scheme (applied
    // at once) and its colours, each the default unless chosen
    void colorPreferences() {
        auto& prefs = feusz::Preferences::instance();
        const QColor startWindow = QApplication::palette().color(QPalette::Window);
        prefs.setValue(QStringLiteral("color_page"), QStringLiteral("#123456"));
        QCOMPARE(feusz::app::uiColor(QStringLiteral("page")), QColor(0x12, 0x34, 0x56));
        QCOMPARE(feusz::app::uiColor(QStringLiteral("error")), QColor(Qt::red));
        {
            feusz::app::PreferencesDialog d;
            auto* scheme = d.findChild<QComboBox*>(QStringLiteral("ColorScheme"));
            QCOMPARE(scheme->count(), 5);
            QCOMPARE(scheme->currentData().toString(), QStringLiteral("default"));
            auto* pageDefault = d.findChild<QCheckBox*>(QStringLiteral("ColorDefault.page"));
            QVERIFY(!pageDefault->isChecked());
            QCOMPARE(d.findChild<QPushButton*>(QStringLiteral("Color.page"))->text(),
                     QStringLiteral("#123456"));
            QVERIFY(d.findChild<QCheckBox*>(QStringLiteral("ColorDefault.error"))->isChecked());
            pageDefault->setChecked(true);
            scheme->setCurrentIndex(scheme->findData(QStringLiteral("breeze-dark")));
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("color_page")).toString(), QString());
        QCOMPARE(prefs.value(QStringLiteral("color_scheme")).toString(),
                 QStringLiteral("breeze-dark"));
        feusz::app::applyColorScheme();
        QCOMPARE(QApplication::palette().color(QPalette::Window), QColor(0x2a, 0x2e, 0x32));
        {
            // (Fusion, with light edges on check boxes and tabs: Veusz #839)
            auto* proxy = qobject_cast<QProxyStyle*>(QApplication::style());
            QVERIFY(proxy);
            QCOMPARE(proxy->baseStyle()->name().toLower(), QStringLiteral("fusion"));
        }
        // (the page white on a dark base: Veusz LightBase)
        QCOMPARE(feusz::app::uiColor(QStringLiteral("page")), QColor(Qt::white));
        QVERIFY(feusz::app::darkScheme());
        {
            // (Veusz #667) the tutorial's note dark too
            MainWindow w;
            auto* dock = new feusz::app::TutorialDock(&w);
            QVERIFY(dock->styleSheet().contains(QLatin1String("#3a3720")));
            delete dock;
        }
        prefs.setValue(QStringLiteral("color_scheme"), QStringLiteral("default"));
        feusz::app::applyColorScheme();
        QCOMPARE(QApplication::palette().color(QPalette::Window), startWindow);
        QVERIFY(!feusz::app::darkScheme());
    }

    // the text of a dark scheme can be read on what it is drawn on (the
    // contrast ratios of WCAG 2)
    void darkSchemeContrast() {
        const auto luminance = [](const QColor& c) {
            const auto part = [](double v) {
                return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF());
        };
        const auto contrast = [&](const QColor& a, const QColor& b) {
            const double la = luminance(a), lb = luminance(b);
            return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
        };
        auto& prefs = feusz::Preferences::instance();
        const auto restore = qScopeGuard([&] {
            prefs.setValue(QStringLiteral("color_scheme"), QStringLiteral("default"));
            feusz::app::applyColorScheme();
        });
        prefs.setValue(QStringLiteral("color_scheme"), QStringLiteral("breeze-dark"));
        feusz::app::applyColorScheme();
        const QPalette pal = QApplication::palette();
        using P = QPalette;
        const std::vector<std::pair<P::ColorRole, P::ColorRole>> pairs = {
            {P::WindowText, P::Window},
            {P::Text, P::Base},
            {P::Text, P::AlternateBase},
            {P::ButtonText, P::Button},
            {P::BrightText, P::Window},
            {P::BrightText, P::Button},
            {P::HighlightedText, P::Highlight},
            {P::Link, P::Base},
            {P::Link, P::Window},
            {P::LinkVisited, P::Base},
            {P::LinkVisited, P::Window},
            {P::ToolTipText, P::ToolTipBase},
            {P::PlaceholderText, P::Base}};
        QStringList low;
        for (const auto group : {P::Active, P::Inactive, P::Disabled})
            for (const auto& [text, on] : pairs) {
                const double c = contrast(pal.color(group, text), pal.color(group, on));
                // (4.5 for text; what is disabled only has to be seen)
                if (c < (group == P::Disabled ? 3.0 : 4.5))
                    low << QStringLiteral("%1/%2/%3: %4").arg(group).arg(text).arg(on).arg(c);
            }
        // the interface's own colours for text
        const auto own = [&](const QString& what, const QColor& c) {
            for (const auto on : {P::Base, P::Window})
                if (contrast(c, pal.color(on)) < 4.5)
                    low << QStringLiteral("%1 %2").arg(what, c.name());
        };
        own(QStringLiteral("error"), feusz::app::uiColor(QStringLiteral("error")));
        own(QStringLiteral("errorText"), feusz::app::errorTextColor());
        own(QStringLiteral("command"), feusz::app::uiColor(QStringLiteral("command")));
        {
            MainWindow w;
            const auto* console = w.findChild<QTextEdit*>(QStringLiteral("ConsoleOutput"));
            QVERIFY(console);
            for (QTextBlock b = console->document()->begin(); b.isValid(); b = b.next())
                for (auto it = b.begin(); !it.atEnd(); ++it)
                    if (it.fragment().charFormat().hasProperty(QTextFormat::ForegroundBrush))
                        own(it.fragment().text(), it.fragment().charFormat().foreground().color());
        }
        QVERIFY2(low.isEmpty(), qPrintable(low.join(QStringLiteral("; "))));
        // (Veusz' colours in a light scheme)
        prefs.setValue(QStringLiteral("color_scheme"), QStringLiteral("breeze-light"));
        feusz::app::applyColorScheme();
        QCOMPARE(feusz::app::uiColor(QStringLiteral("error")), QColor(Qt::red));
        QCOMPARE(feusz::app::uiColor(QStringLiteral("command")), QColor(Qt::blue));
    }

    // the undo history's limits are preferences, applied to the document
    // shown and to those opened later
    void undoPreferences() {
        auto& prefs = feusz::Preferences::instance();
        MainWindow w;
        QCOMPARE(w.document()->undoLimit(), 1000);
        QCOMPARE(w.document()->undoMemoryLimit(), qint64(256) << 20);
        {
            feusz::app::PreferencesDialog d;
            auto* steps = d.findChild<QSpinBox*>(QStringLiteral("UndoSteps"));
            auto* memory = d.findChild<QSpinBox*>(QStringLiteral("UndoMemory"));
            QCOMPARE(steps->value(), 1000);
            QCOMPARE(memory->value(), 256);
            steps->setValue(50);
            memory->setValue(64);
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("undo_steps")), QVariant(50));
        w.applyUndoLimits();
        QCOMPARE(w.document()->undoLimit(), 50);
        QCOMPARE(w.document()->undoMemoryLimit(), qint64(64) << 20);
        MainWindow w2; // (a new window's document)
        QCOMPARE(w2.document()->undoLimit(), 50);
        prefs.setValue(QStringLiteral("undo_steps"), 1000);
        prefs.setValue(QStringLiteral("undo_memory_mb"), 256);
    }

    // Veusz view.pick: the point nearest a click read, then the arrow keys
    // move along the plotter and to the one above or below; shown in the
    // status bar and (by the preferences) copied to the clipboard
    void dataPicker() {
        auto& prefs = feusz::Preferences::instance();
        {
            feusz::app::PreferencesDialog d;
            auto* figs = d.findChild<QSpinBox*>(QStringLiteral("PickerSigFigs"));
            QCOMPARE(figs->value(), 5);
            QCOMPARE(figs->maximum(), 20);
            QVERIFY(d.findChild<QCheckBox*>(QStringLiteral("PickerToConsole"))->isChecked());
            auto* clip = d.findChild<QCheckBox*>(QStringLiteral("PickerToClipboard"));
            QVERIFY(!clip->isChecked());
            clip->setChecked(true);
            figs->setValue(3);
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("picker_sig_figs")), QVariant(3));
        QApplication::clipboard()->clear();

        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        ci.SetData(QStringLiteral("b"), QVariantList{2.0, 4.0, 8.0});
        ci.SetData(QStringLiteral("c"), QVariantList{1.0, 2.0, 3.0});
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("one")},
                                      {QStringLiteral("xData"), QStringLiteral("a")},
                                      {QStringLiteral("yData"), QStringLiteral("b")}});
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("two")},
                                      {QStringLiteral("xData"), QStringLiteral("a")},
                                      {QStringLiteral("yData"), QStringLiteral("c")}});
        ci.Set(QStringLiteral("/page1/graph1/x/min"), 0.0);
        ci.Set(QStringLiteral("/page1/graph1/x/max"), 4.0);
        ci.Set(QStringLiteral("/page1/graph1/y/min"), 0.0);
        ci.Set(QStringLiteral("/page1/graph1/y/max"), 10.0);
        auto* view = w.findChild<PageView*>();
        QCOMPARE(view->pickSets().size(), size_t(2));
        auto* label = w.findChild<QLabel*>(QStringLiteral("PickerLabel"));
        QVERIFY(label->isHidden());

        w.findChild<QAction*>(QStringLiteral("ViewPick"))->trigger();
        QCOMPARE(view->clickMode(), PageView::ClickMode::Pick);
        QVERIFY(!label->isHidden());
        QCOMPARE(label->text(), QStringLiteral("No point selected"));
        const feusz::render::PickSet& one = view->pickSets()[0];
        const QPoint p = view->viewPos(QPointF(one.px[1] + 2, one.py[1] - 2)).toPoint();
        QTest::mousePress(view, Qt::LeftButton, {}, p);
        QTest::mouseRelease(view, Qt::LeftButton, {}, p);
        QCOMPARE(view->pickedPoint().set, 0);
        QCOMPARE(label->text(), QStringLiteral("one: a[2] = 2, b[2] = 4"));
        QCOMPARE(QApplication::clipboard()->text(), label->text());

        QTest::keyClick(view, Qt::Key_Right);
        QCOMPARE(label->text(), QStringLiteral("one: a[3] = 3, b[3] = 8"));
        QCOMPARE(QApplication::clipboard()->text(),
                 QStringLiteral("one: a[2] = 2, b[2] = 4\none: a[3] = 3, b[3] = 8"));
        QTest::keyClick(view, Qt::Key_Right); // (the last point: stays)
        QCOMPARE(label->text(), QStringLiteral("one: a[3] = 3, b[3] = 8"));
        QTest::keyClick(view, Qt::Key_Down);
        QCOMPARE(label->text(), QStringLiteral("two: a[3] = 3, c[3] = 3"));
        QTest::keyClick(view, Qt::Key_Down); // (nothing below)
        QCOMPARE(view->pickedPoint().set, 1);
        QTest::keyClick(view, Qt::Key_Up);
        QCOMPARE(label->text(), QStringLiteral("one: a[3] = 3, b[3] = 8"));

        // a change to the document keeps the point; another mode hides it
        ci.Set(QStringLiteral("/page1/graph1/y/max"), 20.0);
        QCOMPARE(view->pickedPoint().set, 0);
        QCOMPARE(view->pickedPoint().index, qsizetype(2));
        QCOMPARE(view->pickedPoint().pos,
                 QPointF(view->pickSets()[0].px[2], view->pickSets()[0].py[2]));
        w.findChild<QAction*>(QStringLiteral("ViewSelect"))->trigger();
        QVERIFY(!view->pickedPoint());
        QVERIFY(label->isHidden());

        prefs.reset(QStringLiteral("picker_to_clipboard"));
        prefs.reset(QStringLiteral("picker_sig_figs"));
    }

    // Veusz view.fullscreen: the page shown in its own window, which page
    // keys turn and Escape (or the action again) closes
    void fullScreen() {
        MainWindow w;
        w.document()->applyOperation(std::make_unique<feusz::OperationWidgetAdd>(
            QStringLiteral("/"), QStringLiteral("page"), QString(), false, -1));
        auto* action = w.findChild<QAction*>(QStringLiteral("ViewFullScreen"));
        action->trigger();
        QPointer<feusz::app::FullScreenView> f = w.findChild<feusz::app::FullScreenView*>();
        QVERIFY(f);
        QVERIFY(f->isWindow());
        QCOMPARE(f->pageView()->pagePath(), QStringLiteral("/page1"));
        f->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(f));
        // (keys go to the page view, which has the focus)
        QTest::keyClick(f->pageView(), Qt::Key_PageDown);
        QCOMPARE(f->pageView()->pagePath(), QStringLiteral("/page2"));
        QTest::keyClick(f->pageView(), Qt::Key_PageDown);
        QCOMPARE(f->pageView()->pagePath(), QStringLiteral("/page2"));
        QTest::keyClick(f->pageView(), Qt::Key_Escape);
        QTRY_VERIFY(!f);

        action->trigger();
        f = w.findChild<feusz::app::FullScreenView*>();
        QVERIFY(f);
        action->trigger();
        QTRY_VERIFY(!f);
    }

    // Veusz file.new.*: a page holding the kind of graph chosen, the
    // first two levels selected; file.reload enabled for a saved file
    void newDocumentKinds() {
        MainWindow w;
        QVERIFY(!w.findChild<QAction*>(QStringLiteral("FileReload"))->isEnabled());
        const std::pair<const char*, const char*> kinds[] = {{"graph", "/page1/graph1"},
                                                             {"polar", "/page1/polar1"},
                                                             {"ternary", "/page1/ternary1"},
                                                             {"graph3d", "/page1/scene3d1"}};
        for (const auto& [mode, selected] : kinds) {
            w.findChild<QAction*>(QStringLiteral("FileNew.") + QLatin1String(mode))->trigger();
            QVERIFY(!w.document()->isModified());
            QVERIFY(!w.document()->canUndo());
            QCOMPARE(w.selectedWidgetPath(), QString::fromLatin1(selected));
        }
        QVERIFY(w.document()->resolveWidget(nullptr, QStringLiteral("/page1/scene3d1/graph3d1")));

        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("a.vsz"));
        QVERIFY(w.saveFile(file));
        // (Veusz: only with changes to lose)
        QVERIFY(!w.findChild<QAction*>(QStringLiteral("FileReload"))->isEnabled());
        action(&w, QStringLiteral("Add page"))->trigger();
        QVERIFY(w.findChild<QAction*>(QStringLiteral("FileReload"))->isEnabled());
    }

    // Veusz StylesheetDialog: the groups listed, the settings of the one
    // chosen shown for editing; saved and loaded again (.vst)
    void stylesheetDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("EditStylesheet"))->trigger();
            QVERIFY(w.findChild<feusz::app::StylesheetDialog*>());
        }
        feusz::Document doc;
        feusz::app::StylesheetDialog d(&doc);
        auto* list = d.findChild<QListWidget*>(QStringLiteral("StylesList"));
        QVERIFY(list->count() > 10);
        QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("Line"));
        auto paths = [&](const QString& editor) {
            QStringList out;
            auto* p = d.findChild<PropertyEditor*>(editor);
            for (QTreeWidgetItemIterator it(p); *it; ++it)
                if (const QString path = (*it)->data(0, Qt::UserRole + 1).toString();
                    !path.isEmpty())
                    out << path;
            return out;
        };
        QVERIFY(paths(QStringLiteral("StyleFormatting"))
                    .contains(QStringLiteral("/StyleSheet/Line/width")));
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toString() == QLatin1String("xy"))
                list->setCurrentRow(i);
        const QStringList formatting = paths(QStringLiteral("StyleFormatting"));
        QVERIFY(formatting.contains(QStringLiteral("/StyleSheet/xy/marker")));
        QVERIFY(formatting.contains(QStringLiteral("/StyleSheet/xy/PlotLine/color")));
        const QStringList properties = paths(QStringLiteral("StyleProperties"));
        QVERIFY(properties.contains(QStringLiteral("/StyleSheet/xy/xData")));
        for (const QString& path : formatting + properties)
            QVERIFY2(path.startsWith(QLatin1String("/StyleSheet/xy/")), qPrintable(path));

        feusz::CommandInterface(doc).Set(QStringLiteral("/StyleSheet/xy/marker"),
                                         QStringLiteral("square"));
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("s.vst"));
        QCOMPARE(d.saveTo(file), QString());
        feusz::Document other;
        feusz::app::StylesheetDialog d2(&other);
        QCOMPARE(d2.loadFrom(file), QString());
        QCOMPARE(other.undoDescription(), QStringLiteral("load stylesheet"));
        QCOMPARE(other.findSetting(QStringLiteral("/StyleSheet/xy/marker"))->value(),
                 QVariant(QStringLiteral("square")));
        // loaded, but not all of it is UTF-8
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Append));
            f.write("# caf\xe9\n");
        }
        QString warning;
        QCOMPARE(d2.loadFrom(file, &warning), QString());
        QVERIFY2(warning.contains(QLatin1String("not valid UTF-8")), qPrintable(warning));
    }

    // Veusz CustomDialog: entries added on the empty last row and checked,
    // moved and removed; saved and loaded again; a file that is not
    // literal commands refused
    void customDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("EditCustom"))->trigger();
            QVERIFY(w.findChild<feusz::app::CustomDialog*>());
        }
        using Kind = feusz::CustomKind;
        feusz::Document doc;
        feusz::app::CustomDialog d(&doc);
        auto* defs = d.findChild<QTableView*>(QStringLiteral("DefinitionView"))->model();
        QCOMPARE(defs->rowCount(), 1);
        QVERIFY(!defs->setData(defs->index(0, 0), QStringLiteral("1bad")));
        QVERIFY(defs->setData(defs->index(0, 0), QStringLiteral("f(x, y)")));
        QVERIFY(defs->setData(defs->index(0, 1), QStringLiteral("x+y")));
        QVERIFY(defs->setData(defs->index(1, 0), QStringLiteral("k")));
        QVERIFY(!defs->setData(defs->index(1, 1), QStringLiteral("  ")));
        QVERIFY(defs->setData(defs->index(1, 1), QStringLiteral("2")));
        QCOMPARE(defs->rowCount(), 3);
        QCOMPARE(doc.customs(Kind::Definition).size(), size_t(2));
        QCOMPARE(defs->index(0, 1).data().toString(), QStringLiteral("x+y"));
        QCOMPARE(doc.undoDescription(), QStringLiteral("set a custom definition"));

        auto* maps = d.findChild<QTableView*>(QStringLiteral("ColormapView"))->model();
        QVERIFY(maps->setData(maps->index(0, 0), QStringLiteral("grey")));
        QCOMPARE(maps->index(0, 1).data().toString(),
                 QStringLiteral("((0, 0, 0), (255, 255, 255))"));
        QVERIFY(!maps->setData(maps->index(0, 1), QStringLiteral("((0,0")));
        QVERIFY(maps->setData(maps->index(0, 1), QStringLiteral("((1,2,3),(4,5,6))")));
        auto* imports = d.findChild<QTableView*>(QStringLiteral("ImportView"))->model();
        QVERIFY(!imports->setData(imports->index(0, 0), QStringLiteral("a b")));
        QVERIFY(imports->setData(imports->index(0, 0), QStringLiteral("scipy.special")));

        // move "k" up, then remove "f"
        auto* tabs = d.findChild<QTabWidget*>();
        tabs->setCurrentIndex(0);
        auto* view = d.findChild<QTableView*>(QStringLiteral("DefinitionView"));
        view->setCurrentIndex(defs->index(1, 0));
        d.findChild<QPushButton*>(QStringLiteral("UpButton"))->click();
        QCOMPARE(doc.customs(Kind::Definition)[0].first, QStringLiteral("k"));
        QCOMPARE(view->currentIndex().row(), 0);
        view->setCurrentIndex(defs->index(1, 0));
        d.findChild<QPushButton*>(QStringLiteral("RemoveButton"))->click();
        QCOMPARE(doc.customs(Kind::Definition).size(), size_t(1));

        // saved, then loaded into another document as one undo step
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("c.vsz"));
        QCOMPARE(d.saveTo(file), QString());
        feusz::Document other;
        feusz::app::CustomDialog d2(&other);
        QCOMPARE(d2.loadFrom(file), QString());
        QCOMPARE(other.customs(Kind::Definition), doc.customs(Kind::Definition));
        QCOMPARE(other.customs(Kind::Colormap).size(), size_t(1));
        QCOMPARE(other.customs(Kind::Import)[0].first, QStringLiteral("scipy.special"));
        QCOMPARE(other.undoDescription(), QStringLiteral("load custom definitions"));
        other.undo();
        QVERIFY(other.customs(Kind::Definition).empty());

        // not literal commands: refused, nothing changed
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("AddCustom('constant', 'a', '1')\nimport os\n");
        }
        QVERIFY(!d2.loadFrom(file).isEmpty());
        QVERIFY(other.customs(Kind::Definition).empty());

        // Veusz recentButton: the files last used here; one chosen is loaded.
        // (Feusz) They are not looked for before, which is slow on network
        // drives: one that is gone is left out once chosen
        const QString saved = tmp.filePath(QStringLiteral("r.vsz"));
        QCOMPARE(d.saveTo(saved), QString());
        feusz::Preferences& prefs = feusz::Preferences::instance();
        const QString gone = tmp.filePath(QStringLiteral("gone.vsz"));
        prefs.setValue(QStringLiteral("customdialog_recent"), QStringList{gone, saved, saved});
        feusz::Document third;
        feusz::app::CustomDialog d3(&third);
        auto* recent = d3.findChild<QPushButton*>(QStringLiteral("RecentFiles"));
        QVERIFY(recent && recent->isEnabled());
        QCOMPARE(recent->menu()->actions().size(), 2);
        QTimer::singleShot(0, [] {
            if (QWidget* box = QApplication::activeModalWidget())
                box->close();
        });
        recent->menu()->actions()[0]->trigger();
        QCOMPARE(prefs.value(QStringLiteral("customdialog_recent")).toStringList(),
                 QStringList{saved});
        QTRY_COMPARE(recent->menu()->actions().size(), 1);
        QCOMPARE(recent->menu()->actions()[0]->text(), QStringLiteral("r.vsz"));
        recent->menu()->actions()[0]->trigger();
        QCOMPARE(third.customs(Kind::Definition), doc.customs(Kind::Definition));
        prefs.reset(QStringLiteral("customdialog_recent"));
        feusz::app::CustomDialog d4(&third);
        QVERIFY(!d4.findChild<QPushButton*>(QStringLiteral("RecentFiles"))->isEnabled());
    }

    // (Feusz, colour design §1.3.4) Palettes: palettes added, edited (one
    // undo step each), renamed and removed; files and the library. The
    // named colours and the theme's (theme1, …: the automatic colours) are
    // in the custom definitions, as Veusz
    void paletteDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("EditPalettes"))->trigger();
            QVERIFY(w.findChild<feusz::app::PaletteDialog*>());
        }
        using Kind = feusz::CustomKind;
        feusz::Document doc;
        QVERIFY(feusz::loadCommandScript(doc, QStringLiteral("Set('colorTheme', 'default-latest')\n")).ok);
        feusz::app::PaletteDialog d(&doc);
        // (none yet: nothing to edit)
        QCOMPARE(d.current(), QString());
        QVERIFY(!d.findChild<QPushButton*>(QStringLiteral("PaletteRemove"))->isEnabled());
        auto* stops = d.findChild<QTableWidget*>(QStringLiteral("PaletteStops"));
        QCOMPARE(stops->rowCount(), 0);
        QVERIFY(!stops->isEnabled());

        // a copy of viridis (named apart from the built-in one)
        d.findChild<QComboBox*>(QStringLiteral("PaletteSource"))->setCurrentText(
            QStringLiteral("viridis"));
        d.findChild<QPushButton*>(QStringLiteral("PaletteAdd"))->click();
        QCOMPARE(d.current(), QStringLiteral("viridis_2"));
        QCOMPARE(doc.customs(Kind::Colormap).size(), size_t(1));
        QCOMPARE(doc.customs(Kind::Palette).size(), size_t(1));
        QCOMPARE(feusz::render::colorMap(doc, QStringLiteral("viridis_2"), false),
                 feusz::render::colorMap(doc, QStringLiteral("viridis"), false));
        QVERIFY(stops->isEnabled() && stops->rowCount() > 1);
        // (not a colour: put back)
        stops->item(1, 1)->setText(QStringLiteral("nonsense"));
        QVERIFY(stops->item(1, 1)->text().startsWith(QLatin1Char('#')));
        // blended in OKLab: sampled, the definition kept
        auto* space = d.findChild<QComboBox*>(QStringLiteral("PaletteSpace"));
        space->setCurrentIndex(space->findData(int(feusz::render::PaletteDef::Space::OKLab)));
        auto def = feusz::render::documentPaletteDef(doc, QStringLiteral("viridis_2"));
        QVERIFY(def);
        QCOMPARE(def->space, feusz::render::PaletteDef::Space::OKLab);
        QCOMPARE(feusz::render::colorMap(doc, QStringLiteral("viridis_2"), false).size(),
                 size_t(64));
        d.findChild<QDoubleSpinBox*>(QStringLiteral("RangeStart"))->setValue(0.3);
        QCOMPARE(feusz::render::documentPaletteDef(doc, QStringLiteral("viridis_2"))->start, 0.3);
        doc.undo();
        QCOMPARE(feusz::render::documentPaletteDef(doc, QStringLiteral("viridis_2"))->start, 0.1);
        QCOMPARE(d.findChild<QDoubleSpinBox*>(QStringLiteral("RangeStart"))->value(), 0.1);
        // stops: removed, even, inverted, discrete
        const int n = stops->rowCount();
        stops->selectRow(1);
        d.findChild<QPushButton*>(QStringLiteral("StopRemove"))->click();
        QCOMPARE(stops->rowCount(), n - 1);
        QCOMPARE(feusz::render::documentPaletteDef(doc, QStringLiteral("viridis_2"))->stops.size(),
                 size_t(n - 1));
        const QColor first = stops->item(0, 1)->data(Qt::UserRole).value<QColor>();
        d.findChild<QPushButton*>(QStringLiteral("PaletteInvert"))->click();
        QCOMPARE(stops->item(stops->rowCount() - 1, 1)->data(Qt::UserRole).value<QColor>(), first);
        d.findChild<QComboBox*>(QStringLiteral("PaletteKind"))->setCurrentIndex(1);
        QVERIFY(feusz::render::documentPaletteDef(doc, QStringLiteral("viridis_2"))->discrete);
        QVERIFY(!space->isEnabled());

        // (used by a widget, and in the style sheet)
        {
            feusz::CommandInterface ci(doc);
            ci.To(ci.Add(QStringLiteral("page")));
            ci.To(ci.Add(QStringLiteral("graph")));
            ci.Add(QStringLiteral("xy"));
            ci.Set(QStringLiteral("xy1/color"), QStringLiteral("auto:-viridis_2"));
            ci.Set(QStringLiteral("xy1/MarkerFill/colorMap"), QStringLiteral("viridis_2"));
            ci.Set(QStringLiteral("xy1/PlotLine/color"), QStringLiteral("auto:viridis_2"));
            ci.Set(QStringLiteral("/StyleSheet/xy/MarkerFill/colorMap"),
                   QStringLiteral("viridis_2"));
        }
        // renamed, saved to the library and added back, removed
        auto* name = d.findChild<QLineEdit*>(QStringLiteral("PaletteName"));
        name->setText(QStringLiteral("mine"));
        emit name->editingFinished();
        // (no name read as reversed or as the colour theme's)
        name->setText(QStringLiteral("-theme:mine"));
        emit name->editingFinished();
        QCOMPARE(d.current(), QStringLiteral("mine"));
        QCOMPARE(doc.customs(Kind::Palette).front().first, QStringLiteral("mine"));
        // (the settings follow it)
        for (const char* p :
             {"/page1/graph1/xy1/MarkerFill/colorMap",
              "/StyleSheet/xy/MarkerFill/colorMap"})
            QCOMPARE(doc.resolveSetting(nullptr, QLatin1String(p))->value().toString(),
                     QStringLiteral("mine"));
        QCOMPARE(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/PlotLine/color"))
                     ->value()
                     .toString(),
                 QStringLiteral("auto:mine"));
        // (Veusz' master colour, hidden: the parts following it)
        QCOMPARE(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/MarkerFill/color"))
                     ->value()
                     .toString(),
                 QStringLiteral("auto:-mine"));
        QDir(feusz::app::PaletteDialog::libraryDir()).removeRecursively();
        QCOMPARE(d.saveToLibrary(), QString());
        const auto lib = feusz::app::PaletteDialog::libraryPalettes();
        QCOMPARE(lib.size(), size_t(1));
        QCOMPARE(lib[0].first, QStringLiteral("mine"));
        QCOMPARE(d.importFile(lib[0].second), QString());
        QCOMPARE(d.current(), QStringLiteral("mine_2"));
        QCOMPARE(feusz::render::documentPaletteDef(doc, QStringLiteral("mine_2")),
                 feusz::render::documentPaletteDef(doc, QStringLiteral("mine")));
        d.findChild<QPushButton*>(QStringLiteral("PaletteRemove"))->click();
        QVERIFY(!feusz::render::documentPaletteDef(doc, QStringLiteral("mine_2")));
        QCOMPARE(doc.customs(Kind::Palette).size(), size_t(1));
        QDir(feusz::app::PaletteDialog::libraryDir()).removeRecursively();
        QVERIFY(!d.importFile(QStringLiteral("/no/such.gpl")).isEmpty());
        QTemporaryDir sampled;
        QFile table(sampled.filePath(QStringLiteral("sampled.json")));
        QVERIFY(table.open(QIODevice::WriteOnly));
        table.write("[[0,0,1,1],[1,0,0,0.5]]");
        table.close();
        QCOMPARE(d.importFile(table.fileName()), QString());
        QCOMPARE(d.current(), QStringLiteral("sampled"));
        const auto imported = feusz::render::documentPaletteDef(doc, d.current());
        QVERIFY(imported && imported->stops.size() == 2);
        QCOMPARE(imported->stops.back().color.alpha(), 128);
        doc.undo();
        QVERIFY(!feusz::render::documentPaletteDef(doc, QStringLiteral("sampled")));

        // named colours: among the custom definitions, as Veusz
        QVERIFY(!d.findChild<QTableView*>(QStringLiteral("ColorView")));
        feusz::app::CustomDialog custom(&doc);
        QVERIFY(custom.findChild<QTableView*>(QStringLiteral("ColorView")));
        QVERIFY(custom.findChild<QTableView*>(QStringLiteral("ColormapView")));
    }

    // Veusz DataCreateDialog: ranges (linked or as values), parametric
    // and expression datasets made and replaced; errors in the status;
    // datasets re-edited, also from the dataset editor's Edit button
    void dataCreateDialog() {
        {
            MainWindow w;
            w.findChild<QAction*>(QStringLiteral("DataCreate"))->trigger();
            QVERIFY(w.findChild<DataCreateDialog*>());
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        DataCreateDialog d(&doc);
        d.show();
        QVERIFY(d.findChild<feusz::app::DatasetPicker*>(QStringLiteral("NameEdit")));
        QVERIFY(d.findChild<feusz::app::DatasetPicker*>(QStringLiteral("Value")));
        const auto combo = [&](const char* name) {
            return d.findChild<QComboBox*>(QLatin1String(name));
        };
        const auto button = [&](const char* name) {
            return d.findChild<QPushButton*>(QLatin1String(name));
        };
        const auto status = [&] { return d.findChild<QLabel*>(QStringLiteral("Status"))->text(); };
        QVERIFY(!button("CreateButton")->isEnabled());
        combo("NameEdit")->setEditText(QStringLiteral("r"));
        combo("Value")->setEditText(QStringLiteral("0:1"));
        QVERIFY(!button("CreateButton")->isEnabled()); // (no number of steps)
        combo("NumSteps")->setEditText(QStringLiteral("3"));
        combo("SymError")->setEditText(QStringLiteral("0.5"));
        QVERIFY(button("CreateButton")->isEnabled());
        button("CreateButton")->click();
        QCOMPARE(status(), QStringLiteral("Created dataset 'r'"));
        QCOMPARE(doc.dataset(QStringLiteral("r"))->veuszClass(), QStringLiteral("DatasetRange"));
        const auto r =
            std::dynamic_pointer_cast<const feusz::Dataset1D>(doc.evaluated(QStringLiteral("r")));
        QCOMPARE(r->data(), (feusz::Column{0, 0.5, 1}));
        QCOMPARE(*r->serr(), (feusz::Column{0.5, 0.5, 0.5}));
        QVERIFY(button("ReplaceButton")->isVisibleTo(&d));
        QVERIFY(!button("CreateButton")->isVisibleTo(&d));

        // values only; a bad range
        d.findChild<QCheckBox*>(QStringLiteral("LinkCheck"))->setChecked(false);
        combo("Value")->setEditText(QStringLiteral("5"));
        button("ReplaceButton")->click();
        QCOMPARE(status(), QStringLiteral("Replaced dataset 'r'"));
        QCOMPARE(doc.dataset(QStringLiteral("r"))->veuszClass(), QStringLiteral("Dataset"));
        combo("Value")->setEditText(QStringLiteral("1:2:3"));
        button("ReplaceButton")->click();
        QCOMPARE(status(),
                 QStringLiteral("Replacement failed: Incorrect range format, use form 1:10"));

        // an expression of a dataset, and a parametric one
        d.findChild<QCheckBox*>(QStringLiteral("LinkCheck"))->setChecked(true);
        d.findChild<QRadioButton*>(QStringLiteral("ExpressionRadio"))->click();
        QVERIFY(!combo("NumSteps")->isEnabled());
        combo("NameEdit")->setEditText(QStringLiteral("e"));
        combo("Value")->setEditText(QStringLiteral("a"));
        combo("SymError")->setEditText(QString());
        combo("NegError")->setEditText(QStringLiteral("a")); // (a has no such errors)
        button("CreateButton")->click();
        QVERIFY2(status().startsWith(QLatin1String("Creation failed: ")), qPrintable(status()));
        QVERIFY(!doc.datasets().count(QStringLiteral("e")));
        combo("NegError")->setEditText(QString());
        button("CreateButton")->click();
        if (!feusz::expressionEvaluator()) {
            // (Feusz without Python evaluates no expressions)
            QVERIFY2(status().endsWith(QLatin1String("this build of Feusz has no Python")),
                     qPrintable(status()));
            d.findChild<QCheckBox*>(QStringLiteral("LinkCheck"))->setChecked(false);
            ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("a"), {}, {}, {}, true);
            d.findChild<QCheckBox*>(QStringLiteral("LinkCheck"))->setChecked(true);
        } else {
            QCOMPARE(status(), QStringLiteral("Created dataset 'e'"));
        }
        const auto& e =
            dynamic_cast<const feusz::DatasetExpression&>(*doc.dataset(QStringLiteral("e")));
        QCOMPARE(e.parts().data, QStringLiteral("a"));
        QVERIFY(e.parts().nerr.isEmpty());

        d.findChild<QRadioButton*>(QStringLiteral("ParametricRadio"))->click();
        QVERIFY(!button("CreateButton")->isEnabled()); // (no t range)
        combo("TStart")->setEditText(QLocale().toString(0));
        combo("TEnd")->setEditText(QLocale().toString(2));
        combo("TSteps")->setEditText(QStringLiteral("5"));
        combo("NameEdit")->setEditText(QStringLiteral("p"));
        combo("Value")->setEditText(QStringLiteral("t"));
        button("CreateButton")->click();
        QCOMPARE(doc.dataset(QStringLiteral("p"))->saveText(QStringLiteral("p")),
                 QStringLiteral("SetDataExpression('p', 't', parametric=(0.0, 2.0, 5), "
                                "linked=True)\n"));
        // (refused, not made empty)
        combo("NameEdit")->setEditText(QStringLiteral("pbad"));
        combo("Value")->setEditText(QStringLiteral("t*nosuch"));
        button("CreateButton")->click();
        QVERIFY2(status().startsWith(QLatin1String("Creation failed: ")), qPrintable(status()));
        QVERIFY(!doc.datasets().count(QStringLiteral("pbad")));

        // re-editing
        d.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Reset)->click();
        QVERIFY(d.findChild<QRadioButton*>(QStringLiteral("ValueRadio"))->isChecked());
        QVERIFY(combo("Value")->currentText().isEmpty());
        QVERIFY(d.reEdit(QStringLiteral("p")));
        QVERIFY(d.findChild<QRadioButton*>(QStringLiteral("ParametricRadio"))->isChecked());
        QCOMPARE(combo("TEnd")->currentText(), QStringLiteral("2"));
        QCOMPARE(combo("TSteps")->currentText(), QStringLiteral("5"));
        QCOMPARE(combo("Value")->currentText(), QStringLiteral("t"));
        QCOMPARE(combo("NameEdit")->currentText(), QStringLiteral("p"));
        QVERIFY(!d.reEdit(QStringLiteral("a")));
        // (names entered before are offered again)
        QVERIFY(combo("NameEdit")->findText(QStringLiteral("r")) >= 0);

        // (re-edited from the Data pane's menu)
        DataBrowser browser(&doc);
        const auto entries = [&] {
            QStringList texts;
            std::unique_ptr<QMenu> menu(browser.createContextMenu());
            for (QAction* a : menu->actions())
                texts << a->text();
            return texts;
        };
        browser.select({QStringLiteral("a")});
        QVERIFY(!entries().contains(QStringLiteral("Edit")));
        browser.select({QStringLiteral("e")});
        QVERIFY(entries().contains(QStringLiteral("Edit")));
        QSignalSpy spy(&browser, &DataBrowser::editRequested);
        std::unique_ptr<QMenu> menu(browser.createContextMenu());
        for (QAction* a : menu->actions())
            if (a->text() == QLatin1String("Edit"))
                a->trigger();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy[0][0].toString(), QStringLiteral("e"));
    }

    // Feusz (dataset_editor.md §6.1, §6.2): moving with Enter, filling,
    // clearing, rows of the selection, the formula bar, how read-only
    // columns and cells past a dataset's end look
    void dataGridEditing() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        ci.SetData(QStringLiteral("b"), QVariantList{5.0});
        // (a range: computed without Python)
        ci.SetDataRange(QStringLiteral("r"), 2, QVariantList{0.0, 1.0}, {}, {}, {}, true);
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a")});
        QTableView* t = d.table();
        QAbstractItemModel* m = t->model();
        auto a = [&] {
            return dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data();
        };
        auto action = [&](const QString& text) {
            for (QAction* x : t->actions())
                if (x->text() == text)
                    return x;
            return static_cast<QAction*>(nullptr);
        };
        auto select = [&](int r0, int r1) {
            t->setCurrentIndex(m->index(r0, 0));
            t->selectionModel()->select(QItemSelection(m->index(r0, 0), m->index(r1, 0)),
                                        QItemSelectionModel::ClearAndSelect);
        };
        t->setFocus();

        // Enter goes down, also after typing
        t->setCurrentIndex(m->index(0, 0));
        QTest::keyClick(t, Qt::Key_Return);
        QCOMPARE(t->currentIndex().row(), 1);
        t->edit(m->index(1, 0));
        auto* ed = t->viewport()->findChild<QLineEdit*>();
        QVERIFY(ed);
        ed->setText(QStringLiteral("7"));
        QTest::keyClick(ed, Qt::Key_Return);
        // (Qt commits the editor queued)
        QTRY_COMPARE(a(), (feusz::Column{1, 7, 3}));
        QCOMPARE(t->currentIndex().row(), 2);

        // Del, then the blank filled from above
        select(1, 1);
        QCOMPARE(action(QStringLiteral("Clear"))->shortcut(), QKeySequence(QKeySequence::Delete));
        action(QStringLiteral("Clear"))->trigger();
        QVERIFY(std::isnan(a()[1]));
        QCOMPARE(a().size(), size_t(3));
        select(0, 2);
        action(QStringLiteral("Fill blanks from above"))->trigger();
        QCOMPARE(a(), (feusz::Column{1, 1, 3}));
        // a series, into the "+" row; fill down (Ctrl+D)
        select(0, 3);
        action(QStringLiteral("Fill series"))->trigger();
        QCOMPARE(a(), (feusz::Column{1, 2, 3, 4}));
        select(0, 2);
        QCOMPARE(action(QStringLiteral("Fill down"))->shortcut(),
                 QKeySequence(Qt::CTRL | Qt::Key_D));
        action(QStringLiteral("Fill down"))->trigger();
        QCOMPARE(a(), (feusz::Column{1, 1, 1, 4}));
        doc.undo(); // (one step)
        QCOMPARE(a(), (feusz::Column{1, 2, 3, 4}));

        // Ctrl+Enter: what is typed in all the selected cells
        select(0, 1);
        t->edit(m->index(0, 0));
        ed = t->viewport()->findChild<QLineEdit*>();
        QVERIFY(ed);
        ed->setText(QStringLiteral("9"));
        QTest::keyClick(ed, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyRelease(t, Qt::Key_Control); // (the editor gone, QTest leaves Ctrl down)
        QCOMPARE(a(), (feusz::Column{9, 9, 3, 4}));
        QCOMPARE(t->currentIndex().row(), 0);
        doc.undo();
        QCOMPARE(a(), (feusz::Column{1, 2, 3, 4}));

        // rows: as many as selected
        select(1, 2);
        action(QStringLiteral("Insert row"))->trigger();
        QCOMPARE(a(), (feusz::Column{1, 0, 0, 2, 3, 4}));
        select(1, 2);
        action(QStringLiteral("Delete row"))->trigger();
        QCOMPARE(a(), (feusz::Column{1, 2, 3, 4}));

        // the formula bar: all the digits, typed values
        QLineEdit* bar = d.formulaBar();
        t->setCurrentIndex(m->index(0, 0));
        QCOMPARE(bar->text(), QStringLiteral("1.0"));
        QVERIFY(!bar->isReadOnly());
        bar->setText(QStringLiteral("0.30000000000000004"));
        emit bar->returnPressed();
        QCOMPARE(a()[0], 0.30000000000000004);
        QCOMPARE(bar->text(), QStringLiteral("0.30000000000000004"));

        // read only on grey with ƒ; past the end hatched
        d.selectDatasets({QStringLiteral("r")});
        m = t->model();
        QVERIFY(m->headerData(0, Qt::Horizontal).toString().startsWith(QStringLiteral("ƒ ")));
        QVERIFY(m->index(0, 0).data(Qt::BackgroundRole).isValid());
        t->setCurrentIndex(m->index(0, 0));
        QVERIFY(bar->isReadOnly());
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("b")});
        m = t->model();
        QCOMPARE(m->columnCount(), 2);
        QVERIFY(!m->index(0, 1).data(Qt::BackgroundRole).isValid());
        QCOMPARE(m->index(1, 1).data(Qt::BackgroundRole).value<QBrush>().style(), Qt::BDiagPattern);
        QVERIFY(!m->index(4, 1).data(Qt::BackgroundRole).isValid()); // (the "+" row)

        // an expression dataset's expression, in the formula bar
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("a*2"), {}, {}, {}, true);
        d.selectDatasets({QStringLiteral("e")});
        t->setCurrentIndex(t->model()->index(0, 0));
        QCOMPARE(bar->text(), QStringLiteral("=a*2"));
        bar->setText(QStringLiteral("=a*3"));
        emit bar->returnPressed();
        QCOMPARE(dynamic_cast<const feusz::DatasetExpression&>(*doc.dataset(QStringLiteral("e")))
                     .parts()
                     .data,
                 QStringLiteral("a*3"));
        QCOMPARE(m->headerData(1, Qt::Horizontal, Qt::ToolTipRole).toString(), QStringLiteral("b"));
    }

    // Feusz (dataset_editor.md §6.3, §6.1): the selection's statistics,
    // find and replace, rows filtered, 2D grids either way up
    void dataGridViewing() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        ci.SetDataText(QStringLiteral("t"),
                       QStringList{QStringLiteral("apple"), QStringLiteral("Banana"),
                                   QStringLiteral("cherry")});
        ci.ImportString2D(QStringLiteral("z"), QStringLiteral("1 2\n3 4\n"));
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("t")});
        QTableView* t = d.table();
        QAbstractItemModel* m = t->model();
        QCOMPARE(m->columnCount(), 2);
        const auto text = [&] {
            return dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("t")))
                .data();
        };

        QSignalSpy summary(&d, &DataEditor::summaryChanged);
        t->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(2, 0)),
                                    QItemSelectionModel::ClearAndSelect);
        QCOMPARE(d.selectionSummary(),
                 QStringLiteral("Sum: 6  Average: 2  Min: 1  Max: 3  Count: 3"));
        QVERIFY(!summary.isEmpty());
        t->selectionModel()->select(QItemSelection(m->index(0, 1), m->index(1, 1)),
                                    QItemSelectionModel::ClearAndSelect);
        QCOMPARE(d.selectionSummary(), QStringLiteral("Count: 2"));
        t->selectionModel()->select(m->index(0, 0), QItemSelectionModel::ClearAndSelect);
        QCOMPARE(d.selectionSummary(), QString());

        // find (ignoring case), replace
        t->setCurrentIndex(m->index(0, 0));
        QVERIFY(d.findNext(QStringLiteral("AN")));
        QCOMPARE(t->currentIndex(), m->index(1, 1));
        QVERIFY(!d.findNext(QStringLiteral("zzz")));
        QCOMPARE(d.replaceAll(QStringLiteral("an"), QStringLiteral("AN")), 1);
        QCOMPARE(text()[1], QStringLiteral("BANANa"));
        QCOMPARE(d.replaceAll(QStringLiteral("2"), QStringLiteral("5")), 1);
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (feusz::Column{1, 5, 3}));
        doc.undo();
        doc.undo();
        QCOMPARE(text()[1], QStringLiteral("Banana"));
        auto* bar = d.findChild<QWidget*>(QStringLiteral("FindBar"));
        QVERIFY(!bar->isVisible());
        d.showFind(true);
        QVERIFY(bar->isVisible());
        QVERIFY(d.findChild<QLineEdit*>(QStringLiteral("ReplaceText"))->isVisible());

        // rows filtered: shown, not changed; the "+" row stays
        d.setRowFilter(QStringLiteral("CHERRY"));
        QVERIFY(t->isRowHidden(0));
        QVERIFY(t->isRowHidden(1));
        QVERIFY(!t->isRowHidden(2));
        QVERIFY(!t->isRowHidden(3));
        QCOMPARE(text().size(), 3);
        d.setRowFilter({});
        QVERIFY(!t->isRowHidden(0));

        // 2D: the highest y at the top, or the lowest
        auto* low = t->findChild<QAction*>(QStringLiteral("LowestFirst"));
        QVERIFY(!low->isVisible());
        d.selectDatasets({QStringLiteral("z")});
        m = t->model();
        QVERIFY(low->isVisible());
        const double top = m->index(0, 0).data().toDouble();
        const double bottom = m->index(1, 0).data().toDouble();
        low->setChecked(true);
        QCOMPARE(t->model()->index(0, 0).data().toDouble(), bottom);
        QCOMPARE(t->model()->index(1, 0).data().toDouble(), top);
        // (kept for the next grid)
        d.selectDatasets({QStringLiteral("a")});
        d.selectDatasets({QStringLiteral("z")});
        QCOMPARE(t->model()->index(0, 0).data().toDouble(), bottom);
    }

    // Feusz (dataset_editor.md §8.3): a table pasted as new datasets, from
    // a draft shown in place of the table
    void dataPasteAsNew() {
        feusz::Document doc;
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        QWidget* draft = d.pasteDraft();
        QVERIFY(!draft->isVisible());
        QApplication::clipboard()->setText(QStringLiteral("x\t+-\tname\n1\t0.1\ta\n2\t0.2\tb\n"));
        // Paste with nothing shown
        QAction* paste = d.table()->findChild<QAction*>(QStringLiteral("TablePaste"));
        QVERIFY(paste->isEnabled());
        paste->trigger();
        QVERIFY(draft->isVisible());
        QVERIFY(!d.table()->isVisible());
        auto* header = draft->findChild<QCheckBox*>(QStringLiteral("PasteHeader"));
        auto* columns = draft->findChild<QTableWidget*>(QStringLiteral("PasteColumns"));
        QVERIFY(header->isChecked());
        QCOMPARE(columns->columnCount(), 3);
        QCOMPARE(columns->rowCount(), 3 + 2);
        QCOMPARE(columns->item(0, 0)->text(), QStringLiteral("x"));
        QCOMPARE(static_cast<QComboBox*>(columns->cellWidget(1, 2))->currentIndex(), 1); // text
        QCOMPARE(static_cast<QComboBox*>(columns->cellWidget(2, 1))->currentIndex(), 1); // +-

        // a bad name: told in the draft, nothing made
        columns->item(0, 0)->setText(QString());
        draft->findChild<QPushButton*>(QStringLiteral("PasteCreate"))->click();
        QVERIFY(!draft->findChild<QLabel*>(QStringLiteral("PasteError"))->text().isEmpty());
        QVERIFY(doc.datasets().empty());
        // changed, then made: one undo step, shown
        columns->item(0, 0)->setText(QStringLiteral("x"));
        columns->item(0, 2)->setText(QStringLiteral("label"));
        draft->findChild<QPushButton*>(QStringLiteral("PasteCreate"))->click();
        QVERIFY(!draft->isVisible());
        QVERIFY(d.table()->isVisible());
        QCOMPARE(doc.datasets().size(), size_t(2));
        const auto& x = dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("x")));
        QCOMPARE(x.data(), (feusz::Column{1, 2}));
        QCOMPARE(*x.serr(), (feusz::Column{0.1, 0.2}));
        QCOMPARE(
            dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("label"))).data(),
            (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        QCOMPARE(browser.selectedNames(),
                 (QStringList{QStringLiteral("label"), QStringLiteral("x")}));
        QVERIFY(d.table()->model());
        doc.undo();
        QVERIFY(doc.datasets().empty());

        // no names: the first row is values; Ctrl+Shift+V; cancelled
        d.table()->findChild<QAction*>(QStringLiteral("PasteNew"))->trigger();
        header->setChecked(false);
        QCOMPARE(columns->rowCount(), 3 + 3);
        QCOMPARE(columns->item(0, 0)->text(), QStringLiteral("pasted"));
        draft->findChild<QPushButton*>(QStringLiteral("PasteCancel"))->click();
        QVERIFY(!draft->isVisible());
        QVERIFY(doc.datasets().empty());
        // nothing to paste
        QApplication::clipboard()->clear();
        QVERIFY(!d.pasteAsNew());
    }

    // a dataset used by a setting in a group (the colours of points): listed
    // with its widget; an axis that has gone since the page was drawn has
    // no values
    void usagesInGroups() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("c"), QVariantList{1.0, 2.0});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("xy1/Color/points"), QStringLiteral("c"));
        QListWidget* usages = w.dataEditor()->usages();
        w.dataEditor()->selectDatasets({QStringLiteral("c")});
        QCOMPARE(usages->count(), 1);
        QVERIFY2(usages->item(0)->text().startsWith(QStringLiteral("xy1 ")),
                 qPrintable(usages->item(0)->text()));
        emit usages->itemClicked(usages->item(0));
        QCOMPARE(w.selectedWidgets().size(), size_t(1));
        QCOMPARE(w.selectedWidgets().front()->name(), QStringLiteral("xy1"));

        auto* view = w.findChild<PageView*>();
        w.show();
        view->setPagePath(QStringLiteral("/page1"));
        QTRY_VERIFY(!view->isDrawing());
        const QPointF middle = view->rect().center();
        ci.Set(QStringLiteral("x/mode"), QStringLiteral("datetime"));
        QTRY_VERIFY(!view->isDrawing());
        view->refresh();
        const auto before = view->dateAxesAt(middle);
        QVERIFY(before.contains(QStringLiteral("x")));
        ci.Remove(QStringLiteral("x")); // (not drawn again yet)
        QVERIFY(!view->dateAxesAt(middle).contains(QStringLiteral("x")));
    }

    // Feusz (dataset_editor.md §4): "Show data" on a widget: its datasets
    // side by side in the Data mode
    void showDataMenu() {
        MainWindow w;
        feusz::CommandInterface ci(*w.document());
        ci.SetData(QStringLiteral("u"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("v"), QVariantList{3.0, 4.0});
        ci.SetData(QStringLiteral("other"), QVariantList{5.0});
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("xData"), QStringLiteral("u")},
                                      {QStringLiteral("yData"), QStringLiteral("v*2")}});
        w.selectWidget(QStringLiteral("/page1/graph1"), QStringLiteral("new"));
        QMenu menu;
        w.addShowData(&menu); // (a graph: the datasets of what is in it)
        auto* show = menu.findChild<QAction*>(QStringLiteral("ShowData"));
        QVERIFY(show);
        show->trigger();
        QVERIFY(w.dataMode());
        QCOMPARE(w.dataEditor()->browser()->selectedNames(),
                 (QStringList{QStringLiteral("u"), QStringLiteral("v")}));
        // the Dataset pane lists where they are used; a widget clicked
        // there is shown in the Plot mode
        QListWidget* usages = w.dataEditor()->usages();
        QStringList texts;
        for (int i = 0; i < usages->count(); ++i)
            texts << usages->item(i)->text();
        QVERIFY2(texts.contains(QStringLiteral("u: xy1 — xData")), qPrintable(texts.join('|')));
        QVERIFY2(texts.contains(QStringLiteral("v: xy1 — yData")), qPrintable(texts.join('|')));
        w.dataEditor()->selectDatasets({QStringLiteral("other")});
        QCOMPARE(usages->count(), 1);
        QVERIFY(!(usages->item(0)->flags() & Qt::ItemIsEnabled)); // "(not used)"
        w.dataEditor()->selectDatasets({QStringLiteral("u")});
        QCOMPARE(usages->count(), 1);
        emit usages->itemClicked(usages->item(0));
        QVERIFY(!w.dataMode());
        QCOMPARE(w.selectedWidgets().size(), size_t(1));
        QCOMPARE(w.selectedWidgets().front()->name(), QStringLiteral("xy1"));
        // "→" beside a dataset setting: what it names, or its expression
        const auto toData = [&](const QString& settingPath) -> QToolButton* {
            for (PropertyEditor* p : allEditors(w))
                for (QTreeWidgetItemIterator it(p); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == settingPath)
                        if (QWidget* cell = p->itemWidget(*it, 1))
                            return cell->findChild<QToolButton*>(QStringLiteral("ShowDataButton"));
            return nullptr;
        };
        QToolButton* button = nullptr;
        QTRY_VERIFY((button = toData(QStringLiteral("/page1/graph1/xy1/yData"))));
        QVERIFY(qobject_cast<QComboBox*>(PropertyEditor::valueEditor(button->parentWidget())));
        button->click();
        QVERIFY(w.dataMode());
        QCOMPARE(w.dataEditor()->browser()->selectedNames(), QStringList{QStringLiteral("v")});
        w.setDataMode(false);
        // nothing used: no entry
        w.setDataMode(false);
        w.selectWidget(QStringLiteral("/page1/graph1/x"), QStringLiteral("new"));
        QMenu none;
        w.addShowData(&none);
        QVERIFY(!none.findChild<QAction*>(QStringLiteral("ShowData")));
    }

    // Feusz (dataset_editor.md E6): a dataset linked to a file is edited
    // only once unlinked, which the editor offers above the table
    void dataLinkedEdit() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("d.dat"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1\n2\n");
        }
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.ImportFile(file, QStringLiteral("x"), false, true);
        ci.SetData(QStringLiteral("y"), QVariantList{5.0});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        auto* banner = d.findChild<QWidget*>(QStringLiteral("LinkBanner"));
        d.selectDatasets({QStringLiteral("y")});
        QVERIFY(!banner->isVisible());
        d.selectDatasets({QStringLiteral("x")});
        QVERIFY(banner->isVisible());
        QTableView* t = d.table();
        QVERIFY(!(t->model()->flags(t->model()->index(0, 0)) & Qt::ItemIsEditable));
        // not changed by pasting or filling either
        QApplication::clipboard()->setText(QStringLiteral("9"));
        t->setCurrentIndex(t->model()->index(0, 0));
        t->findChild<QAction*>(QStringLiteral("TablePaste"))->trigger();
        const auto x = [&] {
            return dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("x"))).data();
        };
        QCOMPARE(x(), (feusz::Column{1, 2}));
        QVERIFY(!d.sortRows(true));
        // unlinked: edited
        d.findChild<QPushButton*>(QStringLiteral("UnlinkEditButton"))->click();
        QVERIFY(!doc.datasets().at(QStringLiteral("x")).link);
        QVERIFY(!banner->isVisible());
        QVERIFY(t->model()->flags(t->model()->index(0, 0)) & Qt::ItemIsEditable);
        QVERIFY(d.sortRows(true));
        QCOMPARE(x(), (feusz::Column{2, 1}));
        doc.undo();
        doc.undo();
        QVERIFY(doc.datasets().at(QStringLiteral("x")).link);
        QVERIFY(banner->isVisible());
    }

    // Feusz (dataset_editor.md §6.2): the selection's corner dragged down
    // continues the numbers in equal steps, repeats other values
    void dataDragSeries() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 3.0});
        ci.SetDataText(QStringLiteral("t"), QStringList{QStringLiteral("p"), QStringLiteral("q")});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.resize(600, 400);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("t")});
        QTableView* t = d.table();
        QAbstractItemModel* m = t->model();
        t->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 1)),
                                    QItemSelectionModel::ClearAndSelect);
        QWidget* vp = t->viewport();
        const QPoint corner = t->visualRect(m->index(1, 1)).bottomRight();
        QTest::mousePress(vp, Qt::LeftButton, {}, corner);
        QTest::mouseMove(vp, t->visualRect(m->index(2, 1)).center());
        QTest::mouseRelease(vp, Qt::LeftButton, {}, t->visualRect(m->index(2, 1)).center());
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (feusz::Column{1, 3, 5}));
        QCOMPARE(dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("t"))).data(),
                 (QStringList{QStringLiteral("p"), QStringLiteral("q"), QStringLiteral("p")}));
        QCOMPARE(t->selectionModel()->selectedIndexes().size(), 6);
        doc.undo(); // (one step)
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (feusz::Column{1, 3}));
    }

    // Feusz (dataset_editor.md §6.2): the "+": a new dataset from a name
    // and a value or an expression, shown beside the others
    void dataNewColumn() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a")});
        auto* bar = d.findChild<QWidget*>(QStringLiteral("NewColumnBar"));
        QVERIFY(!bar->isVisible());
        d.findChild<QToolButton*>(QStringLiteral("NewColumnButton"))->click();
        QVERIFY(bar->isVisible());
        // a number, down the longest dataset shown
        d.findChild<QLineEdit*>(QStringLiteral("NewColumnName"))->setText(QStringLiteral("w"));
        d.findChild<QLineEdit*>(QStringLiteral("NewColumnValue"))->setText(QStringLiteral("0.5"));
        d.findChild<QPushButton*>(QStringLiteral("NewColumnAdd"))->click();
        QVERIFY(!bar->isVisible());
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("w"))).data(),
                 (feusz::Column{0.5, 0.5, 0.5}));
        QCOMPARE(browser.selectedNames(), (QStringList{QStringLiteral("a"), QStringLiteral("w")}));
        QCOMPARE(d.table()->model()->columnCount(), 2);
        // text; an expression (a linked expression dataset)
        QVERIFY(d.newColumn(QStringLiteral("t"), QStringLiteral("n/a")));
        QCOMPARE(dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("t")))
                     .data()
                     .size(),
                 3);
        QVERIFY(d.newColumn(QStringLiteral("e"), QStringLiteral("= a*2")));
        QCOMPARE(dynamic_cast<const feusz::DatasetExpression&>(*doc.dataset(QStringLiteral("e")))
                     .parts()
                     .data,
                 QStringLiteral("a*2"));
        QCOMPARE(d.table()->model()->columnCount(), 4);
        // refused: a name taken or not valid
        QSignalSpy told(&d, &DataEditor::message);
        QVERIFY(!d.newColumn(QStringLiteral("a"), QStringLiteral("1")));
        QVERIFY(!d.newColumn(QStringLiteral("x`y"), QStringLiteral("1")));
        QCOMPARE(told.count(), 2);
        // or an expression that fails (it made an empty dataset)
        if (feusz::expressionEvaluator()) {
            QVERIFY(!d.newColumn(QStringLiteral("f"), QStringLiteral("=nosuch*2")));
            QCOMPARE(told.count(), 3);
            QVERIFY(told.last().at(0).toString().contains(QLatin1String("nosuch")));
        }
        QCOMPARE(doc.datasets().size(), size_t(4));
    }

    // Feusz: the header's band, each dataset's name with its type under it,
    // tall enough for descenders; the name and the type changed there
    void dataHeaderNameAndType() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0});
        ci.SetData(QStringLiteral("y"), QVariantList{3.0, 4.0});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.resize(600, 400);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a")});
        QAbstractItemModel* m = d.table()->model();
        // (a table of one dataset has the band too)
        QCOMPARE(m->headerData(0, Qt::Horizontal, feusz::app::DatasetHeaderRole).toString(),
                 QStringLiteral("a"));
        QCOMPARE(m->headerData(0, Qt::Horizontal, feusz::app::DatasetTypeRole).toString(),
                 QStringLiteral("1D"));
        QCOMPARE(m->headerData(0, Qt::Horizontal, feusz::app::ColumnHeaderRole).toString(),
                 QStringLiteral("Data"));
        QHeaderView* h = d.table()->horizontalHeader();
        const QFontMetrics fm(h->font());
        QVERIFY(h->height() >= 3 * fm.height());
        // the "+" just after the last column
        auto* plus = h->findChild<QToolButton*>(QStringLiteral("HeaderNewColumn"));
        QVERIFY(plus && plus->isVisible());
        QCOMPARE(plus->menu(), d.newMenu());
        QVERIFY(plus->x() >= h->sectionViewportPosition(0) + h->sectionSize(0) - 1);

        // the type: numbers as text, and back; one undo step each
        QVERIFY(d.setDatasetType(QStringLiteral("a"), 1));
        QCOMPARE(dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (QStringList{QStringLiteral("1"), QStringLiteral("2")}));
        QCOMPARE(m->headerData(0, Qt::Horizontal, feusz::app::DatasetTypeRole).toString(),
                 QStringLiteral("Text"));
        doc.undo();
        QVERIFY(dynamic_cast<const feusz::Dataset1D*>(doc.dataset(QStringLiteral("a")).get()));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("y*2"), {}, {}, {}, true);
        QSignalSpy told(&d, &DataEditor::message);
        QVERIFY(!d.setDatasetType(QStringLiteral("e"), 1)); // (made by an expression)
        QCOMPARE(told.count(), 1);

        // the name, edited over its column (Enter renames)
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("y")});
        d.editDatasetName(QStringLiteral("a"));
        auto* edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QVERIFY(edit && edit->isVisible());
        QCOMPARE(edit->text(), QStringLiteral("a"));
        edit->setText(QStringLiteral("b"));
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(doc.dataset(QStringLiteral("b")) && !doc.dataset(QStringLiteral("a")));
        QCOMPARE(d.shownDatasets(), (QStringList{QStringLiteral("b"), QStringLiteral("y")}));
        // (Escape does not)
        d.editDatasetName(QStringLiteral("y"));
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        edit->setText(QStringLiteral("z"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(doc.dataset(QStringLiteral("y")));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        // (a double click on the name edits it, centred as the name is)
        const QPoint onName(h->sectionViewportPosition(0) + h->sectionSize(0) / 2,
                            fm.height() / 2 + 2);
        QTest::mouseDClick(h->viewport(), Qt::LeftButton, {}, onName);
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QVERIFY(edit && edit->isVisible());
        QCOMPARE(edit->text(), QStringLiteral("b"));
        QCOMPARE(edit->alignment() & Qt::AlignHorizontal_Mask, Qt::AlignHCenter);
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(doc.dataset(QStringLiteral("b")));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // (another band's name double-clicked while one is typed: the one
        // typed renamed first, not lost)
        d.selectDatasets({QStringLiteral("b"), QStringLiteral("y")});
        d.editDatasetName(QStringLiteral("b"));
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        edit->setText(QStringLiteral("b2"));
        d.editDatasetName(QStringLiteral("y"));
        QVERIFY(doc.dataset(QStringLiteral("b2")) && !doc.dataset(QStringLiteral("b")));
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QVERIFY(edit && edit->isVisible());
        QCOMPARE(edit->text(), QStringLiteral("y"));
        // (and so does a new dataset from the "+"; y is used by e, so not
        // renamed here: that asks first)
        d.editDatasetName(QStringLiteral("b2"));
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QCOMPARE(edit->text(), QStringLiteral("b2"));
        edit->setText(QStringLiteral("b3"));
        const QString made = d.addDataset(0);
        QVERIFY(doc.dataset(QStringLiteral("b3")) && !doc.dataset(QStringLiteral("b2")));
        QVERIFY(doc.dataset(made));
        QTest::keyClick(h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor")),
                        Qt::Key_Escape);
        doc.undo(); // (the new dataset)
        doc.undo(); // (b3)
        doc.undo(); // (b2)
        QVERIFY(doc.dataset(QStringLiteral("b")) && doc.dataset(QStringLiteral("y")));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // (other datasets shown while a name is edited: the editor goes,
        // nothing renamed, the selection kept)
        d.selectDatasets({QStringLiteral("b"), QStringLiteral("y")});
        d.editDatasetName(QStringLiteral("b"));
        edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QVERIFY(edit && edit->isVisible());
        edit->setText(QStringLiteral("c"));
        d.selectDatasets({QStringLiteral("y")});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor")));
        QVERIFY(doc.dataset(QStringLiteral("b")) && !doc.dataset(QStringLiteral("c")));
        QCOMPARE(d.shownDatasets(), QStringList{QStringLiteral("y")});
        // (and so does a cell's editor)
        d.selectDatasets({QStringLiteral("b"), QStringLiteral("y")});
        d.table()->setFocus();
        d.table()->edit(d.table()->model()->index(0, 0));
        QVERIFY(d.table()->findChild<QLineEdit*>() &&
                d.table()->findChild<QLineEdit*>()->isVisible());
        d.selectDatasets({QStringLiteral("y")});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (const QLineEdit* e : d.table()->findChildren<QLineEdit*>())
            QVERIFY2(!e->isVisible(), qPrintable(e->objectName()));
    }

    // Feusz: the "+" after the last column: new datasets of a type, of a
    // value, or by an operation, on the sheet shown (with its tag)
    // Feusz: the name edited over its own band, also when the table is
    // wider than the window, and kept there as the columns scroll and
    // change width
    void dataHeaderEditorPlaced() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        QStringList names;
        for (int i = 0; i < 12; ++i) {
            names << QStringLiteral("set%1").arg(i);
            ci.SetData(names.back(), QVariantList{1.0, 2.0});
        }
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.resize(400, 300);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets(names);
        auto* h = d.table()->horizontalHeader();
        auto band = [&](const QString& name) {
            for (int c = 0; c < h->count(); ++c)
                if (h->model()->headerData(c, Qt::Horizontal, feusz::app::DatasetHeaderRole) ==
                    name)
                    return QRect(h->sectionViewportPosition(c), 0, h->sectionSize(c), 1);
            return QRect();
        };
        // (the last dataset, past the right edge: scrolled to, edited there)
        const QString n = QStringLiteral("set9"); // (set10, set11 sort first)
        QVERIFY(band(n).left() > h->viewport()->width());
        d.editDatasetName(n);
        auto* edit = h->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        QVERIFY(edit && edit->isVisible());
        QCOMPARE(edit->text(), n);
        QVERIFY(d.table()->horizontalScrollBar()->value() > 0);
        QVERIFY(h->viewport()->rect().contains(edit->geometry().center()));
        QCOMPARE(edit->geometry().center().x(), band(n).center().x());
        // (scrolled back, and a column wider: it follows its band)
        d.table()->horizontalScrollBar()->setValue(0);
        QTRY_COMPARE(edit->geometry().center().x(), band(n).center().x());
        h->resizeSection(0, h->sectionSize(0) + 40);
        QTRY_COMPARE(edit->geometry().center().x(), band(n).center().x());
        QTest::keyClick(edit, Qt::Key_Escape);
    }

    // Feusz (dataset_editor.md §6.2): the corner dragged below the table
    // scrolls it, and fills as far as the rows shown (not to the end of
    // the data at once)
    void dataFillHandleDrag() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        QVariantList values{0.0, 0.0};
        for (int i = 2; i < 300; ++i)
            values << 5.0;
        ci.SetData(QStringLiteral("a"), values);
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.resize(400, 300);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a")});
        QTableView* t = d.table();
        QAbstractItemModel* m = t->model();
        t->setCurrentIndex(m->index(0, 0));
        t->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 0)),
                                    QItemSelectionModel::ClearAndSelect);
        const QRect cell = t->visualRect(m->index(1, 0));
        const QPoint handle(cell.right() - 1, cell.bottom() - 1);
        QWidget* vp = t->viewport();
        QTest::mousePress(vp, Qt::LeftButton, {}, handle);
        // (just below the table: some steps of scrolling, not the end)
        QTest::mouseMove(vp, QPoint(handle.x(), vp->height() + 10));
        QTRY_VERIFY(t->verticalScrollBar()->value() >= 3);
        // (let go there: as far as the last row shown)
        const int shown = t->rowAt(vp->height() - 1);
        QTest::mouseRelease(vp, Qt::LeftButton, {}, QPoint(handle.x(), vp->height() + 10));
        const auto& a = dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a")));
        QCOMPARE(a.data().size(), size_t(300));
        QVERIFY(shown > 2 && shown < 290);
        QCOMPARE(a.data()[size_t(shown)], 0.0);
        QCOMPARE(a.data()[size_t(shown) + 1], 5.0);
        doc.undo();

        // (the button let go where the table did not hear it: the drag
        // given up, the next click no fill)
        t->verticalScrollBar()->setValue(0);
        t->setCurrentIndex(m->index(0, 0));
        t->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 0)),
                                    QItemSelectionModel::ClearAndSelect);
        QTest::mousePress(vp, Qt::LeftButton, {}, handle);
        QTest::mouseMove(vp, QPoint(handle.x(), vp->height() + 10));
        QTRY_VERIFY(t->verticalScrollBar()->value() > 0);
        QTest::mouseRelease(d.formulaBar(), Qt::LeftButton, {}, QPoint(2, 2));
        QTest::qWait(100);
        const int scrolled = t->verticalScrollBar()->value();
        QTest::qWait(200);
        QCOMPARE(t->verticalScrollBar()->value(), scrolled);
        t->verticalScrollBar()->setValue(0);
        const QRect other = t->visualRect(m->index(5, 0));
        QTest::mouseClick(vp, Qt::LeftButton, {}, other.center());
        const auto& b = dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a")));
        QCOMPARE(b.data()[2], 5.0);
        // (nor after the table lost the focus mid-drag)
        t->setFocus();
        t->setCurrentIndex(m->index(0, 0));
        t->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 0)),
                                    QItemSelectionModel::ClearAndSelect);
        QTest::mousePress(vp, Qt::LeftButton, {}, handle);
        QTest::mouseMove(vp, QPoint(handle.x(), t->visualRect(m->index(4, 0)).center().y()));
        d.formulaBar()->setFocus();
        QTest::mouseRelease(vp, Qt::LeftButton, {}, handle);
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data()[2],
                 5.0);
    }

    void dataNewColumnMenu() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0, 3.0});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a")});
        // a type: as long as those shown, shown with them, its name edited
        QVERIFY(d.newMenu()->findChild<QAction*>(QStringLiteral("NewText")));
        QCOMPARE(d.addDataset(1), QStringLiteral("new dataset"));
        QCOMPARE(
            dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("new dataset")))
                .data()
                .size(),
            3);
        QCOMPARE(d.shownDatasets(),
                 (QStringList{QStringLiteral("a"), QStringLiteral("new dataset")}));
        QVERIFY(d.table()->horizontalHeader()->findChild<QLineEdit*>(
            QStringLiteral("HeaderNameEditor")));
        QVERIFY(doc.datasets().at(QStringLiteral("new dataset")).tags.isEmpty());

        // on a tag's sheet: tagged, so shown there; one undo step
        doc.applyOperation(
            std::make_unique<feusz::OperationDataTag>(QStringLiteral("t"),
                                                     QStringList{QStringLiteral("a")}));
        d.sheets()->setCurrentIndex(1);
        QCOMPARE(d.sheetTag(), QStringLiteral("t"));
        const QString n = d.addDataset(0);
        QCOMPARE(doc.datasets().at(n).tags, QStringList{QStringLiteral("t")});
        QVERIFY(d.shownDatasets().contains(n));
        QVERIFY(d.newColumn(QStringLiteral("e"), QStringLiteral("=a+1")));
        QCOMPARE(doc.datasets().at(QStringLiteral("e")).tags, QStringList{QStringLiteral("t")});
        QVERIFY(d.shownDatasets().contains(QStringLiteral("e")));
        QCOMPARE(d.sheets()->currentIndex(), 1);
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("e")));

        // an operation: what it makes while its dialog is open, tagged
        QDialog* dialog = nullptr;
        d.setOperations([&](QMenu* menu) {
            menu->addAction(QStringLiteral("op"), [&] {
                dialog = new QDialog(&d);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            });
        });
        emit d.newMenu()->aboutToShow();
        auto* ops = d.newMenu()->findChild<QMenu*>(QStringLiteral("NewFromOperation"));
        emit ops->aboutToShow();
        QCOMPARE(ops->actions().size(), 1);
        ops->actions().front()->trigger();
        QVERIFY(dialog);
        QTest::qWait(20);
        dialog->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(dialog));
        const auto steps = doc.undoDescriptions().size();
        ci.SetData(QStringLiteral("made"), QVariantList{1.0});
        QTRY_COMPARE(doc.datasets().at(QStringLiteral("made")).tags,
                     QStringList{QStringLiteral("t")});
        // (tagged in the step that made it: one undo takes it away)
        QCOMPARE(doc.undoDescriptions().size(), steps + 1);
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("made")));
        doc.redo();
        // (made elsewhere meanwhile, the dialog open: not taken)
        QWidget elsewhere;
        elsewhere.show();
        elsewhere.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&elsewhere));
        ci.SetData(QStringLiteral("elsewhere"), QVariantList{1.0});
        QTest::qWait(20);
        QVERIFY(doc.datasets().at(QStringLiteral("elsewhere")).tags.isEmpty());
        dialog->close();
        QTest::qWait(20);
        ci.SetData(QStringLiteral("later"), QVariantList{1.0});
        QTest::qWait(20);
        QVERIFY(doc.datasets().at(QStringLiteral("later")).tags.isEmpty());

        // (a dialog open already, named by the operation: followed too)
        auto* open = new QDialog(&d);
        open->setAttribute(Qt::WA_DeleteOnClose);
        open->show();
        QVERIFY(QTest::qWaitForWindowExposed(open));
        d.setOperations([&](QMenu* menu) {
            menu->addAction(QStringLiteral("again"), [&] {
                open->show();
                d.watchOperation(open);
            });
        });
        ops->clear();
        emit d.newMenu()->aboutToShow();
        emit ops->aboutToShow();
        ops->actions().front()->trigger();
        QTest::qWait(20);
        open->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(open));
        ci.SetData(QStringLiteral("reused"), QVariantList{1.0});
        QTRY_COMPARE(doc.datasets().at(QStringLiteral("reused")).tags,
                     QStringList{QStringLiteral("t")});
        open->close();
        QTest::qWait(20);
        dialog = nullptr;
        d.setOperations([&](QMenu* menu) {
            menu->addAction(QStringLiteral("op"), [&] {
                dialog = new QDialog(&d);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->show();
            });
        });
        ops->clear();
        emit ops->aboutToShow();

        // on the Selection sheet: shown with those selected, untagged
        d.selectDatasets({QStringLiteral("a")});
        QCOMPARE(d.sheets()->currentIndex(), 0);
        emit d.newMenu()->aboutToShow();
        ops->actions().front()->trigger();
        QTest::qWait(20);
        QVERIFY(dialog);
        dialog->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(dialog));
        ci.SetData(QStringLiteral("more"), QVariantList{1.0});
        QTRY_VERIFY(d.shownDatasets().contains(QStringLiteral("more")));
        QVERIFY(doc.datasets().at(QStringLiteral("more")).tags.isEmpty());
        dialog->close();
    }

    // Feusz: the widget specs' rich text labels shown as plain text, and
    // the Formatting tabs without a line across them
    void specTextPlain() {
        QCOMPARE(feusz::app::specText(QStringLiteral("Fit &chi;<sup>2</sup>")),
                 QStringLiteral("Fit χ²"));
        QCOMPARE(feusz::app::specText(QStringLiteral("Fit reduced &chi;<sup>2</sup>")),
                 QStringLiteral("Fit reduced χ²"));
        QCOMPARE(feusz::app::specText(QStringLiteral("Line")), QStringLiteral("Line"));
        feusz::Document doc;
        feusz::app::FormattingTabs tabs(&doc);
        QVERIFY(!tabs.tabBar()->drawBase());
    }

    // Feusz (dataset_editor.md E7, E8): a sheet for each tag; the rows of
    // the datasets shown sorted together
    // Feusz (dataset_editor.md §6.1): a header dragged moves its dataset,
    // all its columns, among those shown; the cell stays current
    void dataColumnOrder() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0}, QVariantList{0.1, 0.2});
        ci.SetData(QStringLiteral("b"), QVariantList{3.0, 4.0});
        ci.SetData(QStringLiteral("c"), QVariantList{5.0, 6.0});
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")});
        QTableView* t = d.table();
        QCOMPARE(t->model()->columnCount(), 4); // a, a ±, b, c
        QHeaderView* h = t->horizontalHeader();
        QVERIFY(h->sectionsMovable());
        t->setCurrentIndex(t->model()->index(1, 1)); // (a's ±)
        // c to the front
        h->moveSection(3, 0);
        QCOMPARE(d.shownDatasets(),
                 (QStringList{QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")}));
        for (int i = 0; i < h->count(); ++i)
            QCOMPARE(h->visualIndex(i), i); // (the order is the model's)
        QCOMPARE(t->model()->headerData(0, Qt::Horizontal, Qt::ToolTipRole).toString(),
                 QStringLiteral("c"));
        QCOMPARE(t->currentIndex(), t->model()->index(1, 2));
        // (the header in two levels: the dataset above its columns)
        QCOMPARE(
            t->model()->headerData(2, Qt::Horizontal, feusz::app::DatasetHeaderRole).toString(),
            QStringLiteral("a"));
        QCOMPARE(t->model()->headerData(2, Qt::Horizontal, feusz::app::ColumnHeaderRole).toString(),
                 QStringLiteral("Sym. errors"));
        // a's error column dragged after b: all of a goes there
        h->moveSection(2, 3);
        QCOMPARE(d.shownDatasets(),
                 (QStringList{QStringLiteral("c"), QStringLiteral("b"), QStringLiteral("a")}));
        QCOMPARE(t->model()->index(0, 3).data().toString(), QStringLiteral("0.1"));
        // a dataset alone: nothing to move
        d.selectDatasets({QStringLiteral("a")});
        h->moveSection(1, 0);
        QCOMPARE(h->visualIndex(0), 0);
        QCOMPARE(t->model()->index(0, 0).data().toString(), QStringLiteral("1"));
    }

    void dataSheetsAndSort() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{3.0, 1.0, 2.0});
        ci.SetData(QStringLiteral("b"), QVariantList{30.0, 10.0, 20.0});
        ci.SetData(QStringLiteral("c"), QVariantList{1.0});
        ci.SetDataRange(QStringLiteral("r"), 3, QVariantList{0.0, 1.0}, {}, {}, {}, true);
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        QTabBar* sheets = d.sheets();
        QVERIFY(!sheets->isVisible()); // (no tags)
        doc.applyOperation(std::make_unique<feusz::OperationDataTag>(
            QStringLiteral("t1"), QStringList{QStringLiteral("a"), QStringLiteral("b")}));
        doc.applyOperation(std::make_unique<feusz::OperationDataTag>(
            QStringLiteral("t2"), QStringList{QStringLiteral("c")}));
        QVERIFY(sheets->isVisible());
        QCOMPARE(sheets->count(), 3);
        QCOMPARE(sheets->tabText(1), QStringLiteral("t1"));
        sheets->setCurrentIndex(1);
        QTableView* t = d.table();
        QCOMPARE(t->model()->columnCount(), 2);
        QCOMPARE(t->model()->headerData(1, Qt::Horizontal, Qt::ToolTipRole).toString(),
                 QStringLiteral("b"));
        const auto values = [&](const char* n) {
            return dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QLatin1String(n))).data();
        };

        // sorted by the current column, the other with it; one undo step
        t->setCurrentIndex(t->model()->index(0, 0));
        QVERIFY(d.sortRows(false));
        QCOMPARE(values("a"), (feusz::Column{1, 2, 3}));
        QCOMPARE(values("b"), (feusz::Column{10, 20, 30}));
        t->setCurrentIndex(t->model()->index(0, 1));
        QVERIFY(d.sortRows(true));
        QCOMPARE(values("a"), (feusz::Column{3, 2, 1}));
        doc.undo();
        QCOMPARE(values("b"), (feusz::Column{10, 20, 30}));
        doc.undo();
        QCOMPARE(values("a"), (feusz::Column{3, 1, 2}));
        QCOMPARE(sheets->currentIndex(), 1); // (still on the sheet)

        // choosing in the Data pane goes back to its sheet
        browser.select({QStringLiteral("a"), QStringLiteral("c")});
        QCOMPARE(sheets->currentIndex(), 0);
        QCOMPARE(t->model()->columnCount(), 2);
        // not sorted: lengths differ, or read only
        QSignalSpy told(&d, &DataEditor::message);
        t->setCurrentIndex(t->model()->index(0, 0));
        QVERIFY(!d.sortRows(false));
        QCOMPARE(told.count(), 1);
        browser.select({QStringLiteral("a"), QStringLiteral("r")});
        t->setCurrentIndex(t->model()->index(0, 0));
        QVERIFY(!d.sortRows(false));
        QCOMPARE(values("a"), (feusz::Column{3, 1, 2}));
        // a tag gone, its sheet too
        doc.undo(); // (the tag t2)
        QCOMPARE(sheets->count(), 2);
    }

    // Veusz DataEditDialog: values edited, rows added at the "+" row,
    // inserted and deleted; several datasets side by side; 2D headers;
    // new, duplicated, unlinked and deleted datasets. (Feusz: the
    // datasets chosen in a Data pane, dataset_editor.md E3)
    // 33df658 #10: pasting into and filling many cells keeps one copy of
    // the dataset for undo, not one per cell (1,000 cells of a 100,000-row
    // dataset were about 800 MB)
    void bulkEditMemory() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        constexpr int n = 100000;
        QVariantList values, errors;
        for (int i = 0; i < n; ++i) {
            values << double(i);
            errors << 0.5;
        }
        ci.SetData(QStringLiteral("big"), values, errors);
        doc.clearHistory();
        const qint64 one = qint64(n) * 2 * sizeof(double); // (data and errors)
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        browser.select({QStringLiteral("big")});
        QAbstractItemModel* m = d.table()->model();
        QVERIFY(m);
        auto action = [&](const QString& text) {
            for (QAction* a : d.table()->actions())
                if (a->text() == text)
                    return a;
            return static_cast<QAction*>(nullptr);
        };
        const auto big = [&] {
            return dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("big")));
        };

        // 1,000 rows of two columns pasted
        QString text;
        for (int i = 0; i < 1000; ++i)
            text += QStringLiteral("%1\t0.25\n").arg(-i);
        QApplication::clipboard()->setText(text);
        d.table()->setCurrentIndex(m->index(0, 0));
        QElapsedTimer timer;
        timer.start();
        action(QStringLiteral("Paste"))->trigger();
        const qint64 pasteMs = timer.elapsed();
        QCOMPARE(big().data()[999], -999.0);
        QCOMPARE((*big().serr())[999], 0.25);
        QCOMPARE(doc.undoDescriptions().size(), 1);
        QVERIFY2(doc.undoMemory() <= 2 * one,
                 qPrintable(QStringLiteral("%1 bytes kept for undo").arg(doc.undoMemory())));
        qInfo("paste of 1,000 rows: %lld ms, %lld bytes kept for undo", qlonglong(pasteMs),
              qlonglong(doc.undoMemory()));

        // one value filling 50,000 selected cells
        QApplication::clipboard()->setText(QStringLiteral("7\n"));
        d.table()->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(49999, 0)),
                                            QItemSelectionModel::ClearAndSelect);
        timer.restart();
        action(QStringLiteral("Paste"))->trigger();
        const qint64 fillMs = timer.elapsed();
        QCOMPARE(big().data()[49999], 7.0);
        QCOMPARE(big().data()[50000], 50000.0);
        QCOMPARE(doc.undoDescriptions().size(), 2);
        QVERIFY2(doc.undoMemory() <= 4 * one,
                 qPrintable(QStringLiteral("%1 bytes kept for undo").arg(doc.undoMemory())));
        qInfo("fill of 50,000 cells: %lld ms, %lld bytes kept for undo", qlonglong(fillMs),
              qlonglong(doc.undoMemory()));

        // each undone in one step
        doc.undo();
        QCOMPARE(big().data()[49999], 49999.0);
        doc.undo();
        QCOMPARE(big().data()[999], 999.0);
        QCOMPARE((*big().serr())[999], 0.5);
    }

    void dataEditDialog() {
        feusz::Document doc;
        feusz::CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.0}, QVariantList{0.1, 0.2});
        ci.SetDataText(QStringLiteral("b"), QStringList{QStringLiteral("p")});
        ci.ImportString2D(QStringLiteral("c"),
                          QStringLiteral("xrange 0 2\nyrange 0 1\n1 2\n3 4\n"));
        DataBrowser browser(&doc);
        DataEditor d(&doc, &browser);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        QVERIFY(!d.table()->model()); // (nothing chosen yet)
        browser.select({QStringLiteral("a")});
        QCOMPARE(d.browser()->selectedNames(), QStringList{QStringLiteral("a")});
        QAbstractItemModel* m = d.table()->model();
        QCOMPARE(m->rowCount(), 3);
        QCOMPARE(m->columnCount(), 4);
        QCOMPARE(m->headerData(1, Qt::Horizontal).toString(), QStringLiteral("Sym. errors"));
        QCOMPARE(m->headerData(2, Qt::Vertical).toString(), QStringLiteral("+"));
        QCOMPARE(m->index(1, 1).data().toDouble(), 0.2);
        QVERIFY(!m->index(0, 2).data().isValid());

        // typing into the "+" row adds one; bad numbers are refused
        d.table()->setCurrentIndex(m->index(1, 0));
        QVERIFY(m->setData(m->index(2, 0), QLocale().toString(7.5), Qt::EditRole));
        QVERIFY(!m->setData(m->index(0, 0), QStringLiteral("x"), Qt::EditRole));
        QCOMPARE(m->rowCount(), 4);
        QCOMPARE(m->index(2, 0).data().toDouble(), 7.5);
        QCOMPARE(m->index(2, 1).data().toDouble(), 0.0);
        QCOMPARE(d.table()->currentIndex().row(), 1); // (kept)
        QCOMPARE(d.table()->model(), m);
        // insert and delete rows at the current one
        auto action = [&](const QString& text) {
            for (QAction* a : d.table()->actions())
                if (a->text() == text)
                    return a;
            return static_cast<QAction*>(nullptr);
        };
        action(QStringLiteral("Insert row"))->trigger();
        QCOMPARE(m->rowCount(), 5);
        QCOMPARE(m->index(1, 0).data().toDouble(), 0.0);
        QCOMPARE(m->index(2, 0).data().toDouble(), 2.0);
        action(QStringLiteral("Delete row"))->trigger();
        action(QStringLiteral("Delete row"))->trigger();
        QCOMPARE(m->rowCount(), 3);
        QCOMPARE(m->index(1, 0).data().toDouble(), 7.5);
        // copying cells: as Python str() gives them, empty ones blank
        // (Veusz: None), and as an HTML table (E12)
        d.table()->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 2)),
                                            QItemSelectionModel::ClearAndSelect);
        action(QStringLiteral("Copy"))->trigger();
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("1.0\t0.1\t\n7.5\t0.0\t\n"));
        QCOMPARE(QApplication::clipboard()->mimeData()->html(),
                 QStringLiteral("<table><tr><td>1.0</td><td>0.1</td><td></td></tr>"
                                "<tr><td>7.5</td><td>0.0</td><td></td></tr></table>"));
        QCOMPARE(action(QStringLiteral("Copy"))->shortcut(), QKeySequence(QKeySequence::Copy));
        action(QStringLiteral("Copy with names"))->trigger();
        QVERIFY(QApplication::clipboard()->text().startsWith(
            QStringLiteral("Data\tSym. errors\tNeg. errors\n1.0\t")));

        // A physical row hidden by a filter must survive a multi-line paste.
        d.table()->setRowHidden(1, true);
        d.table()->setCurrentIndex(m->index(0, 0));
        QApplication::clipboard()->setText(QStringLiteral("11\n12\n"));
        action(QStringLiteral("Paste"))->trigger();
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (feusz::Column{11, 7.5, 12}));
        doc.undo();
        d.table()->setRowHidden(1, false);

        // pasting (E5): at the current cell, rows added; one undo step
        QApplication::clipboard()->setText(QStringLiteral("10\t0.5\n20\t\n30\t0.25\n"));
        d.table()->setCurrentIndex(m->index(1, 0));
        QCOMPARE(action(QStringLiteral("Paste"))->shortcut(), QKeySequence(QKeySequence::Paste));
        action(QStringLiteral("Paste"))->trigger();
        QCOMPARE(doc.undoDescription(), QStringLiteral("paste values"));
        {
            const auto& a =
                dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a")));
            QCOMPARE(a.data(), (feusz::Column{1.0, 10.0, 20.0, 30.0}));
            QCOMPARE(*a.serr(), (feusz::Column{0.1, 0.5, 0.0, 0.25})); // (empty: kept)
        }
        doc.undo();
        QCOMPARE(m->rowCount(), 3);
        // one value fills the selected cells
        QApplication::clipboard()->setText(QStringLiteral("4\n"));
        d.table()->selectionModel()->select(QItemSelection(m->index(0, 0), m->index(1, 0)),
                                            QItemSelectionModel::ClearAndSelect);
        action(QStringLiteral("Paste"))->trigger();
        QCOMPARE(dynamic_cast<const feusz::Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data(),
                 (feusz::Column{4.0, 4.0}));
        doc.undo();

        // several datasets: their columns side by side
        d.selectDatasets({QStringLiteral("a"), QStringLiteral("b")});
        m = d.table()->model();
        QCOMPARE(m->columnCount(), 3);
        QCOMPARE(m->headerData(2, Qt::Horizontal).toString(), QStringLiteral("b\nData"));
        QCOMPARE(m->rowCount(), 3);
        QVERIFY(m->setData(m->index(2, 2), QStringLiteral("q"), Qt::EditRole));
        QCOMPARE(dynamic_cast<const feusz::DatasetText&>(*doc.dataset(QStringLiteral("b"))).data(),
                 (QStringList{QStringLiteral("p"), QString(), QStringLiteral("q")}));

        // 2D: the highest y at the top
        d.selectDatasets({QStringLiteral("c")});
        m = d.table()->model();
        QCOMPARE(m->index(0, 0).data().toDouble(), 1.0);
        QCOMPARE(m->headerData(0, Qt::Vertical).toString(), QStringLiteral("2 (0.75)"));
        QCOMPARE(m->headerData(1, Qt::Horizontal).toString(), QStringLiteral("2 (1.5)"));
        QCOMPARE(m->headerData(0, Qt::Vertical, Qt::ToolTipRole).toString(),
                 QStringLiteral("0.5–1"));
        QVERIFY(m->setData(m->index(1, 1), QLocale().toString(9.0), Qt::EditRole));
        QCOMPARE(
            dynamic_cast<const feusz::Dataset2D&>(*doc.dataset(QStringLiteral("c"))).rows()[0][1],
            9.0);

        // new and duplicated datasets
        d.findChild<QPushButton*>(QStringLiteral("NewButton"))->menu()->actions()[0]->trigger();
        QCOMPARE(d.browser()->selectedNames(), QStringList{QStringLiteral("new dataset")});
        QCOMPARE(d.table()->model()->rowCount(), 2);
        d.findChild<QPushButton*>(QStringLiteral("DuplicateButton"))->click();
        QVERIFY(doc.datasets().count(QStringLiteral("new dataset_2")));
        // (Duplicate: for the Data pane's selection)
        d.selectDatasets({});
        QVERIFY(!d.findChild<QPushButton*>(QStringLiteral("DuplicateButton"))->isEnabled());
    }

    // Veusz ImportTabFITS with Veusz' FITS self-test file: a table and an
    // image imported, the image with its WCS mode; the link saved
    void importFits() {
        using Model = feusz::app::ImportTreeModel;
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.findChild<QAction*>(QStringLiteral("DataImport"))->trigger();
        auto* d = w.findChild<ImportDialog*>();
        d->setFolder(QString()); // (the top level, as before folders)
        d->setFileName(QStringLiteral(FEUSZ_SELFTEST_DIR) + QStringLiteral("/fits_test.fits"));
        d->guessTab();
        auto* tab = d->tabs()->currentWidget();
        QCOMPARE(tab->objectName(), QStringLiteral("FitsTab"));
        QVERIFY(d->importButton()->isEnabled());
        auto* tree = tab->findChild<QTreeView*>(QStringLiteral("ImportTree"));
        auto* model = qobject_cast<Model*>(tree->model());
        const auto at = [&](const QString& name, int column) {
            for (const auto& top : model->root()->children) {
                if (top->info.fullName == name)
                    return model->indexOf(top.get(), column);
                for (const auto& c : top->children)
                    if (c->info.fullName == name)
                        return model->indexOf(c.get(), column);
            }
            return QModelIndex();
        };
        QCOMPARE(at(QStringLiteral("/hdu1"), Model::DataType).data().toString(),
                 QStringLiteral("Table"));
        QCOMPARE(at(QStringLiteral("/hdu1/target"), Model::DataType).data().toString(),
                 QStringLiteral("Text"));
        QVERIFY(model->setData(at(QStringLiteral("/hdu2"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        QVERIFY(model->setData(at(QStringLiteral("/wcstest42"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        // an image's options: its WCS mode
        auto* wcs = tab->findChild<QComboBox*>(QStringLiteral("WcsMode"));
        tree->setCurrentIndex(at(QStringLiteral("/wcstest42"), Model::Name));
        QVERIFY(wcs->isVisibleTo(tab));
        QCOMPARE(wcs->currentIndex(), 0);
        wcs->setCurrentIndex(1); // (pixels)
        tree->setCurrentIndex(at(QStringLiteral("/hdu1/v_mag"), Model::Name));
        QVERIFY(!wcs->isVisibleTo(tab)); // (1D)

        d->importButton()->click();
        const QString status = tab->findChild<QLabel*>(QStringLiteral("ImportStatus"))->text();
        QVERIFY2(status.startsWith(QLatin1String("Import complete (")), qPrintable(status));
        QTemporaryDir tmp;
        const QString saved = tmp.filePath(QStringLiteral("f.vsz"));
        QVERIFY(w.saveFile(saved));
        QFile f(saved);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(f.readAll());
        QVERIFY2(text.contains(QStringLiteral("['/hdu2', '/wcstest42'], linked=True, "
                                              "wcsmodes={'/wcstest42': 'pixel'})")),
                 qPrintable(text));
    }

    // Veusz convertTextToSlice() and convertSliceToText()
    void importSlices() {
        using feusz::app::sliceToText;
        using feusz::app::textToSlice;
        QCOMPARE(sliceToText(*textToSlice(QStringLiteral("1, :4 , ::-1"), 3)),
                 QStringLiteral("1, :4, ::-1"));
        QCOMPARE(sliceToText(*textToSlice(QStringLiteral("2:20:2"), 1)), QStringLiteral("2:20:2"));
        QVERIFY(!textToSlice(QStringLiteral(":"), 1)->isValid()); // (all of it: none)
        QVERIFY(!textToSlice(QString(), 2)->isValid());
        QVERIFY(!textToSlice(QStringLiteral(":, :"), 1));    // (dimensions)
        QVERIFY(!textToSlice(QStringLiteral("a:2"), 1));     // (not numbers)
        QVERIFY(!textToSlice(QStringLiteral("1:2:3:4"), 1)); // (too many parts)
    }

    // Veusz ImportTabHDF5 with Veusz' HDF5 self-test file: datasets and
    // groups checked, a name, a slice and 2D options given
    void importHdf5() {
        if (!feusz::hdf5Supported())
            QSKIP("Feusz was built without HDF5");
        using Model = feusz::app::ImportTreeModel;
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.findChild<QAction*>(QStringLiteral("DataImport"))->trigger();
        auto* d = w.findChild<ImportDialog*>();
        d->setFolder(QString()); // (the top level, as before folders)
        d->setFileName(QStringLiteral(FEUSZ_SELFTEST_DIR) + QStringLiteral("/hdftest.hdf5"));
        d->guessTab();
        auto* tab = d->tabs()->currentWidget();
        QCOMPARE(tab->objectName(), QStringLiteral("Hdf5Tab"));
        QVERIFY(d->importButton()->isEnabled());
        auto* tree = tab->findChild<QTreeView*>(QStringLiteral("ImportTree"));
        auto* model = qobject_cast<Model*>(tree->model());
        QVERIFY(model);
        const auto find = [&](const QString& name) -> Model::Node* {
            Model::Node* found = nullptr;
            const std::function<void(Model::Node*)> walk = [&](Model::Node* n) {
                if (n->info.fullName == name)
                    found = n;
                for (const auto& c : n->children)
                    walk(c.get());
            };
            walk(model->root());
            return found;
        };
        const auto at = [&](const QString& name, int column) {
            return model->indexOf(find(name), column);
        };
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(at(QStringLiteral("/nd"), Model::Shape).data().toString(),
                 QString::fromUtf8("4×4×4"));
        // a dataset, imported as another name (from its vsz_name if given)
        QCOMPARE(at(QStringLiteral("/group/c"), Model::ImportName).data().toString(),
                 QStringLiteral("b (+-)"));
        QVERIFY(model->setData(at(QStringLiteral("/group/a"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        QVERIFY(model->setData(at(QStringLiteral("/group/a"), Model::ImportName),
                               QStringLiteral("x"), Qt::EditRole));
        // (a change of the document leaves what is chosen as it is)
        const QPointer<Model> kept = model;
        feusz::CommandInterface(*w.document()).Add(QStringLiteral("page"));
        QVERIFY2(kept, "the file was read again");
        QCOMPARE(at(QStringLiteral("/group/a"), Model::ToImport).data(Qt::CheckStateRole).toInt(),
                 int(Qt::Checked));
        QCOMPARE(at(QStringLiteral("/group/a"), Model::ImportName).data().toString(),
                 QStringLiteral("x"));
        // a group: all of it, its datasets then not checked themselves
        QVERIFY(model->setData(at(QStringLiteral("/dategrp/idxdate"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        QVERIFY(model->setData(at(QStringLiteral("/dategrp"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        QVERIFY(!find(QStringLiteral("/dategrp/idxdate"))->toImport);
        QCOMPARE(at(QStringLiteral("/dategrp/idxdate"), Model::ToImport)
                     .data(Qt::CheckStateRole)
                     .toInt(),
                 int(Qt::Checked));
        QVERIFY(!(model->flags(at(QStringLiteral("/dategrp/idxdate"), Model::ToImport)) &
                  Qt::ItemIsUserCheckable));
        // a 3D dataset sliced to 2D, with a range: 2D options shown
        QVERIFY(!model->setData(at(QStringLiteral("/nd"), Model::Slice), QStringLiteral("1"),
                                Qt::EditRole)); // (dimensions)
        QVERIFY(model->setData(at(QStringLiteral("/nd"), Model::Slice), QStringLiteral("1, :, :"),
                               Qt::EditRole));
        QCOMPARE(find(QStringLiteral("/nd"))->dims(), 2);
        QVERIFY(model->setData(at(QStringLiteral("/nd"), Model::ToImport), Qt::Checked,
                               Qt::CheckStateRole));
        tree->setCurrentIndex(at(QStringLiteral("/nd"), Model::Name));
        QVERIFY(tab->findChild<QCheckBox*>(QStringLiteral("TwoDAsOneD"))->isVisibleTo(tab));
        const QStringList ends = {QStringLiteral("MinX"), QStringLiteral("MinY"),
                                  QStringLiteral("MaxX"), QStringLiteral("MaxY")};
        const QStringList values = {QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("2"),
                                    QStringLiteral("3")};
        for (int i = 0; i < 4; ++i)
            tab->findChild<QLineEdit*>(ends[i])->setText(values[i]);
        if (const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT"); !shot.isEmpty())
            QVERIFY(d->grab().save(QFileInfo(shot).path() + QLatin1Char('/') +
                                   QFileInfo(shot).completeBaseName() +
                                   QStringLiteral("-hdf5.png")));
        // (options of 1D numbers instead)
        tree->setCurrentIndex(at(QStringLiteral("/group/a"), Model::Name));
        QVERIFY(!tab->findChild<QCheckBox*>(QStringLiteral("TwoDAsOneD"))->isVisibleTo(tab));
        QVERIFY(tab->findChild<QComboBox*>(QStringLiteral("OneDDate"))->isVisibleTo(tab));
        QVERIFY(find(QStringLiteral("/nd"))->options.contains(QStringLiteral("twodranges")));
        QCOMPARE(model->items(), (QStringList{QStringLiteral("/dategrp"),
                                              QStringLiteral("/group/a"), QStringLiteral("/nd")}));

        d->findChild<QCheckBox*>(QStringLiteral("Linked"))->setChecked(false);
        d->importButton()->click();
        QCOMPARE(tab->findChild<QLabel*>(QStringLiteral("ImportStatus"))->text(),
                 QStringLiteral("Import complete (5 datasets)"));
        QCOMPARE(d->lastResult(), QStringList{QStringLiteral("Import complete (5 datasets)")});
        auto* data = w.findChild<DataBrowser*>()->view();
        QStringList names;
        for (int i = 0; i < data->topLevelItemCount(); ++i)
            names << data->topLevelItem(i)->text(0);
        // ((Feusz, dataset hierarchy H2) groups kept as folders)
        QVERIFY(d->findChild<QCheckBox*>(QStringLiteral("GroupFolders"))->isChecked());
        QCOMPARE(names, (QStringList{QStringLiteral("dategrp/idxdate"),
                                     QStringLiteral("dategrp/numdate"),
                                     QStringLiteral("dategrp/txtdate"),
                                     QStringLiteral("nd"), QStringLiteral("x")}));
        // (sliced to 2D)
        QCOMPARE(data->topLevelItem(3)->text(1), QStringLiteral("2"));
    }

    // Veusz Dataset.description()
    void datasetDescriptions() {
        using namespace feusz;
        QCOMPARE(datasetDescription(Dataset1D({1, 2, 3})), QStringLiteral("1D (length 3)"));
        QCOMPARE(datasetDescription(Dataset1D({1, 2}, Column{0.1, 0.1})),
                 QStringLiteral("1D (length 2, symmetric errors)"));
        QCOMPARE(datasetDescription(Dataset1D({1, 2}, {}, Column{0.1, 0.1}, {})),
                 QStringLiteral("1D (length 2, asymmetric errors)"));
        QCOMPARE(datasetDescription(DatasetText({QStringLiteral("a")})),
                 QStringLiteral("Text (length 1)"));
        const Dataset2D twod({{1, 2, 3}, {4, 5, 6}}, Dataset2D::Range{0, 3}, Dataset2D::Range{0, 1},
                             {}, {}, {}, {});
        QCOMPARE(datasetDescription(twod), QString::fromUtf8("2D (2×3), numeric, x=0->3, y=0->1"));
    }

    // the export's file name when a format is chosen: only an extension of
    // a format is taken away, and "jpeg" is as good as "jpg"
    void exportFileNames() {
        using feusz::app::ExportDialog;
        QCOMPARE(ExportDialog::nameForFormat("a.png", "svg"), QStringLiteral("a.svg"));
        QCOMPARE(ExportDialog::nameForFormat("a", "svg"), QStringLiteral("a.svg"));
        QCOMPARE(ExportDialog::nameForFormat("a.jpeg", "jpg"), QStringLiteral("a.jpeg"));
        QCOMPARE(ExportDialog::nameForFormat("a.TIF", "tiff"), QStringLiteral("a.TIF"));
        QCOMPARE(ExportDialog::nameForFormat("a.jpeg", "pdf"), QStringLiteral("a.pdf"));
        QCOMPARE(ExportDialog::nameForFormat("t_0.5", "pdf"), QStringLiteral("t_0.5.pdf"));
        QCOMPARE(ExportDialog::nameForFormat("d.old/a", "pdf"), QStringLiteral("d.old/a.pdf"));
        MainWindow w;
        feusz::CommandInterface(*w.document()).Add(QStringLiteral("page"));
        ExportDialog d(w.document(), QString(), 0, &w);
        auto* name = d.findChild<QLineEdit*>(QStringLiteral("FileName"));
        name->setText(QStringLiteral("t_0.5"));
        d.findChild<QAbstractButton*>(QStringLiteral("FormatSVG"))->click();
        QCOMPARE(name->text(), QStringLiteral("t_0.5.svg"));
    }

    // Veusz controls FloatSlider and Notes
    void sliderAndNotes() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("scene.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Set('notes', 'first line\\nsecond line')\n"
                    "Add('scene3d', name='s', autoadd=False)\nTo('s')\n"
                    "Set('xRotation', 30.0)\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        const QModelIndex page = model->index(0, 0, model->index(0, 0));

        // a slider of positions of 1 (xRotation: -180 to 180, steps of 15)
        tree->setCurrentIndex(model->index(0, 0, page));
        QWidget* rotation = editorOf(w, QStringLiteral("/page1/s/xRotation"));
        QVERIFY(rotation);
        auto* slider = rotation->findChild<QSlider*>();
        QVERIFY(slider);
        QCOMPARE(slider->minimum(), -180);
        QCOMPARE(slider->maximum(), 180);
        QCOMPARE(slider->pageStep(), 15);
        QCOMPARE(slider->tickInterval(), 45);
        QCOMPARE(slider->value(), 30);
        QCOMPARE(rotation->findChild<QLineEdit*>()->text(), QStringLiteral("30"));
        slider->setValue(45);
        QTRY_COMPARE(
            editorOf(w, QStringLiteral("/page1/s/xRotation"))->findChild<QLineEdit*>()->text(),
            QStringLiteral("45"));

        // dragged with the mouse: the same slider to the end of the drag,
        // and no more than one step to undo
        rotation = editorOf(w, QStringLiteral("/page1/s/xRotation"));
        const QPointer<QSlider> dragged = rotation->findChild<QSlider*>();
        const qsizetype steps = w.document()->undoDescriptions().size();
        QStyleOptionSlider option;
        option.initFrom(dragged);
        option.orientation = Qt::Horizontal;
        option.minimum = dragged->minimum();
        option.maximum = dragged->maximum();
        option.sliderPosition = option.sliderValue = dragged->value();
        const QPoint handle = dragged->style()
                                  ->subControlRect(QStyle::CC_Slider, &option,
                                                   QStyle::SC_SliderHandle, dragged)
                                  .center();
        QTest::mousePress(dragged, Qt::LeftButton, {}, handle);
        int last = dragged->value();
        for (int i = 1; i <= 5; ++i) {
            QTest::mouseMove(dragged, handle - QPoint(5 * i, 0));
            QTest::qWait(20);
            QVERIFY2(dragged, "the slider was made again during the drag");
            QVERIFY(dragged->value() < last);
            last = dragged->value();
        }
        QTest::mouseRelease(dragged, Qt::LeftButton, {}, handle - QPoint(25, 0));
        QTRY_COMPARE(editorOf(w, QStringLiteral("/page1/s/xRotation"))
                         ->findChild<QLineEdit*>()
                         ->text(),
                     QString::number(last));
        QVERIFY(w.document()->undoDescriptions().size() <= steps + 1);

        // notes: several lines, as high as they are, set on leaving
        tree->setCurrentIndex(page);
        auto* notes =
            qobject_cast<feusz::app::MultiLineEdit*>(editorOf(w, QStringLiteral("/page1/notes")));
        QVERIFY(notes);
        QCOMPARE(notes->toPlainText(), QStringLiteral("first line\nsecond line"));
        QVERIFY(notes->height() >= 2 * notes->fontMetrics().height());
        notes->setPlainText(QStringLiteral("changed"));
        notes->document()->setModified(true); // (as typing does)
        emit notes->focusLost();
        QTRY_COMPARE(w.document()
                         ->resolveSetting(nullptr, QStringLiteral("/page1/notes"))
                         ->value()
                         .toString(),
                     QStringLiteral("changed"));
        QTRY_COMPARE(
            qobject_cast<feusz::app::MultiLineEdit*>(editorOf(w, QStringLiteral("/page1/notes")))
                ->toPlainText(),
            QStringLiteral("changed"));
    }

    // a fit's Parameters (Veusz FloatDict: "name = value" lines) and its
    // fixed parameters (a list): each row as high as its editor, also as
    // the text grows (rows were all as high as the first)
    void multiLineRows() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("fit.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                    "Set('values', {'a': 0.0, 'b': 1.0, 'c': 2.5})\n"
                    "Set('fixed', ('a', 'b', 'c'))\n");
        }
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        auto* model = tree->model();
        const QModelIndex page = model->index(0, 0, model->index(0, 0));
        tree->setCurrentIndex(model->index(0, 0, model->index(0, 0, page)));
        const QString values = QStringLiteral("/page1/graph1/fit1/values");
        const QString fixed = QStringLiteral("/page1/graph1/fit1/fixed");
        auto rowOf = [&](const QString& path) {
            for (PropertyEditor* e : allEditors(w))
                for (QTreeWidgetItemIterator it(e); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == path)
                        return std::make_pair(e->visualItemRect(*it).height(),
                                              e->itemWidget(*it, 1)->height());
            return std::make_pair(-1, -1);
        };
        auto* edit = qobject_cast<feusz::app::MultiLineEdit*>(editorOf(w, values));
        QVERIFY(edit);
        QCOMPARE(edit->toPlainText(), QStringLiteral("a = 0\nb = 1\nc = 2.5"));
        const int line = edit->fontMetrics().height();
        QTRY_VERIFY(rowOf(values).first >= 3 * line);
        QCOMPARE(rowOf(values).first, rowOf(values).second);
        QTRY_VERIFY(rowOf(fixed).first >= 3 * line);
        QCOMPARE(rowOf(fixed).first, rowOf(fixed).second);

        // typing a line: the editor and its row grow; leaving sets it
        edit->setPlainText(QStringLiteral("a = 0\nb = 1\nc = 2.5\nd = 4"));
        edit->document()->setModified(true); // (as typing does)
        QTRY_VERIFY(rowOf(values).first >= 4 * line);
        QCOMPARE(rowOf(values).first, rowOf(values).second);
        emit edit->focusLost();
        QTRY_COMPARE(w.document()
                         ->resolveSetting(nullptr, values)
                         ->value()
                         .toMap()
                         .value(QStringLiteral("d")),
                     QVariant(4.0));
        QTRY_VERIFY(rowOf(values).first >= 4 * line);
    }

    // Veusz' icons of style choices: drawn, not blank
    void settingIcons() {
        feusz::Document doc;
        auto drawn = [&](const QString& cls, const QString& value) {
            const QIcon icon = feusz::app::settingIcon(doc, cls, value);
            if (icon.isNull())
                return -1;
            const QImage image = icon.pixmap(feusz::app::settingIconSize(cls))
                                     .toImage()
                                     .convertToFormat(QImage::Format_RGB32);
            int dark = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    dark += qGray(image.pixel(x, y)) < 200;
            return dark;
        };
        QVERIFY(drawn(QStringLiteral("LineStyle"), QStringLiteral("solid")) > 0);
        // dashes leave gaps
        QVERIFY(drawn(QStringLiteral("LineStyle"), QStringLiteral("dashed")) <
                drawn(QStringLiteral("LineStyle"), QStringLiteral("solid")));
        QVERIFY(drawn(QStringLiteral("Marker"), QStringLiteral("circle")) > 0);
        QCOMPARE(drawn(QStringLiteral("Marker"), QStringLiteral("none")), 0);
        QVERIFY(drawn(QStringLiteral("Arrow"), QStringLiteral("arrow")) >
                drawn(QStringLiteral("Arrow"), QStringLiteral("none")));
        QVERIFY(drawn(QStringLiteral("FillStyle"), QStringLiteral("cross")) > 0);
        QVERIFY(drawn(QStringLiteral("FillStyleExtended"), QStringLiteral("forward 2")) > 0);
        QCOMPARE(drawn(QStringLiteral("Marker"), QStringLiteral("no such marker")), -1);
        QCOMPARE(drawn(QStringLiteral("Bool"), QStringLiteral("True")), -1);
        QCOMPARE(feusz::app::settingIconSize(QStringLiteral("LineStyle")), QSize(24, 8));
    }

    // Veusz PlotWindow's zoom and page actions
    void zoomAndPages() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("pages.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='first', autoadd=False)\n"
                    "Add('page', name='second', autoadd=False)\n");
        }
        MainWindow w;
        w.resize(1000, 700);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        auto* scroll = w.findChild<QScrollArea*>(QStringLiteral("PageScroll"));
        QVERIFY(view && scroll);
        QCOMPARE(scroll->widget(), view);
        QTRY_VERIFY(view->width() > 300);

        // pages, as Veusz' previous and next page actions
        QAction* prev = action(&w, QStringLiteral("&Previous page"));
        QAction* next = action(&w, QStringLiteral("&Next page"));
        QVERIFY(prev && next);
        QCOMPARE(view->pagePath(), QStringLiteral("/first"));
        QVERIFY(!prev->isEnabled());
        QVERIFY(next->isEnabled());
        next->trigger();
        QCOMPARE(view->pagePath(), QStringLiteral("/second"));
        QVERIFY(prev->isEnabled());
        QVERIFY(!next->isEnabled());
        prev->trigger();
        QCOMPARE(view->pagePath(), QStringLiteral("/first"));

        // fitted to the page at first: no scroll bars
        QCOMPARE(view->fit(), PageView::Fit::Page);
        QCOMPARE(view->minimumSize(), QSize(0, 0));
        const double fitted = view->zoomFactor();
        QVERIFY(fitted > 0);

        // zooming in: by √2, then larger than the view, which scrolls
        action(&w, QStringLiteral("Zoom &In"))->trigger();
        QCOMPARE(view->fit(), PageView::Fit::None);
        QVERIFY(qAbs(view->zoomFactor() - fitted * std::sqrt(2.0)) < 1e-9);
        view->setZoomFactor(4);
        QCOMPARE(view->zoomFactor(), 4.0);
        QTRY_VERIFY(scroll->verticalScrollBar()->isVisible());
        QVERIFY(view->minimumWidth() > scroll->viewport()->width());
        view->setZoomFactor(1000); // (at most 20)
        QCOMPARE(view->zoomFactor(), 20.0);
        action(&w, QStringLiteral("Zoom 1:1"))->trigger();
        QCOMPARE(view->zoomFactor(), 1.0);

        // Ctrl and the wheel: a step each 120
        const QPointF centre(view->width() / 2.0, view->height() / 2.0);
        QWheelEvent wheel(centre, view->mapToGlobal(centre), QPoint(), QPoint(0, 120), Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view, &wheel);
        QVERIFY(qAbs(view->zoomFactor() - std::sqrt(2.0)) < 1e-9);

        // fitted to the width: only the height may scroll
        action(&w, QStringLiteral("Zoom to width"))->trigger();
        QCOMPARE(view->fit(), PageView::Fit::Width);
        QCOMPARE(view->minimumWidth(), 0);
        action(&w, QStringLiteral("Zoom to page"))->trigger();
        QCOMPARE(view->minimumSize(), QSize(0, 0));
        QTRY_VERIFY(!scroll->verticalScrollBar()->isVisible());
        // (fitted to the page again. The panes keep the widths they were
        // given, and the window may lay them out again by a few pixels
        // while the page was large, so the space for it may differ a
        // little from the first fit's.)
        QVERIFY2(qAbs(view->zoomFactor() - fitted) < fitted * 0.02,
                 qPrintable(QStringLiteral("%1 against %2").arg(view->zoomFactor()).arg(fitted)));
        const QRectF page = view->pageRect();
        QVERIFY(QRectF(view->rect()).contains(page));
    }

    // clicking the page selects the widget drawn there (Veusz
    // PlotWindow.mousePressEvent()), and the selection is outlined
    void clickSelects() {
        MainWindow w;
        w.resize(1200, 700);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        // a plot every build draws (no Python)
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString file = tmp.filePath(QStringLiteral("plot.vsz"));
        {
            QFile f(file);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("SetData('x', [0.0, 1.0, 2.0, 3.0, 4.0])\n"
                    "SetData('y', [0.0, 1.0, 4.0, 9.0, 16.0])\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Add('axis', name='x', autoadd=False)\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\nSet('direction', 'vertical')\n"
                    "To('..')\nAdd('xy', name='xy1', autoadd=False)\n");
        }
        QVERIFY(w.openFile(file, false));
        auto* view = w.findChild<PageView*>();
        QVERIFY(view);
        // (the view is new with the document: wait until it is laid out)
        QTRY_VERIFY(view->width() > 300 && view->height() > 300);
        const auto& list = view->displayList();

        // a point on the line of each widget, away from others: a vertex in
        // the middle of the first stroked path it owns (not the plot line's
        // start, on the axes), or a quarter along a single segment
        auto pointOf = [&](const QString& path) -> std::optional<QPointF> {
            for (size_t i = 0; i < list.items().size(); ++i)
                if (const auto* p = std::get_if<feusz::render::PathItem>(&list.items()[i]);
                    p && p->stroke && list.ownerOf(i) == path && p->path.elementCount() > 1) {
                    const int n = p->path.elementCount();
                    if (n > 2)
                        return QPointF(p->path.elementAt(n / 2));
                    return (3 * QPointF(p->path.elementAt(0)) + QPointF(p->path.elementAt(1))) / 4;
                }
            return std::nullopt;
        };
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));
        for (const QString& path :
             {QStringLiteral("/page1/graph1/xy1"), QStringLiteral("/page1/graph1/y")}) {
            const auto point = pointOf(path);
            QVERIFY2(point, qPrintable(path));
            QTest::mouseClick(view, Qt::LeftButton, {}, view->viewPos(*point).toPoint());
            QCOMPARE(view->selectedPath(), path);
            QCOMPARE(tree->currentIndex().data().toString(), path.section(QLatin1Char('/'), -1));
        }
        // nothing drawn there: the page
        QTest::mouseClick(view, Qt::LeftButton, {}, view->viewPos(QPointF(2, 2)).toPoint());
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1"));
        // outside the page: the selection stays
        QTest::mouseClick(view, Qt::LeftButton, {}, QPoint(1, 1));
        QCOMPARE(view->selectedPath(), QStringLiteral("/page1"));

        const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT");
        if (!shot.isEmpty()) {
            QTest::mouseClick(
                view, Qt::LeftButton, {},
                view->viewPos(*pointOf(QStringLiteral("/page1/graph1/xy1"))).toPoint());
            QTest::qWait(50);
            QVERIFY(w.grab().save(
                QString(shot).replace(QLatin1String(".png"), QLatin1String("-click.png"))));
        }
    }

    void openSaveReopen() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto* tree = w.findChild<QTreeView*>(QStringLiteral("WidgetTree"));

        const QString example = QStringLiteral(FEUSZ_GOLDEN_DIR "/sin.vsz");
        QVERIFY(w.openFile(example, /*interactive=*/false));
        tree =
            w.findChild<QTreeView*>(QStringLiteral("WidgetTree")); // views are rebuilt per document
        const int rows = countRows(tree->model());
        QVERIFY(rows > 5);
        QVERIFY(w.windowTitle().startsWith(QLatin1String("sin.vsz")));
        // Save does not overwrite the Veusz file; it suggests a .fsz
        QVERIFY(!MainWindow::savesInPlace(w.fileName()));
        QCOMPARE(MainWindow::suggestedSaveName(w.fileName()),
                 QFileInfo(example).absolutePath() + QStringLiteral("/sin.fsz"));
        QVERIFY(MainWindow::savesInPlace(QStringLiteral("/a/b.FSZ")));
        QVERIFY(!MainWindow::savesInPlace(QStringLiteral("/a/b.vszh5")));
        QVERIFY(MainWindow::savesInPlace(QStringLiteral("/a/b.FSZH5")));
        QCOMPARE(MainWindow::suggestedSaveName(QStringLiteral("/a/b.vszh5")),
                 QStringLiteral("/a/b.fszh5"));
        QCOMPARE(MainWindow::suggestedSaveName(QString()), QStringLiteral("untitled.fsz"));
        const QString shot = qEnvironmentVariable("FEUSZ_SMOKE_SCREENSHOT");
        if (!shot.isEmpty()) {
            QTest::qWait(50);
            QVERIFY(w.grab().save(
                QString(shot).replace(QLatin1String(".png"), QLatin1String("-open.png"))));
        }

        // the page shown exports through its display list
        for (const char* ext : {"pdf", "svg", "png"}) {
            const QString file = tmp.filePath(QStringLiteral("page.") + QLatin1String(ext));
            QCOMPARE(w.exportPage(file), QString());
            QVERIFY(QFileInfo(file).size() > 100);
        }

        const QString out = tmp.filePath(QStringLiteral("copy.fsz"));
        QVERIFY(w.saveFile(out));
        QCOMPARE(w.fileName(), out);

        // (a copy: the file itself, open in w, would show w: Veusz #838)
        const QString reopen = tmp.filePath(QStringLiteral("reopen.fsz"));
        QVERIFY(QFile::copy(out, reopen));
        MainWindow w2;
        QVERIFY(w2.openFile(reopen, false));
        QCOMPARE(countRows(w2.findChild<QTreeView*>(QStringLiteral("WidgetTree"))->model()), rows);

        // the Data dock lists the datasets; deleting there is undoable
        auto* data = w2.findChild<QTreeWidget*>(QStringLiteral("DatasetList"));
        QVERIFY(data);
        QCOMPARE(data->topLevelItemCount(), 2); // x, y
        QCOMPARE(data->topLevelItem(0)->text(0), QStringLiteral("x"));
        QCOMPARE(data->topLevelItem(0)->text(3), QStringLiteral("16"));
        data->topLevelItem(1)->setSelected(true);
        data->setFocus();
        answerNextBox(QMessageBox::Yes); // (y is used by the plot)
        data->actions().constFirst()->trigger();
        QCOMPARE(data->topLevelItemCount(), 1);
        QVERIFY(w2.isWindowModified());
        for (QAction* a : w2.findChildren<QAction*>())
            if (a->shortcut() == QKeySequence(QKeySequence::Undo))
                a->trigger();
        QCOMPARE(data->topLevelItemCount(), 2);

        // Python programs are refused rather than executed
        QVERIFY(!w2.openFile(QStringLiteral(FEUSZ_GOLDEN_DIR "/mandelbrot.vsz"), false));
        QCOMPARE(w2.fileName(), reopen); // the open document is kept
    }
};

QTEST_MAIN(TestGuiSmoke)
#include "test_gui_smoke.moc"
