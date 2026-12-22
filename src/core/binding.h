// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, colour design §2) Bindings: a widget ("binding") that gives the
// settings it names, its targets, the values of a dataset or of a list in
// turn: the n-th target the n-th value. After every change to the
// document (in the same undo step) the targets are set to the values they
// get, so a document read without the binding (Veusz, or the binding
// removed) still shows them.
#pragma once

#include <QString>
#include <QStringList>
#include <QVariant>

#include <memory>
#include <set>
#include <vector>

namespace feusz {

class Document;
class Operation;
class Setting;
class Widget;

namespace binding {

inline const QString kType = QStringLiteral("binding");

bool isBinding(const Widget& w);
// The bindings of the document, in tree order
std::vector<const Widget*> bindings(const Document& doc);

// The paths of a binding's targets, and what they name (nullptr: none)
QStringList targetPaths(const Widget& binding);
std::vector<Setting*> targets(const Document& doc, const Widget& binding);
// The values the targets take, as text (numbers as Veusz shows them,
// dates as ISO text); nullopt-like empty with `problem` set if there are
// none to be had
QStringList values(const Document& doc, const Widget& binding, QString* problem = nullptr);

// (one field, Values, as X data) How a binding's Values reads: the whole
// text a dataset's name; a list "a, b, c" (commas outside quotes and
// brackets; 'quoted' items texts as they are); one number; a name that
// is no dataset, or a 'quoted' text: that text; else a Python expression
// giving numbers or texts (a text if it cannot be evaluated)
enum class ValuesKind { None, Dataset, List, Number, Text, Expression };
struct ValuesReading {
    ValuesKind kind = ValuesKind::None;
    QStringList values;
    QString problem;
};
ValuesReading readValues(const Document& doc, const Widget& binding);
// What a reading is, for the editor ("list: 3 values")
QString describe(const ValuesReading& reading);

// The binding that sets `setting` (the first in tree order), or nullptr
const Widget* bindingOf(const Document& doc, const Setting& setting);
// The path to a setting from a binding that is (or would be) a child of
// `parent`: "../xy1/PlotLine/color"
QString pathFrom(const Widget& parent, const Setting& to);
// Where a binding of these settings goes: the closest widget holding
// them all that may hold a binding (a page, graph or grid), or nullptr
Widget* placeFor(const Document& doc, const std::vector<const Setting*>& settings);
// A setting's value as a binding gives it a text; throws feusz::Error
// if the text cannot be one
QVariant convertedValue(const Setting& target, const QString& text);

// The bindings that set one another's settings in a loop (each is in
// the loop through the bindings that set its settings): they set nothing
std::set<const Widget*> inLoops(const Document& doc);

// What is wrong with a binding, for its user: targets not found, bound by
// an earlier binding, values that do not fit, too few values
QStringList problems(const Document& doc, const Widget& binding);

// The settings changes that bring the targets of all the bindings up to
// date (already applied), or nullptr if there are none. Bindings of
// bindings' settings are followed to the end (a few rounds at most).
std::unique_ptr<Operation> sync(Document& doc);

} // namespace binding
} // namespace feusz
