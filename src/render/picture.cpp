// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/picture.h"

#include "core/document.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMutex>
#include <QSvgRenderer>

#include <map>

namespace feusz::render {

bool Picture::isNull() const {
    if (svg)
        return !svg->isValid() || viewBox.isEmpty();
    return image.isNull() || image.width() == 0 || image.height() == 0;
}

QRectF Picture::bounds() const {
    return svg ? viewBox : QRectF(image.rect());
}

namespace {

QString text(const Widget& w, const QString& name) {
    const Setting* s = w.settings().setting(name);
    return s ? s->value().toString() : QString();
}

} // namespace

Picture loadPicture(const Document& doc, const Widget& w) {
    const bool isSvg = w.typeName() == QLatin1String("svgfile");
    const QString filename = text(w, QStringLiteral("filename"));
    // what is loaded, and what tells it has changed
    QString key;
    QByteArray data;
    QString path;
    if (filename == QLatin1String("{embedded}")) {
        const QString embedded = text(w, isSvg ? QStringLiteral("embeddedSVGData")
                                               : QStringLiteral("embeddedImageData"));
        data = QByteArray::fromBase64(embedded.toLatin1());
        key = QStringLiteral("data:") +
              QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
    } else if (!filename.isEmpty()) {
        QFileInfo info(filename);
        if (info.isRelative() && !doc.fileName().isEmpty())
            info = QFileInfo(QFileInfo(doc.fileName()).dir(), filename);
        if (!info.isFile())
            return {};
        path = info.absoluteFilePath();
        key = QStringLiteral("file:%1:%2:%3")
                  .arg(path)
                  .arg(info.lastModified().toMSecsSinceEpoch())
                  .arg(info.size());
    } else {
        return {};
    }
    key += isSvg ? QStringLiteral(":svg") : QStringLiteral(":image");

    static QMutex mutex;
    static std::map<QString, Picture> cache;
    // (SVG renderers must not outlive the application)
    static const bool cleared = (qAddPostRoutine([] { cache.clear(); }), true);
    Q_UNUSED(cleared);
    QMutexLocker lock(&mutex);
    if (const auto it = cache.find(key); it != cache.end())
        return it->second;
    Picture p;
    if (isSvg) {
        p.svg = std::make_shared<QSvgRenderer>();
        if (path.isEmpty())
            p.svg->load(data);
        else
            p.svg->load(path);
        p.viewBox = p.svg->viewBoxF();
    } else if (path.isEmpty()) {
        p.image.loadFromData(data);
    } else {
        p.image.load(path);
    }
    // (a few: documents seldom have many)
    if (cache.size() >= 32)
        cache.clear();
    cache.emplace(key, p);
    return p;
}

} // namespace feusz::render
