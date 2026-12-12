// SPDX-License-Identifier: GPL-3.0-or-later
// The Python console (Veusz windows/consolewindow.py): a command line
// running Python statements and document commands, with their output.
// Only in builds with the embedded Python.
#pragma once

#include <QDockWidget>
#include <QLineEdit>

#include <memory>

class QLabel;
class QTextEdit;

namespace feusz {
class Document;
namespace python {
class Console;
} // namespace python
} // namespace feusz

namespace feusz::app {

// Veusz _CommandEdit: a line edit with a history of the commands
// entered, searched by prefix with the up and down keys
class CommandEdit : public QLineEdit {
    Q_OBJECT

public:
    explicit CommandEdit(QWidget* parent = nullptr);

signals:
    void entered(const QString& command);

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    QStringList m_history;
    qsizetype m_position = 0;
    QString m_entered; // what was typed before going through the history
};

class ConsoleWindow : public QDockWidget {
    Q_OBJECT

public:
    explicit ConsoleWindow(Document* doc, QWidget* parent = nullptr);
    ~ConsoleWindow() override;

    // Commands act on `doc` from now on; the console's variables are kept
    void setDocument(Document* doc);
    // Veusz slotEnter(): a line typed (statements of several lines are
    // collected until they are complete)
    void enter(const QString& command);

    QTextEdit* output() const { return m_output; }
    CommandEdit* input() const { return m_input; }
    QLabel* prompt() const { return m_prompt; }
    // Veusz appendOutput(text, 'error'): text added to the output, as
    // errors are (the data picker's points)
    void appendError(const QString& text) { append(text, Style::Error); }

private:
    enum class Style { Normal, Error, Command };
    void append(const QString& text, Style style);
    void checkVisible();

    std::unique_ptr<python::Console> m_console;
    QTextEdit* m_output;
    CommandEdit* m_input;
    QLabel* m_prompt;
    QLabel* m_hiddenNotice;
    QString m_building; // the lines of an unfinished statement
};

} // namespace feusz::app
