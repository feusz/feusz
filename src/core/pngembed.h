// SPDX-License-Identifier: GPL-3.0-or-later
// The document embedded in a PNG file (plan §7.4, a Phase B prototype):
// an iTXt chunk with keyword kPngDocumentKey holding, as JSON, a format
// name and version, the document as saved (a Veusz command script) and
// its SHA-256 hash, which finds damage (not who made it). The text is
// stored uncompressed, so what is read is never larger than the file;
// such a document is opened like any other, under the trust model.
#pragma once

#include <QByteArray>
#include <QString>

namespace feusz {

inline constexpr char kPngDocumentKey[] = "feusz.document";

// Whether `bytes` start as a PNG file does.
bool isPng(const QByteArray& bytes);

// `png` with `document` in it (any document it had replaced); empty if
// `png` is not a PNG file.
QByteArray embedDocumentInPng(const QByteArray& png, const QString& document);

struct PngDocument {
    bool found = false; // a Feusz document chunk
    QString text;       // the document, if it could be read
    QString error;      // otherwise why not
};
PngDocument documentFromPng(const QByteArray& png);

} // namespace feusz
