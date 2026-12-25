// SPDX-License-Identifier: GPL-3.0-or-later
#include "commandsearch.h"

#include <QAction>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

namespace {

// a menu's text without its mark of a key, "&" or "(&F)", and the dots
QString plainText(const QAction* a) {
    static const QRegularExpression key(QStringLiteral("\\(&.\\)"));
    QString s = a->text();
    s.remove(key);
    s.replace(QLatin1String("&&"), QStringLiteral("\x01"));
    s.remove(QLatin1Char('&'));
    s.replace(QLatin1Char('\x01'), QLatin1Char('&'));
    return s.trimmed();
}

void collect(QMenu* menu, const QString& path, QList<CommandSearch::Entry>& out) {
    // (filled or enabled as it is opened)
    emit menu->aboutToShow();
    for (QAction* a : menu->actions()) {
        if (a->isSeparator() || !a->isVisible() || a->text().isEmpty())
            continue;
        const QString text = plainText(a);
        if (QMenu* sub = a->menu()) {
            collect(sub, path + QStringLiteral(" › ") + text, out);
            continue;
        }
        CommandSearch::Entry e;
        e.text = text;
        e.detail = path;
        e.keys = a->shortcut().toString(QKeySequence::NativeText);
        e.also = a->objectName();
        if (!a->isEnabled())
            e.why = a->data().toString().isEmpty() || !a->objectName().isEmpty()
                        ? CommandSearch::tr("not possible with what is chosen now")
                        : CommandSearch::tr("choose a widget it can be added to first");
        e.run = [p = QPointer<QAction>(a)] {
            if (p)
                p->trigger();
        };
        out << e;
    }
}

} // namespace

QList<CommandSearch::Entry> CommandSearch::commandsOf(QMenuBar* bar) {
    QList<Entry> out;
    for (const QAction* a : bar->actions())
        if (a->menu())
            collect(a->menu(), plainText(a), out);
    return out;
}

CommandSearch::CommandSearch(QList<Entry> entries, QWidget* parent)
    : QDialog(parent), m_entries(std::move(entries)) {
    setObjectName(QStringLiteral("CommandSearch"));
    setWindowTitle(tr("Find a Command"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto* l = new QVBoxLayout(this);
    m_edit = new QLineEdit(this);
    m_edit->setPlaceholderText(tr("A command, a widget, a dataset, a variable, a function…"));
    m_edit->setClearButtonEnabled(true);
    m_list = new QListWidget(this);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setUniformItemSizes(true);
    l->addWidget(m_edit);
    l->addWidget(m_list, 1);
    resize(fontMetrics().averageCharWidth() * 80, fontMetrics().height() * 24);
    m_edit->installEventFilter(this);
    connect(m_edit, &QLineEdit::textChanged, this, &CommandSearch::fill);
    connect(m_edit, &QLineEdit::returnPressed, this, &CommandSearch::runCurrent);
    connect(m_list, &QListWidget::itemClicked, this, &CommandSearch::runCurrent);
    fill();
}

QList<int> CommandSearch::found(const QString& text) const {
    const QStringList words = text.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    std::vector<std::pair<int, int>> ranked;
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        const QString all = e.text + QLatin1Char(' ') + e.detail + QLatin1Char(' ') + e.also;
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) {
                return all.contains(w, Qt::CaseInsensitive);
            }))
            continue;
        int rank = 0;
        if (!words.isEmpty()) {
            if (e.text.startsWith(words.first(), Qt::CaseInsensitive))
                rank = 0;
            else if (e.text.contains(QLatin1Char(' ') + words.first(), Qt::CaseInsensitive) ||
                     e.text.contains(QLatin1Char('/') + words.first(), Qt::CaseInsensitive))
                rank = 1;
            else
                rank = e.text.contains(words.first(), Qt::CaseInsensitive) ? 2 : 3;
        }
        // (what can be done before what cannot)
        ranked.emplace_back(rank * 2 + (e.why.isEmpty() ? 0 : 1), i);
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    QList<int> out;
    for (const auto& r : ranked)
        out << r.second;
    return out;
}

void CommandSearch::fill() {
    m_list->clear();
    for (int i : found(m_edit->text())) {
        const Entry& e = m_entries[i];
        QString text = e.text + QStringLiteral("  —  ") + e.detail;
        if (!e.keys.isEmpty())
            text += QStringLiteral("  (%1)").arg(e.keys);
        if (!e.why.isEmpty())
            text += QStringLiteral("  [%1]").arg(e.why);
        auto* item = new QListWidgetItem(text, m_list);
        item->setData(Qt::UserRole, i);
        if (!e.why.isEmpty())
            item->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
    }
    m_list->setCurrentRow(0);
}

void CommandSearch::runCurrent() {
    const QListWidgetItem* item = m_list->currentItem();
    if (!item)
        return;
    const Entry e = m_entries[item->data(Qt::UserRole).toInt()];
    if (!e.why.isEmpty())
        return; // (it says why)
    // (after this is gone: the command may open a dialog of its own)
    QTimer::singleShot(0, parentWidget(), e.run);
    accept();
}

bool CommandSearch::eventFilter(QObject* o, QEvent* e) {
    if (o == m_edit && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(e)->key();
        const int step = key == Qt::Key_Down       ? 1
                         : key == Qt::Key_Up       ? -1
                         : key == Qt::Key_PageDown ? 10
                         : key == Qt::Key_PageUp   ? -10
                                                   : 0;
        if (step && m_list->count()) {
            m_list->setCurrentRow(std::clamp(m_list->currentRow() + step, 0, m_list->count() - 1));
            return true;
        }
    }
    return QDialog::eventFilter(o, e);
}

} // namespace feusz::app
