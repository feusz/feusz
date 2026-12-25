// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/document.h"

#include "core/analysis.h"
#include "core/binding.h"
#include "core/datapath.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pyrepr.h"

#include <QRegularExpression>
#include <QScopeGuard>
#include <algorithm>
#include <atomic>
#include <map>
#include <set>

namespace feusz {

const QString Document::kUsesAll = QStringLiteral("*");
const QString Document::kUsesNames = QStringLiteral("names");
thread_local Document::UsesFrame* Document::t_frame = nullptr;

class Document::UsesFrame {
public:
    // (`forPart`: of a variable, ..., not a dataset)
    explicit UsesFrame(const Document* doc, bool forPart = false)
        : m_doc(doc), m_outer(t_frame), m_forPart(forPart) {
        t_frame = this;
    }
    ~UsesFrame() {
        t_frame = m_outer;
        // (what a part of a computation used, the whole used)
        if (m_outer && m_outer->m_doc == m_doc)
            m_outer->uses.unite(uses);
    }
    UsesFrame(const UsesFrame&) = delete;
    UsesFrame& operator=(const UsesFrame&) = delete;

    Uses uses;

private:
    friend class Document;
    const Document* m_doc;
    UsesFrame* m_outer;
    bool m_forPart;
};

void Document::addUse(const QString& use) const {
    if (t_frame && t_frame->m_doc == this)
        t_frame->uses.insert(use);
}

void Document::addUses(const Uses& uses) const {
    if (t_frame && t_frame->m_doc == this)
        t_frame->uses.unite(uses);
}

void Document::forgetUses(Uses changed) const {
    ++m_evaluationEpoch;
    changed.insert(kUsesAll);
    // (the uses of a value include those of the values it used, but not in
    // a circle, where one was not known yet: so those forgotten count too)
    bool more = true;
    const auto forgetIn = [&](auto& kept) {
        for (auto it = kept.begin(); it != kept.end();) {
            if (!it->second.uses.intersects(changed)) {
                ++it;
                continue;
            }
            more = true;
            changed.insert(datasetUse(it->first));
            it = kept.erase(it);
        }
    };
    while (more) {
        more = false;
        forgetIn(m_evaluations);
        forgetIn(m_variableValues);
        forgetIn(m_analysisResults);
    }
    std::erase_if(m_freshness, [&](const auto& e) { return e.second.uses.intersects(changed); });
    std::erase_if(m_pluginValues, [&](const auto& e) { return e.second.uses.intersects(changed); });
}

Document::Document(std::shared_ptr<const Spec> spec, QObject* parent)
    : QObject(parent), m_spec(std::move(spec)) {
    const WidgetTypeSpec* rootType = m_spec->widgetType(QStringLiteral("document"));
    m_root = std::make_unique<Widget>(rootType, QStringLiteral("/"), nullptr, this,
                                      &m_spec->rootSettings());
}

Document::~Document() {
    // Operations may own detached widgets; destroy history before the tree.
    m_undo.clear();
    m_redo.clear();
}

ResolvedNode Document::resolve(const Widget* from, const QString& path) const {
    ResolvedNode node;
    node.widget = (path.startsWith(QLatin1Char('/')) || !from)
                      ? m_root.get()
                      : const_cast<Widget*>(from);

    const QStringList parts = path.split(QLatin1Char('/'));
    for (const QString& p : parts) {
        if (p.isEmpty() || p == QLatin1String("."))
            continue;
        if (p == QLatin1String("..")) {
            if (!node.widget || !node.widget->parent())
                throw Error(QStringLiteral("Base graph has no parent"));
            node.widget = node.widget->parent();
            continue;
        }
        if (node.widget) {
            // Veusz looks up settings before child widgets.
            if (SettingNode* s = node.widget->settings().child(p)) {
                node.widget = nullptr;
                if (s->isGroup())
                    node.group = static_cast<SettingsGroup*>(s);
                else
                    node.setting = static_cast<Setting*>(s);
            } else if (Widget* w = node.widget->child(p)) {
                node.widget = w;
            } else {
                throw Error(QStringLiteral("Widget has no child %1").arg(p));
            }
        } else if (node.group) {
            SettingNode* s = node.group->child(p);
            if (!s)
                throw Error(QStringLiteral("Settings has no child %1").arg(p));
            if (s->isGroup()) {
                node.group = static_cast<SettingsGroup*>(s);
            } else {
                node.group = nullptr;
                node.setting = static_cast<Setting*>(s);
            }
        } else {
            throw Error(QStringLiteral("Item has no children"));
        }
    }
    return node;
}

Widget* Document::resolveWidget(const Widget* from, const QString& path) const {
    ResolvedNode n = resolve(from, path);
    if (!n.widget)
        throw Error(QStringLiteral("Not path to widget"));
    return n.widget;
}

Setting* Document::resolveSetting(const Widget* from, const QString& path) const {
    ResolvedNode n = resolve(from, path);
    if (!n.setting)
        throw Error(QStringLiteral("Not path to setting"));
    return n.setting;
}

Widget* Document::findWidget(const QString& absPath) const noexcept {
    Widget* w = m_root.get();
    for (const QString& p : absPath.split(QLatin1Char('/'), Qt::SkipEmptyParts))
        if (!(w = w->child(p)))
            return nullptr;
    return w;
}

Setting* Document::findSetting(const QString& absPath) const noexcept {
    const Widget* w = m_root.get();
    const SettingsGroup* g = nullptr;
    const QStringList parts = absPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const QString& p = parts[i];
        const bool last = (i + 1 == parts.size());
        SettingNode* n = g ? g->child(p) : w->settings().child(p);
        if (n) {
            if (!n->isGroup())
                return last ? static_cast<Setting*>(n) : nullptr;
            g = static_cast<SettingsGroup*>(n);
            continue;
        }
        if (g)
            return nullptr;
        w = w->child(p);
        if (!w)
            return nullptr;
    }
    return nullptr;
}

namespace {

// the settings' states of `from` onto `to`, of the same spec
void copySettings(const SettingsGroup& from, SettingsGroup& to) {
    std::vector<const Setting*> source;
    from.forEachSetting([&](const Setting* s) { source.push_back(s); });
    size_t i = 0;
    to.forEachSetting([&](Setting* s) {
        if (i < source.size())
            s->restoreState(source[i]->state());
        ++i;
    });
}

void copyTree(const Widget& from, Widget& to, Document* doc) {
    copySettings(from.settings(), to.settings());
    for (const auto& c : from.children()) {
        auto w = std::make_unique<Widget>(&c->type(), c->name(), nullptr, doc);
        copyTree(*c, *w, doc);
        to.insertChild(std::move(w));
    }
}

} // namespace

void Document::resetSettings() {
    // (some have a value from the start, not their default)
    const Widget fresh(&m_root->type(), m_root->name(), nullptr, this, &m_spec->rootSettings());
    copySettings(fresh.settings(), m_root->settings());
    clearEvaluations();
}

std::unique_ptr<Document> Document::snapshot() const {
    auto out = std::make_unique<Document>(m_spec);
    out->m_compatLevel = m_compatLevel;
    out->m_preserved = m_preserved;
    out->m_data = m_data;
    out->m_parts = m_parts;
    for (int i = 0; i < kCustomKinds; ++i)
        out->m_customs[i] = m_customs[i];
    out->m_trusted = m_trusted;
    out->m_fileName = m_fileName;
    out->m_changeset = m_changeset;
    for (const auto& [name, e] : m_evaluations)
        if (e.values) // (not those being computed)
            out->m_evaluations.emplace(name, e);
    for (const auto& [name, e] : m_variableValues)
        if (e.value)
            out->m_variableValues.emplace(name, e);
    for (const auto& [name, e] : m_analysisResults)
        if (e.result)
            out->m_analysisResults.emplace(name, e);
    for (const auto& [name, e] : m_freshness)
        if (e.outOfDate)
            out->m_freshness.emplace(name, e);
    out->m_pluginValues = m_pluginValues;
    copyTree(*m_root, *out->m_root, out.get());
    out->m_savedOffset = m_savedOffset;
    out->m_evaluationEpoch = m_evaluationEpoch;
    out->m_snapshotOf = this;
    return out;
}

void Document::adoptEvaluations(const Document& copy) {
    if (copy.m_snapshotOf != this || copy.m_evaluationEpoch != m_evaluationEpoch)
        return;
    for (const auto& [name, e] : copy.m_evaluations)
        if (e.values)
            m_evaluations.emplace(name, e); // (not replacing any)
    for (const auto& [name, e] : copy.m_variableValues)
        if (e.value)
            m_variableValues.emplace(name, e);
    for (const auto& [name, e] : copy.m_analysisResults)
        if (e.result)
            m_analysisResults.emplace(name, e);
    for (const auto& [name, e] : copy.m_freshness)
        if (e.outOfDate)
            m_freshness.emplace(name, e);
    m_pluginValues.insert(copy.m_pluginValues.begin(), copy.m_pluginValues.end());
}

std::shared_ptr<const PluginValues> Document::pluginValues(
    const std::shared_ptr<const PluginCall>& call) const {
    const auto it = m_pluginValues.find(call);
    if (it == m_pluginValues.end())
        return nullptr;
    addUses(it->second.uses);
    return it->second.values;
}

void Document::keepPluginValues(const std::shared_ptr<const PluginCall>& call,
                                std::shared_ptr<const PluginValues> values) const {
    // (made in the computation of one of its outputs)
    m_pluginValues[call] = {std::move(values), t_frame && t_frame->m_doc == this ? t_frame->uses
                                                                                 : Uses{kUsesAll}};
}

std::unique_ptr<Widget> Document::makeWidget(const QString& type, const QString& name) {
    const WidgetTypeSpec* t = m_spec->widgetType(type);
    if (!t || type == QLatin1String("document"))
        throw Error(QStringLiteral("Unknown widget type '%1'").arg(type));
    auto w = std::make_unique<Widget>(t, name, nullptr, this);
    // Veusz Axis.__init__() and Axis3D.__init__(): an axis named after a
    // direction points that way
    static const QStringList axes = {QStringLiteral("axis"), QStringLiteral("axis-broken"),
                                     QStringLiteral("axis-function")};
    QString direction;
    if (axes.contains(type) && name == QLatin1String("x"))
        direction = QStringLiteral("horizontal");
    else if (axes.contains(type) && name == QLatin1String("y"))
        direction = QStringLiteral("vertical");
    else if (type == QLatin1String("axis3d") &&
             (name == QLatin1String("x") || name == QLatin1String("y") || name == QLatin1String("z")))
        direction = name;
    if (!direction.isEmpty())
        if (Setting* s = w->settings().findSetting(QStringLiteral("direction"));
            s && s->value().toString() != direction)
            s->setValue(direction);
    return w;
}

namespace {

// (Feusz, colour design §2) the bindings' targets brought up to date in
// the same undo step as the change
std::unique_ptr<Operation> withBindings(Document& doc, std::unique_ptr<Operation> op) {
    std::unique_ptr<Operation> synced;
    try {
        synced = binding::sync(doc);
    } catch (const Error&) {
    }
    if (!synced)
        return op;
    auto joined = std::make_unique<OperationMultiple>(op->description());
    joined->addApplied(std::move(op));
    joined->addApplied(std::move(synced));
    return joined;
}

} // namespace

QVariant Document::applyOperation(std::unique_ptr<Operation> op) {
    // (in a batch, listeners hear of the change once, at its end)
    if (m_batch) {
        QVariant result = op->apply(*this); // throws -> nothing recorded
        m_batch->addApplied(std::move(op));
        ++m_changeset;
        return result;
    }
    emit aboutToChange();
    QVariant result;
    try {
        result = op->apply(*this); // throws -> nothing recorded
    } catch (...) {
        emit changeAborted();
        throw;
    }
    const Operation* told = op.get();
    recordStep(withBindings(*this, std::move(op)), told);
    return result;
}

Document::StepGroup::StepGroup(QString descr) : m_descr(std::move(descr)) {
    static std::atomic<quint64> last{0};
    m_id = ++last;
}

void Document::recordStep(std::unique_ptr<Operation> op, const Operation* told) {
    bool joined = false;
    if (!told)
        told = op.get();
    if (m_group) {
        auto* step = m_undo.empty() ? nullptr : dynamic_cast<OperationMultiple*>(m_undo.back().get());
        joined = step && step->group() == m_group->m_id;
        if (joined) {
            step->addApplied(std::move(op));
        } else {
            auto first = std::make_unique<OperationMultiple>(m_group->m_descr, m_group->m_id);
            first->addApplied(std::move(op));
            op = std::move(first);
        }
    }
    if (!joined)
        m_undo.push_back(std::move(op));
    m_redo.clear();
    // (before the history may forget it)
    emit stepRecorded(*told, joined);
    trimHistory();
    recordEdit(joined);
    emit historyChanged();
}

QVariant Document::applyOperationJoined(std::unique_ptr<Operation> op) {
    if (m_batch || m_group || m_undo.empty())
        return applyOperation(std::move(op));
    emit aboutToChange();
    QVariant result;
    try {
        result = op->apply(*this); // throws -> nothing recorded
    } catch (...) {
        emit changeAborted();
        throw;
    }
    std::unique_ptr<Operation> last = std::move(m_undo.back());
    m_undo.pop_back();
    auto joined = std::make_unique<OperationMultiple>(last->description());
    joined->addApplied(std::move(last));
    const Operation* told = op.get();
    joined->addApplied(withBindings(*this, std::move(op)));
    m_undo.push_back(std::move(joined));
    m_redo.clear();
    emit stepRecorded(*told, true);
    trimHistory();
    recordEdit(true);
    emit historyChanged();
    return result;
}

void Document::beginBatch(const QString& descr) {
    if (m_batch)
        throw Error(QStringLiteral("Operations are already being batched"));
    emit aboutToChange();
    m_batch = std::make_unique<OperationMultiple>(descr);
}

void Document::endBatch() {
    if (!m_batch)
        return;
    std::unique_ptr<OperationMultiple> batch = std::move(m_batch);
    if (batch->isEmpty()) {
        emit changeAborted();
        return;
    }
    try {
        if (auto synced = binding::sync(*this))
            batch->addApplied(std::move(synced));
    } catch (const Error&) {
    }
    recordStep(std::move(batch));
}

void Document::abortBatch() {
    if (!m_batch)
        return;
    std::unique_ptr<OperationMultiple> batch = std::move(m_batch);
    if (batch->isEmpty()) {
        emit changeAborted();
        return;
    }
    batch->revert(*this);
    markChanged();
}

QString Document::undoDescription() const {
    return m_undo.empty() ? QString() : m_undo.back()->description();
}

QStringList Document::undoDescriptions() const {
    QStringList out;
    for (const auto& op : m_undo)
        out << op->description();
    return out;
}

QStringList Document::redoDescriptions() const {
    QStringList out;
    for (auto it = m_redo.rbegin(); it != m_redo.rend(); ++it)
        out << (*it)->description();
    return out;
}

QString Document::redoDescription() const {
    return m_redo.empty() ? QString() : m_redo.back()->description();
}

void Document::checkNotBatching() const {
    if (m_batch)
        throw Error(QStringLiteral("The history cannot be changed while operations are batched"));
}

void Document::undo() {
    checkNotBatching();
    if (m_undo.empty())
        return;
    emit aboutToChange();
    std::unique_ptr<Operation> op = std::move(m_undo.back());
    m_undo.pop_back();
    op->revert(*this);
    m_redo.push_back(std::move(op));
    if (m_savedOffset)
        --*m_savedOffset;
    markChanged();
    emit stepUndone();
    emit historyChanged();
}

void Document::redo() {
    checkNotBatching();
    if (m_redo.empty())
        return;
    emit aboutToChange();
    std::unique_ptr<Operation> op = std::move(m_redo.back());
    m_redo.pop_back();
    try {
        op->apply(*this);
    } catch (...) {
        m_redo.push_back(std::move(op));
        emit changeAborted();
        throw;
    }
    m_undo.push_back(std::move(op));
    if (m_savedOffset)
        ++*m_savedOffset;
    markChanged();
    emit stepRedone();
    emit historyChanged();
}

void Document::clearHistory() {
    checkNotBatching();
    if (isModified())
        m_savedOffset.reset();
    m_undo.clear();
    m_redo.clear();
    m_historyBytes = 0;
    m_historyTrimmed = false;
    emit historyChanged();
}

void Document::setUndoLimit(int limit) {
    m_undoLimit = limit < 0 ? 0 : limit;
    trimHistory();
    emit historyChanged();
}

void Document::setUndoMemoryLimit(qint64 bytes) {
    m_undoMemoryLimit = bytes < 0 ? 0 : bytes;
    trimHistory();
    emit historyChanged();
}

namespace {

// the memory of a dataset's values, roughly (derived datasets keep none)
qint64 datasetMemory(const Dataset* ds) {
    if (!ds || dynamic_cast<const DerivedDataset*>(ds))
        return 0;
    if (const auto* d = dynamic_cast<const Dataset1D*>(ds)) {
        qint64 columns = 1;
        for (const auto* c : {&d->serr(), &d->nerr(), &d->perr()})
            if (*c)
                ++columns;
        return qint64(d->size()) * columns * qint64(sizeof(double));
    }
    if (const auto* t = dynamic_cast<const DatasetText*>(ds)) {
        qint64 bytes = 0;
        for (const QString& s : t->data())
            bytes += qint64(sizeof(QString)) + s.size() * qint64(sizeof(QChar));
        return bytes;
    }
    return qint64(ds->size()) * qint64(sizeof(double));
}

} // namespace

qint64 Document::undoMemory() const {
    std::set<const Dataset*> current, seen;
    for (const auto& kv : m_data)
        current.insert(kv.second.dataset.get());
    qint64 total = 0;
    std::vector<const Dataset*> held;
    for (const auto* stack : {&m_undo, &m_redo})
        for (const auto& op : *stack)
            op->heldDatasets(held);
    for (const Dataset* ds : held)
        if (!current.count(ds) && seen.insert(ds).second)
            total += datasetMemory(ds);
    return total;
}

void Document::trimHistory() {
    if (m_undoLimit > 0)
        while (static_cast<int>(m_undo.size()) > m_undoLimit) {
            m_undo.pop_front();
            m_historyTrimmed = true;
        }
    if (m_undoMemoryLimit <= 0 || m_historyBytes <= m_undoMemoryLimit)
        return;
    // the datasets only the history keeps, and how many steps keep each
    std::set<const Dataset*> current;
    for (const auto& kv : m_data)
        current.insert(kv.second.dataset.get());
    std::map<const Dataset*, int> users;
    std::vector<std::vector<const Dataset*>> perStep;
    qint64 total = 0;
    const auto heldBy = [&](const Operation& op) {
        std::vector<const Dataset*> held;
        op.heldDatasets(held);
        std::sort(held.begin(), held.end());
        held.erase(std::unique(held.begin(), held.end()), held.end());
        std::erase_if(held, [&](const Dataset* d) { return !d || current.count(d); });
        return held;
    };
    for (const auto& op : m_redo)
        for (const Dataset* d : heldBy(*op))
            if (users[d]++ == 0)
                total += datasetMemory(d);
    for (const auto& op : m_undo) {
        perStep.push_back(heldBy(*op));
        for (const Dataset* d : perStep.back())
            if (users[d]++ == 0)
                total += datasetMemory(d);
    }
    // the oldest steps go first; the newest stays
    size_t drop = 0;
    while (total > m_undoMemoryLimit && m_undo.size() - drop > 1) {
        for (const Dataset* d : perStep[drop])
            if (--users[d] == 0)
                total -= datasetMemory(d);
        ++drop;
    }
    for (size_t i = 0; i < drop; ++i)
        m_undo.pop_front();
    m_historyBytes = total;
    if (drop > 0)
        m_historyTrimmed = true;
}

std::shared_ptr<const Dataset> Document::dataset(const QString& name) const {
    auto it = m_data.find(name);
    noteUse(datasetUse(name));
    if (it == m_data.end()) {
        const QString key = datapath::canonical(name);
        if (key == name)
            return nullptr;
        noteUse(datasetUse(key));
        it = m_data.find(key);
    }
    return it == m_data.end() ? nullptr : it->second.dataset;
}

QString Document::datasetKey(const QString& name) const {
    noteUse(datasetUse(name));
    if (m_data.count(name))
        return name;
    const QString key = datapath::canonical(name);
    if (key == name)
        return {};
    noteUse(datasetUse(key));
    return m_data.count(key) ? key : QString();
}

void Document::replaceDatasetEntry(const QString& name, std::optional<DatasetEntry> entry) {
    // Only displaced values can newly become history-only. Overcounting
    // shared values is safe: trimHistory verifies the exact cost before eviction.
    const auto old = dataset(name);
    if (old && (!entry || old != entry->dataset))
        m_historyBytes += datasetMemory(old.get());
    const auto it = m_data.find(name);
    const auto was = it == m_data.end() ? nullptr : it->second.dataset;
    const auto now = entry ? entry->dataset : nullptr;
    if (entry)
        m_data[name] = std::move(*entry);
    else
        m_data.erase(name);
    if (was && was == now)
        return; // (its tags or link)
    Uses changed{datasetUse(name)};
    if (!was || !now || was->dimensions() != now->dimensions() ||
        was->dataType() != now->dataType() || was->veuszClass() != now->veuszClass())
        changed.insert(kUsesNames);
    m_evaluations.erase(name);
    forgetUses(std::move(changed));
}

namespace {

thread_local EvaluationProblems* g_problems = nullptr;

QString problemMessage(const QString& name, const QStringList& log) {
    return QStringLiteral("Dataset '%1': %2")
        .arg(name, log.join(QStringLiteral("; ")).replace(QLatin1Char('\n'), QLatin1Char(' ')));
}

} // namespace

EvaluationProblems::EvaluationProblems() : m_outer(g_problems) { g_problems = this; }

EvaluationProblems::~EvaluationProblems() { g_problems = m_outer; }

void EvaluationProblems::add(const QString& message) {
    if (g_problems && !g_problems->m_messages.contains(message))
        g_problems->m_messages << message;
}

std::shared_ptr<const Dataset> Document::evaluated(const QString& spelt) const {
    const auto report = [](const QString& name, const QStringList& log) {
        if (!g_problems || log.isEmpty())
            return;
        if (const QString m = problemMessage(name, log); !g_problems->m_messages.contains(m))
            g_problems->m_messages << m;
    };
    // (the evaluations are kept by the canonical name)
    const QString key = datasetKey(spelt);
    const QString& name = key.isEmpty() ? spelt : key;
    std::shared_ptr<const Dataset> ds = dataset(name);
    const auto* derived = dynamic_cast<const DerivedDataset*>(ds.get());
    if (!derived)
        return ds;
    if (auto it = m_evaluations.find(name); it != m_evaluations.end()) {
        if (it->second.values) {
            addUses(it->second.uses);
            report(name, it->second.log);
            return it->second.values;
        }
        // a dataset that depends on itself (Veusz returns its values so
        // far, which are empty)
        if (!it->second.log.contains(QLatin1String("circular")))
            it->second.log << QStringLiteral("circular");
        return Dataset1D::raw({}, {}, {}, {});
    }
    m_evaluations[name] = {};
    // (not left as being computed, if computing throws)
    auto forget = qScopeGuard([&] { m_evaluations.erase(name); });
    QStringList log;
    // ((Feusz, dataset hierarchy H3) its names at the top level, as in
    // Veusz, whichever widget needs it)
    const DataScopeGuard top{QString()};
    std::shared_ptr<const Dataset> values;
    Uses uses;
    {
        UsesFrame frame(this);
        values = derived->compute(*this, log);
        uses = frame.uses;
    }
    forget.dismiss();
    Evaluation& e = m_evaluations[name];
    if (e.log.contains(QLatin1String("circular"))) {
        log.prepend(QStringLiteral("Dataset '%1' depends on itself").arg(name));
    }
    e.values = values;
    e.log = log;
    e.uses = std::move(uses);
    report(name, log);
    return values;
}

QStringList Document::evaluationLog(const QString& name) const {
    evaluated(name);
    const QString key = datasetKey(name);
    auto it = m_evaluations.find(key.isEmpty() ? name : key);
    return it == m_evaluations.end() ? QStringList{} : it->second.log;
}

QString Document::evaluationProblem(const QString& name) const {
    const QStringList log = evaluationLog(name);
    return log.isEmpty() ? QString() : problemMessage(name, log);
}

QString Document::scopedKey(const QString& ref) const {
    const QString scope = expressionDataScope();
    if (scope.isEmpty()) {
        if (QString key = datasetKey(ref); !key.isEmpty())
            return key;
    }
    const std::optional<QString> path = datapath::resolve(ref, scope);
    return path ? datasetKey(*path) : QString();
}

std::shared_ptr<const Dataset> Document::scopedDataset(const QString& ref) const {
    const QString key = scopedKey(ref);
    return key.isEmpty() ? nullptr : dataset(key);
}

std::shared_ptr<const Dataset> Document::scopedEvaluated(const QString& ref) const {
    const QString key = scopedKey(ref);
    return key.isEmpty() ? nullptr : evaluated(key);
}

QStringList Document::scopedEvaluationLog(const QString& ref) const {
    const QString key = scopedKey(ref);
    return key.isEmpty() ? QStringList{} : evaluationLog(key);
}

QStringList Document::scopedNames() const {
    const QString scope = expressionDataScope();
    noteUse(kUsesNames);
    QStringList out;
    for (const auto& kv : m_data)
        if (datapath::isWithin(kv.first, scope))
            out << datapath::reference(kv.first, scope);
    return out;
}

const Part* Document::part(const QString& name) const {
    noteUse(datasetUse(name));
    auto it = m_parts.find(name);
    if (it == m_parts.end()) {
        const QString key = datapath::canonical(name);
        if (key == name)
            return nullptr;
        noteUse(datasetUse(key));
        it = m_parts.find(key);
    }
    return it == m_parts.end() ? nullptr : &it->second;
}

void Document::replacePart(const QString& name, std::optional<Part> part) {
    const auto it = m_parts.find(name);
    if (it == m_parts.end() ? !part : part && it->second == *part)
        return;
    Uses changed{datasetUse(name)};
    if (it == m_parts.end() || !part || it->second.index() != part->index())
        changed.insert(kUsesNames);
    if (part)
        m_parts.insert_or_assign(name, std::move(*part));
    else
        m_parts.erase(it);
    m_variableValues.erase(name);
    forgetUses(std::move(changed));
}

bool Document::nameTaken(const QString& name) const {
    return !datasetKey(name).isEmpty() || part(name);
}

QString Document::partKey(const QString& ref) const {
    if (m_parts.empty())
        return {};
    const QString scope = expressionDataScope();
    const auto known = [&](const QString& key) { return !key.isEmpty() && part(key); };
    if (!scope.isEmpty())
        if (const auto path = datapath::resolve(ref, scope); path && known(*path))
            return *path;
    const QString key = datapath::canonical(ref);
    return known(key) ? key : QString();
}

QStringList Document::partNames() const {
    noteUse(kUsesNames);
    QStringList out;
    const QString scope = expressionDataScope();
    for (const auto& kv : m_parts) {
        if (std::holds_alternative<Analysis>(kv.second))
            continue; // (a folder of what it makes)
        if (!scope.isEmpty() && datapath::isWithin(kv.first, scope))
            out << datapath::reference(kv.first, scope);
        out << kv.first;
    }
    return out;
}

namespace {

// The value of a variable that an operation gives
VariableValue outputValue(const Document& doc, const QString& key, const Variable& v) {
    const auto result = doc.analysisResult(v.from);
    VariableValue out;
    if (!result) {
        out.log << QStringLiteral("there is no operation '%1'").arg(v.from);
    } else if (const auto it = result->variables.find(key.mid(v.from.size() + 1));
               result->ok && it != result->variables.end()) {
        out = it->second;
    } else {
        out.log << (result->ok ? QStringLiteral("operation '%1' did not give it").arg(v.from)
                               : result->problem());
    }
    return out;
}

} // namespace

Document::AnalysisRun Document::calculate(const QString& key, const Analysis& a,
                                          Uses* uses) const {
    // (its names at the top level, whichever widget needs it)
    const DataScopeGuard top{QString()};
    auto result = std::make_shared<AnalysisResult>();
    UsesFrame frame(this, true);
    addUse(datasetUse(key));
    try {
        const auto kind = analysisKind(a.kind);
        if (!kind)
            throw Error(analysisKindProblem(a.kind));
        *result = kind->run(*this, a.settings);
    } catch (const Error& e) {
        result->ok = false;
        result->variables.clear();
        result->datasets.clear();
        result->log << e.message();
    }
    if (!result->ok && result->log.isEmpty())
        result->log << QStringLiteral("it gave nothing");
    if (uses)
        *uses = frame.uses;
    return {result, {}};
}

std::shared_ptr<const AnalysisResult> Document::analysisResult(const QString& name) const {
    const Analysis* a = analysis(name);
    if (!a)
        return nullptr;
    const auto failed = [](const QString& why) {
        auto r = std::make_shared<AnalysisResult>();
        r->log << why;
        return r;
    };
    const QString key = m_parts.count(name) ? name : datapath::canonical(name);
    if (a->manual)
        return a->results ? a->results
                          : failed(QStringLiteral("operation '%1' has not been calculated yet").arg(key));
    if (auto it = m_analysisResults.find(key); it != m_analysisResults.end()) {
        if (!it->second.result)
            return failed(QStringLiteral("it depends on itself"));
        addUses(it->second.uses);
        return it->second.result;
    }
    m_analysisResults[key] = {};
    auto forget = qScopeGuard([&] { m_analysisResults.erase(key); });
    Uses uses;
    const auto result = calculate(key, *a, &uses).result;
    // (its own outputs are not among what it can use)
    forget.dismiss();
    m_analysisResults[key] = {result, std::move(uses)};
    return result;
}

Document::AnalysisRun Document::runAnalysis(const QString& name) const {
    const Analysis* a = analysis(name);
    if (!a)
        throw Error(QStringLiteral("There is no operation '%1'").arg(name));
    const QString key = datapath::canonical(name);
    Uses uses;
    AnalysisRun run = calculate(key, *a, &uses);
    QVariantMap inputs{{kSettingsInput, QString()}};
    for (const QString& use : std::as_const(uses)) {
        if (use == kUsesNames || use == datasetUse(key))
            continue;
        if (const QString used = use.mid(2);
            use.startsWith(QLatin1String("d/")) && (!nameTaken(used) || madeBy(*this, used) == key))
            continue; // (a name looked for and not there; a parameter of its own)
        inputs[use] = QString();
    }
    run.inputs = inputDigests(*a, inputs);
    return run;
}

QVariantMap Document::inputDigests(const Analysis& a, const QVariantMap& inputs) const {
    const auto ofDataset = [this](const QString& name) {
        const auto values = evaluated(name);
        return values ? contentDigest(*values) : QString();
    };
    QVariantMap out;
    for (auto it = inputs.begin(); it != inputs.end(); ++it) {
        const QString& use = it.key();
        QString digest;
        if (use == kSettingsInput) {
            digest = settingsDigest(a);
        } else if (use == kUsesAll) {
            for (const auto& [name, entry] : m_data)
                digest += name + ofDataset(name);
            digest = contentDigest(digest.toUtf8());
        } else if (use.startsWith(QLatin1String("customs/"))) {
            QString text;
            const int kind = use.mid(8).toInt();
            if (kind >= 0 && kind < kCustomKinds)
                for (const auto& [name, value] : m_customs[kind])
                    text += name + QLatin1Char('\n') + pyRepr(value) + QLatin1Char('\n');
            digest = contentDigest(text.toUtf8());
        } else {
            const QString name = use.mid(2);
            const Part* p = part(name);
            if (const auto* v = p ? std::get_if<Variable>(p) : nullptr) {
                const auto value = variableValue(name);
                digest = contentDigest(QStringLiteral("%1 %2 %3")
                                           .arg(pyRepr(value->number), pyRepr(value->error), value->text)
                                           .toUtf8());
            } else if (p && std::holds_alternative<Function>(*p)) {
                digest = contentDigest(partSaveText(QStringLiteral("f"), *p).toUtf8());
            } else if (!p) {
                digest = ofDataset(name);
            } // (an operation: what it gave is used by its own names)
        }
        out[use] = digest;
    }
    return out;
}

bool Document::outOfDate(const QString& name) const {
    const Analysis* a = analysis(name);
    if (!a)
        return false;
    const QString key = datapath::canonical(name);
    if (const auto it = m_freshness.find(key); it != m_freshness.end()) {
        addUses(it->second.uses);
        return it->second.outOfDate.value_or(false);
    }
    m_freshness[key] = {};
    auto forget = qScopeGuard([&] { m_freshness.erase(key); });
    bool old = false;
    Uses uses;
    {
        const DataScopeGuard top{QString()};
        UsesFrame frame(this);
        addUse(datasetUse(key));
        if (a->manual) {
            old = !a->results || inputDigests(*a, a->inputs) != a->inputs;
        } else {
            analysisResult(key);
        }
        // those it was calculated from
        const Uses used = frame.uses;
        for (const QString& use : used)
            if (const QString other = use.mid(2); !old && use.startsWith(QLatin1String("d/")) &&
                                                  other != key && m_parts.count(other) &&
                                                  analysis(other))
                old = outOfDate(other);
        uses = frame.uses;
    }
    forget.dismiss();
    m_freshness[key] = {old, std::move(uses)};
    return old;
}

OutOfDateWatch::OutOfDateWatch(const Document& doc)
    : m_doc(doc), m_frame(std::make_unique<Document::UsesFrame>(&doc)) {}

OutOfDateWatch::~OutOfDateWatch() = default;

QStringList OutOfDateWatch::names() const {
    QStringList out;
    const Document::Uses uses = m_frame->uses;
    for (const QString& use : uses)
        if (const QString name = use.mid(2);
            use.startsWith(QLatin1String("d/")) && m_doc.m_parts.count(name) &&
            m_doc.analysis(name) && m_doc.outOfDate(name))
            out << name;
    out.sort();
    return out;
}

std::shared_ptr<const VariableValue> Document::variableValue(const QString& name) const {
    const Variable* v = variable(name);
    if (!v)
        return nullptr;
    const QString key = m_parts.count(name) ? name : datapath::canonical(name);
    return computed(key, [&] {
        return v->from.isEmpty() ? computeVariable(*this, *v) : outputValue(*this, key, *v);
    });
}

std::shared_ptr<const VariableValue> Document::expressionValue(const QString& expr,
                                                               ExpressionWant want) const {
    // (kept beside the variables: no name begins with a "=")
    const auto prefix = want == ExpressionWant::Number ? QLatin1String("=")
                        : want == ExpressionWant::Text ? QLatin1String("=text:")
                                                       : QLatin1String("=list:");
    return computed(prefix + expr, [&] {
        static const QRegularExpression name(
            QStringLiteral(R"(^(?:`([^`]+)`|([A-Za-z_][\w.]*))$)"));
        if (const auto m = name.match(expr); m.hasMatch()) {
            const QString key =
                partKey(m.captured(1).isEmpty()
                            ? m.captured(2).replace(QLatin1Char('.'), datapath::kSeparator)
                            : m.captured(1));
            if (const auto v = key.isEmpty() ? nullptr : variableValue(key)) {
                VariableValue out = *v;
                if (out.ok && out.text.isEmpty() && want != ExpressionWant::Number &&
                    variable(key)->kind != Variable::Kind::Text)
                    out.text = uiFloatToString(out.number);
                out.items = {out.text};
                return out;
            }
        }
        if (want != ExpressionWant::Number) {
            VariableValue out;
            ExpressionEvaluator* evaluator = expressionEvaluator();
            try {
                if (!evaluator)
                    throw Error(QStringLiteral("this build of Feusz has no Python to evaluate '%1'")
                                    .arg(expr));
                out.items = evaluator->evaluateTexts(*this, expr, true);
                if (want == ExpressionWant::Text && out.items.size() != 1)
                    throw Error(QStringLiteral("'%1' gives %2 values, not one")
                                    .arg(expr)
                                    .arg(out.items.size()));
                out.text = out.items.value(0);
                out.ok = true;
            } catch (const Error& e) {
                out.log << e.message();
            }
            return out;
        }
        Variable v;
        v.value = expr;
        return computeVariable(*this, v);
    });
}

std::shared_ptr<const VariableValue>
Document::computed(const QString& key, const std::function<VariableValue()>& compute) const {
    if (auto it = m_variableValues.find(key); it != m_variableValues.end()) {
        if (it->second.value) {
            addUses(it->second.uses);
            return it->second.value;
        }
        auto circular = std::make_shared<VariableValue>();
        circular->log << QStringLiteral("it depends on itself");
        return circular;
    }
    m_variableValues[key] = {};
    // (not left as being computed, if computing throws)
    auto forget = qScopeGuard([&] { m_variableValues.erase(key); });
    // (its names at the top level, whichever widget needs it)
    const DataScopeGuard top{QString()};
    std::shared_ptr<const VariableValue> value;
    Uses uses;
    {
        UsesFrame frame(this, true);
        value = std::make_shared<const VariableValue>(compute());
        uses = frame.uses;
    }
    forget.dismiss();
    m_variableValues[key] = {value, std::move(uses)};
    return value;
}

bool Document::computingPart() const {
    return t_frame && t_frame->m_doc == this && t_frame->m_forPart;
}

QString Document::inputProblem(const QString& name) const {
    if (!t_frame || t_frame->m_doc != this || !t_frame->m_forPart)
        return {};
    const QString key = datasetKey(name);
    const auto it = m_evaluations.find(key.isEmpty() ? name : key);
    if (it == m_evaluations.end())
        return {};
    if (!it->second.values)
        return QStringLiteral("Dataset '%1' depends on itself").arg(it->first);
    return it->second.values->size() == 0 && !it->second.log.isEmpty()
               ? problemMessage(it->first, it->second.log)
               : QString();
}

void Document::replaceCustoms(CustomKind kind, CustomList list) {
    if (m_customs[int(kind)] == list)
        return;
    m_customs[int(kind)] = std::move(list);
    forgetUses({customsUse(kind)});
}

void Document::setTrusted(bool trusted) {
    const bool was = m_trusted;
    m_trusted = trusted;
    clearEvaluations();
    if (was != trusted)
        emit trustChanged(trusted);
}

// The compatibility level a script run as one step sets: undone with it
class Document::CompatLevelChange final : public Operation {
public:
    explicit CompatLevelChange(int level) : m_level(level) {}
    QString description() const override { return QStringLiteral("compatibility level"); }
    QVariant apply(Document& doc) override {
        std::swap(doc.m_compatLevel, m_level);
        doc.clearEvaluations();
        return {};
    }
    void revert(Document& doc) override { apply(doc); }

private:
    int m_level; // the other one
};

void Document::setCompatLevel(int level) {
    if (level < 0)
        level = m_spec->maxCompatLevel();
    if (level > m_spec->maxCompatLevel())
        throw Error(QStringLiteral("Compatibility level %1 is not supported (maximum %2)")
                        .arg(level)
                        .arg(m_spec->maxCompatLevel()));
    if (level == m_compatLevel)
        return;
    if (m_batch) {
        applyOperation(std::make_unique<CompatLevelChange>(level));
        return;
    }
    emit aboutToChange();
    m_compatLevel = level;
    clearEvaluations();
    m_savedOffset.reset();
    markChanged();
}

void Document::setModified(bool modified) {
    if (modified)
        m_savedOffset.reset();
    else
        m_savedOffset = 0;
}

void Document::recordEdit(bool joined) {
    // A new branch discards redo states. Joining replaces the current state.
    if (m_savedOffset) {
        if (*m_savedOffset < 0 || (joined && *m_savedOffset == 0))
            m_savedOffset.reset();
        else if (!joined)
            ++*m_savedOffset;
    }
    markChanged();
}

void Document::markChanged() {
    ++m_changeset;
    emit changed();
}

} // namespace feusz
