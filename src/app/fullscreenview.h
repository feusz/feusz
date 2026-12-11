// SPDX-License-Identifier: GPL-3.0-or-later
// A page shown full screen (Veusz FullScreenPlotWindow in
// windows/plotwindow.py): fitted to the screen, with a toolbar to zoom,
// turn pages and close; Escape closes it.
#pragma once

#include <QWidget>

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class PageView;

class FullScreenView : public QWidget {
    Q_OBJECT

public:
    // `pagePath` is the page shown first. A separate window (child of
    // `parent` only for its lifetime); show it with showFullScreen().
    FullScreenView(Document* doc, const QString& pagePath, QWidget* parent = nullptr);

    PageView* pageView() const { return m_view; }
    // the page `step` pages on from the one shown, if there is one
    void showPage(int step);

private:
    Document* m_doc;
    PageView* m_view;
};

} // namespace feusz::app
