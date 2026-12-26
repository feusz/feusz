// SPDX-License-Identifier: GPL-3.0-or-later
#include "partspane.h"

#include "pageview.h"
#include "uicolors.h"

#include "core/analysis.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"

#include <QAction>
#include <QButtonGroup>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QToolButton>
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

// a list as high as what is in it, to a limit
void fitRows(QListWidget* list) {
    const int row = std::max(list->sizeHintForRow(0), list->fontMetrics().height() + 2);
    list->setFixedHeight(std::clamp(list->count(), 1, 6) * row + 2 * list->frameWidth() + 2);
    list->setVisible(list->count() > 0);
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
    // (scrolled where it is low, as with the console shown: the page is not
    // squeezed for the lists)
    auto* rightScroll = new QScrollArea(split);
    rightScroll->setObjectName(QStringLiteral("PartGives"));
    rightScroll->setWidgetResizable(true);
    rightScroll->setFrameShape(QFrame::NoFrame);
    rightScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* right = new QWidget(rightScroll);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(4, 4, 4, 4);
    // (the page it is seen on, or it alone)
    m_pictureSwitch = new QWidget(right);
    auto* sl = new QHBoxLayout(m_pictureSwitch);
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setSpacing(2);
    auto* which = new QButtonGroup(this);
    const auto choice = [&](const char* name, const QString& text, const QString& tip, bool page) {
        auto* b = new QToolButton(m_pictureSwitch);
        b->setObjectName(QLatin1String(name));
        b->setText(text);
        b->setToolTip(tip);
        b->setCheckable(true);
        b->setAutoRaise(true);
        which->addButton(b);
        sl->addWidget(b);
        connect(b, &QToolButton::clicked, this, [this, page] { setShowsPage(page); });
        return b;
    };
    m_showPicture = choice("ShowPreview", tr("Preview"), tr("It alone"), false);
    m_showPage = choice("ShowPage", tr("Page"), tr("The page: what uses it is framed"), true);
    sl->addStretch(1);
    rl->addWidget(m_pictureSwitch);
    m_pictureSwitch->hide();
    m_pageTitle = new QLabel(right);
    m_pageTitle->setWordWrap(true);
    rl->addWidget(m_pageTitle);
    // (its own least height: PageView sets its minimum by the page)
    auto* pageArea = new QWidget(right);
    pageArea->setObjectName(QStringLiteral("PartPageArea"));
    pageArea->setMinimumHeight(150);
    m_pageLayout = new QVBoxLayout(pageArea);
    m_pageLayout->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(pageArea, 3);
    m_previewLayout = new QVBoxLayout;
    rl->addLayout(m_previewLayout);
    m_inputsTitle = heading(QString(), right);
    rl->addWidget(m_inputsTitle);
    m_inputs = new QListWidget(right);
    m_inputs->setObjectName(QStringLiteral("PartInputs"));
    rl->addWidget(m_inputs);
    m_usagesTitle = heading(QString(), right);
    rl->addWidget(m_usagesTitle);
    m_usages = new QListWidget(right);
    m_usages->setObjectName(QStringLiteral("PartUsages"));
    rl->addWidget(m_usages);

    rightScroll->setWidget(right);

    split->addWidget(left);
    split->addWidget(scroll);
    split->addWidget(rightScroll);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setStretchFactor(2, 2);
    split->setChildrenCollapsible(false);
    middle->setMinimumWidth(300);
    scroll->setMinimumWidth(200);
    rightScroll->setMinimumWidth(200);
    split->setSizes({180, 340, 300});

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
    else
        updatePage();
}

void PartsPane::setPicture(QWidget* picture) {
    m_picture = picture;
    m_pageLayout->addWidget(picture, 1);
    m_pictureSwitch->show();
}

bool PartsPane::showsPage() const {
    if (!m_picture || m_current.isEmpty() || !hasPicture())
        return true;
    return m_pageChosen.value_or(m_added == m_current);
}

void PartsPane::setShowsPage(bool page) {
    m_pageChosen = page;
    updatePage();
}

void PartsPane::showAdded() {
    m_added = m_current;
    updatePage();
}

void PartsPane::setPictureOption(QWidget* option) {
    m_pictureOption = option;
    m_pictureSwitch->layout()->addWidget(option);
}

void PartsPane::setPage(const QString& page, const QString& target) {
    m_pagePath = page;
    m_target = target;
    updatePage();
}

void PartsPane::updatePage() {
    if (!isVisible())
        return;
    const bool page = showsPage();
    if (m_added != m_current)
        m_added.clear();
    (page ? m_showPage : m_showPicture)->setChecked(true);
    m_showPicture->setEnabled(!m_current.isEmpty() && hasPicture());
    if (m_pictureOption)
        m_pictureOption->setVisible(!page);
    if (page && !m_page) {
        m_page = new PageView(m_doc, this);
        m_page->setObjectName(QStringLiteral("PartPage"));
        m_page->setMinimumSize(120, 150);
        m_page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        m_pageLayout->insertWidget(0, m_page, 1);
        connect(m_page, &PageView::widgetClicked, this,
                [this](const QString& path) { emit widgetRequested(path); });
    }
    if (m_picture && m_picture->isHidden() == !page) {
        m_picture->setVisible(!page);
        if (!page)
            pictureShown();
    }
    if (m_page)
        m_page->setVisible(page);
    m_pageTitle->setVisible(page);
    if (!page)
        return;
    // the page chosen, or the first that shows it if that one does not
    const auto on = [](const QString& widget, const QString& in) {
        return !in.isEmpty() && (widget + QLatin1Char('/')).startsWith(in + QLatin1Char('/'));
    };
    QString shown = m_pagePath;
    if (!m_usedIn.isEmpty() && std::none_of(m_usedIn.begin(), m_usedIn.end(),
                                            [&](const QString& w) { return on(w, shown); }))
        shown = m_usedIn.first().section(QLatin1Char('/'), 0, 1);
    m_page->setPagePath(shown);
    m_page->setPreview(m_usedIn, m_target);
    m_pageTitle->setText(shown.isEmpty()      ? tr("No page yet")
                         : m_current.isEmpty() ? shown.mid(1)
                         : m_usedIn.isEmpty()  ? tr("%1 (it is not on it)").arg(shown.mid(1))
                                               : shown.mid(1));
}

void PartsPane::refresh() {
    m_dirty = false;
    rebuildList();
    loadCurrent();
}

void PartsPane::rebuildList() {
    const QScopedValueRollback<bool> updating(m_updating, true);
    const int scrolled = m_list->verticalScrollBar()->value();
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
    // (where it was, if the one chosen is in sight there)
    m_list->verticalScrollBar()->setValue(scrolled);
    if (chosen)
        m_list->scrollToItem(chosen);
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
    m_usedIn.clear();
    const auto told = qScopeGuard([this] {
        for (QListWidget* l : {m_inputs, m_usages})
            fitRows(l);
        m_inputsTitle->setVisible(m_inputs->count() > 0);
        m_inputsTitle->setText(tr("Uses"));
        m_usagesTitle->setVisible(!m_current.isEmpty());
        m_usagesTitle->setText(m_usages->count() ? tr("Used in") : tr("Not used yet"));
        updatePage();
    });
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
            if (!m_usedIn.contains(path))
                m_usedIn << path;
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
