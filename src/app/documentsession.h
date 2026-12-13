// SPDX-License-Identifier: GPL-3.0-or-later
// One document open in a window, with everything bound to it (review
// 9eb892f #12, 33df658 #17): the views, docks and dialogs given the
// document are made and owned here, so opening another document closes
// them all, before the document they point at goes.
#pragma once

#include "core/commandinterface.h"
#include "core/document.h"

#include <QPointer>
#include <QWidget>

#include <memory>
#include <utility>
#include <vector>

namespace feusz::app {

class DocumentSession {
public:
    explicit DocumentSession(std::unique_ptr<Document> doc);
    // closes what is still open, then the document goes
    ~DocumentSession();
    DocumentSession(const DocumentSession&) = delete;
    DocumentSession& operator=(const DocumentSession&) = delete;

    Document& document() { return *m_doc; }
    const Document& document() const { return *m_doc; }
    CommandInterface& commands() { return *m_ci; }

    // `widget`, deleted when the session closes. Widgets are deleted in
    // the reverse of the order they were bound in: bind what others use
    // (such as a dock whose pane a view uses) before them.
    template <class T> T* bind(T* widget) {
        std::erase_if(m_bound, [](const QPointer<QWidget>& w) { return w.isNull(); });
        m_bound.emplace_back(widget);
        return widget;
    }
    // a widget made with this document, `new T(&document(), args...)`,
    // and bound: the way to give the document to a view or a dialog
    template <class T, class... Args> T* make(Args&&... args) {
        return bind(new T(m_doc.get(), std::forward<Args>(args)...));
    }
    // the bound widgets deleted (latest first) and the command interface
    // gone; the document stays until the session is destroyed
    void close();
    // how many bound widgets are open (for tests)
    int openCount() const;

private:
    std::unique_ptr<Document> m_doc;
    std::unique_ptr<CommandInterface> m_ci;
    std::vector<QPointer<QWidget>> m_bound;
};

} // namespace feusz::app
