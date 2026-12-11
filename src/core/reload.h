// SPDX-License-Identifier: GPL-3.0-or-later
// Reloading the datasets linked to files (Veusz
// Document.reloadLinkedDatasets() and LinkedFileBase.reloadLinks()).
#pragma once

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

namespace feusz {

class Document;
class LinkedFile;

// Veusz Document.getLinkedFiles(): the files datasets are linked to, each
// once, only those named in `filenames` if given
std::vector<std::shared_ptr<const LinkedFile>>
linkedFiles(const Document& doc, const QSet<QString>* filenames = nullptr);

struct ReloadResult {
    QStringList read;          // datasets read, sorted
    QMap<QString, int> errors; // conversions failed, by dataset
    QStringList problems;      // files that could not be read again
};

// Each linked file imported again with its parameters into an empty
// document; the datasets linked to it are replaced by those read (with
// their tags kept), except where an unlinked dataset has the name. A
// file that fails leaves its datasets, which count one error each. One
// undoable step ("reload linked datasets"), if anything changed.
ReloadResult reloadLinkedDatasets(Document& doc, const QSet<QString>* filenames = nullptr);

} // namespace feusz
