// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The named parts of a document beside its datasets.
//
// A variable is one value: a number with an error, a text or a date. It is
// given by an expression, which may use datasets and other variables, and
// follows them. Expressions name it as they name datasets ("a", "fit1.a",
// `fit1/a`; "a_serr" is its error).
//
// Names are paths, as those of datasets (core/datapath.h), and one name is
// one part: a dataset or a variable. Those at the top level can be used
// in every data scope.
#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <limits>
#include <map>
#include <variant>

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

    bool operator==(const Variable&) const = default;
};

QString variableKindName(Variable::Kind kind); // "number", "text", "date"
// Throws feusz::Error for another name.
Variable::Kind variableKind(const QString& name);

// A part of a document that is not a dataset
using Part = std::variant<Variable>;
using Parts = std::map<QString, Part>;
// "variable"
QString partKind(const Part& part);

// What a variable is worth now
struct VariableValue {
    bool ok = false;
    double number = std::numeric_limits<double>::quiet_NaN(); // (a date: seconds since 2009)
    double error = std::numeric_limits<double>::quiet_NaN();  // NaN: none
    QString text;
    QStringList log; // why it has no value, and warnings
    QString problem() const { return log.join(QStringLiteral("; ")); }
};

// Whether the text of a number is one ("9.81", "-1e-3"), without Python
bool plainNumber(const QString& text, double* value = nullptr);

// Computes `v` (Document::variableValue() keeps the result).
VariableValue computeVariable(const Document& doc, const Variable& v);

// `value` as shown in a label: "2.31 ± 0.04", "(1.2 ± 0.3)×10^{5}", a text
// or a date. `format` as Variable::format; the text markup is Veusz'.
QString variableText(const VariableValue& value, Variable::Kind kind, const QString& format,
                     QChar decimalPoint = QLatin1Char('.'));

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
enum class TextKind { Expression, Label }; // (a label: in its %{{ }}%)
void forEachPartText(Part& part,
                     const std::function<void(const char*, QString&, TextKind)>& fn);

// `text` with each "%{{ expr }}%" in it replaced by fn(whole, expr)
QString replacedInLabel(const QString& text,
                        const std::function<QString(const QString&, const QString&)>& fn);
// `text` with each expression in it ("%{{ expr }}%") changed by `fn`
QString changedLabel(const QString& text, const std::function<QString(const QString&)>& fn);

// `stem`, or it with a number ("a2"), that no part or dataset has
QString uniquePartName(const Document& doc, const QString& stem);

} // namespace feusz
