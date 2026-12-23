// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Files that datasets are linked to (veusz/dataimport/base.py).
//
// A linked dataset is not stored in the saved document; the import
// command is written instead, so the data is read again from the file
// when the document is opened.

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <memory>

namespace feusz {

class LinkedFile {
public:
    // `command`: the import command, e.g. "ImportFile". `fixed`: the
    // parameters written positionally, in order. `defaults`: every
    // parameter of the command with its default (Python values).
    // `params`: the values used, including "filename", the file as found.
    // `renamed`: parameters written under another keyword.
    LinkedFile(QString command, QStringList fixed, QVariantMap defaults, QVariantMap params,
               QMap<QString, QString> renamed = {});

    const QString& command() const { return m_command; }
    QString filename() const;
    const QVariantMap& params() const { return m_params; }

    // Veusz LinkedFileBase._saveHelper(): the command that reloads the
    // file, with the filename relative to `relDir` if given, then every
    // parameter that is set and differs from its default (except tags),
    // sorted by name.
    QString saveText(const QString& relDir = {}) const;

    // (Feusz) The arguments of import commands that only Feusz has (Veusz
    // refuses the command), and those of them saveText() writes
    static const QStringList& feuszArguments();
    QStringList feuszArgumentsUsed() const;

    // Veusz OperationDatasetRename.do(): this file with the dataset now
    // named `from` read as `to` (its renames parameter); nullptr if the
    // command has no renames parameter
    std::shared_ptr<const LinkedFile> withRename(const QString& from, const QString& to) const;

private:
    // (whether saveText() writes parameter `par` as a keyword)
    bool writes(const QString& par) const;
    QString m_command;
    QStringList m_fixed;
    QVariantMap m_defaults, m_params;
    QMap<QString, QString> m_renamed;
};

// Veusz utils.relpath(): `filename` relative to directory `dir`, or the
// absolute filename if they share no root. Uses '/' separators.
QString relativeFilePath(const QString& filename, const QString& dir);

// Veusz utils.openEncoding(): the text of a file decoded with a Python
// codec name (utf_8 skips a BOM; undecodable bytes are dropped), with
// universal newlines. Throws feusz::Error if the file cannot be read or
// the encoding is unknown. With `maxBytes` (>= 0) only that many bytes are
// read (for previews; a character cut at the end is dropped).
// The file "{clipboard}" is the text on the clipboard (Veusz
// openEncoding()), only while a ClipboardText is in scope.
QString readTextFile(const QString& filename, const QString& encoding = QStringLiteral("utf_8"),
                     qint64 maxBytes = -1);

// Where `bytes` are not UTF-8, for the user, or empty
QString invalidUtf8(const QByteArray& bytes);

// Veusz utils.openEncoding(): the file name that reads the clipboard
inline const QString& clipboardFileName() {
    static const QString name = QStringLiteral("{clipboard}");
    return name;
}

// While one exists, readTextFile(clipboardFileName()) gives `text` (the
// GUI puts the clipboard's text here; core has no clipboard). Feusz lets
// only the import dialog read the clipboard: in Veusz an ImportFile()
// command of any document opened reads it, so that saving keeps
// whatever was copied (plan §6).
class ClipboardText {
public:
    explicit ClipboardText(QString text);
    ~ClipboardText();
    ClipboardText(const ClipboardText&) = delete;
    ClipboardText& operator=(const ClipboardText&) = delete;

private:
    const QString* m_outer;
    QString m_text;
};

// Python truth value of a QVariant (None, False, 0, '' and empty
// containers are false).
bool pyTruth(const QVariant& v);

} // namespace feusz
