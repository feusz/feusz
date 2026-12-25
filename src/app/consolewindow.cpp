// SPDX-License-Identifier: GPL-3.0-or-later
#include "consolewindow.h"

#include "core/document.h"
#include "core/operations.h"
#include "core/preferences.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/widget.h"
#include "icons.h"
#include "python/runtime.h"
#include "uicolors.h"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QScrollBar>
#include <QStringDecoder>
#include <QStringListModel>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace feusz::app {

namespace {

constexpr int kMostLines = 8; // (the input's; more are scrolled)

QFont fixedFont() { return QFontDatabase::systemFont(QFontDatabase::FixedFont); }

} // namespace

CommandEdit::CommandEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setToolTip(tr("Python or a command. Return runs it, or begins a new line if it is not whole; "
                  "Shift+Return is a new line, Ctrl+Return runs. Tab completes; Up and Down "
                  "bring back what was entered."));
    setFont(fixedFont());
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    m_names = new QStringListModel(this);
    m_completer = new QCompleter(m_names, this);
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    connect(m_completer, qOverload<const QString&>(&QCompleter::activated), this,
            &CommandEdit::insertCompletion);
    connect(this, &QPlainTextEdit::textChanged, this, [this] {
        m_recalled = false;
        fitHeight();
    });
    fitHeight();
}

void CommandEdit::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        fitHeight();
}

void CommandEdit::fitHeight() {
    const int lines = std::clamp(document()->blockCount(), 1, kMostLines);
    setFixedHeight(int(std::ceil(lines * QFontMetricsF(font()).lineSpacing() +
                                 2 * document()->documentMargin() + 2 * frameWidth())));
}

void CommandEdit::setText(const QString& text) {
    QTextCursor c(document());
    c.select(QTextCursor::Document);
    c.insertText(text);
    setTextCursor(c);
}

void CommandEdit::enter() {
    // Veusz slotReturnPressed()
    const QString command = text();
    clear();
    if (!command.trimmed().isEmpty() && (m_history.isEmpty() || m_history.last() != command))
        m_history << command;
    m_position = m_history.size();
    m_entered.clear();
    emit entered(command);
}

void CommandEdit::newLine() {
    // (as far in as the line before, further after a colon)
    QTextCursor c = textCursor();
    const QString line = c.block().text().left(c.positionInBlock());
    qsizetype in = 0;
    while (in < line.size() && line[in].isSpace())
        ++in;
    QString indent = line.left(in);
    if (line.trimmed().endsWith(QLatin1Char(':')))
        indent += QStringLiteral("    ");
    c.insertText(QLatin1Char('\n') + indent);
    setTextCursor(c);
    ensureCursorVisible();
}

bool CommandEdit::recall(int step) {
    // Veusz keyPressEvent(): the previous or next command starting with
    // what was typed
    const QTextCursor c = textCursor();
    if (step < 0 ? c.blockNumber() > 0 : c.blockNumber() < blockCount() - 1)
        return false; // (within the lines)
    if (!m_recalled) {
        m_entered = text();
        m_position = m_history.size();
    }
    qsizetype pos = m_position + step;
    while (pos >= 0 && pos < m_history.size() && !m_history[pos].startsWith(m_entered))
        pos += step;
    if (pos < 0)
        return true;
    // (at the end: back to what was typed)
    m_position = std::min(pos, m_history.size());
    setText(m_position < m_history.size() ? m_history[m_position] : m_entered);
    if (step < 0 && blockCount() > 1) {
        // (the key again goes on back)
        QTextCursor first = textCursor();
        first.movePosition(QTextCursor::Start);
        first.movePosition(QTextCursor::EndOfBlock);
        setTextCursor(first);
    }
    m_recalled = true;
    return true;
}

void CommandEdit::complete() {
    if (!completions)
        return;
    const QTextCursor c = textCursor();
    const Completions found = completions(text().left(c.position()));
    if (found.names.isEmpty())
        return;
    m_typed = found.typed;
    // as far as they are the same
    QString common = found.names.first();
    for (const QString& n : found.names) {
        qsizetype same = 0;
        while (same < std::min(n.size(), common.size()) && n[same] == common[same])
            ++same;
        common.truncate(same);
    }
    if (common.size() > m_typed || found.names.size() == 1) {
        insertCompletion(common);
        m_typed = common.size();
    }
    if (found.names.size() == 1)
        return;
    m_names->setStringList(found.names);
    m_completer->setCompletionPrefix(common);
    QAbstractItemView* list = m_completer->popup();
    list->setCurrentIndex(m_completer->completionModel()->index(0, 0));
    QRect r = cursorRect();
    r.setWidth(list->sizeHintForColumn(0) + list->verticalScrollBar()->sizeHint().width() + 8);
    m_completer->complete(r);
}

void CommandEdit::insertCompletion(const QString& name) {
    QTextCursor c = textCursor();
    c.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, int(m_typed));
    c.insertText(name);
    setTextCursor(c);
}

void CommandEdit::keyPressEvent(QKeyEvent* event) {
    const int key = event->key();
    const auto mods = event->modifiers() & ~Qt::KeypadModifier;
    if (m_completer->popup()->isVisible()) {
        // (the list's own; anything else is typed, and it goes)
        if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape ||
            key == Qt::Key_Tab || key == Qt::Key_Backtab) {
            event->ignore();
            return;
        }
        m_completer->popup()->hide();
    }
    if ((mods == Qt::NoModifier && key == Qt::Key_Escape) ||
        (mods == Qt::ControlModifier && key == Qt::Key_C && !textCursor().hasSelection())) {
        emit stopRequested();
        return;
    }
    if (isReadOnly()) // (something runs)
        return QPlainTextEdit::keyPressEvent(event);
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        if (mods == Qt::ShiftModifier) {
            newLine();
        } else if (mods == Qt::ControlModifier) {
            enter();
        } else {
            // (among several lines, a new one; at their end, if whole)
            const QString all = text();
            const bool atEnd = blockCount() == 1 ||
                               QStringView(all).mid(textCursor().position()).trimmed().isEmpty();
            if (atEnd && (!isWhole || isWhole(all)))
                enter();
            else
                newLine();
        }
        return;
    }
    if (mods == Qt::NoModifier && (key == Qt::Key_Up || key == Qt::Key_Down) &&
        recall(key == Qt::Key_Up ? -1 : 1))
        return;
    if (mods == Qt::ControlModifier && key == Qt::Key_Space) {
        complete();
        return;
    }
    if (mods == Qt::NoModifier && key == Qt::Key_Tab) {
        // at the beginning of a line: further in
        const QTextCursor c = textCursor();
        if (!c.block().text().left(c.positionInBlock()).trimmed().isEmpty())
            complete();
        else if (text().isEmpty())
            QPlainTextEdit::focusNextPrevChild(true); // (out of it, by the key)
        else
            insertPlainText(QStringLiteral("    "));
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

ConsoleWindow::ConsoleWindow(Document* doc, QWidget* parent)
    : QDockWidget(tr("Console"), parent), m_doc(doc),
      m_console(std::make_unique<python::Console>(*doc)) {
    setObjectName(QStringLiteral("ConsoleDock"));
    auto* box = new QWidget(this);
    setWidget(box);
    auto* layout = new QVBoxLayout(box);
    const int s = layout->contentsMargins().left() / 4;
    layout->setContentsMargins(s, s, s, s);
    layout->setSpacing(s);

    m_output = new QTextEdit(box);
    m_output->setObjectName(QStringLiteral("ConsoleOutput"));
    m_output->setReadOnly(true);
    m_output->setFont(fixedFont());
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
    append(tr("Undo reverts what one entry did to the document (not Python's variables or files "
              "written).") +
               QLatin1Char('\n'),
           Style::Normal);
    layout->addWidget(m_output, 1);

    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    m_prompt = new QLabel(QStringLiteral(">>>"), box);
    m_prompt->setObjectName(QStringLiteral("ConsolePrompt"));
    m_prompt->setFont(fixedFont());
    m_input = new CommandEdit(box);
    m_input->setObjectName(QStringLiteral("ConsoleInput"));
    auto* menuButton = new QToolButton(box);
    menuButton->setObjectName(QStringLiteral("ConsoleMenu"));
    menuButton->setText(QStringLiteral("⋯"));
    menuButton->setToolTip(tr("The console's commands"));
    menuButton->setAutoRaise(true);
    menuButton->setPopupMode(QToolButton::InstantPopup);
    row->addWidget(m_prompt, 0, Qt::AlignTop);
    row->addWidget(m_input, 1);
    m_stop = new QToolButton(box);
    m_stop->setObjectName(QStringLiteral("ConsoleStop"));
    m_stop->setIcon(icon(QStringLiteral("feusz-stop")));
    m_stop->setText(tr("Stop"));
    m_stop->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_stop->setToolTip(tr("Stop what runs, at its next step (Esc)"));
    connect(m_stop, &QToolButton::clicked, this, &ConsoleWindow::stop);
    row->addWidget(m_stop, 0, Qt::AlignTop);
    m_stop->hide();
    row->addWidget(menuButton, 0, Qt::AlignTop);
    layout->addLayout(row);

    auto* menu = new QMenu(menuButton);
    const auto add = [&](const char* name, const QString& text, auto&& slot) {
        QAction* a = menu->addAction(text, this, slot);
        a->setObjectName(QLatin1String(name));
        return a;
    };
    add("ConsoleRunFile", tr("&Run a Python file…"), [this] { runFileDialog(); });
    m_again = add("ConsoleRunAgain", tr("Run it a&gain"), [this] { runFileAgain(); });
    m_again->setEnabled(false);
    menu->addSeparator();
    add("ConsoleClear", tr("&Clear the output"), [this] { m_output->clear(); });
    add("ConsoleCopy", tr("Copy the &output"),
        [this] { QApplication::clipboard()->setText(m_output->toPlainText()); });
    add("ConsoleSave", tr("&Save what was entered as a script…"), [this] { saveScript(); });
    menu->addSeparator();
    QAction* tell = add("ConsoleTells", tr("Show what is done in the &window as commands"), [] {});
    tell->setCheckable(true);
    tell->setToolTip(tr("To learn them and to make a script of them. What has no command is a "
                        "comment."));
    m_tells = Preferences::instance().value(QStringLiteral("console_tells")).toBool();
    tell->setChecked(m_tells);
    connect(tell, &QAction::toggled, this, &ConsoleWindow::setTells);
    menu->addSeparator();
    m_detach = add("ConsoleDetach", tr("&Detach as a window"), [this] { setDetached(!isFloating()); });
    menuButton->setMenu(menu);

    m_input->isWhole = [this](const QString& text) { return m_console->isComplete(text); };
    m_input->completions = [this](const QString& before) { return completions(before); };
    setFocusProxy(m_input);
    connect(m_input, &CommandEdit::entered, this, &ConsoleWindow::enter);
    connect(m_input, &CommandEdit::stopRequested, this, &ConsoleWindow::stop);
    // (not without end)
    m_output->document()->setMaximumBlockCount(20000);
    connect(this, &QDockWidget::topLevelChanged, this, [this] { updateTitle(); });

    follow();
    if (const QString e = m_console->startError(); !e.isEmpty())
        append(e + QLatin1Char('\n'), Style::Error);
}

ConsoleWindow::~ConsoleWindow() = default;

void ConsoleWindow::setDocument(Document* doc) {
    m_doc = doc;
    m_console->setDocument(*doc);
    if (!m_entered.isEmpty())
        m_entered << Entered{QStringLiteral("# (another document)"), true, true};
    follow();
}

void ConsoleWindow::setTells(bool on) {
    m_tells = on;
    Preferences::instance().setValue(QStringLiteral("console_tells"), on);
}

void ConsoleWindow::follow() {
    m_steps.clear();
    m_undone.clear();
    connect(m_doc, &Document::stepRecorded, this, [this](const Operation& op, bool joined) {
        m_undone.clear();
        qsizetype whose = -1;
        if (m_doc->inStepGroup()) {
            if (joined)
                return;
            whose = m_running;
        } else if (m_tells) {
            const QString text = op.commands().join(QLatin1Char('\n'));
            if (!text.isEmpty()) {
                append((text.size() > 1000 ? text.left(1000) + QStringLiteral("…") : text) +
                           QLatin1Char('\n'),
                       Style::Told);
                if (joined && !m_steps.isEmpty() && m_steps.last() >= 0 &&
                    m_entered[m_steps.last()].window) {
                    m_entered[m_steps.last()].text += QLatin1Char('\n') + text;
                    return;
                }
                m_entered << Entered{text, true, true};
                whose = m_entered.size() - 1;
            }
        }
        if (joined)
            return;
        m_steps << whose;
        if (whose >= 0)
            ++m_entered[whose].steps;
    });
    const auto moved = [this](QList<qsizetype>& from, QList<qsizetype>& to, int by,
                              const QString& what) {
        if (from.isEmpty())
            return; // (a step of before)
        const qsizetype whose = from.takeLast();
        to << whose;
        if (whose < 0)
            return;
        Entered& e = m_entered[whose];
        e.undone += by;
        if (m_tells)
            append(QStringLiteral("# %1: %2\n")
                       .arg(what, e.text.trimmed().section(QLatin1Char('\n'), 0, 0).left(60)),
                   Style::Told);
    };
    connect(m_doc, &Document::stepUndone, this,
            [this, moved] { moved(m_steps, m_undone, 1, tr("undone")); });
    connect(m_doc, &Document::stepRedone, this,
            [this, moved] { moved(m_undone, m_steps, -1, tr("done again")); });
}

void ConsoleWindow::setDocumentName(const QString& name) {
    m_documentName = name;
    updateTitle();
}

void ConsoleWindow::updateTitle() {
    setWindowTitle(isFloating() && !m_documentName.isEmpty()
                       ? tr("Console — %1").arg(m_documentName)
                       : tr("Console"));
    m_detach->setText(isFloating() ? tr("Put back in the main &window")
                                   : tr("&Detach as a window"));
}

void ConsoleWindow::setDetached(bool on) {
    setFloating(on);
    if (on) {
        // (Qt's floating docks are always above the main window; one worked
        // in for long is a window like others)
        setWindowFlags(Qt::Window | Qt::CustomizeWindowHint | Qt::WindowTitleHint |
                       Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint |
                       Qt::WindowCloseButtonHint);
        winId();
        if (QWindow* w = windowHandle())
            w->setTransientParent(nullptr);
    }
    show();
    if (on && windowHandle())
        windowHandle()->setTransientParent(nullptr);
    updateTitle();
    focusInput();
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
    else if (style == Style::Told)
        fmt.setForeground(palette().brush(QPalette::PlaceholderText));
    else
        fmt.clearForeground();
    cursor.insertText(text, fmt);
    m_output->setTextCursor(cursor);
    m_output->ensureCursorVisible();
}

void ConsoleWindow::focusInput() { m_input->setFocus(); }

void ConsoleWindow::enter(const QString& command) {
    // Veusz slotEnter()
    QString shown = command;
    append(QStringLiteral(">>> %1\n")
               .arg(shown.replace(QLatin1Char('\n'), QLatin1String("\n... "))),
           Style::Command);
    begin(command, {}, {});
}

namespace {
int g_consoleWait = 100;
}

void ConsoleWindow::setWait(int ms) { g_consoleWait = ms; }

bool ConsoleWindow::isRunning() const { return m_console->isRunning(); }

void ConsoleWindow::stop() { m_console->stop(); }

bool ConsoleWindow::waitDone(int ms) { return m_console->wait(ms); }

void ConsoleWindow::begin(const QString& text, const QString& filename,
                          std::function<void(bool)> finished) {
    const bool refused = isRunning(); // (it says so itself)
    if (!refused) {
        const QString file = pyReprString(filename);
        m_entered << Entered{
            filename.isEmpty() ? m_console->source(text)
                               : QStringLiteral("exec(compile(open(%1, encoding='utf-8').read(), "
                                                "%1, 'exec'))")
                                     .arg(file)};
        m_running = m_entered.size() - 1;
        emit runningChanged(true);
    }
    m_console->start(
        text,
        [this](const QString& out, bool error) {
            append(out, error ? Style::Error : Style::Normal);
        },
        [this, finished = std::move(finished), refused](bool done) {
            if (finished)
                finished(done);
            if (!refused) {
                m_entered[m_running].done = done;
                m_running = -1;
                m_input->setReadOnly(false);
                m_stop->hide();
                m_prompt->setText(QStringLiteral(">>>"));
                emit runningChanged(false);
            }
            if (!done)
                emit failed();
        },
        filename);
    if (refused || m_console->wait(g_consoleWait))
        return;
    // (it goes on by itself)
    m_input->setReadOnly(true);
    m_stop->show();
    m_prompt->setText(QStringLiteral("···"));
}

void ConsoleWindow::runFileDialog() {
    const QString name = QFileDialog::getOpenFileName(
        this, tr("Run Python File"), m_file.isEmpty() ? QString() : m_file,
        tr("Python scripts (*.py)") + QStringLiteral(";;") + tr("All files (*)"));
    if (!name.isEmpty())
        runFile(name);
}

void ConsoleWindow::runFileAgain() {
    if (!m_file.isEmpty())
        runFile(m_file);
}

void ConsoleWindow::runFile(const QString& filename) {
    m_file = QFileInfo(filename).absoluteFilePath();
    m_again->setEnabled(true);
    m_again->setText(tr("Run %1 a&gain").arg(QFileInfo(m_file).fileName()));
    emit fileChanged(m_file);
    append(tr("Running %1").arg(QDir::toNativeSeparators(m_file)) + QLatin1Char('\n'),
           Style::Command);
    QFile f(m_file);
    if (!f.open(QIODevice::ReadOnly)) {
        append(f.errorString() + QLatin1Char('\n'), Style::Error);
        emit failed();
        return;
    }
    QStringDecoder decode(QStringDecoder::Utf8);
    QString text = decode(f.readAll());
    if (decode.hasError()) {
        append(tr("The file is not UTF-8 text") + QLatin1Char('\n'), Style::Error);
        emit failed();
        return;
    }
    text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    begin(text, m_file, {});
}

QString ConsoleWindow::script() const {
    QString out = QStringLiteral("# Feusz console\n");
    for (const Entered& e : m_entered) {
        if (e.text.trimmed().isEmpty())
            continue;
        const bool undone = e.steps > 0 && e.undone >= e.steps;
        if (e.done && !undone) {
            out += e.text + QLatin1Char('\n');
            continue;
        }
        out += undone        ? QStringLiteral("# (undone)\n")
               : e.steps > 0 ? QStringLiteral("# (failed, after it had changed the document)\n")
                             : QStringLiteral("# (failed)\n");
        for (const QString& line : e.text.split(QLatin1Char('\n')))
            out += QStringLiteral("# ") + line + QLatin1Char('\n');
    }
    return out;
}

void ConsoleWindow::saveScript() {
    const QString name = QFileDialog::getSaveFileName(this, tr("Save as Script"), {},
                                                      tr("Python scripts (*.py)"));
    if (name.isEmpty())
        return;
    QSaveFile f(name);
    if (!f.open(QIODevice::WriteOnly) || f.write(script().toUtf8()) < 0 || !f.commit())
        QMessageBox::warning(this, tr("Error - Feusz"),
                             tr("Cannot save %1: %2").arg(name, f.errorString()));
}

CommandEdit::Completions ConsoleWindow::completions(const QString& before) const {
    // whether the cursor is in a string: its line looked through
    const QString line = before.mid(before.lastIndexOf(QLatin1Char('\n')) + 1);
    QChar quote;
    qsizetype from = 0;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (!quote.isNull()) {
            if (c == QLatin1Char('\\'))
                ++i;
            else if (c == quote)
                quote = QChar();
        } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            from = i + 1;
        } else if (c == QLatin1Char('#')) {
            return {};
        }
    }
    CommandEdit::Completions out;
    if (quote.isNull()) {
        qsizetype i = line.size();
        while (i > 0 && (line[i - 1].isLetterOrNumber() || line[i - 1] == QLatin1Char('_') ||
                         line[i - 1] == QLatin1Char('.')))
            --i;
        const QString word = line.mid(i);
        out.typed = word.size();
        if (!word.isEmpty())
            out.names = m_console->names(word);
        return out;
    }
    const QString typed = line.mid(from);
    out.typed = typed.size();
    // the widgets and settings of what the path so far is
    const qsizetype slash = typed.lastIndexOf(QLatin1Char('/'));
    const QString base = typed.left(slash + 1); // (with its slash)
    const QString here = m_console->currentPath();
    const QString path = base.startsWith(QLatin1Char('/')) ? base
                         : here == QLatin1String("/")      ? here + base
                                                           : here + QLatin1Char('/') + base;
    const Widget* w = m_doc->root();
    const SettingsGroup* group = &w->settings();
    for (const QString& part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        const Widget* child = nullptr;
        if (w)
            for (const auto& c : w->children())
                if (c->name() == part)
                    child = c.get();
        const SettingsGroup* inner = nullptr;
        if (!child && group)
            for (const auto& n : group->children())
                if (n->name() == part)
                    inner = dynamic_cast<const SettingsGroup*>(n.get());
        w = child;
        group = child ? &child->settings() : inner;
    }
    if (w)
        for (const auto& c : w->children())
            out.names << base + c->name();
    if (group)
        for (const auto& n : group->children())
            out.names << base + n->name();
    // the names of data, which may have slashes too
    for (const auto& [name, entry] : m_doc->datasets())
        out.names << name;
    out.names += m_doc->partNames();
    out.names.removeIf([&](const QString& n) { return !n.startsWith(typed); });
    out.names.sort();
    out.names.removeDuplicates();
    return out;
}

} // namespace feusz::app
