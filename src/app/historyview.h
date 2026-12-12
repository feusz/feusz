// SPDX-License-Identifier: GPL-3.0-or-later
// The undo history as a list (plan §8.2; Veusz has none): the document as
// it was (or as far back as is kept), each step that can be undone, then
// those that can be redone
// (greyed). Choosing an entry undoes or redoes back to just after it.
#pragma once

#include <QListWidget>

namespace feusz {
class Document;
}

namespace feusz::app {

class HistoryView : public QListWidget {
    Q_OBJECT

public:
    explicit HistoryView(Document* doc, QWidget* parent = nullptr);

    // Undo or redo until the steps up to entry `row` are done (0: none)
    void goTo(int row);

private:
    void refresh();

    Document* m_doc;
    bool m_moving = false;
};

} // namespace feusz::app
