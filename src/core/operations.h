// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Undoable document operations (cf. veusz/document/operations.py).
//
// Operations refer to widgets and settings by *path*, never by pointer,
// so that they stay valid while other operations are undone and redone.

#include "core/customs.h"
#include "core/dataset.h"
#include "core/parts.h"
#include "core/setting.h"

#include <QList>
#include <QPair>
#include <QString>
#include <QVariant>

#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace feusz {

class Document;
class Widget;

// Ordered keyword arguments, e.g. settings passed to Add().
using KwArgs = QList<QPair<QString, QVariant>>;

class Operation {
public:
    virtual ~Operation() = default;
    // Short user-visible description, e.g. "add", "change setting".
    virtual QString description() const = 0;
    // Perform the operation; may throw feusz::Error, in which case the
    // document must be left unchanged. Returns an operation-specific result.
    virtual QVariant apply(Document& doc) = 0;
    // Exactly reverse a successful apply().
    virtual void revert(Document& doc) = 0;
    // (Feusz, knowledge.md §3.1) What was applied, as the lines of a script
    // that do the same to the document as it was before, wherever its
    // current widget is. What cannot be written so is told by a comment,
    // "# description": never by a command that does something else.
    virtual QStringList commands() const;
    // The datasets the operation keeps (for undo or redo), to measure the
    // memory the history uses
    virtual void heldDatasets(std::vector<const Dataset*>& out) const { (void)out; }
};

// Add a widget of a given type to a parent (OperationWidgetAdd).
class OperationWidgetAdd final : public Operation {
public:
    OperationWidgetAdd(QString parentPath, QString type, QString name = {},
                       bool autoadd = true, int index = -1, KwArgs settings = {});
    QString description() const override;
    QStringList commands() const override;
    QVariant apply(Document& doc) override; // returns new widget name
    void revert(Document& doc) override;

private:
    QString m_parentPath;
    QString m_type;
    QString m_name;
    bool m_autoadd;
    int m_index;
    KwArgs m_settings;
    QString m_createdName;
};

// Remove a widget (OperationWidgetDelete).
class OperationWidgetDelete final : public Operation {
public:
    explicit OperationWidgetDelete(QString path);
    QString description() const override;
    QStringList commands() const override;
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    QString m_path;
    QString m_parentPath;
    int m_index = -1;
    std::unique_ptr<Widget> m_removed;
};

// Rename a widget (OperationWidgetRename).
class OperationWidgetRename final : public Operation {
public:
    OperationWidgetRename(QString path, QString newName);
    QString description() const override;
    QStringList commands() const override;
    QVariant apply(Document& doc) override; // returns new path
    void revert(Document& doc) override;

private:
    QString m_path;
    QString m_newName;
    QString m_oldName;
};

// (Feusz) `inner` (widgets renamed or moved), with the links to settings
// (SetToReference) that it breaks rewritten to reach the settings they
// reached before: relative ones relative from where they are now,
// absolute ones absolute. For the user interface: Veusz' Rename and
// MoveWidget commands leave links as they are.
class OperationFollowLinks final : public Operation {
public:
    explicit OperationFollowLinks(std::unique_ptr<Operation> inner);
    QString description() const override { return m_inner->description(); }
    QStringList commands() const override;
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

    // the reference from `from` to `target` (absolute: from the root,
    // "/a/b"), as short as it can be; empty if there is none
    static QString referenceBetween(const Setting& from, const Setting& target, bool absolute);

private:
    struct Changed {
        QString path, oldRef, newRef;
    };
    // (Feusz) the targets of bindings, rewritten the same way
    struct Retargeted {
        QString path; // of the binding's targets setting
        SettingState old;
    };
    std::unique_ptr<Operation> m_inner;
    std::vector<Changed> m_changed;
    std::vector<Retargeted> m_retargeted;
};

// Move a widget among its siblings, or to a new parent
// (OperationWidgetMove / OperationWidgetMoveUpDown).
class OperationWidgetMove final : public Operation {
public:
    // `newName`: the widget renamed as it moves (Veusz moveChild() on a
    // name clash), if not empty
    OperationWidgetMove(QString path, QString newParentPath, int newIndex, QString newName = {});
    QString description() const override;
    QStringList commands() const override;
    QVariant apply(Document& doc) override; // returns new path
    void revert(Document& doc) override;

private:
    QString m_path;
    QString m_newParentPath;
    int m_newIndex;
    QString m_newName;
    QString m_oldName;
    QString m_oldParentPath;
    int m_oldIndex = -1;
    QString m_movedPath;
};

// Set a setting to a value or reference (OperationSettingSet).
class OperationSettingSet final : public Operation {
public:
    static std::unique_ptr<OperationSettingSet> value(QString path, QVariant v);
    static std::unique_ptr<OperationSettingSet> reference(QString path, QString ref);
    // (Feusz, plan §7.6, D33) Setting::setExpression()
    static std::unique_ptr<OperationSettingSet> expression(QString path, QString expr);
    // `state` as another setting has it
    static std::unique_ptr<OperationSettingSet> state(QString path, SettingState state);
    static std::unique_ptr<OperationSettingSet> reset(QString path);

    QString description() const override;
    QStringList commands() const override;
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    OperationSettingSet(QString path, SettingState newState);
    QString m_path;
    SettingState m_new;
    SettingState m_old;
    bool m_ignored = false;
};

// Set, replace or delete datasets (Veusz OperationDatasetSet,
// OperationDatasetDelete and the data import operations). A new dataset
// starts without tags; nullptr deletes the dataset.
class OperationDatasetsSet final : public Operation {
public:
    using Datasets = std::map<QString, std::shared_ptr<const Dataset>>;
    // New datasets get `tags` and are linked to `link` (imports).
    explicit OperationDatasetsSet(Datasets datasets, QString descr = QStringLiteral("set dataset"),
                                  QStringList tags = {},
                                  std::shared_ptr<const LinkedFile> link = {});
    static std::unique_ptr<OperationDatasetsSet> one(const QString& name,
                                                     std::shared_ptr<const Dataset> ds);
    static std::unique_ptr<OperationDatasetsSet> remove(const QString& name);

    QString description() const override { return m_descr; }
    QStringList commands() const override;
    QVariant apply(Document& doc) override; // returns the sorted names
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override;

private:
    Datasets m_new;
    QString m_descr;
    QStringList m_tags;
    std::shared_ptr<const LinkedFile> m_link;
    std::map<QString, std::optional<DatasetEntry>> m_old;
};

// Set or delete whole dataset entries, with their own tags and links
// (reloading linked files); nullopt deletes the dataset.
class OperationDatasetEntriesSet final : public Operation {
public:
    using Entries = std::map<QString, std::optional<DatasetEntry>>;
    OperationDatasetEntriesSet(Entries entries, QString descr)
        : m_new(std::move(entries)), m_descr(std::move(descr)) {}
    QString description() const override { return m_descr; }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override;

private:
    Entries m_new;
    QString m_descr;
    Entries m_old;
};

// Add a tag to datasets (Veusz OperationDataTag).
class OperationDataTag final : public Operation {
public:
    OperationDataTag(QString tag, QStringList names) : m_tag(std::move(tag)), m_names(std::move(names)) {}
    QString description() const override { return QStringLiteral("add dataset tags"); }
    QStringList commands() const override;
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    QString m_tag;
    QStringList m_names;
    QStringList m_tagged; // datasets that did not have the tag
};

// Remove a tag from datasets (Veusz OperationDataUntag).
class OperationDataUntag final : public Operation {
public:
    OperationDataUntag(QString tag, QStringList names)
        : m_tag(std::move(tag)), m_names(std::move(names)) {}
    QString description() const override { return QStringLiteral("remove dataset tags"); }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    QString m_tag;
    QStringList m_names;
    QStringList m_untagged; // datasets that had the tag
};

// Replace a list of custom definitions (Veusz OperationSetCustom).
class OperationCustomsSet final : public Operation {
public:
    OperationCustomsSet(CustomKind kind, CustomList list)
        : m_kind(kind), m_new(std::move(list)) {}
    QString description() const override { return QStringLiteral("set a custom definition"); }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    CustomKind m_kind;
    CustomList m_new, m_old;
};

// (Feusz, plan §7.6) Set, replace or (nullopt) delete parts. A new one
// takes the place of an old definition of its name. Throws feusz::Error if
// a name is not valid or is a dataset's, or a part is made by an operation.
//
// What operations make (core/analysis.h) is set along with them, and with
// the functions it depends on (a fit has a variable for each parameter).
class OperationPartsSet final : public Operation {
public:
    using New = std::map<QString, std::optional<Part>>;
    explicit OperationPartsSet(New parts, QString descr = {});
    static std::unique_ptr<OperationPartsSet> one(const QString& name, std::optional<Part> part,
                                                  QString descr = {});
    QString description() const override { return m_descr; }
    QStringList commands() const override;
    QVariant apply(Document& doc) override; // returns the names
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override;

private:
    void makeOutputs(Document& doc);
    void set(Document& doc, const QString& name, std::optional<Part> part);

    New m_new, m_old;
    // what operations make, changed with them: the datasets before
    std::map<QString, std::optional<DatasetEntry>> m_oldDatasets;
    QString m_descr;
    std::optional<CustomList> m_definitions; // before, if changed
};

// (Feusz) What manual operations `names` used noted as it is now: after a
// change of names alone, which leaves them up to date
class OperationInputsNoted final : public Operation {
public:
    explicit OperationInputsNoted(QStringList names) : m_names(std::move(names)) {}
    QString description() const override { return QStringLiteral("note inputs"); }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;

private:
    QStringList m_names;
    std::map<QString, Part> m_old;
};

// Several operations applied and undone as one (OperationMultiple).
class OperationMultiple final : public Operation {
public:
    explicit OperationMultiple(QString descr);
    // (Feusz) the group (Document::StepGroup) whose edits it holds; 0: none
    OperationMultiple(QString descr, quint64 group)
        : OperationMultiple(std::move(descr)) {
        m_group = group;
    }
    quint64 group() const { return m_group; }
    void add(std::unique_ptr<Operation> op) { m_ops.push_back(std::move(op)); }
    // an operation already applied to the document (Document batches)
    void addApplied(std::unique_ptr<Operation> op) {
        m_ops.push_back(std::move(op));
        m_applied = m_ops.size();
    }
    bool isEmpty() const { return m_ops.empty(); }
    std::vector<std::unique_ptr<Operation>> takeAll() { return std::move(m_ops); }
    QString description() const override { return m_descr; }
    QStringList commands() const override;
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override {
        for (const auto& op : m_ops)
            op->heldDatasets(out);
    }

private:
    QString m_descr;
    std::vector<std::unique_ptr<Operation>> m_ops;
    size_t m_applied = 0;
    quint64 m_group = 0;
};

} // namespace feusz
