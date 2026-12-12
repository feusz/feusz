// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/pngembed.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

#include <array>

namespace feusz {

namespace {

constexpr char kSignature[] = "\x89PNG\r\n\x1a\n";
constexpr char kFormat[] = "feusz-embedded-document";
constexpr int kVersion = 1;

quint32 crc32(const QByteArray& data) {
    // (PNG's CRC, ISO 3309)
    static const std::array<quint32, 256> table = [] {
        std::array<quint32, 256> t{};
        for (quint32 n = 0; n < 256; ++n) {
            quint32 c = n;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    quint32 c = 0xffffffffu;
    for (char b : data)
        c = table[(c ^ quint8(b)) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

void appendU32(QByteArray& out, quint32 v) {
    out.append(char(v >> 24)).append(char(v >> 16)).append(char(v >> 8)).append(char(v));
}

quint32 readU32(const QByteArray& b, qsizetype at) {
    return quint32(quint8(b[at])) << 24 | quint32(quint8(b[at + 1])) << 16 |
           quint32(quint8(b[at + 2])) << 8 | quint32(quint8(b[at + 3]));
}

struct Chunk {
    qsizetype start = 0; // of its length
    qsizetype size = 0;  // the whole chunk
    QByteArray type;
    QByteArray data;
};

// the file's chunks, in order; empty if it is not a PNG file (or damaged)
std::vector<Chunk> chunks(const QByteArray& png) {
    std::vector<Chunk> out;
    if (!isPng(png))
        return out;
    qsizetype at = 8;
    while (at + 12 <= png.size()) {
        const quint32 length = readU32(png, at);
        if (length > quint32(png.size() - at - 12))
            return {};
        Chunk c;
        c.start = at;
        c.size = qsizetype(length) + 12;
        c.type = png.mid(at + 4, 4);
        c.data = png.mid(at + 8, length);
        out.push_back(c);
        at += c.size;
        if (c.type == "IEND")
            return out;
    }
    return {};
}

bool isDocumentChunk(const Chunk& c) {
    return c.type == "iTXt" && c.data.startsWith(QByteArray(kPngDocumentKey) + '\0');
}

} // namespace

bool isPng(const QByteArray& bytes) {
    return bytes.startsWith(QByteArray(kSignature, 8));
}

QByteArray embedDocumentInPng(const QByteArray& png, const QString& document) {
    const std::vector<Chunk> all = chunks(png);
    if (all.empty() || all.back().type != "IEND")
        return {};
    const QByteArray text = document.toUtf8();
    QJsonObject o;
    o.insert(QStringLiteral("format"), QLatin1String(kFormat));
    o.insert(QStringLiteral("version"), kVersion);
    o.insert(QStringLiteral("generator"), QStringLiteral("Feusz"));
    o.insert(
        QStringLiteral("sha256"),
        QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex()));
    o.insert(QStringLiteral("document"), document);
    // iTXt: keyword, 0, not compressed (0, 0), no language, no translated
    // keyword, the text in UTF-8
    QByteArray body = QByteArray(kPngDocumentKey) + '\0';
    body.append('\0').append('\0').append('\0').append('\0');
    body += QJsonDocument(o).toJson(QJsonDocument::Indented);
    QByteArray out = png.left(8);
    for (const Chunk& c : all) {
        if (isDocumentChunk(c))
            continue;
        if (c.type == "IEND") {
            appendU32(out, quint32(body.size()));
            const QByteArray typed = QByteArray("iTXt") + body;
            out += typed;
            appendU32(out, crc32(typed));
        }
        out += png.mid(c.start, c.size);
    }
    return out;
}

PngDocument documentFromPng(const QByteArray& png) {
    PngDocument r;
    for (const Chunk& c : chunks(png)) {
        if (!isDocumentChunk(c))
            continue;
        r.found = true;
        if (crc32(c.type + c.data) != readU32(png, c.start + 8 + c.data.size())) {
            r.error =
                QStringLiteral("The document in the image is damaged (its checksum is wrong)");
            return r;
        }
        // keyword, 0, compression flag and method, language, 0, translated
        // keyword, 0
        qsizetype at = qsizetype(sizeof(kPngDocumentKey));
        if (at + 2 > c.data.size()) {
            r.error = QStringLiteral("The document in the image is damaged");
            return r;
        }
        if (c.data[at] != '\0') {
            r.error = QStringLiteral("The document in the image is compressed, which this "
                                     "version of Feusz does not read");
            return r;
        }
        at += 2;
        for (int field = 0; field < 2; ++field) {
            const qsizetype end = c.data.indexOf('\0', at);
            if (end < 0) {
                r.error = QStringLiteral("The document in the image is damaged");
                return r;
            }
            at = end + 1;
        }
        QJsonParseError err;
        const QJsonDocument json = QJsonDocument::fromJson(c.data.mid(at), &err);
        const QJsonObject o = json.object();
        if (err.error != QJsonParseError::NoError ||
            o.value(QStringLiteral("format")).toString() != QLatin1String(kFormat)) {
            r.error = QStringLiteral("The document in the image is not in a form Feusz knows");
            return r;
        }
        if (o.value(QStringLiteral("version")).toInt() > kVersion) {
            r.error = QStringLiteral("The document in the image was saved by a newer Feusz");
            return r;
        }
        const QString text = o.value(QStringLiteral("document")).toString();
        if (QString::fromLatin1(
                QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex()) !=
            o.value(QStringLiteral("sha256")).toString()) {
            r.error = QStringLiteral("The document in the image has been changed or damaged "
                                     "(its hash does not match)");
            return r;
        }
        r.text = text;
        return r;
    }
    if (!r.found)
        r.error = QStringLiteral("The image holds no Feusz document");
    return r;
}

} // namespace feusz
