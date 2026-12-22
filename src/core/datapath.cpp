// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/datapath.h"

#include <set>

namespace feusz::datapath {

namespace {

bool isDots(const QString& part) {
    return part == QLatin1String(".") || part == QLatin1String("..");
}

// The trimmed, non-empty parts of `name`
QStringList trimmedParts(const QString& name) {
    QStringList out;
    for (const QString& p : name.split(kSeparator, Qt::SkipEmptyParts)) {
        const QString t = p.trimmed();
        if (!t.isEmpty())
            out << t;
    }
    return out;
}

} // namespace

QString canonical(const QString& name) {
    // (the common case: nothing to change)
    if (!name.contains(kSeparator) && !name.isEmpty() && !name.front().isSpace() &&
        !name.back().isSpace() && !isDots(name))
        return name;
    QStringList parts = trimmedParts(name);
    for (QString& p : parts)
        if (isDots(p))
            p = QStringLiteral("_");
    return parts.join(kSeparator);
}

QString nameProblem(const QString& name) {
    if (name.trimmed().isEmpty())
        return QStringLiteral("A dataset name may not be blank");
    if (name.contains(QLatin1Char('`')))
        return QStringLiteral("A dataset name may not contain a back-quote (`)");
    if (name.trimmed().endsWith(kSeparator))
        return QStringLiteral("A dataset name may not end with a folder separator (/)");
    const QStringList parts = trimmedParts(name);
    if (parts.isEmpty())
        return QStringLiteral("A dataset name may not be blank");
    for (const QString& p : parts)
        if (isDots(p))
            return QStringLiteral("'.' and '..' are not names of folders or datasets");
    return {};
}

QString folderOf(const QString& name) {
    const qsizetype i = name.lastIndexOf(kSeparator);
    return i < 0 ? QString() : name.left(i);
}

QString leafOf(const QString& name) {
    return name.mid(name.lastIndexOf(kSeparator) + 1);
}

QString joined(const QString& folder, const QString& name) {
    if (folder.isEmpty())
        return name;
    if (name.isEmpty())
        return folder;
    return folder + kSeparator + name;
}

bool isWithin(const QString& name, const QString& folder) {
    return folder.isEmpty() ||
           (name.size() > folder.size() && name.startsWith(folder) &&
            name.at(folder.size()) == kSeparator);
}

std::optional<QString> resolve(const QString& ref, const QString& scope) {
    std::optional<QString> out = resolveFolder(ref, scope);
    if (out && out->isEmpty())
        return std::nullopt;
    return out;
}

std::optional<QString> resolveFolder(const QString& ref, const QString& scope) {
    QStringList out;
    if (!ref.trimmed().startsWith(kSeparator))
        out = trimmedParts(scope);
    for (const QString& p : trimmedParts(ref)) {
        if (p == QLatin1String("."))
            continue;
        if (p == QLatin1String("..")) {
            if (out.isEmpty())
                return std::nullopt;
            out.removeLast();
            continue;
        }
        out << p;
    }
    return out.join(kSeparator);
}

QString reference(const QString& path, const QString& scope) {
    if (isWithin(path, scope))
        return scope.isEmpty() ? path : path.mid(scope.size() + 1);
    return kSeparator + path;
}

QStringList folders(const QStringList& names) {
    std::set<QString> out;
    for (const QString& n : names) {
        QString f = folderOf(n);
        while (!f.isEmpty() && out.insert(f).second)
            f = folderOf(f);
    }
    return QStringList(out.begin(), out.end());
}

} // namespace feusz::datapath
