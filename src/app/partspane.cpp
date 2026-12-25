// SPDX-License-Identifier: GPL-3.0-or-later
#include "partspane.h"

#include "uicolors.h"

#include "core/analysis.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"

#include <QAction>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSplitter>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <map>

namespace feusz::app {

namespace {

constexpr int NameRole = Qt::UserRole;
constexpr int FolderRole = Qt::UserRole + 1;
constexpr int TargetRole = Qt::UserRole + 2; // of a usage: a name, not a path

void forEachItem(QTreeWidgetItem* parent, const std::function<void(QTreeWidgetItem*)>& fn) {
    for (int i = 0; i < parent->childCount(); ++i) {
        fn(parent->child(i));
        forEachItem(parent->child(i), fn);
    }
}

QLabel* heading(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    QFont f = l->font();
    f.setBold(true);
    l->setFont(f);
    return l;
}

} // namespace

PartsPane::PartsPane(Document* doc, QWidget* parent) : QWidget(parent), m_doc(doc) {
    // (its size must not make the page's place wider while it is not shown)
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto* split = new QSplitter(Qt::Horizontal, this);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(split);

    // the list
    auto* left = new QWidget(split);
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(4, 4, 4, 4);
    // (what is done to the list, over it: in the same place in each mode)
    auto* buttons = new QHBoxLayout;
    m_new = new QPushButton(tr("New"), left);
    m_new->setObjectName(QStringLiteral("NewPart"));
    m_duplicate = new QPushButton(tr("Duplicate"), left);
    m_duplicate->setObjectName(QStringLiteral("DuplicatePart"));
    m_remove = new QPushButton(tr("Delete"), left);
    m_remove->setObjectName(QStringLiteral("DeletePart"));
    for (QPushButton* b : {m_new, m_duplicate, m_remove})
        buttons->addWidget(b);
    ll->addLayout(buttons);
    m_filter = new QLineEdit(left);
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    ll->addWidget(m_filter);
    m_list = new QTreeWidget(left);
    m_list->setObjectName(QStringLiteral("PartList"));
    m_list->setHeaderLabels({tr("Name"), tr("Value")});
    m_list->setUniformRowHeights(true);
    m_list->header()->setStretchLastSection(true);
    ll->addWidget(m_list, 1);

    // the editor
    auto* scroll = new QScrollArea(split);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* middle = new QWidget(scroll);
    auto* ml = new QVBoxLayout(middle);
    m_empty = new QLabel(middle);
    m_empty->setWordWrap(true);
    m_empty->setText(tr("Nothing is chosen. “New” makes one."));
    ml->addWidget(m_empty);
    m_editor = new QWidget(middle);
    m_editorLayout = new QVBoxLayout(m_editor);
    m_editorLayout->setContentsMargins(0, 0, 0, 0);
    m_form = new QFormLayout;
    m_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    m_name = new QLineEdit(m_editor);
    m_name->setObjectName(QStringLiteral("PartName"));
    m_name->setToolTip(tr("Its name in expressions. In a folder: “fit/a”, written fit.a"));
    m_form->addRow(tr("Name"), m_name);
    // (made by an operation: changed there)
    m_madeBy = new QPushButton(m_editor);
    m_madeBy->setObjectName(QStringLiteral("PartMadeBy"));
    m_editorLayout->addWidget(m_madeBy, 0, Qt::AlignLeft);
    connect(m_madeBy, &QPushButton::clicked, this,
            [this] { emit nameRequested(madeBy(*m_doc, m_current)); });
    m_editorLayout->addLayout(m_form);
    ml->addWidget(m_editor);
    m_problem = new QLabel(middle);
    m_problem->setObjectName(QStringLiteral("PartProblem"));
    m_problem->setWordWrap(true);
    m_problem->setTextInteractionFlags(Qt::TextSelectableByMouse);
    ml->addWidget(m_problem);
    ml->addStretch(1);
    scroll->setWidget(middle);

    // what it gives, and its uses
    auto* right = new QWidget(split);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(4, 4, 4, 4);
    rl->addWidget(heading(tr("Preview"), right));
    m_previewLayout = new QVBoxLayout;
    rl->addLayout(m_previewLayout, 2);
    rl->addWidget(heading(tr("Uses"), right));
    m_inputs = new QListWidget(right);
    m_inputs->setObjectName(QStringLiteral("PartInputs"));
    rl->addWidget(m_inputs, 1);
    rl->addWidget(heading(tr("Used in"), right));
    m_usages = new QListWidget(right);
    m_usages->setObjectName(QStringLiteral("PartUsages"));
    rl->addWidget(m_usages, 1);

    split->addWidget(left);
    split->addWidget(scroll);
    split->addWidget(right);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setStretchFactor(2, 2);
    split->setChildrenCollapsible(false);
    middle->setMinimumWidth(300);
    scroll->setMinimumWidth(200);
    split->setSizes({200, 340, 240});

    connect(m_new, &QPushButton::clicked, this, [this] {
        if (!m_new->menu())
            addNew();
    });
    connect(m_duplicate, &QPushButton::clicked, this, &PartsPane::duplicateCurrent);
    connect(m_remove, &QPushButton::clicked, this, &PartsPane::removeCurrent);
    auto* del = new QAction(m_list);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetShortcut);
    m_list->addAction(del);
    connect(del, &QAction::triggered, this, &PartsPane::removeCurrent);
    connect(m_filter, &QLineEdit::textChanged, this, &PartsPane::rebuildList);
    connect(m_name, &QLineEdit::editingFinished, this, [this] { renameCurrent(m_name->text()); });
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (m_updating || !item || !item->data(0, NameRole).isValid())
            return;
        m_current = item->data(0, NameRole).toString();
        m_refused.clear();
        loadCurrent();
    });
    connect(m_list, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* i) {
        if (const QString f = i->data(0, FolderRole).toString(); !m_collapsed.contains(f))
            m_collapsed << f;
    });
    connect(m_list, &QTreeWidget::itemExpanded, this,
            [this](QTreeWidgetItem* i) { m_collapsed.removeAll(i->data(0, FolderRole).toString()); });
    const auto go = [this](QListWidgetItem* item) {
        if (const QString path = item->data(NameRole).toString(); !path.isEmpty())
            emit widgetRequested(path);
        else if (const QString name = item->data(TargetRole).toString(); !name.isEmpty())
            emit nameRequested(name);
    };
    connect(m_inputs, &QListWidget::itemClicked, this, go);
    connect(m_usages, &QListWidget::itemClicked, this, go);
    connect(m_doc, &Document::changed, this, &PartsPane::documentChanged);
    connect(m_doc, &Document::trustChanged, this, &PartsPane::documentChanged);
}

QString PartsPane::problem() const { return m_problem->text(); }

QMenu* PartsPane::newMenu() {
    if (!m_new->menu())
        m_new->setMenu(new QMenu(m_new));
    return m_new->menu();
}

QStringList PartsPane::names() const {
    QStringList out;
    forEachItem(m_list->invisibleRootItem(), [&](QTreeWidgetItem* i) {
        if (i->data(0, NameRole).isValid())
            out << i->data(0, NameRole).toString();
    });
    return out;
}

void PartsPane::documentChanged() {
    // (values are computed to be shown: not for a mode that is not)
    m_dirty = true;
    if (isVisible())
        refresh();
}

void PartsPane::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (m_dirty)
        refresh();
}

void PartsPane::refresh() {
    m_dirty = false;
    rebuildList();
    loadCurrent();
}

void PartsPane::rebuildList() {
    const QScopedValueRollback<bool> updating(m_updating, true);
    m_list->clear();
    const QString filter = m_filter->text().trimmed();
    std::map<QString, QTreeWidgetItem*> folders;
    const std::function<QTreeWidgetItem*(const QString&)> folder =
        [&](const QString& path) -> QTreeWidgetItem* {
        if (path.isEmpty())
            return m_list->invisibleRootItem();
        QTreeWidgetItem*& item = folders[path];
        if (!item) {
            QTreeWidgetItem* in = folder(datapath::folderOf(path));
            item = new QTreeWidgetItem(in, {datapath::leafOf(path)});
            item->setData(0, FolderRole, path);
            item->setExpanded(!m_collapsed.contains(path));
        }
        return item;
    };
    std::map<QString, QTreeWidgetItem*> groups;
    bool found = false;
    QTreeWidgetItem* chosen = nullptr;
    for (const Row& r : rows()) {
        found = found || r.name == m_current;
        if (!filter.isEmpty() && !r.name.contains(filter, Qt::CaseInsensitive) &&
            !r.value.contains(filter, Qt::CaseInsensitive))
            continue;
        QTreeWidgetItem* in = nullptr;
        if (r.group.isEmpty()) {
            in = folder(datapath::folderOf(r.name));
        } else {
            QTreeWidgetItem*& g = groups[r.group];
            if (!g) {
                g = new QTreeWidgetItem(m_list, {r.group});
                g->setData(0, FolderRole, QLatin1Char('\n') + r.group);
                g->setExpanded(!m_collapsed.contains(QLatin1Char('\n') + r.group));
                g->setFirstColumnSpanned(true);
            }
            in = g;
        }
        auto* item = new QTreeWidgetItem(
            in, {r.group.isEmpty() ? datapath::leafOf(r.name) : r.name,
                 r.problem.isEmpty() ? r.value : r.problem});
        item->setData(0, NameRole, r.name);
        item->setToolTip(0, r.note.isEmpty() ? r.name : r.note);
        item->setToolTip(1, item->text(1));
        if (!r.problem.isEmpty())
            item->setForeground(1, errorTextColor());
        if (!r.editable) {
            QFont f = item->font(0);
            f.setItalic(true);
            item->setFont(0, f);
        }
        if (r.name == m_current)
            chosen = item;
    }
    if (!found)
        m_current.clear();
    if (chosen)
        m_list->setCurrentItem(chosen);
    m_list->resizeColumnToContents(0);
}

bool PartsPane::select(const QString& name) {
    if (m_dirty)
        rebuildList();
    if (!names().contains(name) && !m_filter->text().isEmpty())
        m_filter->clear(); // (it may hide it)
    if (!names().contains(name))
        return false;
    m_current = name;
    m_refused.clear();
    m_dirty = false;
    rebuildList();
    loadCurrent();
    return true;
}

void PartsPane::loadCurrent() {
    const QScopedValueRollback<bool> updating(m_updating, true);
    m_editor->setVisible(!m_current.isEmpty());
    m_empty->setVisible(m_current.isEmpty());
    m_duplicate->setEnabled(!m_current.isEmpty());
    m_remove->setEnabled(!m_current.isEmpty());
    const QString operation = m_current.isEmpty() ? QString() : madeBy(*m_doc, m_current);
    m_madeBy->setVisible(!operation.isEmpty());
    m_madeBy->setText(tr("Made by %1: go there").arg(operation));
    if (!operation.isEmpty())
        m_remove->setEnabled(false);
    m_name->setEnabled(true);
    if (!m_name->hasFocus() || !m_name->isModified())
        m_name->setText(m_current);
    showProblem({});
    load(m_current);
    if (!operation.isEmpty())
        m_name->setEnabled(false);
    updateUses();
    emit shown(m_current);
}

void PartsPane::setEmptyText(const QString& text) { m_empty->setText(text); }

void PartsPane::showProblem(const QString& problem) {
    const QString shown = m_refused.isEmpty() ? problem : m_refused;
    m_problem->setText(shown);
    QPalette p = m_problem->palette();
    p.setColor(QPalette::WindowText, errorTextColor());
    m_problem->setPalette(p);
    m_problem->setVisible(!shown.isEmpty());
}

bool PartsPane::attempt(const std::function<void()>& edit) {
    m_refused.clear();
    try {
        edit();
    } catch (const Error& e) {
        m_refused = e.message();
        showProblem(m_refused);
        return false;
    }
    if (isVisible() && m_dirty)
        refresh();
    return true;
}

QString PartsPane::addNew() {
    QString made;
    if (!attempt([&] { made = create(); }))
        return {};
    m_dirty = true;
    select(made);
    m_name->setFocus();
    m_name->selectAll();
    return made;
}

void PartsPane::duplicateCurrent() {
    if (m_current.isEmpty())
        return;
    const QString made = uniquePartName(*m_doc, m_current);
    if (!attempt([&] { copy(m_current, made); }))
        return;
    m_dirty = true;
    select(made);
}

void PartsPane::removeCurrent() {
    if (m_current.isEmpty())
        return;
    const QString name = m_current;
    const auto uses = datasetReferences(*m_doc, name).size();
    if (!attempt([&] { remove(name); }))
        return;
    m_dirty = true;
    if (isVisible())
        refresh();
    if (uses > 0)
        emit message(tr("“%1” was deleted; %n place(s) used it (undo brings it back).", nullptr,
                        int(uses))
                         .arg(name));
}

void PartsPane::renameCurrent(const QString& name) {
    const QString to = name.trimmed();
    if (m_current.isEmpty() || to == m_current)
        return;
    const QString from = m_current;
    m_name->setModified(false);
    if (!attempt([&] { rename(from, to); })) {
        m_name->setText(from);
        return;
    }
    m_dirty = true;
    select(datapath::canonical(to));
}

void PartsPane::updateUses() {
    m_inputs->clear();
    m_usages->clear();
    if (m_current.isEmpty())
        return;
    for (const QString& n : partInputs(*m_doc, m_current)) {
        auto* item = new QListWidgetItem(n, m_inputs);
        item->setData(TargetRole, n);
    }
    std::vector<DatasetReference> references = datasetReferences(*m_doc, m_current);
    // (an operation is used where what it makes is)
    if (m_doc->analysis(m_current))
        for (const QString& n : analysisOutputs(*m_doc, m_current))
            for (DatasetReference& r : datasetReferences(*m_doc, n)) {
                const bool there = std::any_of(references.begin(), references.end(),
                                               [&](const DatasetReference& o) {
                                                   return o.where == r.where && o.what == r.what;
                                               });
                if (!there)
                    references.push_back(std::move(r));
            }
    for (const DatasetReference& r : references) {
        QListWidgetItem* item = nullptr;
        if (!r.where.startsWith(QLatin1Char('/'))) {
            // ("dataset d", "variable b")
            item = new QListWidgetItem(QStringLiteral("%1 (%2)").arg(r.where, r.what), m_usages);
            item->setData(TargetRole, r.where.section(QLatin1Char(' '), 1));
        } else {
            QString path = r.where;
            while (path.lastIndexOf(QLatin1Char('/')) > 0) {
                path.truncate(path.lastIndexOf(QLatin1Char('/')));
                if (m_doc->findWidget(path))
                    break;
            }
            item = new QListWidgetItem(
                QStringLiteral("%1 — %2").arg(path.section(QLatin1Char('/'), -1), r.what), m_usages);
            item->setData(NameRole, path);
        }
        item->setToolTip(r.where);
    }
}

void PartsPane::addInsertButton(QLineEdit* edit) {
    // (a menu of the names there are, in the box itself)
    QAction* a = edit->addAction(style()->standardIcon(QStyle::SP_ArrowDown),
                                 QLineEdit::TrailingPosition);
    a->setToolTip(tr("Insert a dataset or a variable"));
    connect(a, &QAction::triggered, this, [this, edit] {
        QMenu menu(edit);
        QStringList all;
        for (const auto& [name, entry] : m_doc->datasets())
            all << name;
        all += m_doc->partNames();
        all.removeAll(m_current);
        all.sort();
        for (const QString& name : std::as_const(all))
            menu.addAction(name, edit, [edit, name] {
                QString written = partReference(name);
                if (!partNameProblem(name).isEmpty())
                    written = QLatin1Char('`') + name + QLatin1Char('`');
                edit->insert(written);
                edit->setFocus();
            });
        if (all.isEmpty())
            menu.addAction(tr("(there is none yet)"))->setEnabled(false);
        menu.exec(edit->mapToGlobal(QPoint(0, edit->height())));
    });
}

} // namespace feusz::app
