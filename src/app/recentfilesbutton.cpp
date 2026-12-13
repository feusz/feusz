// SPDX-License-Identifier: GPL-3.0-or-later
#include "recentfilesbutton.h"

#include "core/preferences.h"

#include <QDir>
#include <QFileInfo>
#include <QMenu>

namespace feusz::app {

RecentFilesButton::RecentFilesButton(const QString& key, QWidget* parent)
    : QPushButton(tr("Recent"), parent), m_key(key) {
    setObjectName(QStringLiteral("RecentFiles"));
    setToolTip(tr("Load a file used recently"));
    setMenu(new QMenu(this));
    fillMenu();
}

void RecentFilesButton::addFile(const QString& filename) {
    Preferences& prefs = Preferences::instance();
    QStringList recent = prefs.value(m_key).toStringList();
    const QString path = QDir::cleanPath(QFileInfo(filename).absoluteFilePath());
    recent.removeAll(path);
    recent.prepend(path);
    prefs.setValue(m_key, recent.mid(0, 10));
    fillMenu();
}

void RecentFilesButton::fillMenu() {
    // Veusz removeBadRecents(): no repeats, no files gone
    Preferences& prefs = Preferences::instance();
    const QStringList stored = prefs.value(m_key).toStringList();
    QStringList recent;
    for (const QString& f : stored)
        if (!recent.contains(f) && QFileInfo::exists(f))
            recent << f;
    recent = recent.mid(0, 10);
    if (recent != stored)
        prefs.setValue(m_key, recent);
    menu()->clear();
    for (const QString& f : std::as_const(recent))
        menu()->addAction(QFileInfo(f).fileName(), this, [this, f] { emit fileChosen(f); })
            ->setToolTip(QDir::toNativeSeparators(f));
    menu()->setToolTipsVisible(true);
    setEnabled(!recent.isEmpty());
}

} // namespace feusz::app
