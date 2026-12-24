// SPDX-License-Identifier: GPL-3.0-or-later
#include "consolewindow.h"

#include "python/runtime.h"
#include "uicolors.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

namespace feusz::app {

CommandEdit::CommandEdit(QWidget* parent) : QLineEdit(parent) {
    setToolTip(tr("Input a python expression here and press enter"));
    connect(this, &QLineEdit::returnPressed, this, [this] {
        // Veusz slotReturnPressed()
        const QString command = text();
        setText(QString());
        m_history << command;
        m_position = m_history.size();
        m_entered.clear();
        emit entered(command);
    });
}

void CommandEdit::keyPressEvent(QKeyEvent* event) {
    // Veusz keyPressEvent(): the previous or next command starting with
    // what was typed
    QLineEdit::keyPressEvent(event);
    const int key = event->key();
    if (key != Qt::Key_Up && key != Qt::Key_Down)
        return;
    QString prefix;
    if (isModified()) {
        prefix = text();
        m_position = m_history.size();
    } else {
        prefix = m_entered;
    }
    const qsizetype step = key == Qt::Key_Up ? -1 : 1;
    qsizetype pos = m_position + step;
    while (pos < m_history.size()) {
        if (pos < 0)
            return;
        if (m_history[pos].startsWith(prefix))
            break;
        pos += step;
    }
    if (pos >= m_history.size()) {
        // back to what was typed
        m_position = m_history.size();
        setText(m_entered);
        return;
    }
    m_position = pos;
    if (isModified())
        m_entered = prefix;
    setText(m_history[pos]);
}

ConsoleWindow::ConsoleWindow(Document* doc, QWidget* parent)
    : QDockWidget(tr("Console"), parent), m_console(std::make_unique<python::Console>(*doc)) {
    setObjectName(QStringLiteral("ConsoleDock"));
    auto* box = new QWidget(this);
    setWidget(box);
    auto* layout = new QVBoxLayout(box);
    const int s = layout->contentsMargins().left() / 4;
    layout->setContentsMargins(s, s, s, s);
    layout->setSpacing(s);

    // (mostly) hidden notice
    m_hiddenNotice = new QLabel(box);
    m_hiddenNotice->setWordWrap(true);
    m_hiddenNotice->hide();
    layout->addWidget(m_hiddenNotice);

    m_output = new QTextEdit(box);
    m_output->setObjectName(QStringLiteral("ConsoleOutput"));
    m_output->setReadOnly(true);
    // Veusz introtext
    QString intro =
        tr("Welcome to <b><font color=\"#a000a0\">Feusz %1</font></b> --- a scientific "
           "plotting application, based on Veusz.<br>"
           "Feusz comes with ABSOLUTELY NO WARRANTY. Feusz is Free Software, and you are<br>"
           "welcome to redistribute it under the terms of the GNU General Public License,<br>"
           "version 3 or later.<br>"
           "This window is a Python command line console and acts as a calculator.<br>")
            .arg(QApplication::applicationVersion().toHtmlEscaped());
    if (darkScheme()) // (Feusz: a lighter colour, not part of the translations)
        intro.replace(QLatin1String("#a000a0"), QLatin1String("#d58fe0"));
    m_output->insertHtml(intro);
    layout->addWidget(m_output, 1);

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    m_prompt = new QLabel(QStringLiteral(">>>"), box);
    m_prompt->setObjectName(QStringLiteral("ConsolePrompt"));
    m_input = new CommandEdit(box);
    m_input->setObjectName(QStringLiteral("ConsoleInput"));
    row->addWidget(m_prompt);
    row->addWidget(m_input, 1);
    layout->addLayout(row);
    m_input->setFocus();
    connect(m_input, &CommandEdit::entered, this, &ConsoleWindow::enter);

    if (const QString e = m_console->startError(); !e.isEmpty())
        append(e + QLatin1Char('\n'), Style::Error);
}

ConsoleWindow::~ConsoleWindow() = default;

void ConsoleWindow::setDocument(Document* doc) {
    m_console->setDocument(*doc);
}

void ConsoleWindow::append(const QString& text, Style style) {
    // Veusz appendOutput(), with its default colours for errors and
    // commands
    QTextCursor cursor = m_output->textCursor();
    cursor.movePosition(QTextCursor::End);
    QTextCharFormat fmt = cursor.charFormat();
    if (style == Style::Error)
        fmt.setForeground(uiColor(QStringLiteral("error")));
    else if (style == Style::Command)
        fmt.setForeground(uiColor(QStringLiteral("command")));
    else
        fmt.clearForeground();
    cursor.insertText(text, fmt);
    m_output->setTextCursor(cursor);
    m_output->ensureCursorVisible();
}

void ConsoleWindow::checkVisible() {
    // Veusz checkVisible(): shown for a while if hidden
    if (!isHidden())
        return;
    m_hiddenNotice->setText(tr("This window will shortly disappear. You can bring it back by "
                               "selecting View, Windows, Console on the menu."));
    QTimer::singleShot(5000, this, [this] {
        m_hiddenNotice->hide();
        hide();
    });
    show();
    m_hiddenNotice->show();
}

void ConsoleWindow::enter(const QString& command) {
    // Veusz slotEnter()
    const QString text = m_building + QLatin1Char('\n') + command;
    const bool complete = m_console->isComplete(text);
    const QString prompt = m_building.isEmpty() ? QStringLiteral(">>>") : QStringLiteral("...");
    append(QStringLiteral("%1 %2\n").arg(prompt, command), Style::Command);
    const bool indented = !command.isEmpty() && !m_building.isEmpty() &&
                          (command[0] == QLatin1Char(' ') || command[0] == QLatin1Char('\t'));
    if (!complete || indented) {
        m_building = text;
        m_prompt->setText(QStringLiteral("..."));
        return;
    }
    m_building.clear();
    m_prompt->setText(QStringLiteral(">>>"));
    m_console->run(text, [this](const QString& out, bool error) {
        checkVisible();
        append(out, error ? Style::Error : Style::Normal);
    });
}

} // namespace feusz::app
