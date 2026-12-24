// SPDX-License-Identifier: GPL-3.0-or-later
// Help > About (Veusz dialogs/aboutdialog.py): the version, the authors
// Feusz builds on, and buttons for the licence and the software versions.
#pragma once

#include <QDialog>
#include <QString>

namespace feusz::app {

class AboutDialog : public QDialog {
    Q_OBJECT

public:
    explicit AboutDialog(QWidget* parent = nullptr);

    // Veusz versionHeader(): Feusz, Qt, the system and (if built in)
    // Python and numpy, one a line
    static QString softwareVersions();
    // Veusz utils.getLicense(): the GPL text Feusz is distributed under
    static QString licenseText();
    // what Feusz includes from others, with their licences
    static QString thirdPartyText();
};

} // namespace feusz::app
