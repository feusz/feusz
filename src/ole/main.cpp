// SPDX-License-Identifier: GPL-3.0-or-later
// feusz_ole: the local OLE server of Feusz plots (plan §7.5 stage 3; a
// technical prototype). Registration is an explicit user action, never a
// build step: `feusz_ole -regserverperuser` (and -unregserverperuser).
// OLE starts it with -Embedding when a container needs a plot.
#include "ole/nativeserver.h"

#include <QApplication>
#include <QMessageBox>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QSettings classes(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"),
                      QSettings::NativeFormat);
    bool embedding = false;
    for (const QString& argument : app.arguments().mid(1)) {
        // (as OLE and ActiveQt spell them: with - or /, in any case)
        const QString option = argument.mid(1).toLower();
        if (!argument.startsWith(QLatin1Char('-')) && !argument.startsWith(QLatin1Char('/')))
            continue;
        if (option == QLatin1String("regserverperuser")) {
            feusz::ole::registerNativeServer(classes, QApplication::applicationFilePath());
            return classes.status() == QSettings::NoError ? 0 : 1;
        }
        if (option == QLatin1String("unregserverperuser")) {
            feusz::ole::unregisterNativeServer(classes);
            return classes.status() == QSettings::NoError ? 0 : 1;
        }
        if (option == QLatin1String("embedding"))
            embedding = true;
    }
    if (!embedding) {
        // Started by hand: it would wait, unseen, for requests that never come
        QMessageBox::information(
            nullptr, QStringLiteral("Feusz Plot"),
            QCoreApplication::translate(
                "FeuszOle", "feusz_ole serves Feusz plots to Word, PowerPoint and other OLE "
                            "programs, which start it themselves.\n\nRegister it once with "
                            "\"feusz_ole -regserverperuser\" (remove it with "
                            "\"feusz_ole -unregserverperuser\"), then insert a plot with "
                            "Insert > Object > Feusz Plot."));
        return 2;
    }
    if (FAILED(OleInitialize(nullptr)))
        return 1;
    DWORD cookie = 0;
    int result = 1;
    if (SUCCEEDED(feusz::ole::registerPlotFactory(&cookie))) {
        result = QApplication::exec();
        CoRevokeClassObject(cookie);
    }
    OleUninitialize();
    return result;
}
