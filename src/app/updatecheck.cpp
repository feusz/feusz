// SPDX-License-Identifier: GPL-3.0-or-later
#include "updatecheck.h"

#include "core/preferences.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QVersionNumber>

namespace feusz::app {

UpdateCheck::UpdateCheck(QObject* parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this)) {}

QUrl UpdateCheck::defaultUrl() {
    return QUrl(QStringLiteral(FEUSZ_UPDATE_URL));
}

QString UpdateCheck::parseLatest(const QByteArray& reply) {
    const QJsonObject o = QJsonDocument::fromJson(reply).object();
    // (drafts and pre-releases are not offered)
    if (o.value(QLatin1String("draft")).toBool() || o.value(QLatin1String("prerelease")).toBool())
        return QString();
    QString tag = o.value(QLatin1String("tag_name")).toString().trimmed();
    if (tag.startsWith(QLatin1Char('v')) || tag.startsWith(QLatin1Char('V')))
        tag.remove(0, 1);
    // (Veusz versionToTuple(): numbers and dots only)
    qsizetype suffix = 0;
    if (QVersionNumber::fromString(tag, &suffix).isNull() || suffix != tag.size())
        return QString();
    return tag;
}

bool UpdateCheck::isNewer(const QString& latest, const QString& current) {
    const QVersionNumber l = QVersionNumber::fromString(latest);
    const QVersionNumber c = QVersionNumber::fromString(current);
    return !l.isNull() && !c.isNull() && l > c;
}

bool UpdateCheck::shouldFetch(const QDate& today) {
#ifdef FEUSZ_DISABLE_VERSION_CHECK
    // (Veusz disableVersionChecks: for packagers)
    Q_UNUSED(today);
    return false;
#else
    const Preferences& p = Preferences::instance();
    if (p.value(QStringLiteral("vercheck_disabled")).toBool())
        return false;
    const QDate last =
        QDate::fromString(p.value(QStringLiteral("vercheck_last_done")).toString(), Qt::ISODate);
    // (Veusz: also if the clock went back)
    return !last.isValid() || last != today;
#endif
}

void UpdateCheck::report(const QString& current) {
    const QString latest =
        Preferences::instance().value(QStringLiteral("vercheck_latest")).toString();
    if (isNewer(latest, current))
        emit newVersion(latest);
    emit finished();
}

void UpdateCheck::start(const QString& current, const QUrl& url, const QDate& today) {
#ifdef FEUSZ_DISABLE_VERSION_CHECK
    Q_UNUSED(current);
    Q_UNUSED(url);
    Q_UNUSED(today);
    emit finished();
#else
    if (Preferences::instance().value(QStringLiteral("vercheck_disabled")).toBool()) {
        emit finished();
        return;
    }
    if (!shouldFetch(today) || !url.isValid()) {
        report(current);
        return;
    }
    Preferences::instance().setValue(QStringLiteral("vercheck_last_done"),
                                     today.toString(Qt::ISODate));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Feusz/%1").arg(current));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setTransferTimeout(10000);
    QNetworkReply* reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, current] {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::NoError) {
            const QString latest = parseLatest(reply->readAll());
            if (!latest.isEmpty())
                Preferences::instance().setValue(QStringLiteral("vercheck_latest"), latest);
        }
        report(current);
    });
#endif
}

} // namespace feusz::app
