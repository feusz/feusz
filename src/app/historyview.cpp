// SPDX-License-Identifier: GPL-3.0-or-later
#include "historyview.h"

#include "core/document.h"
#include "core/error.h"

#include <QSignalBlocker>

namespace feusz::app {

HistoryView::HistoryView(Document* doc, QWidget* parent) : QListWidget(parent), m_doc(doc) {
    setObjectName(QStringLiteral("HistoryView"));
    setSelectionMode(QAbstractItemView::SingleSelection);
    connect(m_doc, &Document::historyChanged, this, &HistoryView::refresh);
    connect(this, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_moving && row >= 0)
            goTo(row);
    });
    refresh();
}

void HistoryView::goTo(int row) {
    m_moving = true;
    struct Reset {
        bool& b;
        ~Reset() { b = false; }
    } reset{m_moving};
    const int done = int(m_doc->undoDescriptions().size());
    try {
        for (int i = done; i > row && m_doc->canUndo(); --i)
            m_doc->undo();
        for (int i = done; i < row && m_doc->canRedo(); ++i)
            m_doc->redo();
    } catch (const Error&) {
        // (a step that cannot be redone: the history stops there)
    }
    m_moving = false;
    refresh();
}

void HistoryView::refresh() {
    if (m_moving)
        return;
    const QSignalBlocker block(this);
    clear();
    // (the first steps may have been forgotten, beyond the limits)
    addItem(m_doc->historyTrimmed() ? tr("(earlier steps forgotten)") : tr("(original)"));
    const QStringList undo = m_doc->undoDescriptions();
    for (const QString& d : undo)
        addItem(d);
    for (const QString& d : m_doc->redoDescriptions()) {
        auto* item = new QListWidgetItem(d, this);
        item->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
    }
    setCurrentRow(int(undo.size()));
}

} // namespace feusz::app
