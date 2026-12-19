// SPDX-License-Identifier: GPL-3.0-or-later
#include "fileopen.h"

#include "mainwindow.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QFileOpenEvent>

namespace feusz::app {

MainWindow* openInWindow(const QString& file) {
    if (MainWindow* open = MainWindow::showing(file)) {
        open->show();
        open->raise();
        open->activateWindow();
        return open;
    }
    MainWindow* into = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        auto* m = qobject_cast<MainWindow*>(w);
        if (m && m->isBlank()) {
            into = m;
            break;
        }
    }
    if (!into) {
        into = new MainWindow;
        into->setAttribute(Qt::WA_DeleteOnClose);
        into->show();
    }
    into->openFile(file);
    return into;
}

QString exampleDirectory() {
    const QString env = qEnvironmentVariable("FEUSZ_EXAMPLES_DIR");
    if (!env.isEmpty())
        return QFileInfo(env).isDir() ? env : QString();
    const QDir app(QCoreApplication::applicationDirPath());
    for (const char* candidate : {"examples", "../Resources/examples", "../share/feusz/examples"}) {
        const QString dir = QDir::cleanPath(app.filePath(QString::fromLatin1(candidate)));
        if (QFileInfo(dir).isDir())
            return dir;
    }
    return {};
}

bool FileOpenHandler::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::FileOpen) {
        openInWindow(static_cast<QFileOpenEvent*>(event)->file());
        return true;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace feusz::app
