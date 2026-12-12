// SPDX-License-Identifier: GPL-3.0-or-later
#include "reload.h"

#include "dataset.h"
#include "document.h"
#include "error.h"
#include "linkedfile.h"
#include "operations.h"
#include "vszreader.h"

#include <QFileInfo>

#include <algorithm>

namespace feusz {

std::vector<std::shared_ptr<const LinkedFile>> linkedFiles(const Document& doc,
                                                           const QSet<QString>* filenames) {
    std::vector<std::shared_ptr<const LinkedFile>> out;
    for (const auto& [name, entry] : doc.datasets()) {
        if (!entry.link || (filenames && !filenames->contains(entry.link->filename())))
            continue;
        if (std::find(out.begin(), out.end(), entry.link) == out.end())
            out.push_back(entry.link);
    }
    return out;
}

ReloadResult reloadLinkedDatasets(Document& doc, const QSet<QString>* filenames) {
    ReloadResult result;
    OperationDatasetEntriesSet::Entries changes;
    // (names taken by datasets in the document as it will be)
    auto taken = [&](const QString& name) {
        const auto c = changes.find(name);
        if (c != changes.end())
            return c->second.has_value();
        return doc.datasets().count(name) > 0;
    };
    for (const auto& link : linkedFiles(doc, filenames)) {
        // Veusz reloadLinks(): the import run again in a temporary
        // document, from the command that saves the link
        Document temp;
        QHash<QString, int> invalids;
        try {
            const QString text = link->saveText();
            ScriptRunner runner(temp, QFileInfo(link->filename()).absolutePath());
            for (const ScriptStatement& st : parseCommandScript(text))
                runner.run(st);
            invalids = runner.invalidConversions();
            // an import this build cannot do is kept, not run
            LoadResult kept;
            runner.finish(kept);
            if (kept.preservedCount > 0)
                throw Error(QStringLiteral("Cannot reload '%1': %2")
                                .arg(link->filename(), kept.warnings.join(QLatin1Char(' '))));
        } catch (const Error& e) {
            result.problems << e.message();
            for (const auto& [name, entry] : doc.datasets())
                if (entry.link == link)
                    result.errors[name] = 1;
            continue;
        } catch (const ScriptSyntaxError& e) {
            result.problems << e.message();
            for (const auto& [name, entry] : doc.datasets())
                if (entry.link == link)
                    result.errors[name] = 1;
            continue;
        }
        // _deleteLinkedDatasets(): their tags are kept for those read again
        QMap<QString, QStringList> tags;
        for (const auto& [name, entry] : doc.datasets())
            if (entry.link == link) {
                tags[name] = entry.tags;
                changes[name] = std::nullopt;
            }
        // _moveReadDatasets(): those not clashing with other datasets
        for (const auto& [name, entry] : temp.datasets()) {
            if (taken(name))
                continue;
            DatasetEntry e = entry;
            e.link = link;
            if (tags.contains(name))
                e.tags = tags.value(name);
            changes[name] = e;
            result.read << name;
        }
        for (auto it = invalids.cbegin(); it != invalids.cend(); ++it)
            result.errors[it.key()] = it.value();
    }
    result.read.sort();
    if (!changes.empty())
        doc.applyOperation(std::make_unique<OperationDatasetEntriesSet>(
            std::move(changes), QStringLiteral("reload linked datasets")));
    return result;
}

} // namespace feusz
