// SPDX-License-Identifier: GPL-3.0-or-later
// Documents the system asks Feusz to open while it runs (Veusz
// VeuszApp.event(): on macOS, from the Finder or the Dock).
#pragma once

#include <QObject>
#include <QString>

namespace feusz::app {

class MainWindow;

// Veusz openMainWindow(): `file` opened in a window that has no document
// of its own yet (MainWindow::isBlank()), or else in a new one. Returns
// that window.
MainWindow* openInWindow(const QString& file);

// Veusz utils.exampleDirectory: the folder of the example documents
// installed with Feusz (FEUSZ_EXAMPLES_DIR if set; else beside the
// program: examples on Windows, ../Resources/examples in a macOS bundle,
// ../share/feusz/examples on Linux). Empty if there is none.
QString exampleDirectory();

// Installed on the application: each QFileOpenEvent's file is opened
// with openInWindow().
class FileOpenHandler : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};

} // namespace feusz::app
