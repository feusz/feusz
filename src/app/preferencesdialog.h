// SPDX-License-Identifier: GPL-3.0-or-later
// The preferences dialog (Veusz dialogs/preferences.py), for the
// preferences Feusz has so far: antialiasing the page, where files are
// looked for and exports go, what new documents start with, and where the
// data picker puts the points it reads, and the trusted folders.
#pragma once

#include <QColor>
#include <QDialog>

#include <map>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace feusz::app {

class PreferencesDialog : public QDialog {
    Q_OBJECT

public:
    explicit PreferencesDialog(QWidget* parent = nullptr);

    // Veusz accept(): the preferences shown are kept
    void accept() override;
    // Adds `dir` to the trusted folders listed, asking first if it is one
    // of MainWindow::isUnsuitableTrustLocation(); whether it was added
    bool addSecureDirectory(const QString& dir);

private:
    QCheckBox* m_antialias;
    QComboBox* m_interval;
    QComboBox* m_iconSize;
    QCheckBox* m_noVersionCheck;
    QButtonGroup* m_docDir;
    QLineEdit* m_templateSingle;
    QLineEdit* m_templateMulti;
    QButtonGroup* m_exportDir;
    QLineEdit* m_stylesheet;
    QLineEdit* m_custom;
    QComboBox* m_theme;
    QCheckBox* m_pickerConsole;
    QCheckBox* m_pickerClipboard;
    QSpinBox* m_pickerSigFigs;
    QSpinBox* m_undoSteps;
    QSpinBox* m_undoMemory;
    QSpinBox* m_gridSize;
    // the interface's language: none, a built-in one, or a .qm file
    QComboBox* m_language;
    QLineEdit* m_translationFile;
    // Veusz' Colors tab: the scheme, and each colour chosen and whether
    // the default is used instead
    QComboBox* m_colorScheme;
    std::map<QString, QColor> m_colors;
    std::map<QString, QCheckBox*> m_colorDefault;
    QListWidget* m_secureDirs;
};

} // namespace feusz::app
