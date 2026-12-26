// SPDX-License-Identifier: GPL-3.0-or-later
// The Python console (Veusz windows/consolewindow.py): a command line
// running Python statements and document commands, with their output.
// Only in builds with the embedded Python.
#pragma once

#include <QDockWidget>
#include <QPlainTextEdit>
#include <QStringList>

#include <functional>
#include <memory>

class QCompleter;
class QLabel;
class QStringListModel;
class QTextEdit;
class QToolButton;

namespace feusz {
class Document;
namespace python {
class Console;
} // namespace python
} // namespace feusz

namespace feusz::app {

// Veusz _CommandEdit: what is typed, with a history of what was entered,
// searched by its beginning with the up and down keys. Feusz (knowledge.md
// §3.1): of several lines, growing with them; Return enters what is whole
// and else goes to a new line, Shift+Return is always a new line, and
// Ctrl+Return always enters; what is pasted is not run. Tab completes.
class CommandEdit : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit CommandEdit(QWidget* parent = nullptr);

    QString text() const { return toPlainText(); }
    void setText(const QString& text); // (the cursor at its end; may be undone)

    // whether Return enters a text (else a new line is begun)
    std::function<bool(const QString& text)> isWhole;
    // what the text before the cursor may go on as: the names, and how many
    // characters before the cursor they replace
    struct Completions {
        qsizetype typed = 0;
        QStringList names;
    };
    std::function<Completions(const QString& before)> completions;
    void complete();
    QCompleter* completer() const { return m_completer; }

    const QStringList& history() const { return m_history; }

signals:
    void entered(const QString& command);
    void stopRequested(); // (Escape, or Ctrl+C with nothing selected)

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void enter();
    void newLine();
    bool recall(int step); // whether the key was for the history
    void fitHeight();
    void insertCompletion(const QString& name);

    QStringList m_history;
    qsizetype m_position = 0;
    QString m_entered; // what was typed before going through the history
    bool m_recalled = false; // the text is one of the history, as it was
    QCompleter* m_completer;
    QStringListModel* m_names;
    qsizetype m_typed = 0;
};

class ConsoleWindow : public QDockWidget {
    Q_OBJECT

public:
    explicit ConsoleWindow(Document* doc, QWidget* parent = nullptr);
    ~ConsoleWindow() override;

    // Commands act on `doc` from now on; the console's variables are kept
    void setDocument(Document* doc);
    // the document's name, in the title of a window of its own
    void setDocumentName(const QString& name);
    // Veusz slotEnter(): `command` (of one or more lines) run; one step of
    // the document's history
    void enter(const QString& command);

    QTextEdit* output() const { return m_output; }
    CommandEdit* input() const { return m_input; }
    // (knowledge.md §3.1) what is entered runs on a thread of its own: enter()
    // waits this long (ms; -1: until the end) before it goes on by itself.
    // Default 100
    static void setWait(int ms);
    bool isRunning() const;
    void stop();
    bool waitDone(int ms = -1);
    // a Python file run on the document shown, as one step; again the last
    void runFile(const QString& filename);
    void runFileDialog();
    void runFileAgain();
    const QString& lastFile() const { return m_file; }

    // text added to the output (the data picker's points)
    void appendText(const QString& text) { append(text, Style::Normal); }
    void focusInput();

    // what may follow the text before the cursor: in a string the paths of
    // widgets and settings and the names of data, else Python's names
    CommandEdit::Completions completions(const QString& before) const;
    // (knowledge.md §3.1) what is done in the window told as commands too, as
    // it is done; what cannot be written as one as a comment
    void setTells(bool on);
    bool tells() const { return m_tells; }
    // what was entered, and told, as a Python file; what failed or was
    // undone since as comments
    QString script() const;
    // a window like the main one, which may be behind it, or in it again
    void setDetached(bool on);

signals:
    void runningChanged(bool running);
    // something failed (told on the console's button while it is hidden)
    void failed();
    void fileChanged(const QString& filename); // (lastFile())

private:
    enum class Style { Normal, Error, Command, Told };
    void append(const QString& text, Style style);
    void saveScript();
    void follow(); // the document's steps
    void begin(const QString& text, const QString& filename, std::function<void(bool)> finished);
    void updateTitle();

    Document* m_doc;
    std::unique_ptr<python::Console> m_console;
    QTextEdit* m_output;
    CommandEdit* m_input;
    QLabel* m_prompt;
    QAction *m_detach, *m_again;
    QToolButton* m_stop;
    QString m_file;
    QString m_documentName;
    struct Entered {
        QString text;
        bool done = false;
        bool window = false; // (told, not entered)
        int steps = 0, undone = 0; // (of the document's history)
    };
    QList<Entered> m_entered;
    qsizetype m_running = -1; // (of m_entered)
    // whose steps the document's are, those to undo and to redo; -1: none's
    QList<qsizetype> m_steps, m_undone;
    bool m_tells = false;
};

} // namespace feusz::app
