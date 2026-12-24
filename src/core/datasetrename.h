// SPDX-License-Identifier: GPL-3.0-or-later
// Renaming a dataset, and following the places that refer to it by name
// (Feusz addition, plan §8.2 and docs/plan/dataset_editor.md E9).
//
// Veusz renames a dataset (OperationDatasetRename) without changing
// what refers to it, so plots lose their data. Feusz finds the
// references as Veusz resolves them:
// - settings: a DatasetExtended value that is the name, or an
//   expression naming it (Veusz evalDatasetExpression() and
//   substituteDatasets()); a DatasetOrStr that is the name; the names
//   of a Datasets list;
// - derived datasets: dataset expressions (1D, 2D, x/y/z), histogram
//   and filter inputs;
// and lists what it cannot change (filter input lists, plugin fields,
// Python statements kept verbatim).
#pragma once

#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace feusz {

class Dataset;
class Document;
class Operation;
class Setting;

// A place that refers to a dataset by name
struct DatasetReference {
    // a setting path ("/page1/graph1/xy1/xData"), or "dataset NAME" for
    // a derived dataset
    QString where;
    // what refers there, for the user: "xData", "expression", ...
    QString what;
    // false: Feusz cannot change it (`why` says why)
    bool changeable = true;
    QString why = {};
};

// Veusz substituteDatasets(): whether `expr` names dataset `name`
// (as a word between Python operators, possibly with a _data, _serr,
// _perr or _nerr part, or `back-quoted`)
// (Feusz, dataset hierarchy H3) words read in data scope `scope` ("x"
// in "a" names "a/x"). Pass the document to distinguish a folder path
// "run.x" from an attribute of a dataset named "run".
bool expressionNamesDataset(const QString& expr, const QString& name, const QString& scope = {},
                            const Document* doc = nullptr);

// `expr` with dataset `from` named `to` instead. `to` is back-quoted if
// it is not a plain identifier. Sets `ok` false (and returns `expr`) if a
// reference cannot be written with the new name (a back-quoted name
// cannot have a part, as in `x`_serr).
// (Feusz, dataset hierarchy H3) in data scope `scope`, `to` written
// relative to it if in it, else from the top level ("/b/x").
QString renameDatasetInExpression(const QString& expr, const QString& from, const QString& to,
                                  bool* ok = nullptr, const QString& scope = {},
                                  const Document* doc = nullptr);

// The places in `doc` that refer to dataset `name`, whether or not it
// exists (for a name that does not, the references a dataset of that
// name would get). Settings are given where they are used: a widget
// setting that follows the style sheet is listed, the style sheet's
// setting is changed. `newName`: whether each can be changed is for a
// rename to it (by default, to a plain identifier).
std::vector<DatasetReference> datasetReferences(const Document& doc, const QString& name,
                                                const QString& newName = {});

// The datasets of `doc` that something refers to: those for which
// datasetReferences() is not empty, found in one walk of the document.
// `under`: only those the settings of widget `under` and the widgets in
// it refer to (Feusz, dataset_editor.md §4: "Show data").
std::set<QString> referencedDatasets(const Document& doc, const QString& under = {});

// Why a rename of dataset `name` would be lost when the document is
// opened again (its saved form makes the old name), or empty
QString datasetRenameCaveat(const Document& doc, const QString& name);

// The operation renaming dataset `from` to `to` (Veusz
// OperationDatasetRename: a linked file remembers the rename), with the
// references changed too if `references`. One undo step. Throws
// feusz::Error if `from` does not exist, `to` is taken or not a valid
// dataset name (Veusz validateDatasetName(): not blank, no back-quote).
std::unique_ptr<Operation> datasetRenameOperation(const Document& doc, const QString& from,
                                                  const QString& to, bool references);

// (Feusz, plan §7.6) The same for a part (a variable) or an old
// definition (AddCustom(); by the name expressions use, "f" for "f(x)"):
// `from`, renamed `to`, and the expressions and labels that name it.
std::unique_ptr<Operation> partRenameOperation(const Document& doc, const QString& from,
                                               const QString& to, bool references);
// The same applied, also to an operation (core/analysis.h), with what it
// makes and what refers to that; one undo step
void renamePart(Document& doc, const QString& from, const QString& to);

// The datasets and parts that part or definition `name` names in its
// expressions, sorted; and those that expression `expr` names
QStringList partInputs(const Document& doc, const QString& name);
QStringList expressionInputs(const Document& doc, const QString& expr,
                             const QStringList& own = {});
// The old definitions that use definition `name`
QStringList definitionUsers(const Document& doc, const QString& name);

// The expressions of derived dataset `ds`
QStringList datasetExpressions(const Dataset& ds);

// `expr` of a widget whose data scope is `scope` as the top level names what
// it uses. Throws feusz::Error if it cannot be written so.
QString expressionAtTopLevel(const Document& doc, QString expr, const QString& scope,
                             const QStringList& own = {});

// A setting that is an expression using parts, but no datasets: that of a
// function plotted. The names it has of its own (x, a fit's parameters).
bool isFunctionSetting(const Setting& setting);
QStringList functionSettingNames(const Setting& setting);

// The operation making the expression of function setting `path` a function
// of the document, `name`, which the setting then names. Its variables are
// those of the setting, its parameters a fit's and the names nothing else
// has. Throws feusz::Error if it cannot be one.
std::unique_ptr<Operation> registerFunctionOperation(const Document& doc, const QString& path,
                                                     QString* name);

// (Feusz, dataset hierarchy H2) Renames: (from, to) pairs of dataset
// names, applied in order by applyRenames().
using DatasetRenames = std::vector<std::pair<QString, QString>>;

// The renames moving each dataset in folder `from` (and the folders in it)
// into folder `to` ("" is the root), keeping their names in it. Throws
// feusz::Error if `from` has no datasets, `to` is not a valid folder or
// is in `from`, or a dataset there has a name taken.
DatasetRenames folderRenames(const Document& doc, const QString& from, const QString& to);

// The renames moving datasets `names` into `folder` ("" is the root) by
// their last names ("a/x" into "b" is "b/x"); those already there are
// left out. Throws feusz::Error if a dataset does not exist, `folder` is
// not valid, two would have one name or a name is taken.
DatasetRenames moveRenames(const Document& doc, const QStringList& names, const QString& folder);

// `renames` applied as one undo step named `descr` (datasetRenameOperation()
// each, with the references changed if `references`); nothing if one
// fails, which throws feusz::Error.
// (Feusz, dataset hierarchy H3) `folders`, the folders moved (from, to),
// are followed by the widgets' data scopes first, if `references`: a
// widget in "a" moved to "b" reads its "x" in "b" as before.
void applyRenames(Document& doc, const DatasetRenames& renames, bool references,
                  const QString& descr, const DatasetRenames& folders = {});

// (Feusz, dataset hierarchy H3) the dataScope settings to change when
// `folders` (from, to) move: by their paths, the new values
std::map<QString, QString> dataScopeRenames(const Document& doc, const DatasetRenames& folders);

} // namespace feusz
