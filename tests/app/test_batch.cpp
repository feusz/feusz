// SPDX-License-Identifier: GPL-3.0-or-later
// Feusz from the command line (Veusz veusz_main.py): --export and its
// options, --unsafe-mode, the options Feusz does not have, and files the
// system asks to open.
#include "batch.h"
#include "core/document.h"
#include "core/preferences.h"
#include "fileopen.h"
#include "mainwindow.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QImage>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using feusz::app::BatchExport;
using feusz::app::exportDocument;
using feusz::app::MainWindow;
using feusz::app::parseExportOptions;

namespace {

const QString kSin = QStringLiteral(FEUSZ_GOLDEN_DIR "/sin.vsz");
// a Python program (Veusz' example)
const QString kMandelbrot = QStringLiteral(FEUSZ_GOLDEN_DIR "/mandelbrot.vsz");

QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& text) {
    const QString path = dir.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
        return {};
    return path;
}

QString feuszExecutable() { return QStringLiteral(FEUSZ_EXECUTABLE); }

} // namespace

class TestBatch : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        feusz::Preferences::instance().resetAll();
    }

    // Veusz export(): the options are Export()'s keyword arguments
    void strictMissingSeries() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source = writeFile(dir, QStringLiteral("missing.fsz"),
            "Add('page')\nTo('page1')\nAdd('graph')\nTo('graph1')\n"
            "SetData('x', [1,2])\nAdd('xy', xData='x', yData='missing')\n");
        const QString target = dir.filePath(QStringLiteral("missing.svg"));
        QString error;
        const auto options = parseExportOptions({QStringLiteral("strict=True")}, error);
        QVERIFY2(options, qPrintable(error));
        const auto problem = exportDocument(source, target, *options, false);
        QVERIFY2(problem.contains(QStringLiteral("xy1")) && problem.contains(QStringLiteral("missing")),
                 qPrintable(problem));
        QVERIFY(!QFileInfo::exists(target));
    }

    void options() {
        QString error;
        auto o = parseExportOptions({}, error);
        QVERIFY(o);
        QCOMPARE(o->pages, std::vector<int>{0});
        QCOMPARE(o->dpi, 100.0);
        QVERIFY(o->antialias);
        QCOMPARE(o->quality, 85);
        QCOMPARE(o->backcolor, QStringLiteral("#ffffff00"));

        o = parseExportOptions({QStringLiteral("dpi=300"), QStringLiteral("page=[0, 2]"),
                                QStringLiteral("antialias=False"), QStringLiteral("quality=50"),
                                QStringLiteral("backcolor='white'")},
                               error);
        QVERIFY2(o, qPrintable(error));
        QCOMPARE(o->dpi, 300.0);
        QCOMPARE(o->pages, (std::vector<int>{0, 2}));
        QVERIFY(!o->antialias);
        QCOMPARE(o->quality, 50);
        QCOMPARE(o->backcolor, QStringLiteral("white"));
        // one page, a tuple, several in one option, and what Feusz takes
        // without effect
        o = parseExportOptions({QStringLiteral("page=1, dpi=72.5"),
                                QStringLiteral("pdfdpi=300, svgdpi=90, svgtextastext=True"),
                                QStringLiteral("color=True")},
                               error);
        QVERIFY2(o, qPrintable(error));
        QCOMPARE(o->pages, std::vector<int>{1});
        QCOMPARE(o->dpi, 72.5);
        o = parseExportOptions({QStringLiteral("page=(1, 0)")}, error);
        QVERIFY2(o, qPrintable(error));
        QCOMPARE(o->pages, (std::vector<int>{1, 0}));
        // values without names, in Export()'s order (color, page, dpi)
        o = parseExportOptions({QStringLiteral("True, [1], 200")}, error);
        QVERIFY2(o, qPrintable(error));
        QCOMPARE(o->pages, std::vector<int>{1});
        QCOMPARE(o->dpi, 200.0);

        // refused, never run as Python
        const QStringList bad = {
            QStringLiteral("page=4294967296"), QStringLiteral("page=[0, -4294967296]"),
            QStringLiteral("dpi=100*3"),    QStringLiteral("__import__('os')"),
            QStringLiteral("size=3"),       QStringLiteral("color=False"),
            QStringLiteral("dpi='high'"),   QStringLiteral("dpi=0"),      QStringLiteral("dpi=1e999"),
            QStringLiteral("quality=101"),  QStringLiteral("quality=8.5"),
            QStringLiteral("page='1'"),     QStringLiteral("page=[0, 1.5]"),
            QStringLiteral("backcolor=1"),  QStringLiteral("antialias='no'"),
            QStringLiteral("dpi=1, dpi=2"), QStringLiteral("dpi=1, True"),
            QStringLiteral("dpi=("),        QStringLiteral("1, 2, 3, 4, 5, 6, 7, 8, 9, 10")};
        for (const QString& b : bad) {
            error.clear();
            QVERIFY2(!parseExportOptions({b}, error), qPrintable(b));
            QVERIFY2(!error.isEmpty(), qPrintable(b));
        }
        parseExportOptions({QStringLiteral("color=False")}, error);
        QVERIFY(error.contains(QStringLiteral("grey scale")));
    }

    void exportFormats() {
        QTemporaryDir dir;
        // a bitmap at the resolution asked for (sin.vsz's page is 15cm
        // wide)
        BatchExport how;
        how.dpi = 72;
        const QString png = dir.filePath(QStringLiteral("sin.png"));
        QCOMPARE(exportDocument(kSin, png, how, false), QString());
        const QImage image(png);
        QVERIFY(!image.isNull());
        QVERIFY(qAbs(image.width() - qRound(15 / 2.54 * 72)) <= 1);
        how.dpi = 144;
        QCOMPARE(exportDocument(kSin, png, how, false), QString());
        QVERIFY(qAbs(QImage(png).width() - qRound(15 / 2.54 * 144)) <= 1);

        const QString svg = dir.filePath(QStringLiteral("sin.svg"));
        QCOMPARE(exportDocument(kSin, svg, {}, false), QString());
        QFile f(svg);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("<svg"));

        // several pages: one PDF; other formats take one page
        const QString two = writeFile(dir, QStringLiteral("two.vsz"),
                                      "Add('page', name='a')\nAdd('page', name='b')\n");
        QVERIFY(!two.isEmpty());
        how = {};
        how.pages = {0, 1};
        const QString pdf = dir.filePath(QStringLiteral("two.pdf"));
        QCOMPARE(exportDocument(two, pdf, how, false), QString());
        QFile p(pdf);
        QVERIFY(p.open(QIODevice::ReadOnly));
        const QByteArray data = p.readAll();
        QCOMPARE(data.count("/Type /Page") - data.count("/Type /Pages"), qsizetype(2));
        QVERIFY(
            !exportDocument(two, dir.filePath(QStringLiteral("two.png")), how, false).isEmpty());
        const auto literal = dir.filePath(QStringLiteral("two-%PAGE%.png"));
        how.pages = {1};
        QCOMPARE(exportDocument(two, literal, how, false), QString());
        QVERIFY(!QImage(literal).isNull());
        // a page it does not have
        how.pages = {2};
        QVERIFY(exportDocument(two, pdf, how, false).contains(QStringLiteral("no page 2")));
        // not a colour
        how = {};
        how.backcolor = QStringLiteral("no such colour");
        QVERIFY(exportDocument(kSin, png, how, false).contains(QStringLiteral("not a colour")));
        // no document
        QVERIFY(exportDocument(dir.filePath(QStringLiteral("none.vsz")), png, {}, false)
                    .startsWith(QStringLiteral("Could not open")));
    }

    // plan §6: a Python program runs only in unsafe mode (or from a
    // trusted folder); Veusz' export runs any document as Python
    void pythonDocuments() {
        QTemporaryDir dir;
        const QString png = dir.filePath(QStringLiteral("m.png"));
        const QString refused = exportDocument(kMandelbrot, png, {}, false);
        QVERIFY(refused.contains(QStringLiteral("Python")));
        QVERIFY(!QFile::exists(png));
#ifdef FEUSZ_WITH_PYTHON
        QCOMPARE(exportDocument(kMandelbrot, png, {}, true), QString());
        QVERIFY(!QImage(png).isNull());
#endif
    }

    // --unsafe-mode in the window: documents are trusted, their Python run
    // without asking
    void unsafeModeWindow() {
        MainWindow w;
        QVERIFY(!w.openFile(kMandelbrot, false));
        QVERIFY(w.openFile(kSin, false));
        QVERIFY(!w.document()->isTrusted());
        MainWindow::setUnsafeMode(true);
        QVERIFY(w.openFile(kSin, false));
        QVERIFY(w.document()->isTrusted());
#ifdef FEUSZ_WITH_PYTHON
        QVERIFY(w.openFile(kMandelbrot, false));
        QVERIFY(w.document()->isTrusted());
#endif
        MainWindow::setUnsafeMode(false);
        QVERIFY(!w.openFile(kMandelbrot, false));
    }

    // feusz --export: no window, an exit code
    void commandLine() {
        QTemporaryDir dir;
        const auto run = [](const QStringList& args, QByteArray* err = nullptr) {
            QProcess feusz;
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("FEUSZ_TEST_MODE"), QStringLiteral("1"));
            feusz.setProcessEnvironment(env);
            feusz.start(feuszExecutable(), args);
            if (!feusz.waitForFinished(60000)) {
                feusz.kill();
                feusz.waitForFinished();
                return -1;
            }
            if (err)
                *err = feusz.readAllStandardError();
            return feusz.exitStatus() == QProcess::NormalExit ? feusz.exitCode() : -2;
        };
        const QString png = dir.filePath(QStringLiteral("a.png"));
        const QString svg = dir.filePath(QStringLiteral("b.svg"));
        QByteArray err;
        QCOMPARE(run({QStringLiteral("--export"), png, QStringLiteral("--export"), svg,
                      QStringLiteral("--export-option"), QStringLiteral("dpi=50"), kSin, kSin},
                     &err),
                 0);
        QVERIFY2(err.isEmpty(), err.constData());
        QVERIFY(qAbs(QImage(png).width() - qRound(15 / 2.54 * 50)) <= 1);
        QVERIFY(QFile::exists(svg));
        // as many files as documents
        QCOMPARE(run({QStringLiteral("--export"), png, kSin, kSin}, &err), 2);
        QVERIFY(err.contains("same number"));
        // a bad option, a failed export
        QCOMPARE(run({QStringLiteral("--export"), png, QStringLiteral("--export-option"),
                      QStringLiteral("size=1"), kSin},
                     &err),
                 2);
        QVERIFY(err.contains("Unknown export option size"));
        QCOMPARE(run({QStringLiteral("--export"), png, kMandelbrot}, &err), 1);
        QVERIFY(err.contains("--unsafe-mode"));
        // Veusz options Feusz does not have
        QCOMPARE(run({QStringLiteral("--listen")}, &err), 2);
        QVERIFY(err.contains("feusz.embed"));
        // a plugin is not loaded, which is said; the export goes on
        QCOMPARE(run({QStringLiteral("--veusz-plugin"), QStringLiteral("p.py"),
                      QStringLiteral("--export"), png, kSin},
                     &err),
                 0);
        QVERIFY(err.contains("plugin p.py"));
    }

    // Veusz VeuszApp.event(): a file the system asks to open goes into a
    // window without a document of its own, else into a new one
    void fileOpenEvents() {
        feusz::app::FileOpenHandler handler;
        qApp->installEventFilter(&handler);
        MainWindow w;
        w.show();
        QVERIFY(w.isBlank());
        QFileOpenEvent first(kSin);
        QApplication::sendEvent(qApp, &first);
        QCOMPARE(QFileInfo(w.fileName()), QFileInfo(kSin));
        QVERIFY(!w.isBlank());
        const auto windows = [] {
            QList<MainWindow*> out;
            for (QWidget* t : QApplication::topLevelWidgets())
                if (auto* m = qobject_cast<MainWindow*>(t))
                    out << m;
            return out;
        };
        QCOMPARE(windows().size(), 1);
        // (Feusz, Veusz #838) the same file again: its window
        QFileOpenEvent again(kSin);
        QApplication::sendEvent(qApp, &again);
        QCOMPARE(windows().size(), 1);
        const QString another = QStringLiteral(FEUSZ_GOLDEN_DIR "/coloredpoints.vsz");
        QFileOpenEvent second(another);
        QApplication::sendEvent(qApp, &second);
        const QList<MainWindow*> now = windows();
        QCOMPARE(now.size(), 2);
        MainWindow* other = now.front() == &w ? now.back() : now.front();
        QCOMPARE(QFileInfo(other->fileName()), QFileInfo(another));
        QVERIFY(other->testAttribute(Qt::WA_DeleteOnClose));
        delete other;
        qApp->removeEventFilter(&handler);
    }

    // Veusz openMainWindow(): several documents, each in a window
    void severalDocuments() {
        QProcess feusz;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("FEUSZ_TEST_MODE"), QStringLiteral("1"));
        feusz.setProcessEnvironment(env);
        feusz.start(feuszExecutable(), {kSin, kSin});
        QVERIFY2(feusz.waitForStarted(), qPrintable(feusz.errorString()));
        QTest::qWait(3000);
        const bool running = feusz.state() == QProcess::Running;
        const QByteArray error = feusz.readAllStandardError();
        if (running) {
            feusz.kill();
            feusz.waitForFinished();
        }
        QVERIFY2(running, error.constData());
    }
};

QTEST_MAIN(TestBatch)
#include "test_batch.moc"
