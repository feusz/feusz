// SPDX-License-Identifier: GPL-3.0-or-later
#include "shortcutsdialog.h"

#include "core/preferences.h"
#include "uicolors.h"

#include <QAction>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <functional>

namespace feusz::app {

namespace {

constexpr char kDefault[] = "feuszDefaultShortcut";

// the preference as action name -> keys (portable text)
std::map<QString, QString> chosen() {
    std::map<QString, QString> m;
    for (const QString& entry :
         Preferences::instance().value(QStringLiteral("shortcuts")).toStringList()) {
        const qsizetype eq = entry.indexOf(QLatin1Char('='));
        if (eq > 0)
            m[entry.left(eq)] = entry.mid(eq + 1);
    }
    return m;
}

QString plain(QString text) {
    return text.remove(QLatin1Char('&')).replace(QStringLiteral("…"), QString()).trimmed();
}

} // namespace

namespace {

// an action's default shortcuts (some have more than one: Qt's standard
// keys)
QList<QKeySequence> defaults(const QAction* action) {
    const QVariant v = action->property(kDefault);
    return v.isValid() ? v.value<QList<QKeySequence>>() : action->shortcuts();
}

} // namespace

QKeySequence ShortcutsDialog::defaultShortcut(const QAction* action) {
    const QList<QKeySequence> keys = defaults(action);
    return keys.isEmpty() ? QKeySequence() : keys.front();
}

void ShortcutsDialog::applyShortcuts(QWidget* window) {
    const std::map<QString, QString> keys = chosen();
    for (QAction* a : window->findChildren<QAction*>()) {
        if (a->objectName().isEmpty())
            continue;
        if (!a->property(kDefault).isValid())
            a->setProperty(kDefault, QVariant::fromValue(a->shortcuts()));
        const auto it = keys.find(a->objectName());
        if (it == keys.end())
            a->setShortcuts(defaults(a));
        else
            a->setShortcut(QKeySequence(it->second, QKeySequence::PortableText));
    }
}

ShortcutsDialog::ShortcutsDialog(QMenuBar* menus, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Keyboard Shortcuts"));
    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("ShortcutTree"));
    m_tree->setHeaderLabels({tr("Command"), tr("Shortcut")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_edit = new QKeySequenceEdit(this);
    m_edit->setObjectName(QStringLiteral("ShortcutEdit"));
    m_edit->setMaximumSequenceLength(1);
    m_edit->setEnabled(false);
    auto* clear = new QPushButton(tr("Clear"), this);
    clear->setObjectName(QStringLiteral("ShortcutClear"));
    auto* reset = new QPushButton(tr("Default"), this);
    reset->setObjectName(QStringLiteral("ShortcutDefault"));
    auto* resetAll = new QPushButton(tr("All defaults"), this);
    resetAll->setObjectName(QStringLiteral("ShortcutDefaultAll"));
    m_conflict = new QLabel(this);
    m_conflict->setObjectName(QStringLiteral("ShortcutConflict"));
    m_conflict->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

    fill(menus);
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* item) { choose(item); });
    connect(m_edit, &QKeySequenceEdit::keySequenceChanged, this,
            [this](const QKeySequence& keys) { setKeys(keys); });
    connect(clear, &QPushButton::clicked, this, [this] {
        m_edit->clear();
        setKeys(QKeySequence());
    });
    connect(reset, &QPushButton::clicked, this, [this] {
        if (const auto it = m_actions.find(m_tree->currentItem()); it != m_actions.end()) {
            m_edit->setKeySequence(defaultShortcut(it->second));
            setKeys(defaultShortcut(it->second));
        }
    });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        for (const auto& [item, action] : m_actions)
            item->setText(1, defaultShortcut(action).toString(QKeySequence::NativeText));
        for (const auto& [item, action] : m_actions)
            item->setData(1, Qt::UserRole, defaultShortcut(action).toString());
        choose(m_tree->currentItem());
        showConflicts();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("Shortcut"), this));
    row->addWidget(m_edit, 1);
    row->addWidget(clear);
    row->addWidget(reset);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tree, 1);
    layout->addLayout(row);
    layout->addWidget(m_conflict);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(resetAll);
    bottom->addStretch();
    bottom->addWidget(buttons);
    layout->addLayout(bottom);
    resize(560, 600);
}

void ShortcutsDialog::fill(QMenuBar* menus) {
    // each menu a branch, its named commands below (submenus nested)
    std::function<void(QMenu*, QTreeWidgetItem*)> add = [&](QMenu* menu, QTreeWidgetItem* parent) {
        for (QAction* a : menu->actions()) {
            if (a->isSeparator())
                continue;
            if (QMenu* sub = a->menu()) {
                auto* branch = new QTreeWidgetItem(parent, {plain(a->text())});
                add(sub, branch);
                if (branch->childCount() == 0)
                    delete branch;
                continue;
            }
            if (a->objectName().isEmpty() || a->text().isEmpty())
                continue;
            auto* item = new QTreeWidgetItem(
                parent, {plain(a->text()), a->shortcut().toString(QKeySequence::NativeText)});
            item->setData(0, Qt::UserRole, a->objectName());
            item->setData(1, Qt::UserRole, a->shortcut().toString());
            m_actions[item] = a;
        }
    };
    for (QAction* top : menus->actions())
        if (QMenu* menu = top->menu()) {
            auto* branch = new QTreeWidgetItem(m_tree, {plain(top->text())});
            add(menu, branch);
            if (branch->childCount() == 0)
                delete branch;
        }
    m_tree->expandAll();
}

void ShortcutsDialog::choose(QTreeWidgetItem* item) {
    const bool command = m_actions.count(item) != 0;
    m_edit->setEnabled(command);
    const QSignalBlocker block(m_edit);
    m_edit->setKeySequence(command ? QKeySequence(item->data(1, Qt::UserRole).toString())
                                   : QKeySequence());
}

void ShortcutsDialog::setKeys(const QKeySequence& keys) {
    QTreeWidgetItem* item = m_tree->currentItem();
    if (m_actions.count(item) == 0)
        return;
    item->setData(1, Qt::UserRole, keys.toString());
    item->setText(1, keys.toString(QKeySequence::NativeText));
    showConflicts();
}

void ShortcutsDialog::showConflicts() {
    // the same keys for two commands: both shown red, and named
    std::map<QString, std::vector<QTreeWidgetItem*>> byKeys;
    for (const auto& [item, action] : m_actions) {
        item->setForeground(1, palette().color(QPalette::Text));
        const QString keys = item->data(1, Qt::UserRole).toString();
        if (!keys.isEmpty())
            byKeys[keys].push_back(item);
    }
    QStringList conflicts;
    for (const auto& [keys, items] : byKeys) {
        if (items.size() < 2)
            continue;
        QStringList names;
        for (QTreeWidgetItem* i : items) {
            i->setForeground(1, errorTextColor());
            names << i->text(0);
        }
        conflicts << tr("%1 is used by: %2")
                         .arg(QKeySequence(keys).toString(QKeySequence::NativeText),
                              names.join(QStringLiteral(", ")));
    }
    m_conflict->setText(conflicts.join(QLatin1Char('\n')));
}

void ShortcutsDialog::accept() {
    // (kept: those differing from the defaults)
    std::map<QString, QString> keys = chosen();
    for (const auto& [item, action] : m_actions) {
        const QKeySequence k(item->data(1, Qt::UserRole).toString());
        if (k == defaultShortcut(action))
            keys.erase(action->objectName());
        else
            keys[action->objectName()] = k.toString(QKeySequence::PortableText);
    }
    QStringList list;
    for (const auto& [name, k] : keys)
        list << name + QLatin1Char('=') + k;
    Preferences::instance().setValue(QStringLiteral("shortcuts"), list);
    QDialog::accept();
}

} // namespace feusz::app
