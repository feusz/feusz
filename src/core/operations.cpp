// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/operations.h"

#include "core/binding.h"
#include "core/analysis.h"
#include "core/datapath.h"
#include "core/document.h"
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/widget.h"

#include <QRegularExpression>
#include <array>
#include <algorithm>
#include <functional>

namespace feusz {

namespace {

QString joinPath(const QString& parent, const QString& name) {
    return parent == QLatin1String("/") ? parent + name : parent + QLatin1Char('/') + name;
}

} // namespace

// --------------------------------------------------------------------------
// OperationWidgetAdd

OperationWidgetAdd::OperationWidgetAdd(QString parentPath, QString type, QString name,
                                       bool autoadd, int index, KwArgs settings)
    : m_parentPath(std::move(parentPath)), m_type(std::move(type)), m_name(std::move(name)),
      m_autoadd(autoadd), m_index(index), m_settings(std::move(settings)) {}

QString OperationWidgetAdd::description() const { return QStringLiteral("add"); }

namespace {

// Widgets inside widgets: the document is drawn, copied and saved by
// recursion, so a file may not nest them without limit.
constexpr int maxWidgetDepth = 100;

int widgetDepth(const Widget* w) {
    int depth = 0;
    for (; w->parent(); w = w->parent())
        ++depth;
    return depth;
}

// the levels of widgets below `w`
int widgetHeight(const Widget* w) {
    int height = 0;
    for (const auto& c : w->children())
        height = std::max(height, 1 + widgetHeight(c.get()));
    return height;
}

// The names of what operation `op` made, whether it is still there or not
QStringList analysisOutputsOf(const Document& doc, const QString& op) {
    QStringList out;
    const QString folder = op + datapath::kSeparator;
    for (const auto& [name, part] : doc.parts())
        if (name.startsWith(folder)) {
            const auto* v = std::get_if<Variable>(&part);
            const auto* f = std::get_if<Function>(&part);
            if ((v && v->from == op) || (f && f->from == op))
                out << name;
        }
    for (const auto& [name, entry] : doc.datasets())
        if (name.startsWith(folder))
            if (const auto* d = dynamic_cast<const DatasetAnalysisOutput*>(entry.dataset.get());
                d && d->analysis() == op)
                out << name;
    return out;
}

// (what an operation makes is changed there)
void checkNotOutput(const Document& doc, const QString& name) {
    if (const QString op = madeBy(doc, name); !op.isEmpty())
        throw Error(QStringLiteral("'%1' is made by operation '%2', and changed there").arg(name, op));
}

// (a name is one part's)
void checkNotPart(const Document& doc, const QString& name) {
    if (const Part* p = doc.part(name))
        throw Error(QStringLiteral("There is a %1 named '%2' already").arg(partKind(*p), name));
}

// `below`: the levels below the widget put into `parent`
void checkWidgetDepth(const Widget* parent, int below) {
    if (widgetDepth(parent) + 1 + below > maxWidgetDepth)
        throw Error(QStringLiteral("Widgets cannot be nested more than %1 deep")
                        .arg(maxWidgetDepth));
}

} // namespace

QVariant OperationWidgetAdd::apply(Document& doc) {
    Widget* parent = doc.resolveWidget(nullptr, m_parentPath);
    const Spec& spec = doc.spec();
    const WidgetTypeSpec* type = spec.widgetType(m_type);
    if (!type || m_type == QLatin1String("document"))
        throw Error(QStringLiteral("Unknown widget type '%1'").arg(m_type));
    if (!type->allowedParents.contains(parent->typeName()))
        throw Error(QStringLiteral("Cannot add widget of type '%1' to widget of type '%2'")
                        .arg(m_type, parent->typeName()));
    // (with the axes added below it, or the document saved could not be
    // loaded again)
    checkWidgetDepth(parent, m_autoadd && !type->defaultChildren.empty() ? 1 : 0);

    QString name = m_name;
    if (name.isEmpty())
        name = parent->createUniqueName(m_type);
    if (name.contains(QLatin1Char('/')))
        throw Error(QStringLiteral("name cannot contain \"/\""));
    // (in a path these are the widget itself and its parent)
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        throw Error(QStringLiteral("A widget cannot be named \"%1\"").arg(name));
    if (parent->child(name))
        throw Error(QStringLiteral("Widget '%1' already exists").arg(joinPath(parent->path(), name)));

    std::unique_ptr<Widget> w = doc.makeWidget(m_type, name);
    // Apply passed settings on the detached widget so that a failure
    // leaves the document untouched. "__" separates sub-settings.
    for (const auto& kv : m_settings) {
        QString spath = kv.first;
        spath.replace(QStringLiteral("__"), QStringLiteral("/"));
        Setting* s = w->settings().findSetting(spath);
        if (!s)
            throw Error(QStringLiteral("Widget type '%1' has no setting '%2'").arg(m_type, spath));
        QVariant v = kv.second;
        // backward-compatibility names (e.g. colorbar 'image')
        while (Setting* fwd = s->forwardTarget()) {
            v = s->translateForward(v);
            s = fwd;
        }
        s->setValue(v);
    }

    Widget* added = parent->insertChild(std::move(w), m_index);

    if (m_autoadd) {
        // Veusz graph/graph3d: add default axes unless the *parent*
        // (e.g. a grid) already provides a shared axis of that name.
        for (const DefaultChild& dc : added->type().defaultChildren) {
            if (!parent->child(dc.name))
                added->insertChild(doc.makeWidget(dc.type, dc.name));
        }
    }

    m_createdName = name;
    return name;
}

void OperationWidgetAdd::revert(Document& doc) {
    Widget* parent = doc.resolveWidget(nullptr, m_parentPath);
    Widget* w = parent->child(m_createdName);
    if (w)
        parent->takeChild(w);
}

// --------------------------------------------------------------------------
// OperationCustomsSet

QVariant OperationCustomsSet::apply(Document& doc) {
    m_old = doc.customs(m_kind);
    doc.replaceCustoms(m_kind, m_new);
    return {};
}

void OperationCustomsSet::revert(Document& doc) { doc.replaceCustoms(m_kind, m_old); }

// --------------------------------------------------------------------------
// OperationPartsSet

OperationPartsSet::OperationPartsSet(New parts, QString descr)
    : m_new(std::move(parts)), m_descr(std::move(descr)) {
    if (m_descr.isEmpty())
        m_descr = !m_new.empty() && m_new.begin()->second
                      ? QStringLiteral("set ") + partKind(*m_new.begin()->second)
                      : QStringLiteral("delete");
}

std::unique_ptr<OperationPartsSet> OperationPartsSet::one(const QString& name,
                                                          std::optional<Part> part,
                                                          QString descr) {
    New parts;
    parts.emplace(name, std::move(part));
    return std::make_unique<OperationPartsSet>(std::move(parts), std::move(descr));
}

QVariant OperationPartsSet::apply(Document& doc) {
    New named;
    for (auto& [name, part] : m_new) {
        const QString key = datapath::canonical(name);
        if (const QString op = madeBy(doc, key); !op.isEmpty())
            throw Error(QStringLiteral("'%1' is made by operation '%2', and changed there")
                            .arg(key, op));
        if (!part) {
            if (!doc.part(key))
                throw Error(QStringLiteral("There is no variable or function '%1'").arg(name));
        } else {
            if (const QString why = partNameProblem(name); !why.isEmpty())
                throw Error(QStringLiteral("'%1' cannot be used as a name: %2").arg(name, why));
            if (const auto* f = std::get_if<Function>(&*part))
                checkFunction(*f);
            if (!doc.datasetKey(key).isEmpty())
                throw Error(QStringLiteral("There is a dataset named '%1' already").arg(key));
        }
        named[key] = std::move(part);
    }
    m_new = std::move(named);
    m_old.clear();
    m_oldDatasets.clear();
    m_definitions.reset();
    QStringList names;
    try {
        for (const auto& [name, part] : m_new) {
            set(doc, name, part);
            names << name;
        }
        makeOutputs(doc);
    } catch (...) {
        revert(doc);
        throw;
    }
    const CustomList& now = doc.customs(CustomKind::Definition);
    CustomList kept;
    for (const auto& d : now) {
        const Part* there = m_old.count(definitionName(d.first)) ? doc.part(definitionName(d.first))
                                                                 : nullptr;
        if (!there)
            kept.push_back(d);
    }
    if (kept.size() != now.size()) {
        m_definitions = now;
        doc.replaceCustoms(CustomKind::Definition, std::move(kept));
    }
    return names;
}

void OperationPartsSet::set(Document& doc, const QString& name, std::optional<Part> part) {
    const Part* old = doc.part(name);
    // (as it was before all this)
    m_old.emplace(name, old ? std::optional<Part>(*old) : std::nullopt);
    doc.replacePart(name, std::move(part));
}

void OperationPartsSet::makeOutputs(Document& doc) {
    const auto setDataset = [&](const QString& name, std::optional<DatasetEntry> entry) {
        const auto it = doc.datasets().find(name);
        m_oldDatasets.emplace(name, it == doc.datasets().end() ? std::nullopt
                                                               : std::optional(it->second));
        doc.replaceDatasetEntry(name, std::move(entry));
    };
    // those of operations that are not there now
    std::vector<QString> gone;
    for (const auto& [name, part] : m_old)
        if (part && std::holds_alternative<Analysis>(*part) && !doc.analysis(name))
            gone.push_back(name);
    for (const QString& op : gone)
        for (const QString& name : analysisOutputsOf(doc, op)) {
            if (doc.part(name))
                set(doc, name, std::nullopt);
            else
                setDataset(name, std::nullopt);
        }
    // (what one makes can depend on what another does)
    bool changed = true;
    for (int pass = 0; changed && pass < 10; ++pass) {
        changed = false;
        QStringList operations;
        for (const auto& [name, part] : doc.parts())
            if (std::holds_alternative<Analysis>(part))
                operations << name;
        for (const QString& op : std::as_const(operations)) {
            const Analysis a = *doc.analysis(op);
            std::vector<AnalysisOutput> outputs;
            try {
                const auto kind = analysisKind(a.kind);
                if (!kind)
                    continue;
                outputs = kind->outputs(doc, a.settings);
            } catch (const Error&) {
                continue; // (as they were; its result says what is wrong)
            }
            QStringList before = analysisOutputsOf(doc, op);
            for (const AnalysisOutput& o : outputs) {
                const QString name = datapath::joined(op, o.name);
                before.removeAll(name);
                const Part* there = doc.part(name);
                const QString made = madeBy(doc, name);
                const auto taken = [&](const QString& what) {
                    return Error(QStringLiteral("Operation '%1' makes '%2', which is the name of a "
                                                "%3 already")
                                     .arg(op, name, what));
                };
                if (there && made != op)
                    throw taken(partKind(*there));
                if (o.what == AnalysisOutput::What::Dataset) {
                    const auto ds = doc.dataset(name);
                    const auto* now = dynamic_cast<const DatasetAnalysisOutput*>(ds.get());
                    if (now && now->analysis() == op && now->kind() == o.datasetKind)
                        continue;
                    // (its saved values are taken in place of the dataset)
                    const bool own = made == op || (a.results && a.results->datasets.count(o.name) &&
                                                    a.results->datasets.at(o.name) == ds);
                    if (ds && !own)
                        throw taken(QStringLiteral("dataset"));
                    if (const QString why = datapath::nameProblem(name); !why.isEmpty())
                        throw Error(QStringLiteral("'%1' cannot be used as a name: %2").arg(name, why));
                    if (there)
                        set(doc, name, std::nullopt);
                    setDataset(name, DatasetEntry{std::make_shared<DatasetAnalysisOutput>(
                                                      op, o.name, o.datasetKind),
                                                  {},
                                                  nullptr});
                    changed = true;
                    continue;
                }
                if (doc.dataset(name)) {
                    if (made != op)
                        throw taken(QStringLiteral("dataset"));
                    setDataset(name, std::nullopt);
                }
                if (const QString why = partNameProblem(name); !why.isEmpty())
                    throw Error(QStringLiteral("'%1' cannot be used as a name: %2").arg(name, why));
                Part wanted;
                if (o.what == AnalysisOutput::What::Function) {
                    Function f = o.function;
                    f.from = op;
                    for (const QString& p : o.params)
                        f.params[p] = partReference(datapath::joined(op, p));
                    wanted = f;
                } else {
                    Variable v;
                    v.kind = o.kind;
                    v.format = a.formats.value(o.name);
                    v.from = op;
                    wanted = v;
                }
                if (!there || !(*there == wanted)) {
                    set(doc, name, wanted);
                    changed = true;
                }
            }
            for (const QString& name : std::as_const(before)) {
                changed = true;
                if (doc.part(name))
                    set(doc, name, std::nullopt);
                else
                    setDataset(name, std::nullopt);
            }
        }
    }
}

void OperationPartsSet::revert(Document& doc) {
    for (const auto& [name, entry] : m_oldDatasets)
        if (!entry)
            doc.replaceDatasetEntry(name, entry);
    for (const auto& [name, part] : m_old)
        doc.replacePart(name, part);
    for (const auto& [name, entry] : m_oldDatasets)
        if (entry)
            doc.replaceDatasetEntry(name, entry);
    if (m_definitions)
        doc.replaceCustoms(CustomKind::Definition, *m_definitions);
}

void OperationPartsSet::heldDatasets(std::vector<const Dataset*>& out) const {
    for (const New* parts : {&m_new, &m_old})
        for (const auto& [name, part] : *parts)
            if (const auto* a = part ? std::get_if<Analysis>(&*part) : nullptr; a && a->results)
                for (const auto& [output, ds] : a->results->datasets)
                    out.push_back(ds.get());
    for (const auto& [name, entry] : m_oldDatasets)
        if (entry)
            out.push_back(entry->dataset.get());
}

QVariant OperationInputsNoted::apply(Document& doc) {
    m_old.clear();
    for (const QString& name : std::as_const(m_names)) {
        const Analysis* a = doc.analysis(name);
        if (!a || !a->manual || !a->results)
            continue;
        Analysis now = *a;
        now.inputs = doc.inputDigests(now, now.inputs);
        m_old.emplace(name, *a);
        doc.replacePart(name, now);
    }
    return {};
}

void OperationInputsNoted::revert(Document& doc) {
    for (const auto& [name, part] : m_old)
        doc.replacePart(name, part);
}

// --------------------------------------------------------------------------
// OperationWidgetDelete

OperationWidgetDelete::OperationWidgetDelete(QString path) : m_path(std::move(path)) {}

QString OperationWidgetDelete::description() const { return QStringLiteral("delete"); }

QVariant OperationWidgetDelete::apply(Document& doc) {
    Widget* w = doc.resolveWidget(nullptr, m_path);
    if (w->isRoot())
        throw Error(QStringLiteral("Cannot remove root widget"));
    Widget* parent = w->parent();
    m_parentPath = parent->path();
    m_index = parent->childIndex(w);
    m_removed = parent->takeChild(w);
    return {};
}

void OperationWidgetDelete::revert(Document& doc) {
    Widget* parent = doc.resolveWidget(nullptr, m_parentPath);
    parent->insertChild(std::move(m_removed), m_index);
}

// --------------------------------------------------------------------------
// OperationWidgetRename

OperationWidgetRename::OperationWidgetRename(QString path, QString newName)
    : m_path(std::move(path)), m_newName(std::move(newName)) {}

QString OperationWidgetRename::description() const { return QStringLiteral("rename"); }

QVariant OperationWidgetRename::apply(Document& doc) {
    Widget* w = doc.resolveWidget(nullptr, m_path);
    m_oldName = w->name();
    w->rename(m_newName);
    m_path = w->path();
    return m_path;
}

void OperationWidgetRename::revert(Document& doc) {
    Widget* w = doc.resolveWidget(nullptr, m_path);
    w->rename(m_oldName);
    m_path = w->path(); // original path again, for a subsequent redo
}

// --------------------------------------------------------------------------
// OperationFollowLinks

OperationFollowLinks::OperationFollowLinks(std::unique_ptr<Operation> inner)
    : m_inner(std::move(inner)) {}

QString OperationFollowLinks::referenceBetween(const Setting& from, const Setting& target,
                                               bool absolute) {
    const QStringList parts = target.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    // (from its group to the root)
    const auto depth = from.path().count(QLatin1Char('/'));
    if (absolute) {
        const QString ref = QLatin1Char('/') + parts.join(QLatin1Char('/'));
        return from.followReference(ref) == &target ? ref : QString();
    }
    // (up as little as can be, then down as little: Veusz' ".." climbs
    // the settings groups first, then the widgets)
    for (int up = 0; up <= depth; ++up) {
        const QString ups = QStringLiteral("../").repeated(up);
        for (qsizetype from_ = parts.size() - 1; from_ >= 0; --from_) {
            const QString ref = ups + parts.mid(from_).join(QLatin1Char('/'));
            if (from.followReference(ref) == &target)
                return ref;
        }
    }
    return {};
}

QVariant OperationFollowLinks::apply(Document& doc) {
    // the links, and what they reach now
    struct Link {
        Setting* setting;
        QString ref;
        const Setting* target;
    };
    std::vector<Link> links;
    std::function<void(Widget*)> walk = [&](Widget* w) {
        w->settings().forEachSetting([&](Setting* s) {
            if (const auto& ref = s->state().reference)
                if (const Setting* t = s->followReference(*ref))
                    links.push_back({s, *ref, t});
        });
        for (const auto& c : w->children())
            walk(c.get());
    };
    walk(doc.root());
    // (Feusz) and the settings bindings set
    std::vector<std::pair<Widget*, std::vector<Setting*>>> bound;
    for (const Widget* b : binding::bindings(doc))
        bound.emplace_back(const_cast<Widget*>(b), binding::targets(doc, *b));
    const QVariant result = m_inner->apply(doc);
    m_changed.clear();
    m_retargeted.clear();
    for (const auto& [b, was] : bound) {
        const std::vector<Setting*> now = binding::targets(doc, *b);
        QStringList paths = binding::targetPaths(*b);
        bool changed = false;
        for (size_t i = 0; i < was.size() && i < size_t(paths.size()); ++i)
            if (was[i] && (i >= now.size() || now[i] != was[i]) && b->parent()) {
                paths[qsizetype(i)] = binding::pathFrom(*b->parent(), *was[i]);
                changed = true;
            }
        if (!changed)
            continue;
        Setting* s = b->settings().setting(QStringLiteral("targets"));
        m_retargeted.push_back({s->path(), s->state()});
        QVariantList items;
        for (const QString& p : paths)
            items << p;
        s->setValue(QVariant::fromValue(PyTuple{items}));
    }
    for (const Link& l : links) {
        if (l.setting->followReference(l.ref) == l.target)
            continue;
        const QString ref =
            referenceBetween(*l.setting, *l.target, l.ref.startsWith(QLatin1Char('/')));
        if (ref.isEmpty())
            continue;
        l.setting->setReference(ref);
        m_changed.push_back({l.setting->path(), l.ref, ref});
    }
    return result;
}

void OperationFollowLinks::revert(Document& doc) {
    for (auto it = m_changed.rbegin(); it != m_changed.rend(); ++it)
        if (Setting* s = doc.resolveSetting(nullptr, it->path))
            s->setReference(it->oldRef);
    for (auto it = m_retargeted.rbegin(); it != m_retargeted.rend(); ++it)
        if (Setting* s = doc.resolveSetting(nullptr, it->path))
            s->restoreState(it->old);
    m_inner->revert(doc);
}

// --------------------------------------------------------------------------
// OperationWidgetMove

OperationWidgetMove::OperationWidgetMove(QString path, QString newParentPath, int newIndex,
                                         QString newName)
    : m_path(std::move(path)), m_newParentPath(std::move(newParentPath)), m_newIndex(newIndex),
      m_newName(std::move(newName)) {}

QString OperationWidgetMove::description() const { return QStringLiteral("move"); }

QVariant OperationWidgetMove::apply(Document& doc) {
    Widget* w = doc.resolveWidget(nullptr, m_path);
    if (w->isRoot())
        throw Error(QStringLiteral("Cannot move root widget"));
    Widget* newParent = doc.resolveWidget(nullptr, m_newParentPath);
    if (!w->type().allowedParents.contains(newParent->typeName()))
        throw Error(QStringLiteral("Cannot move widget of type '%1' into '%2'")
                        .arg(w->typeName(), newParent->typeName()));
    for (Widget* p = newParent; p; p = p->parent())
        if (p == w)
            throw Error(QStringLiteral("Cannot move a widget into itself"));
    checkWidgetDepth(newParent, widgetHeight(w));
    Widget* oldParent = w->parent();
    const QString name = m_newName.isEmpty() ? w->name() : m_newName;
    const Widget* clash = newParent->child(name);
    if (clash && clash != w)
        throw Error(
            QStringLiteral("Widget '%1' already exists").arg(joinPath(newParent->path(), name)));

    m_oldParentPath = oldParent->path();
    m_oldIndex = oldParent->childIndex(w);
    m_oldName = w->name();
    // (moved, then renamed: the name need only be free in the new parent)
    Widget* moved = newParent->insertChild(oldParent->takeChild(w), m_newIndex);
    if (name != m_oldName) {
        try {
            moved->rename(name);
        } catch (...) {
            oldParent->insertChild(newParent->takeChild(moved), m_oldIndex);
            throw;
        }
    }
    m_movedPath = moved->path();
    return m_movedPath;
}

void OperationWidgetMove::revert(Document& doc) {
    Widget* w = doc.resolveWidget(nullptr, m_movedPath);
    Widget* oldParent = doc.resolveWidget(nullptr, m_oldParentPath);
    std::unique_ptr<Widget> taken = w->parent()->takeChild(w);
    Widget* back = oldParent->insertChild(std::move(taken), m_oldIndex);
    if (back->name() != m_oldName)
        back->rename(m_oldName);
}

// --------------------------------------------------------------------------
// OperationSettingSet

OperationSettingSet::OperationSettingSet(QString path, SettingState newState)
    : m_path(std::move(path)), m_new(std::move(newState)) {}

std::unique_ptr<OperationSettingSet> OperationSettingSet::value(QString path, QVariant v) {
    SettingState s;
    s.value = std::move(v);
    return std::unique_ptr<OperationSettingSet>(new OperationSettingSet(std::move(path), s));
}

std::unique_ptr<OperationSettingSet> OperationSettingSet::reference(QString path, QString ref) {
    SettingState s;
    s.reference = std::move(ref);
    return std::unique_ptr<OperationSettingSet>(new OperationSettingSet(std::move(path), s));
}

std::unique_ptr<OperationSettingSet> OperationSettingSet::expression(QString path, QString expr) {
    SettingState s;
    s.expression = std::move(expr);
    return state(std::move(path), std::move(s));
}

std::unique_ptr<OperationSettingSet> OperationSettingSet::state(QString path, SettingState s) {
    return std::unique_ptr<OperationSettingSet>(
        new OperationSettingSet(std::move(path), std::move(s)));
}

std::unique_ptr<OperationSettingSet> OperationSettingSet::reset(QString path) {
    return std::unique_ptr<OperationSettingSet>(new OperationSettingSet(std::move(path), {}));
}

QString OperationSettingSet::description() const { return QStringLiteral("change setting"); }

QVariant OperationSettingSet::apply(Document& doc) {
    Setting* s = doc.resolveSetting(nullptr, m_path);
    // Backward-compatibility settings forward values to their replacement
    // (Veusz SettingBackwardCompat.set ignores references).
    while (Setting* fwd = s->forwardTarget()) {
        if (!m_new.value) {
            m_path = s->path();
            m_old = m_new;
            m_ignored = true;
            return {};
        }
        m_new.value = s->translateForward(*m_new.value);
        s = fwd;
    }
    m_path = s->path(); // normalise to absolute path
    m_old = s->state();
    if (m_new.value)
        s->setValue(*m_new.value); // validates; throws before any change
    else if (m_new.reference)
        s->setReference(*m_new.reference);
    else if (m_new.expression)
        s->setExpression(*m_new.expression);
    else
        s->resetToDefault();
    return {};
}

void OperationSettingSet::revert(Document& doc) {
    if (m_ignored)
        return;
    Setting* s = doc.resolveSetting(nullptr, m_path);
    s->restoreState(m_old);
}

// --------------------------------------------------------------------------
// OperationDatasetsSet

OperationDatasetsSet::OperationDatasetsSet(Datasets datasets, QString descr, QStringList tags,
                                           std::shared_ptr<const LinkedFile> link)
    : m_new(std::move(datasets)), m_descr(std::move(descr)), m_tags(std::move(tags)),
      m_link(std::move(link)) {
    m_tags.sort();
    m_tags.removeDuplicates();
}

std::unique_ptr<OperationDatasetsSet> OperationDatasetsSet::one(const QString& name,
                                                                std::shared_ptr<const Dataset> ds) {
    return std::make_unique<OperationDatasetsSet>(Datasets{{name, std::move(ds)}});
}

std::unique_ptr<OperationDatasetsSet> OperationDatasetsSet::remove(const QString& name) {
    return std::make_unique<OperationDatasetsSet>(Datasets{{name, nullptr}},
                                                  QStringLiteral("delete dataset"));
}

void OperationDatasetsSet::heldDatasets(std::vector<const Dataset*>& out) const {
    for (const auto& kv : m_new)
        out.push_back(kv.second.get());
    for (const auto& kv : m_old)
        if (kv.second)
            out.push_back(kv.second->dataset.get());
}

QVariant OperationDatasetsSet::apply(Document& doc) {
    m_old.clear();
    QStringList names;
    // (Feusz, dataset hierarchy H1) kept by their canonical names; those
    // removed by any spelling
    Datasets named;
    for (auto& [name, ds] : m_new) {
        const QString key = ds ? datapath::canonical(name) : doc.datasetKey(name);
        if (key.isEmpty()) {
            if (!ds)
                throw Error(QStringLiteral("No dataset '%1'").arg(name));
            throw Error(QStringLiteral("'%1' is not a valid dataset name").arg(name));
        }
        checkNotOutput(doc, key);
        if (ds)
            checkNotPart(doc, key);
        named[key] = ds;
    }
    m_new = std::move(named);
    for (const auto& [name, ds] : m_new) {
        auto it = doc.datasets().find(name);
        m_old[name] = it == doc.datasets().end() ? std::nullopt
                                                  : std::optional<DatasetEntry>(it->second);
        doc.replaceDatasetEntry(name, ds ? std::optional<DatasetEntry>(DatasetEntry{ds, m_tags, m_link})
                                         : std::nullopt);
        names << name;
    }
    return names;
}

void OperationDatasetsSet::revert(Document& doc) {
    for (auto& [name, entry] : m_old)
        doc.replaceDatasetEntry(name, entry);
}

// --------------------------------------------------------------------------
// OperationDatasetEntriesSet

void OperationDatasetEntriesSet::heldDatasets(std::vector<const Dataset*>& out) const {
    for (const Entries* entries : {&m_new, &m_old})
        for (const auto& kv : *entries)
            if (kv.second)
                out.push_back(kv.second->dataset.get());
}

QVariant OperationDatasetEntriesSet::apply(Document& doc) {
    m_old.clear();
    Entries named;
    for (auto& [name, entry] : m_new) {
        // (removing one that is not there: nothing, as before)
        QString key = entry ? datapath::canonical(name) : doc.datasetKey(name);
        if (key.isEmpty() && entry)
            throw Error(QStringLiteral("'%1' is not a valid dataset name").arg(name));
        // (its tags may change)
        if (const auto now = doc.dataset(key); !key.isEmpty() && (!entry || entry->dataset != now))
            checkNotOutput(doc, key);
        if (entry)
            checkNotPart(doc, key);
        named[key.isEmpty() ? name : key] = entry;
    }
    m_new = std::move(named);
    for (const auto& [name, entry] : m_new) {
        auto it = doc.datasets().find(name);
        m_old[name] = it == doc.datasets().end() ? std::nullopt
                                                  : std::optional<DatasetEntry>(it->second);
        doc.replaceDatasetEntry(name, entry);
    }
    return {};
}

void OperationDatasetEntriesSet::revert(Document& doc) {
    for (auto& [name, entry] : m_old)
        doc.replaceDatasetEntry(name, entry);
}

// --------------------------------------------------------------------------
// OperationDataTag

QVariant OperationDataTag::apply(Document& doc) {
    for (QString& n : m_names) {
        const QString key = doc.datasetKey(n);
        if (key.isEmpty())
            throw Error(QStringLiteral("No dataset '%1'").arg(n));
        n = key;
    }
    m_tagged.clear();
    for (const QString& n : m_names) {
        DatasetEntry e = doc.datasets().at(n);
        if (!e.tags.contains(m_tag)) {
            e.tags << m_tag;
            e.tags.sort();
            doc.replaceDatasetEntry(n, e);
            m_tagged << n;
        }
    }
    return {};
}

void OperationDataTag::revert(Document& doc) {
    for (const QString& n : m_tagged) {
        DatasetEntry e = doc.datasets().at(n);
        e.tags.removeAll(m_tag);
        doc.replaceDatasetEntry(n, e);
    }
    m_tagged.clear();
}

QVariant OperationDataUntag::apply(Document& doc) {
    for (QString& n : m_names) {
        const QString key = doc.datasetKey(n);
        if (key.isEmpty())
            throw Error(QStringLiteral("No dataset '%1'").arg(n));
        n = key;
    }
    m_untagged.clear();
    for (const QString& n : m_names) {
        DatasetEntry e = doc.datasets().at(n);
        if (e.tags.removeAll(m_tag) > 0) {
            doc.replaceDatasetEntry(n, e);
            m_untagged << n;
        }
    }
    return {};
}

void OperationDataUntag::revert(Document& doc) {
    for (const QString& n : m_untagged) {
        DatasetEntry e = doc.datasets().at(n);
        e.tags << m_tag;
        e.tags.sort();
        doc.replaceDatasetEntry(n, e);
    }
    m_untagged.clear();
}

// --------------------------------------------------------------------------
// OperationMultiple

OperationMultiple::OperationMultiple(QString descr) : m_descr(std::move(descr)) {}

QVariant OperationMultiple::apply(Document& doc) {
    QVariantList results;
    m_applied = 0;
    try {
        for (auto& op : m_ops) {
            results << op->apply(doc);
            ++m_applied;
        }
    } catch (...) {
        // roll back the part that succeeded, keeping the document unchanged
        while (m_applied > 0)
            m_ops[--m_applied]->revert(doc);
        throw;
    }
    return results;
}

void OperationMultiple::revert(Document& doc) {
    for (size_t i = m_ops.size(); i-- > 0;)
        m_ops[i]->revert(doc);
    m_applied = 0;
}

// --- as commands (knowledge.md §3.1) ---

namespace {

// (in one line, whatever is in it)
QString comment(const QString& text) { return QStringLiteral("# ") + text.simplified(); }

// whether a value is written as it is (pyRepr() writes others as a string)
bool written(const QVariant& v) {
    if (v.metaType() == QMetaType::fromType<PyTuple>()) {
        const QVariantList items = v.value<PyTuple>().items;
        return std::all_of(items.begin(), items.end(), written);
    }
    if (v.metaType() == QMetaType::fromType<PySet>()) {
        const QVariantList items = v.value<PySet>().items;
        return std::all_of(items.begin(), items.end(), written);
    }
    switch (v.metaType().id()) {
    case QMetaType::UnknownType:
    case QMetaType::Nullptr:
    case QMetaType::Bool:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Long:
    case QMetaType::ULong:
    case QMetaType::Double:
    case QMetaType::Float:
    case QMetaType::QString:
    case QMetaType::QStringList:
        return true;
    case QMetaType::QVariantList: {
        const QVariantList items = v.toList();
        return std::all_of(items.begin(), items.end(), written);
    }
    case QMetaType::QVariantMap: {
        const QVariantMap m = v.toMap();
        return std::all_of(m.begin(), m.end(), written);
    }
    default:
        return false;
    }
}

QString call(const char* command, const QStringList& args) {
    return QStringLiteral("%1(%2)").arg(QLatin1String(command), args.join(QStringLiteral(", ")));
}

} // namespace

QStringList Operation::commands() const { return {comment(description())}; }

QStringList OperationWidgetAdd::commands() const {
    QStringList args{pyReprString(m_type), QStringLiteral("widget=") + pyReprString(m_parentPath),
                     QStringLiteral("name=") + pyReprString(m_createdName)};
    if (!m_autoadd)
        args << QStringLiteral("autoadd=False");
    if (m_index >= 0)
        args << QStringLiteral("index=%1").arg(m_index);
    static const QRegularExpression name(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    for (const auto& [key, value] : m_settings) {
        QString k = key;
        k.replace(QLatin1Char('/'), QStringLiteral("__"));
        if (!name.match(k).hasMatch() || !written(value))
            return {comment(QStringLiteral("add %1 to %2").arg(m_type, m_parentPath))};
        args << k + QLatin1Char('=') + pyRepr(value);
    }
    return {call("Add", args)};
}

QStringList OperationWidgetDelete::commands() const {
    return {call("Remove", {pyReprString(m_path)})};
}

QStringList OperationWidgetRename::commands() const {
    return {call("Rename", {pyReprString(m_path), pyReprString(m_newName)})};
}

QStringList OperationWidgetMove::commands() const {
    if (!m_newName.isEmpty() && m_newName != m_oldName)
        return {comment(QStringLiteral("move %1 to %2").arg(m_path, m_movedPath))};
    return {call("MoveWidget", {pyReprString(m_path), pyReprString(m_newParentPath),
                                QString::number(m_newIndex)})};
}

QStringList OperationFollowLinks::commands() const {
    QStringList out = m_inner->commands();
    for (const Changed& c : m_changed)
        out << call("SetToReference", {pyReprString(c.path), pyReprString(c.newRef)});
    for (const Retargeted& r : m_retargeted)
        out << comment(QStringLiteral("the targets of %1 follow").arg(r.path));
    return out;
}

QStringList OperationSettingSet::commands() const {
    if (m_ignored)
        return {};
    if (m_new.value && written(*m_new.value))
        return {call("Set", {pyReprString(m_path), pyRepr(*m_new.value)})};
    if (m_new.reference)
        return {call("SetToReference", {pyReprString(m_path), pyReprString(*m_new.reference)})};
    if (m_new.expression)
        return {call("SetToExpression", {pyReprString(m_path), pyReprString(*m_new.expression)})};
    return {comment(QStringLiteral("%1: %2").arg(
        m_path, m_new.value ? QStringLiteral("changed") : QStringLiteral("back to its default")))};
}

QStringList OperationDatasetsSet::commands() const {
    // (what is saved as commands, if it is short to look at)
    constexpr qsizetype kMostValues = 100;
    QStringList out;
    for (const auto& [name, ds] : m_new) {
        const QString text = ds && !m_link && m_tags.isEmpty() && ds->size() <= kMostValues
                                 ? ds->saveText(name).trimmed()
                                 : QString();
        if (!text.isEmpty() && !text.contains(QLatin1Char('#')))
            out << text;
        else
            out << comment(QStringLiteral("%1: %2").arg(m_descr, name));
    }
    return out;
}

QStringList OperationDataTag::commands() const {
    return {call("TagDatasets", {pyReprString(m_tag), pyRepr(m_names)})};
}

QStringList OperationPartsSet::commands() const {
    // (those another uses before it)
    std::array<QStringList, 4> out;
    for (const auto& [name, part] : m_new) {
        if (!part) {
            out[0] << call("RemovePart", {pyReprString(name)});
            continue;
        }
        if (const auto* now = std::get_if<Analysis>(&*part)) {
            // (calculated, nothing else about it changed: the numbers are
            // the command's to find)
            const auto it = m_old.find(name);
            const Analysis* old =
                it != m_old.end() && it->second ? std::get_if<Analysis>(&*it->second) : nullptr;
            Analysis same = *now;
            if (old) {
                same.results = old->results;
                same.inputs = old->inputs;
            }
            if (old && now->manual && now->results && now->results != old->results &&
                partSaveText(name, same) == partSaveText(name, *old)) {
                out[3] << call("RunOperation", {pyReprString(name)});
                continue;
            }
        }
        out[part->index() == Part(Analysis{}).index()   ? 3
            : part->index() == Part(Function{}).index() ? 2
                                                        : 1]
            << partSaveText(name, *part).trimmed();
    }
    return out[0] + out[1] + out[2] + out[3];
}

QStringList OperationMultiple::commands() const {
    QStringList out;
    for (const auto& op : m_ops)
        out += op->commands();
    const auto is = [](const QString& line) { return line.startsWith(QLatin1Char('#')); };
    // (nothing but comments: what it was as a whole says more)
    if (!out.isEmpty() && std::all_of(out.begin(), out.end(), is))
        return {comment(m_descr)};
    return out;
}

} // namespace feusz
