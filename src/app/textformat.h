// SPDX-License-Identifier: GPL-3.0-or-later
// Buttons formatting a label's text with Veusz' markup (Veusz PR #840,
// "LabPlot-style label formatting toolbar", taken in as the plan §8.2
// says, its gaps filled): bold, italic, underline, superscript,
// subscript, a fraction, a size, a colour, and palettes of Greek letters
// and symbols, each wrapping the selected text (or put in at the cursor)
// as one step that can be undone. Ctrl+B, Ctrl+I and Ctrl+U do the same.
#pragma once

#include <QStringList>
#include <QWidget>

class QKeyEvent;
class QMenu;

namespace feusz::app {

class TextFormatBar : public QWidget {
    Q_OBJECT

public:
    // for `target`, a QTextEdit or QLineEdit
    explicit TextFormatBar(QWidget* target, QWidget* parent = nullptr);

    // the selection in `target` wrapped by `prefix` and `suffix` (the
    // cursor after `prefix` if nothing is selected), undoable
    static void wrap(QWidget* target, const QString& prefix, const QString& suffix);
    // Ctrl+B, Ctrl+I or Ctrl+U on `target`: wrapped; whether it was one
    static bool formatKey(QWidget* target, QKeyEvent* event);

    // the palettes' markup, all of it known to the text renderer
    static const QStringList& greekLetters();
    static const QStringList& symbols();
    // the sizes (pt) and colours offered
    static const QList<int>& sizes();
    static const QStringList& colors();

private:
    QMenu* palette(const QStringList& names, const QString& objectName);

    QWidget* m_target;
};

} // namespace feusz::app
