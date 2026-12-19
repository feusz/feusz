// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QHeaderView>
#include <QObject>
#include <QTreeView>

namespace feusz::app {

// (Feusz, Veusz #430) the first column of a tree, the names, dragged wider
// or narrower by the user; until they do, it fits the names shown. The
// columns after it are what is left over, the view scrolling sideways
// when the names need more.
class NameColumnFit final : public QObject {
public:
    explicit NameColumnFit(QTreeView* view) : QObject(view), m_view(view) {
        QHeaderView* h = view->header();
        h->setSectionResizeMode(0, QHeaderView::Interactive);
        connect(h, &QHeaderView::sectionResized, this, [this](int logical, int, int) {
            if (logical == 0 && !m_fitting)
                m_userSized = true;
        });
    }

    // the column fitted to the names shown, unless the user sized it
    void fit() {
        if (m_userSized)
            return;
        m_fitting = true;
        m_view->resizeColumnToContents(0);
        m_fitting = false;
    }

    bool userSized() const { return m_userSized; }

    // A change of size not made by the user (e.g. Qt keeping the column
    // as wide as its minimum).
    template <class F> void quietly(F&& f) {
        m_fitting = true;
        f();
        m_fitting = false;
    }

private:
    QTreeView* m_view;
    bool m_fitting = false;
    bool m_userSized = false;
};

} // namespace feusz::app
