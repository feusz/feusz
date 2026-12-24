// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Loading Veusz/Feusz command scripts (.vsz / .fsz) without executing
// Python (plan v3 §6, command layer).
//
// Veusz executes document files as Python. Almost all saved documents
// are, however, a flat sequence of calls with literal arguments:
//
//     Add('graph', name='graph1', autoadd=False)
//     Set('leftMargin', u'1.5cm')
//
// The reader parses that subset of Python (calls whose arguments are
// literals: str, int, float, bool, None, tuples, lists, dicts) and runs
// the commands against the document model. A file that needs anything
// else (variables, loops, imports, expressions) is rejected as needing
// trusted Python execution, which arrives with the embedded runtime.

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <stdexcept>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {

class CommandInterface;
class Document;

// Call after checking the literal type. QVariant::toInt can silently truncate.
inline std::optional<int> scriptInt(const QVariant& value) {
    const qlonglong n = value.toLongLong();
    if (!std::in_range<int>(n))
        return std::nullopt;
    return int(n);
}

// One positional or keyword argument of a parsed call.
struct ScriptArg {
    QString keyword; // empty for positional arguments
    QVariant value;
};

// A top-level statement of a command script.
struct ScriptStatement {
    int line = 0;           // 1-based line of the first token
    QString source;         // exact source text, without trailing newline
    bool isLiteralCall = false;
    QString function;       // valid if isLiteralCall
    std::vector<ScriptArg> args;
    QString problem;        // why the statement is not a literal call
};

// (Feusz) Lines a Veusz-format save (.vsz, .vszh5, .vst) wrote as
// comments because Veusz cannot read them, starting "#feusz: ", restored
// as statements; line numbers are kept. Veusz skips them as comments.
// Restored is only what a save writes: a line between statements holding
// one document command with literal arguments. The others stay comments.
inline constexpr char kFeuszCommentPrefix[] = "#feusz: ";
QString restoreFeuszStatements(const QString& text);

// Parse a script into statements. Throws ScriptSyntaxError for text that
// cannot be tokenised (unterminated strings, unbalanced brackets).
std::vector<ScriptStatement> parseCommandScript(const QString& text);

class ScriptSyntaxError : public std::runtime_error {
public:
    ScriptSyntaxError(const QString& msg, int line)
        : std::runtime_error(msg.toStdString()), m_message(msg), m_line(line) {}
    QString message() const { return m_message; }
    int line() const { return m_line; }

private:
    QString m_message;
    int m_line;
};

struct LoadResult {
    bool ok = false;
    QString error;            // set if !ok
    int errorLine = 0;        // line of the failing statement, if known
    bool needsTrustedPython = false; // the file is a real Python program
    QStringList warnings;     // e.g. commands preserved but not applied
    int preservedCount = 0;   // statements kept verbatim (data commands)
    QString details;          // e.g. a Python traceback
};

// How documents that are Python programs are run (feusz::python
// provides one); without it they are not loaded.
struct LoadOptions {
    std::function<LoadResult(Document& doc, const QString& text, const QString& filename,
                             const QString& directory)>
        runPython;
    // Trust the document (Document::setTrusted()) from the start, so that
    // expressions computed while it is loaded may use all of Python too.
    // Otherwise it is not trusted, unless it was run by runPython.
    bool trusted = false;
};

// Builds a document from command statements one at a time: the
// statements of a command file, or the calls a trusted Python document
// makes. Commands Feusz does not model yet are kept verbatim (see
// LoadResult::preservedCount); unsafe commands (Export, ...) are skipped.
class ScriptRunner {
public:
    // Empties `doc`. Files are looked up in `directory` first. With
    // `python`, commands Feusz cannot carry out yet throw instead of being
    // ignored.
    ScriptRunner(Document& doc, const QString& directory, bool python = false);
    // For a console on `doc` (Veusz CommandInterpreter): the document is
    // kept, and commands Feusz cannot carry out yet throw feusz::Error
    // instead of being kept or ignored.
    struct Live {};
    ScriptRunner(Document& doc, Live);
    ~ScriptRunner();
    ScriptRunner(const ScriptRunner&) = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    // Run a statement (function and arguments; `source` is kept for
    // commands that are preserved). Returns what the command returns,
    // e.g. the name of an added widget. Throws feusz::Error.
    QVariant run(const ScriptStatement& statement);
    // Refuse all commands but these (what is pasted: only what is copied)
    void allowOnly(const QStringList& commands);
    // Store the kept statements, report warnings in `result`, clear the
    // undo history and mark the document unmodified.
    void finish(LoadResult& result);
    // After a failure: leave the document empty.
    void abort();
    // Values the last ImportFile() could not convert, by dataset name
    // (Veusz OperationDataImport.outinvalids)
    const QHash<QString, int>& invalidConversions() const;
    // (for a live runner) CommandInterface::takeWarnings(); otherwise they
    // are warnings of finish()
    QStringList takeWarnings();

    // Commands a Python document can call (Veusz' safe, import and
    // unsafe commands).
    static QStringList knownCommands();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Veusz OperationLoadStyleSheet / OperationLoadCustom: the commands of
// `text` run on `doc`, keeping what it has, as one undo step `descr`.
// Only calls with literal arguments are run (never Python); commands
// Feusz cannot carry out are errors. Throws feusz::Error (the document
// is then unchanged).
// (with `allowed`, other commands are refused.)
void runCommandsOnDocument(Document& doc, const QString& text, const QString& descr,
                           const QStringList& allowed = {});
// ... of a file (a stylesheet or custom definitions). Returns a warning
// about text that is not UTF-8, or nothing.
QString runCommandFile(Document& doc, const QString& filename, const QString& descr);

// Replace the contents of `doc` with the commands of a script. On
// failure the document is left empty. The undo history is cleared and
// the document is marked unmodified. Files to import are looked up in
// `directory` (the document's directory) first. The document is `trusted`
// from the start or not at all (see LoadOptions).
LoadResult loadCommandScript(Document& doc, const QString& text, const QString& directory = {},
                             bool trusted = false);

// Read a file (UTF-8) and load it with loadCommandScript(); a Python
// program is run with `options.runPython`, if given. A document Veusz
// saved as HDF5 (.vszh5) has its script run, then its datasets set.
LoadResult loadDocumentFile(Document& doc, const QString& filename,
                            const LoadOptions& options = {});

} // namespace feusz
