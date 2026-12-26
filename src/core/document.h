// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/customs.h"
#include "core/dataset.h"
#include "core/operations.h"
#include "core/parts.h"
#include "core/spec.h"
#include "core/widget.h"

#include <QObject>
#include <QSet>
#include <QString>

#include <deque>
#include <map>
#include <optional>
#include <memory>
#include <utility>

namespace feusz {

// Result of resolving a document path: exactly one member is non-null.
struct PluginCall;
struct PluginValues;

struct ResolvedNode {
    Widget* widget = nullptr;
    SettingsGroup* group = nullptr;
    Setting* setting = nullptr;
    QString nodeType() const {
        return widget ? QStringLiteral("widget")
             : group  ? QStringLiteral("settinggroup")
                      : QStringLiteral("setting");
    }
};

// A Feusz document: widget tree, stylesheet, datasets and undo history.
//
// All modifications must go through applyOperation() so that they are
// undoable and observers are notified. The document is not thread-safe;
// background work must use snapshots (see docs/plan §5.2).
class Document : public QObject {
    Q_OBJECT

public:
    explicit Document(std::shared_ptr<const Spec> spec = Spec::veusz(),
                      QObject* parent = nullptr);
    ~Document() override;

    const Spec& spec() const { return *m_spec; }
    Widget* root() const { return m_root.get(); }

    // Veusz Document.resolvePath(): `path` is absolute if it starts with
    // '/' or `from` is null, otherwise relative to `from`. Supports "."
    // and "..", and descends into settings groups and settings.
    // Throws feusz::Error if the path does not exist.
    ResolvedNode resolve(const Widget* from, const QString& path) const;
    Widget* resolveWidget(const Widget* from, const QString& path) const;
    Setting* resolveSetting(const Widget* from, const QString& path) const;
    // Non-throwing lookup of an absolute widget path; nullptr if it is
    // absent, or not of a widget.
    Widget* findWidget(const QString& absPath) const noexcept;
    // Non-throwing lookup of an absolute setting path; nullptr if absent.
    Setting* findSetting(const QString& absPath) const noexcept;

    // (Feusz) A copy of the document for work on another thread (review
    // 9eb892f #12): its widgets, settings, datasets (shared: they are
    // immutable), customs, trust, file name and the values derived so
    // far, without history. The copy is independent: it may be used on
    // one other thread while this document goes on changing.
    std::unique_ptr<Document> snapshot() const;
    // (Feusz) The values a snapshot of this document derived, kept here
    // too if the data they depend on has not changed since the snapshot
    // was made (so a page drawn from a snapshot does not derive them again
    // next time). Nothing if `copy` is not a snapshot of this document.
    void adoptEvaluations(const Document& copy);

    // Construct a (detached) widget of a registered type.
    std::unique_ptr<Widget> makeWidget(const QString& type, const QString& name);

    // Apply an operation and record it for undo. Clears the redo stack.
    QVariant applyOperation(std::unique_ptr<Operation> op);
    // Feusz: `op` applied as part of the last undoable step (keeping its
    // description), so that one undo reverts both; as applyOperation()
    // if there is no step, or in a batch
    QVariant applyOperationJoined(std::unique_ptr<Operation> op);

    // Veusz batchHistory(): the operations applied from beginBatch() until
    // endBatch() are recorded as one undoable step named `descr` (nothing
    // if none were applied); abortBatch() reverts them instead. Batches do
    // not nest. Listeners get aboutToChange() at beginBatch() and one
    // changed() (or changeAborted() if nothing changed) at its end.
    void beginBatch(const QString& descr);
    void endBatch();
    void abortBatch();

    // Group synchronous edits into one undo step. Only roll back a batch
    // we successfully opened, and leave an existing redo branch on failure.
    template<typename Edit>
    void applyBatch(const QString& descr, Edit edit) {
        beginBatch(descr);
        try {
            edit();
        } catch (...) {
            abortBatch();
            throw;
        }
        endBatch();
    }
    bool isBatching() const { return m_batch != nullptr; }

    // (Feusz, knowledge.md §3.1) Edits made one after another, recorded as one
    // undoable step (a command of the console). Unlike a batch each is told
    // to the listeners, batches may be among them, what was done before a
    // failure is kept, and other edits may come between: those made while no
    // Scope of the group is there are steps of their own, after which the
    // group goes on in a new step.
    class StepGroup {
    public:
        explicit StepGroup(QString descr);
        class Scope {
        public:
            Scope(Document& doc, const StepGroup& group)
                : m_doc(doc), m_before(std::exchange(doc.m_group, &group)) {}
            ~Scope() { m_doc.m_group = m_before; }
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            Document& m_doc;
            const StepGroup* m_before;
        };

    private:
        friend class Document;
        QString m_descr;
        quint64 m_id;
    };

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    QString undoDescription() const;
    QString redoDescription() const;
    // All the steps: those to undo (the oldest first) and those to redo
    // (the next first)
    QStringList undoDescriptions() const;
    QStringList redoDescriptions() const;
    // (whether an edit is being made in a StepGroup)
    bool inStepGroup() const { return m_group != nullptr; }
    // (these throw feusz::Error in a batch)
    void undo();
    void redo();
    void clearHistory();

    // Maximum number of operations kept for undo (0 = unlimited).
    int undoLimit() const { return m_undoLimit; }
    void setUndoLimit(int limit);
    // Maximum memory (bytes, roughly) of the datasets only the undo history
    // keeps; the oldest steps are forgotten beyond it, keeping the newest
    // (0 = unlimited; plan §8.2)
    qint64 undoMemoryLimit() const { return m_undoMemoryLimit; }
    void setUndoMemoryLimit(qint64 bytes);
    // The memory of the datasets only the history keeps (roughly)
    qint64 undoMemory() const;
    // Whether older steps were forgotten (by the limits) since the
    // history was last cleared
    bool historyTrimmed() const { return m_historyTrimmed; }

    // Incremented on every change (Veusz changeset).
    quint64 changeset() const { return m_changeset; }
    // What a dataset plugin made for all its outputs, so that it runs once
    // for them: kept, as the values of derived datasets are, until what
    // they depend on changes; null if there is nothing
    std::shared_ptr<const PluginValues> pluginValues(
        const std::shared_ptr<const PluginCall>& call) const;
    void keepPluginValues(const std::shared_ptr<const PluginCall>& call,
                          std::shared_ptr<const PluginValues> values) const;

    bool isModified() const { return m_savedOffset != 0; }

    // Veusz document compatibility level (Document.compatlevel). Level 0
    // reproduces old documents; new documents use maxCompatLevel(). It
    // changes the defaults of some settings (addSettingsCompatLevel).
    int compatLevel() const { return m_compatLevel; }
    // Veusz SetCompatLevel(): -1 selects the newest level. Throws
    // feusz::Error for unsupported levels. Not undoable.
    void setCompatLevel(int level);

    // Datasets by name, sorted (Veusz Document.data).
    // (Feusz) A calculation that asks for them depends on all of them:
    // see datasetsByName() and "what calculations use" below.
    const std::map<QString, DatasetEntry>& datasets() const {
        noteUse(kUsesAll);
        return m_data;
    }
    // (Feusz) The same, for a calculation that reads only the names and
    // kinds of the datasets there, not their values
    const std::map<QString, DatasetEntry>& datasetsByName() const {
        noteUse(kUsesNames);
        return m_data;
    }
    // (Feusz, dataset hierarchy H1) `name` may be any spelling of a
    // canonical name ("/grp/x" for "grp/x"; datapath::canonical()).
    std::shared_ptr<const Dataset> dataset(const QString& name) const;
    // The name the dataset `name` is kept under (`name` itself, or its
    // canonical form), or empty if there is no such dataset
    QString datasetKey(const QString& name) const;
    // Low-level replacement used by operations: set or (nullopt) remove.
    // Use OperationDatasetsSet & co. so that changes are undoable.
    // (the name by value: it may be the key of the entry that is removed)
    void replaceDatasetEntry(QString name, std::optional<DatasetEntry> entry);

    // Values of a dataset: the dataset itself, or for a derived dataset
    // (an expression, ...) its values, computed when first needed after a
    // change. nullptr if there is no such dataset.
    std::shared_ptr<const Dataset> evaluated(const QString& name) const;
    // Problems found when computing evaluated(name).
    QStringList evaluationLog(const QString& name) const;
    // The same as a message for the user, empty without problems.
    QString evaluationProblem(const QString& name) const;

    // (Feusz, dataset hierarchy H3) the key of the dataset reference
    // `ref` names in the data scope of the expressions this thread
    // evaluates (expressionDataScope(): the widget drawn): "/a/x" is
    // absolute, "x" and "../b/x" relative to it, which is strict (a name
    // not in it is not looked for higher up). Empty if none. At the top
    // level, as datasetKey().
    QString scopedKey(const QString& ref) const;
    std::shared_ptr<const Dataset> scopedDataset(const QString& ref) const;
    std::shared_ptr<const Dataset> scopedEvaluated(const QString& ref) const;
    QStringList scopedEvaluationLog(const QString& ref) const;
    // the names datasets have in that scope: theirs relative to it, for
    // those in it
    QStringList scopedNames() const;

    // (Feusz, plan §7.6) The parts beside the datasets, by name
    const Parts& parts() const {
        noteUse(kUsesNames);
        return m_parts;
    }
    // Part `name` (any spelling of its name), or nullptr
    const Part* part(const QString& name) const;
    const Variable* variable(const QString& name) const {
        const Part* p = part(name);
        return p ? std::get_if<Variable>(p) : nullptr;
    }
    const Function* function(const QString& name) const {
        const Part* p = part(name);
        return p ? std::get_if<Function>(p) : nullptr;
    }
    const Analysis* analysis(const QString& name) const {
        const Part* p = part(name);
        return p ? std::get_if<Analysis>(p) : nullptr;
    }
    // What operation `name` gives: an automatic one's calculated when first
    // needed after a change, a manual one's as it was when it last ran.
    // nullptr if there is no such operation.
    std::shared_ptr<const AnalysisResult> analysisResult(const QString& name) const;
    // Operation `name` calculated now, and what that used: Analysis::inputs.
    // It only reads the document, so it can run on another thread from a
    // snapshot.
    struct AnalysisRun {
        std::shared_ptr<const AnalysisResult> result;
        QVariantMap inputs;
    };
    AnalysisRun runAnalysis(const QString& name) const;
    // Whether operation `name` is manual and what it used has changed since
    // it ran, or it has not run, or it uses results out of date
    bool outOfDate(const QString& name) const;
    // The present digests of the `inputs` of an operation
    QVariantMap inputDigests(const Analysis& a, const QVariantMap& inputs) const;
    // Low-level replacement used by OperationPartsSet: set or (nullopt)
    // remove
    void replacePart(QString name, std::optional<Part> part);
    // Whether a dataset or a part has the name
    bool nameTaken(const QString& name) const;
    // The key of the part that reference `ref` names in the data scope of
    // this thread's expressions: one in it, else that of the name at the
    // top level. Empty if none.
    QString partKey(const QString& ref) const;
    // The names expressions in that scope can use for parts (not those of
    // operations, which have no value)
    QStringList partNames() const;
    // What a variable is worth, computed when first needed after a change;
    // nullptr if there is no such variable. (For itself while it is being
    // computed: a value that says so.)
    std::shared_ptr<const VariableValue> variableValue(const QString& name) const;
    // The same for an expression of a setting (SetToExpression): a variable's
    // name, which may be a text, or what gives what the setting `want`s.
    // Never nullptr.
    std::shared_ptr<const VariableValue> expressionValue(const QString& expr,
                                                         ExpressionWant want = {}) const;
    // Whether a part, or such an expression, is being computed (in this
    // thread, not a dataset it needs): it cannot read settings, which are
    // not among the inputs that are watched, and may follow it
    bool computingPart() const;
    // Why the values of dataset `name`, needed for a part, cannot be used:
    // it depends on the part, or could not be computed. Empty outside the
    // computation of a part (a dataset then has the values Veusz gives it)
    QString inputProblem(const QString& name) const;

    // The document's own settings and its style sheet as those of a new
    // document (for loading a file over this one)
    void resetSettings();

    // Custom definitions (Veusz Evaluate.def_imports, def_definitions,
    // def_colors, def_colormaps), in order: (name, value).
    using CustomKind = feusz::CustomKind;
    using CustomList = feusz::CustomList;
    const CustomList& customs(CustomKind kind) const {
        noteUse(customsUse(kind));
        return m_customs[int(kind)];
    }
    // Low-level replacement used by OperationCustomsSet.
    void replaceCustoms(CustomKind kind, CustomList list);

    // Whether the user trusts the document: expressions of untrusted
    // documents may only use an allow-list of names (plan §6).
    bool isTrusted() const { return m_trusted; }
    void setTrusted(bool trusted);

    // The file the document was loaded from or saved to, absolute (Veusz
    // Document.filename), or empty
    const QString& fileName() const { return m_fileName; }
    void setFileName(QString fileName) {
        m_fileName = std::move(fileName);
        clearEvaluations();
    }

    // Statements of a loaded file that Feusz does not model yet (dataset
    // expressions, file imports, plugins, definitions), kept verbatim so
    // that saving does not lose them. Temporary until those are modelled.
    const QStringList& preservedStatements() const { return m_preserved; }
    void setPreservedStatements(QStringList statements) { m_preserved = std::move(statements); }
    void setModified(bool modified);

signals:
    // (Feusz) an operation was recorded, as a step or (`joined`) in the last
    // one; steps were undone and redone
    void stepRecorded(const feusz::Operation& op, bool joined);
    void stepUndone();
    void stepRedone();
    // Emitted before the document is modified; always followed by
    // changed() or, if the modification failed, changeAborted().
    // Item models use this pair to bracket model resets.
    void aboutToChange();
    // Emitted after any change to the document.
    void changed();
    // Emitted when a modification announced by aboutToChange() failed
    // and left the document unchanged.
    void changeAborted();
    // Emitted when undo/redo availability or descriptions change.
    void historyChanged();
    // Emitted when setTrusted() changes whether the document is trusted
    // (Veusz sigSecuritySet).
    void trustChanged(bool trusted);

private:
    void markChanged();

    std::shared_ptr<const Spec> m_spec;
    std::unique_ptr<Widget> m_root;
    std::deque<std::unique_ptr<Operation>> m_undo;
    std::deque<std::unique_ptr<Operation>> m_redo;
    std::unique_ptr<OperationMultiple> m_batch;
    const StepGroup* m_group = nullptr;
    // an operation just applied put on the history, as a step or in that of
    // the group there is, and told
    // (`told`: what was asked for, of what `op` holds; null: `op`)
    void recordStep(std::unique_ptr<Operation> op, const Operation* told = nullptr);
    // Veusz kept only 10 operations; the default here is provisional
    // until memory-based limits are measured (docs/plan §5.1).
    int m_undoLimit = 1000;
    qint64 m_undoMemoryLimit = qint64(256) << 20;
    // Upper bound on bytes displaced since the last exact history scan.
    qint64 m_historyBytes = 0;
    bool m_historyTrimmed = false;
    void trimHistory();
    quint64 m_changeset = 0;
    class CompatLevelChange;
    void checkNotBatching() const;

    int m_compatLevel = 0;
    QStringList m_preserved;
    std::map<QString, DatasetEntry> m_data;
    Parts m_parts; // (no name is in both)
    CustomList m_customs[kCustomKinds];
    bool m_trusted = false;
    QString m_fileName;
    // (Feusz, plan §7.6) What calculations use. While the value of a
    // derived part is computed, what it asks the document for is noted: a
    // dataset or another part ("d/" and its name, whether it exists or
    // not: they share their names), the names
    // there are (kUsesNames), a list of definitions (customsUse()) or
    // everything (kUsesAll). A change forgets only the values that used
    // what changed, and those that used them (forgetUses()).
    using Uses = QSet<QString>;
    static const QString kUsesAll, kUsesNames;
    static QString customsUse(CustomKind kind) {
        return QStringLiteral("customs/%1").arg(int(kind));
    }
    static QString datasetUse(const QString& name) { return QStringLiteral("d/") + name; }
    // (collects the uses of one computation on this thread, and gives them
    // to the computation it is part of)
    class UsesFrame;
    void noteUse(const QString& use) const {
        if (t_frame)
            addUse(use);
    }
    void addUse(const QString& use) const;
    void addUses(const Uses& uses) const;
    void forgetUses(Uses changed) const;
    static thread_local UsesFrame* t_frame;

    // Values of derived datasets. They depend only on the datasets, the
    // custom definitions, trust (and, to be safe, the compatibility level
    // and file name): not on widgets, so that editing a widget does not
    // recompute every derived dataset.
    struct Evaluation {
        std::shared_ptr<const Dataset> values; // nullptr while computing
        QStringList log;
        Uses uses;
    };
    struct KeptPluginValues {
        std::shared_ptr<const PluginValues> values;
        Uses uses;
    };
    struct VariableEvaluation {
        std::shared_ptr<const VariableValue> value; // nullptr while computing
        Uses uses;
    };
    mutable std::map<QString, Evaluation> m_evaluations;
    struct AnalysisEvaluation {
        std::shared_ptr<const AnalysisResult> result; // nullptr while computing
        Uses uses;
    };
    struct Freshness {
        std::optional<bool> outOfDate; // nullopt while it is being found
        Uses uses;
    };
    mutable std::map<QString, VariableEvaluation> m_variableValues;
    mutable std::map<QString, AnalysisEvaluation> m_analysisResults; // (automatic ones)
    mutable std::map<QString, Freshness> m_freshness;
    std::shared_ptr<const VariableValue>
    computed(const QString& key, const std::function<VariableValue()>& compute) const;
    AnalysisRun calculate(const QString& key, const Analysis& a, Uses* uses) const;
    friend class OutOfDateWatch;
    mutable std::map<std::shared_ptr<const PluginCall>, KeptPluginValues> m_pluginValues;
    // (incremented as the evaluations are cleared: see adoptEvaluations())
    mutable quint64 m_evaluationEpoch = 0;
    const Document* m_snapshotOf = nullptr;
    void clearEvaluations() const {
        m_evaluations.clear();
        m_variableValues.clear();
        m_analysisResults.clear();
        m_freshness.clear();
        m_pluginValues.clear();
        ++m_evaluationEpoch;
    }
    // Signed steps from the saved state, independent of cache invalidation
    // and trimming the oldest undo entries. Empty when unreachable.
    std::optional<qint64> m_savedOffset = 0;
    void recordEdit(bool joined = false);
};

// (Feusz, plan §7.6) While it exists, notes which operations the work of
// this thread on `doc` uses: those of the numbers a page shows
class OutOfDateWatch {
public:
    explicit OutOfDateWatch(const Document& doc);
    ~OutOfDateWatch();
    OutOfDateWatch(const OutOfDateWatch&) = delete;
    OutOfDateWatch& operator=(const OutOfDateWatch&) = delete;
    // those out of date, sorted
    QStringList names() const;

private:
    const Document& m_doc;
    std::unique_ptr<Document::UsesFrame> m_frame;
};

// (Feusz) While it exists, collects the problems of the derived datasets
// evaluated() on this thread, computed then or before: those a drawing
// uses. Each message is kept once.
class EvaluationProblems {
public:
    EvaluationProblems();
    ~EvaluationProblems();
    EvaluationProblems(const EvaluationProblems&) = delete;
    // another problem, for the innermost of this thread
    static void add(const QString& message);
    EvaluationProblems& operator=(const EvaluationProblems&) = delete;
    const QStringList& messages() const { return m_messages; }

private:
    friend class Document;
    QStringList m_messages;
    EvaluationProblems* m_outer;
};

} // namespace feusz
