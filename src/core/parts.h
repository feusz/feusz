// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The named parts of a document beside its datasets.
//
// A variable is one value: a number with an error, a text or a date. It is
// given by an expression, which may use datasets and other variables, and
// follows them. Expressions name it as they name datasets ("a", "fit1.a",
// `fit1/a`; "a_serr" is its error).
//
// A function gives the points of a line or a surface from the values that
// run ("a*x + b" for x), with parameters that have values of their own.
// Expressions and plots call it: "line(x)", "line(x, a=2)"; where a plot
// takes a function its name alone will do.
//
// Names are paths, as those of datasets (core/datapath.h), and one name is
// one part: a dataset, a variable, a function or an operation. Those at the
// top level can be used in every data scope.
#pragma once

#include <QString>
#include <QMap>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace feusz {

class Document;

struct Variable {
    enum class Kind { Number, Text, Date };
    Kind kind = Kind::Number;
    // Number: an expression. Text: the text, in which %{{ expr }}% is
    // replaced as in a label. Date: "2026-12-25T09:00", or an expression
    // giving Veusz' seconds since 2009.
    QString value;
    // Number: an expression of the error; empty: the errors of what
    // `value` uses carried through it, if it only computes with them
    QString error;
    // how it is shown (formatNumber()); empty: as its error allows
    QString format;
    // the operation that gives it, in place of `value` and `error`
    // (core/analysis.h); empty: none
    QString from = {};

    bool operator==(const Variable&) const = default;
};

struct Function {
    // the variables that run, in the order they are given: one makes a
    // line, two a surface, more a helper for other expressions
    QStringList over{QStringLiteral("x")};
    // its value; or two or three: the coordinates (x, y) or (x, y, z)
    QStringList exprs;
    // The values the parameters have unless a call gives others:
    // expressions, which may use datasets and variables. A call gives
    // them by name.
    std::map<QString, QString> params;
    // where a plot draws it, by the variable that runs: expressions of
    // the lowest and highest value (empty: as the plot)
    struct Range {
        QString min, max;
        bool operator==(const Range&) const = default;
    };
    std::map<QString, Range> domain;
    bool implicit = false; // F(x, y), the curve where it is 0
    // how EQ() writes it: "y = {a}x + {b}"; empty: from the expression
    QString format;
    QString from = {}; // the operation that makes it, as Variable::from

    bool operator==(const Function&) const = default;
};

struct AnalysisResult;

// An operation: what it calculates, and from what (core/analysis.h)
struct Analysis {
    QString kind;         // "Statistics", a dataset plugin's name, ...
    QVariantMap settings; // all its kind has
    bool manual = false;  // calculated only when asked
    QMap<QString, QString> formats; // of the variables it makes, by output
    // of a manual one: what its last run gave (nullptr: it has not run) and
    // what that used, with a digest of each (Document::inputDigests())
    std::shared_ptr<const AnalysisResult> results = {};
    QVariantMap inputs = {};

    bool operator==(const Analysis&) const = default;
};

// The parameters of `f` as they first appear in its expressions
QStringList parameterOrder(const Function& f);
// Names in `f`'s expressions that nothing else has: likely parameters
QStringList unknownNames(const Document& doc, const Function& f);
// Throws feusz::Error if `f` cannot be a function
void checkFunction(const Function& f);
// The function expression `expr` is, called or by its name alone
// ("fit1.model", "line(x, a=2)"); nullptr if it is another expression
const Function* functionNamed(const Document& doc, const QString& expr);
// The part of the domain of `f` for variable `var` that is given: its
// expressions computed. Throws feusz::Error if they are not numbers.
struct DomainRange {
    std::optional<double> min, max;
};
DomainRange functionDomain(const Document& doc, const Function& f, const QString& var);
QString variableKindName(Variable::Kind kind); // "number", "text", "date"
// Throws feusz::Error for another name.
Variable::Kind variableKind(const QString& name);

// A part of a document that is not a dataset
using Part = std::variant<Variable, Function, Analysis>;
using Parts = std::map<QString, Part>;
// An old definition (AddCustom()) as a part: a constant as a variable, and
// "f(x, a)" as a function; nullopt for one that can be neither
std::optional<Part> definitionPart(const QString& name, const QString& value);
// "variable", "function", "operation"
QString partKind(const Part& part);

// What a variable is worth now
struct VariableValue {
    bool ok = false;
    double number = std::numeric_limits<double>::quiet_NaN(); // (a date: seconds since 2009)
    double error = std::numeric_limits<double>::quiet_NaN();  // NaN: none
    QString text;
    QStringList items; // of an expression that gives a list (ExpressionWant::List)
    // What `error` is made of, if it was carried from other variables: by how
    // much each moves the value as it moves by its error (signed), and under
    // "" the rest, that is only its own. Errors that come from the same
    // variable, or from one fit, are not independent. Empty: all its own.
    std::map<QString, double> shares;
    QStringList log; // why it has no value, and warnings
    QString problem() const { return log.join(QStringLiteral("; ")); }
};

// Whether the text of a number is one ("9.81", "-1e-3"), without Python
bool plainNumber(const QString& text, double* value = nullptr);

// What a setting wants of the expression it follows: a number, one text
// ("'dashed' if n > 3 else 'solid'"; a number as its text), or a list
enum class ExpressionWant { Number, Text, List };

// Computes `v` (Document::variableValue() keeps the result).
VariableValue computeVariable(const Document& doc, const Variable& v);

// `value` as shown in a label: "2.31 ± 0.04", "(1.2 ± 0.3)×10^{5}", a text
// or a date. `format` as Variable::format; the text markup is Veusz'.
QString variableText(const VariableValue& value, Variable::Kind kind, const QString& format,
                     QChar decimalPoint = QLatin1Char('.'));
// ... without its error, but to the digits this allows
QString variableNumberText(const VariableValue& value, Variable::Kind kind, const QString& format);

// Why `name` cannot be that of a new variable, or empty: each part of the
// path is a Python name, not one Python or an expression reserves ("lambda",
// "x_serr")
QString partNameProblem(const QString& name);
// The part of an old definition's name that expressions use: "f" for
// "f(x, a=1)" (AddCustom())
QString definitionName(const QString& name);
// The command that makes `part` again
QString partSaveText(const QString& name, const Part& part);

// The texts of `part` that can name other parts and datasets, and what
// each is to it ("value", "error")
// (a label: in its %{{ }}%; data: a dataset's name, whatever it is, or an
// expression)
enum class TextKind { Expression, Label, Data };
// (`own`: names that mean something else in it, a function's variables)
void forEachPartText(
    Part& part,
    const std::function<void(const char*, QString&, TextKind, const QStringList& own)>& fn);

// `text` with each "%{{ expr }}%" in it replaced by fn(whole, expr)
QString replacedInLabel(const QString& text,
                        const std::function<QString(const QString&, const QString&)>& fn);
// `text` with each expression in it ("%{{ expr }}%") changed by `fn`
QString changedLabel(const QString& text, const std::function<QString(const QString&)>& fn);

// How expressions write the name of a part: "fit1.a" for "fit1/a"
QString partReference(const QString& name);

// The widget that plots function `f`, called `name`: its type and settings
// (of "function", "implicit" or "function3d"); nullopt for a helper
struct FunctionPlot {
    QString widget;
    QList<std::pair<QString, QVariant>> settings;
};
std::optional<FunctionPlot> functionPlot(const QString& name, const Function& f);

// What makes old definition `name` of `doc` into `part`: also the
// definitions that use it, which can only use definitions, as parts. As it
// is for a name that is no definition. Throws feusz::Error if one cannot
// be a part.
std::map<QString, std::optional<Part>> definitionsToParts(const Document& doc, const QString& name,
                                                          const Part& part);

// `stem`, or it with a number ("a2"), that no part or dataset has
QString uniquePartName(const Document& doc, const QString& stem);

} // namespace feusz
