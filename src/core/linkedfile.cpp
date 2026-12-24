// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/linkedfile.h"

#include "core/error.h"
#include "core/pyrepr.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringDecoder>

namespace feusz {

bool pyTruth(const QVariant& v) {
    if (!v.isValid() || v.isNull())
        return false;
    switch (v.metaType().id()) {
    case QMetaType::Bool:
        return v.toBool();
    case QMetaType::Int:
    case QMetaType::LongLong:
        return v.toLongLong() != 0;
    case QMetaType::Double:
        return v.toDouble() != 0.0;
    case QMetaType::QString:
        return !v.toString().isEmpty();
    case QMetaType::QVariantMap:
        return !v.toMap().isEmpty();
    default:
        break;
    }
    QVariantList items;
    if (pySequence(v, &items))
        return !items.isEmpty();
    return true;
}

LinkedFile::LinkedFile(QString command, QStringList fixed, QVariantMap defaults, QVariantMap params,
                       QMap<QString, QString> renamed)
    : m_command(std::move(command)), m_fixed(std::move(fixed)), m_defaults(std::move(defaults)),
      m_params(std::move(params)), m_renamed(std::move(renamed)) {}

QString LinkedFile::filename() const { return m_params.value(QStringLiteral("filename")).toString(); }

bool LinkedFile::writes(const QString& par) const {
    const QVariant def = m_defaults.value(par);
    const QVariant val = m_params.value(par, def);
    // (Veusz leaves out what is false or 0 even where the default is not)
    return (pyTruth(val) || (val.isValid() && pyTruth(def))) && !pyEqual(def, val) &&
           !m_fixed.contains(par) &&
           par != QLatin1String("tags");
}

const QStringList& LinkedFile::feuszArguments() {
    static const QStringList names{QStringLiteral("blockfolders"), QStringLiteral("groupfolders"),
                                   QStringLiteral("splitcolumn")};
    return names;
}

QStringList LinkedFile::feuszArgumentsUsed() const {
    QStringList out;
    // (a plugin's own parameters may have any names)
    if (m_command != QLatin1String("ImportFilePlugin"))
        for (const QString& par : feuszArguments())
            if (m_defaults.contains(par) && writes(par))
                out << par;
    return out;
}

QString LinkedFile::saveText(const QString& relDir) const {
    QStringList args;
    for (const QString& par : m_fixed) {
        if (par == QLatin1String("filename")) {
            QString f = relDir.isEmpty() ? filename() : relativeFilePath(filename(), relDir);
            // Veusz does this on Windows only; Feusz always writes '/',
            // which every platform reads
            args << pyReprString(f.replace(QLatin1Char('\\'), QLatin1Char('/')));
        } else {
            args << pyRepr(m_params.value(par));
        }
    }
    // QVariantMap iterates in sorted key order, as Veusz sorts
    for (auto it = m_defaults.constBegin(); it != m_defaults.constEnd(); ++it) {
        const QString& par = it.key();
        if (writes(par))
            args << QStringLiteral("%1=%2").arg(m_renamed.value(par, par),
                                                pyRepr(m_params.value(par, it.value())));
    }
    return QStringLiteral("%1(%2)\n").arg(m_command, args.join(QStringLiteral(", ")));
}

std::shared_ptr<const LinkedFile> LinkedFile::withRename(const QString& from,
                                                         const QString& to) const {
    const QString key = QStringLiteral("renames");
    if (!m_defaults.contains(key))
        return nullptr;
    QVariantMap renames = m_params.value(key).toMap();
    // (renamed before: the name read from the file is renamed again)
    QString orig = from;
    for (auto it = renames.constBegin(); it != renames.constEnd(); ++it)
        if (it.value().toString() == from) {
            orig = it.key();
            break;
        }
    if (orig == to)
        renames.remove(orig); // (back to the name in the file)
    else
        renames[orig] = to;
    QVariantMap params = m_params;
    params[key] = renames.isEmpty() ? QVariant() : QVariant(renames);
    return std::make_shared<LinkedFile>(m_command, m_fixed, m_defaults, params, m_renamed);
}

QString relativeFilePath(const QString& filename, const QString& dir) {
    const QString absFile = QDir::cleanPath(QFileInfo(filename).absoluteFilePath());
    QStringList fileParts = absFile.split(QLatin1Char('/'));
    QStringList dirParts = QDir::cleanPath(QDir(dir).absolutePath()).split(QLatin1Char('/'));

    // if the first non-empty parts differ (e.g. another drive), keep
    // the absolute name
    qsizetype i = 0;
    while (i < fileParts.size() && i < dirParts.size() && fileParts[i].isEmpty() &&
           dirParts[i].isEmpty())
        ++i;
    if (i >= fileParts.size() || i >= dirParts.size() || fileParts[i] != dirParts[i])
        return absFile;

    while (!fileParts.isEmpty() && !dirParts.isEmpty() && fileParts.first() == dirParts.first()) {
        fileParts.removeFirst();
        dirParts.removeFirst();
    }
    QStringList out;
    for (const QString& d : dirParts)
        if (!d.isEmpty())
            out << QStringLiteral("..");
    out << fileParts;
    return out.join(QLatin1Char('/'));
}

namespace {
// the innermost ClipboardText's of this thread
thread_local const QString* g_clipboard = nullptr;
} // namespace

ClipboardText::ClipboardText(QString text) : m_outer(g_clipboard), m_text(std::move(text)) {
    g_clipboard = &m_text;
}

ClipboardText::~ClipboardText() { g_clipboard = m_outer; }

// (A line feed is never within a character, so that lines can be looked
// at one by one.)
QString invalidUtf8(const QByteArray& bytes) {
    if (bytes.isValidUtf8())
        return {};
    int first = 0, count = 0, line = 0;
    for (qsizetype at = 0; at < bytes.size();) {
        qsizetype end = bytes.indexOf('\n', at);
        if (end < 0)
            end = bytes.size();
        ++line;
        if (!QUtf8StringView(bytes.constData() + at, end - at).isValidUtf8() && ++count == 1)
            first = line;
        at = end + 1;
    }
    return count == 1 ? QStringLiteral("Line %1 is not valid UTF-8 text").arg(first)
                      : QStringLiteral("%1 lines are not valid UTF-8 text, the first is line %2")
                            .arg(count)
                            .arg(first);
}

QString readTextFile(const QString& filename, const QString& encoding, qint64 maxBytes) {
    if (filename == clipboardFileName()) {
        if (!g_clipboard)
            throw Error(QStringLiteral("The clipboard can only be read in the import dialog"));
        return maxBytes >= 0 ? g_clipboard->left(maxBytes) : *g_clipboard;
    }
    QFile f(filename);
    if (!f.open(QIODevice::ReadOnly))
        throw Error(QStringLiteral("Cannot read file '%1': %2").arg(filename, f.errorString()));
    const QByteArray bytes = maxBytes >= 0 ? f.read(maxBytes) : f.readAll();

    // Python codec names (case and '-'/'_' insensitive)
    const QString enc = encoding.toLower().replace(QLatin1Char('-'), QLatin1Char('_'));
    QString text;
    auto decode = [&](QStringConverter::Encoding e) {
        QStringDecoder d(e); // skips an initial BOM
        return QString(d(bytes));
    };
    if (enc == QLatin1String("utf_8") || enc == QLatin1String("utf8") ||
        enc == QLatin1String("utf_8_sig") || enc == QLatin1String("u8")) {
        text = decode(QStringConverter::Utf8);
    } else if (enc == QLatin1String("utf_16") || enc == QLatin1String("utf16")) {
        text = decode(QStringConverter::Utf16);
    } else if (enc == QLatin1String("utf_16_le")) {
        text = decode(QStringConverter::Utf16LE);
    } else if (enc == QLatin1String("utf_16_be")) {
        text = decode(QStringConverter::Utf16BE);
    } else if (enc == QLatin1String("utf_32") || enc == QLatin1String("utf32")) {
        text = decode(QStringConverter::Utf32);
    } else if (enc == QLatin1String("latin_1") || enc == QLatin1String("latin1") ||
               enc == QLatin1String("iso8859_1") || enc == QLatin1String("l1")) {
        text = QString::fromLatin1(bytes);
    } else if (enc == QLatin1String("ascii")) {
        QByteArray ascii;
        for (char c : bytes)
            if (static_cast<unsigned char>(c) < 128)
                ascii += c;
        text = QString::fromLatin1(ascii);
    } else {
        QStringDecoder d(encoding.toLatin1().constData());
        if (!d.isValid())
            throw Error(QStringLiteral("Unsupported text encoding '%1'").arg(encoding));
        text = d(bytes);
    }
    // errors='ignore'
    text.remove(QChar::ReplacementCharacter);
    // universal newlines
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    return text;
}

} // namespace feusz
