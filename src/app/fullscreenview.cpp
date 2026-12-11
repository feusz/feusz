// SPDX-License-Identifier: GPL-3.0-or-later
#include "fullscreenview.h"

#include "core/document.h"
#include "core/widget.h"
#include "pageview.h"

#include <QToolBar>
#include <QVBoxLayout>

namespace feusz::app {

FullScreenView::FullScreenView(Document* doc, const QString& pagePath, QWidget* parent)
    : QWidget(parent, Qt::Window), m_doc(doc) {
    setObjectName(QStringLiteral("FullScreenView"));
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Full screen - Feusz"));

    m_view = new PageView(doc, this);
    m_view->setPagePath(pagePath);
    // Veusz resizeEvent(): the page fills the screen
    m_view->setFit(PageView::Fit::Page);

    // Veusz: close, then the zoom and page actions
    auto* toolbar = new QToolBar(tr("Full screen toolbar"), this);
    toolbar->setObjectName(QStringLiteral("FullScreenToolbar"));
    // (Veusz keyPressEvent(): Escape closes; Feusz: the page keys turn pages)
    toolbar->addAction(tr("Close"), QKeySequence(Qt::Key_Escape), this, &QWidget::close);
    toolbar->addSeparator();
    toolbar->addAction(tr("Zoom 1:1"), this, [this] { m_view->setZoomFactor(1); });
    toolbar->addAction(tr("Zoom In"), this, [this] { m_view->zoomIn(); });
    toolbar->addAction(tr("Zoom Out"), this, [this] { m_view->zoomOut(); });
    toolbar->addAction(tr("Zoom to width"), this, [this] { m_view->setFit(PageView::Fit::Width); });
    toolbar->addAction(tr("Zoom to height"), this,
                       [this] { m_view->setFit(PageView::Fit::Height); });
    toolbar->addAction(tr("Zoom to page"), this, [this] { m_view->setFit(PageView::Fit::Page); });
    toolbar->addSeparator();
    toolbar->addAction(tr("Previous page"), QKeySequence(Qt::Key_PageUp), this,
                       [this] { showPage(-1); });
    toolbar->addAction(tr("Next page"), QKeySequence(Qt::Key_PageDown), this,
                       [this] { showPage(1); });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(toolbar);
    layout->addWidget(m_view, 1);
    m_view->setFocus();
}

void FullScreenView::showPage(int step) {
    QStringList pages;
    for (const auto& c : m_doc->root()->children())
        if (c->typeName() == QLatin1String("page"))
            pages << c->path();
    const qsizetype page = pages.indexOf(m_view->pagePath()) + step;
    if (page >= 0 && page < pages.size())
        m_view->setPagePath(pages[page]);
}

} // namespace feusz::app
