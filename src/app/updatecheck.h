// SPDX-License-Identifier: GPL-3.0-or-later
// Looking online for a newer Feusz release (Veusz utils/version.py
// VersionCheckThread): asked for in the background as the program starts,
// so nothing waits for it, at most once a day; any failure is ignored.
#pragma once

#include <QDate>
#include <QObject>
#include <QString>
#include <QUrl>

class QByteArray;
class QNetworkAccessManager;

namespace feusz::app {

class UpdateCheck : public QObject {
    Q_OBJECT

public:
    explicit UpdateCheck(QObject* parent = nullptr);

    // where releases are listed (the GitHub API's latest release of the
    // project, FEUSZ_UPDATE_URL when built)
    static QUrl defaultUrl();
    // the release version in a GitHub "latest release" reply (its tag
    // without a leading "v"), "" if there is none
    static QString parseLatest(const QByteArray& reply);
    // is `latest` a later version than `current`?
    static bool isNewer(const QString& latest, const QString& current);
    // Veusz VersionCheckThread.run(): whether to ask again (the
    // preference vercheck_disabled not set, not built without it, and
    // not asked today)
    static bool shouldFetch(const QDate& today);

    // Start: newVersion() is emitted if a release later than `current` is
    // known, from the last reply kept (vercheck_latest) or the one asked
    // for now; finished() follows once done either way.
    void start(const QString& current, const QUrl& url = defaultUrl(),
               const QDate& today = QDate::currentDate());

signals:
    void newVersion(const QString& version);
    void finished();

private:
    void report(const QString& current);
    QNetworkAccessManager* m_network;
};

} // namespace feusz::app
