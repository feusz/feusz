// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz qtwidgets/recentfilesbutton.py: a "Recent" button whose menu lists
// the files last saved or loaded in a dialog, kept in a preference.
#pragma once

#include <QPushButton>

namespace feusz::app {

class RecentFilesButton : public QPushButton {
    Q_OBJECT

public:
    // `key`: the preference keeping the files (Veusz customdialog_recent,
    // stylesheetdialog_recent)
    RecentFilesButton(const QString& key, QWidget* parent = nullptr);

    // Veusz addFile(): `filename` first in the list
    void addFile(const QString& filename);

signals:
    // Veusz filechosen
    void fileChosen(const QString& filename);

private:
    // Veusz fillMenu(): at most 10 files (not looked for: one that is gone
    // is left out once it is chosen)
    void fillMenu();
    void choose(const QString& filename);

    QString m_key;
};

} // namespace feusz::app
