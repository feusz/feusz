// SPDX-License-Identifier: GPL-3.0-or-later
#include "icons.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>

namespace feusz::app {

QIcon icon(const QString& name) {
    // (Veusz caches them too)
    static QHash<QString, QIcon> cache;
    // (pictures must not outlive the application)
    static const bool cleared = (qAddPostRoutine([] { cache.clear(); }), true);
    Q_UNUSED(cleared);
    if (const auto it = cache.constFind(name); it != cache.constEnd())
        return *it;
    const QString file = QStringLiteral(":/icons/") + name + QStringLiteral(".svg");
    const QIcon icon = QFile::exists(file) ? QIcon(file) : QIcon();
    cache.insert(name, icon);
    return icon;
}

QIcon appIcon() {
    return QIcon(QStringLiteral(":/appicon/feusz.svg"));
}

} // namespace feusz::app
