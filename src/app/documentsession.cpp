// SPDX-License-Identifier: GPL-3.0-or-later
#include "documentsession.h"

#include <algorithm>

namespace feusz::app {

DocumentSession::DocumentSession(std::unique_ptr<Document> doc)
    : m_doc(std::move(doc)), m_ci(std::make_unique<CommandInterface>(*m_doc)) {}

DocumentSession::~DocumentSession() { close(); }

void DocumentSession::close() {
    // (one at a time, latest first: deleting one can delete others bound
    // after it, which the QPointers then skip)
    while (!m_bound.empty()) {
        QPointer<QWidget> w = m_bound.back();
        m_bound.pop_back();
        delete w.data();
    }
    m_ci.reset();
}

int DocumentSession::openCount() const {
    return int(std::count_if(m_bound.begin(), m_bound.end(),
                             [](const QPointer<QWidget>& w) { return !w.isNull(); }));
}

} // namespace feusz::app
