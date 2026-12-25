// SPDX-License-Identifier: GPL-3.0-or-later
// The embedded CPython runtime (plan §5.4): starting the interpreter and
// running documents that are Python programs.
#pragma once

#include "core/vszreader.h"

#include <QString>

#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace feusz {
class Document;
}

namespace feusz::python {

// Start the interpreter (once per process). Returns false, with the
// reason in `error`, if Python cannot be started.
bool initialize(QString* error = nullptr);

// The Python standard library shipped with Feusz (plan §11), as found
// from the folder of Feusz' program `appDir`: python beside it (Windows),
// ../Resources/python (a macOS bundle) or ../lib/feusz/python (Linux);
// empty if there is none. Feusz' interpreter uses it, unless the
// environment variable FEUSZ_PYTHONHOME names another; development
// builds use the Python they were built with.
QString bundledPythonHome(const QString& appDir);

// Why Python cannot be started with the folder `home` (FEUSZ_PYTHONHOME):
// no standard library there, or one of another version or processor;
// empty if nothing is wrong. (Python itself would end the program, or fail
// later in ways hard to understand.)
QString pythonHomeProblem(const QString& home);

// The user's own folder of Python packages for Feusz (one for each Python
// version, as compiled packages need), searched after Feusz' own. Install
// into it with the same version of Python: pip install --target <folder>
QString userPackagesDir();

// Use the embedded Python to evaluate dataset expressions (call once at
// start-up; Python itself starts when an expression is first evaluated).
void installExpressionEvaluator();

// Version, location, module search path and numpy status, for the
// diagnostics shown to users.
QString diagnostics();

// Run a document that is a Python program, as Veusz does: the script is
// executed with numpy's functions and the document commands in scope.
// Only for documents the user trusts: the script can do anything.
LoadResult runCommandScript(Document& doc, const QString& text, const QString& filename,
                            const QString& directory);

// A Python console on a document (Veusz CommandInterpreter): typed
// statements are run with numpy's functions and the document commands in
// scope, keeping their variables from one to the next. The user types
// them, so they can do anything.
// It runs on a thread of its own, so that the program goes on and it can be
// stopped; the document is only touched on the thread of the Console, which
// carries out the commands the other asks for. One runs at a time in the
// program (it has one standard output).
class Console {
public:
    // text written to stdout, or (`error`) stderr
    using Output = std::function<void(const QString& text, bool error)>;

    explicit Console(Document& doc);
    ~Console();
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    // Commands act on `doc` from now on (the variables are kept).
    void setDocument(Document& doc);
    // Why Python cannot be used, or empty
    QString startError() const;
    // Whether `text` is to be run by the Return key: false if a statement
    // is not finished yet (e.g. "for i in x:"), or the last line is one of a
    // block, which may go on (an empty line ends it)
    bool isComplete(const QString& text) const;
    // Begin to run `text`; errors are written to stderr as Python
    // tracebacks. What it changes in the document is one undoable step, also
    // what it changed before an error; edits made meanwhile by others are
    // steps of their own. `output` and at the end `finished` (whether there
    // was no error) are called on this thread, from its event loop or
    // wait(). `filename`: of a script, for its tracebacks and __file__.
    void start(const QString& text, Output output, std::function<void(bool)> finished,
               const QString& filename = {});
    bool isRunning() const;
    // KeyboardInterrupt in what runs: at its next step of Python (a call
    // that waits or calculates in C ends first)
    void stop();
    // Waits for the end, carrying out its commands, at most `ms` (-1: until
    // it is there); whether it is
    bool wait(int ms = -1);
    // start() and wait(): whether there was no error
    bool run(const QString& text, const Output& output);
    // The names and attributes there are that begin as `word` does
    // ("lin", "random.no"), sorted
    QStringList names(const QString& word) const;
    // `text` as Python: the commands typed as "Set 'x' 1" as calls
    QString source(const QString& text) const;
    // The widget commands are relative to
    QString currentPath() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Qt's QColor for plugins (Feusz' Python has no PyQt): `parse` reads a
// colour name as QColor(name) does, giving (red, green, blue, alpha, hue,
// saturation, value), or nothing if not a colour; `fromHsv` is
// QColor::fromHsv(h, s, v).name(). Set by the program, which has Qt GUI.
struct ColorFunctions {
    std::function<std::optional<std::array<int, 7>>(const QString&)> parse;
    std::function<QString(int, int, int)> fromHsv;
};
void setColorFunctions(ColorFunctions functions);

// The runner for LoadOptions::runPython.
inline LoadOptions loadOptions() {
    LoadOptions o;
    o.runPython = &runCommandScript;
    return o;
}

} // namespace feusz::python
