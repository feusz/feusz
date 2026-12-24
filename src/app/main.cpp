// SPDX-License-Identifier: GPL-3.0-or-later
#include "batch.h"
#include "core/preferences.h"
#include "fileopen.h"
#include "icons.h"
#include "mainwindow.h"
#include "translation.h"
#include "uicolors.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// Messages for the console Feusz was started from. On Windows Feusz is a
// windowed program, which has none: the console it was started from is
// used, unless its output is redirected.
void attachConsole() {
#ifdef Q_OS_WIN
    const bool out = GetStdHandle(STD_OUTPUT_HANDLE), err = GetStdHandle(STD_ERROR_HANDLE);
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    FILE* f = nullptr;
    if (!out)
        freopen_s(&f, "CONOUT$", "w", stdout);
    if (!err)
        freopen_s(&f, "CONOUT$", "w", stderr);
#endif
}

void tell(const QString& text) {
    std::fputs(qPrintable(text + QLatin1Char('\n')), stderr);
    std::fflush(stderr);
}

} // namespace

int main(int argc, char** argv) {
    attachConsole();
    QApplication app(argc, argv);
    const bool testMode = qEnvironmentVariableIsSet("FEUSZ_TEST_MODE");
    if (testMode)
        QStandardPaths::setTestModeEnabled(true);
    QApplication::setApplicationName(QStringLiteral("Feusz"));
    QApplication::setOrganizationName(QStringLiteral("Feusz"));
    QApplication::setOrganizationDomain(QStringLiteral("feusz.github.io"));
    QApplication::setApplicationVersion(QStringLiteral(FEUSZ_VERSION));
    QApplication::setWindowIcon(feusz::app::appIcon());

    // Veusz VeuszApp.__init__(): its options (those of veusz_listen,
    // DBus and SAMP are not kept: plan D8)
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Feusz scientific plotting"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("files"),
                                 QStringLiteral("Documents to open (.fsz, .fszh5, .vsz, .vszh5)."),
                                 QStringLiteral("[files...]"));
    const QCommandLineOption unsafe(
        QStringLiteral("unsafe-mode"),
        QStringLiteral("Trust every document: run documents that are Python programs, and "
                       "Python in expressions, without asking."));
    const QCommandLineOption exportTo(
        QStringLiteral("export"),
        QStringLiteral("Export the next document to this file, then exit (repeat it, one for "
                       "each document)."),
        QStringLiteral("file"));
    const QCommandLineOption exportOption(
        QStringLiteral("export-option"),
        QStringLiteral("An option when exporting, such as dpi=300 or page=[0,1] (Veusz' "
                       "Export command)."),
        QStringLiteral("value"));
    const QCommandLineOption plugin(QStringLiteral("veusz-plugin"),
                                    QStringLiteral("Load the Veusz plugin from this file "
                                                   "(not supported yet)."),
                                    QStringLiteral("file"));
    const QCommandLineOption translation(
        QStringLiteral("translation"),
        QStringLiteral("Load this translation: a .qm file, or a language Feusz has (such as ja)."),
        QStringLiteral("file"));
    // Veusz options Feusz does not have, told as such rather than unknown
    QCommandLineOption listen(QStringLiteral("listen"));
    QCommandLineOption quiet(QStringLiteral("quiet"));
    QCommandLineOption embedRemote(QStringLiteral("embed-remote"));
    // (for Feusz' OLE server, which starts Feusz to edit a plot: see
    // MainWindow::editOlePlot)
    QCommandLineOption oleEdit(QStringLiteral("ole-edit"), QString(), QStringLiteral("name"));
    QCommandLineOption oleKey(QStringLiteral("ole-key"), QString(), QStringLiteral("key"));
    for (QCommandLineOption* hidden : {&listen, &quiet, &embedRemote, &oleEdit, &oleKey})
        hidden->setFlags(QCommandLineOption::HiddenFromHelp);
    parser.addOptions({unsafe, exportTo, exportOption, plugin, translation, listen, quiet,
                       embedRemote, oleEdit, oleKey});
    parser.process(app);

    if (parser.isSet(listen) || parser.isSet(quiet) || parser.isSet(embedRemote)) {
        tell(QStringLiteral("Feusz does not have Veusz' --listen, --quiet and --embed-remote "
                            "(veusz_listen is not kept): use feusz.embed from Python instead."));
        return 2;
    }
    const QStringList docs = parser.positionalArguments();
    const QStringList exports = parser.values(exportTo);
    // Veusz: as many documents as files to export to
    if (!exports.isEmpty() && exports.size() != docs.size()) {
        tell(QStringLiteral("--export needs the same number of documents and files to export "
                            "to."));
        return 2;
    }
    feusz::app::MainWindow::setUnsafeMode(parser.isSet(unsafe));

    // Veusz slotStartApplication(): problems are told once started
    QStringList problems;
    // (Veusz: --translation, else the preference translation_file)
    const QString language =
        parser.isSet(translation)
            ? parser.value(translation)
            : feusz::Preferences::instance().value(QStringLiteral("translation_file")).toString();
    if (const QString problem = feusz::app::installTranslation(language); !problem.isEmpty())
        problems << problem;
    for (const QString& file : parser.values(plugin))
        problems << QStringLiteral("Could not load the plugin %1: Feusz does not load Veusz "
                                   "plugins from files yet.")
                        .arg(file);

    if (!exports.isEmpty()) {
        // Veusz export(): no window; the first failure ends it
        for (const QString& p : problems)
            tell(p);
        QString error;
        const auto how = feusz::app::parseExportOptions(parser.values(exportOption), error);
        if (!how) {
            tell(error);
            return 2;
        }
        for (qsizetype i = 0; i < docs.size(); ++i) {
            error = feusz::app::exportDocument(docs[i], exports[i], *how, parser.isSet(unsafe));
            if (!error.isEmpty()) {
                tell(error);
                return 1;
            }
        }
        return 0;
    }

    feusz::app::applyColorScheme();
    // (closed, a window is gone, with its document: opening the file again
    // must not bring back changes that were discarded)
    auto* w = new feusz::app::MainWindow;
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->show();
    if (parser.isSet(oleEdit)) {
        // (once the event loop runs, as a document below)
        const QString name = parser.value(oleEdit), key = parser.value(oleKey);
        QTimer::singleShot(0, w, [w, name, key] { w->editOlePlot(name, key); });
    } else {
        // (once the event loop runs: the window's saved layout, restored
        // above, is kept pending until it is first laid out, with pointers
        // to the docks that opening a document deletes; opened now, the
        // pending layout was applied to deleted docks, crashing Feusz when
        // started by the OLE server)
        // Veusz openMainWindow(): the first document here, the others
        // each in a window of its own
        for (qsizetype i = 0; i < docs.size(); ++i) {
            feusz::app::MainWindow* into = w;
            if (i > 0) {
                into = new feusz::app::MainWindow;
                into->setAttribute(Qt::WA_DeleteOnClose);
                into->show();
            }
            const QString file = docs[i];
            QTimer::singleShot(0, into, [into, file] { into->openFile(file); });
        }
    }
    // Veusz VeuszApp.event(): documents opened from the Finder or the Dock
    // (macOS) once Feusz runs
    feusz::app::FileOpenHandler fileOpen;
    app.installEventFilter(&fileOpen);
    if (!problems.isEmpty())
        QTimer::singleShot(0, w, [w, problems] {
            for (const QString& p : problems)
                QMessageBox::critical(w, QStringLiteral("Error starting - Feusz"), p);
        });
    // Veusz CreateWindow(): the tutorial offered on the first start (but not
    // over a plot opened from another program, nor looking for updates then)
    const bool greet = !testMode && !parser.isSet(oleEdit);
    if (greet)
        QTimer::singleShot(0, w, [w] { w->offerTutorial(); });
    // (in the background: the window does not wait for it)
    if (greet)
        w->startUpdateCheck();
    const int result = QApplication::exec();
    // (those still there: Feusz was told to quit)
    QList<QPointer<feusz::app::MainWindow>> left;
    for (QWidget* top : QApplication::topLevelWidgets())
        if (auto* m = qobject_cast<feusz::app::MainWindow*>(top))
            left << m;
    for (const auto& m : left)
        delete m.data();
    return result;
}
