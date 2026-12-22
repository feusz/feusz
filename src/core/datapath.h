// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz) Dataset names as paths: folders of datasets (dataset hierarchy
// design H1). A name "run1/x" is the dataset "x" in the folder "run1";
// folders are not stored, they are the names' leading parts.
//
// Canonical names have parts joined by single "/", no leading "/", parts
// trimmed, none empty, "." or "..". References (in settings, expressions
// and the API) are absolute when they start with "/", else relative to a
// scope folder, as file paths are.
#pragma once

#include <QString>
#include <QStringList>

#include <optional>

namespace feusz::datapath {

inline constexpr QChar kSeparator = QLatin1Char('/');

// The canonical form of `name`, leniently (documents of Veusz may hold
// any name but a back-quote): a leading "/" and empty parts dropped,
// parts trimmed, "." and ".." parts made "_". Empty if nothing is left.
QString canonical(const QString& name);

// Why `name` is not a valid name for a new dataset (empty if it is):
// blank, a back-quote, a trailing "/", or a part "." or "..". Valid
// names are taken as canonical(name).
QString nameProblem(const QString& name);

// "a/b/x" -> "a/b"; "x" -> "" (the root). Of canonical names.
QString folderOf(const QString& name);
// "a/b/x" -> "x"
QString leafOf(const QString& name);
// `name` in `folder` (folder "" is the root)
QString joined(const QString& folder, const QString& name);
// Whether `name` is in `folder` or a folder in it (always for the root)
bool isWithin(const QString& name, const QString& folder);

// The canonical path reference `ref` names from folder `scope`: "/a/x"
// is absolute, "x" and "../b/x" are relative to `scope`. Nothing if it
// goes above the root or names nothing.
std::optional<QString> resolve(const QString& ref, const QString& scope);
// The folder `ref` names from folder `scope`, as resolve(): "" (the top
// level) for "/" or "a/..". Nothing if it goes above the root.
std::optional<QString> resolveFolder(const QString& ref, const QString& scope);

// How canonical `path` is referred to from `scope`: relative if it is in
// the scope, else absolute ("/" + path)
QString reference(const QString& path, const QString& scope);

// Every folder of `names` (canonical), with the folders they are in,
// sorted; the root ("") is not listed
QStringList folders(const QStringList& names);

} // namespace feusz::datapath
