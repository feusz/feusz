// SPDX-License-Identifier: GPL-3.0-or-later
// Copying, pasting and moving widgets (Veusz veusz/document/mime.py and
// Widget.moveChild()). The clipboard text is Veusz' widget mime format,
// so widgets copied in Veusz paste into Feusz and the other way round.
//
// Veusz runs pasted text with its Python interpreter; Feusz runs it with
// the command reader, which accepts only calls with literal arguments
// (plan v3 §6): pasted text never executes Python.
#pragma once

#include <QString>
#include <QStringList>

#include <memory>
#include <optional>
#include <vector>

namespace feusz {

class Document;
class Operation;
class Widget;

// Veusz widgetmime
inline constexpr char kWidgetMimeType[] = "text/x-vnd.veusz-widget-3";

// Veusz generateWidgetsMime(): the number of widgets, then the type,
// name, path and number of lines of each, then the commands making them.
QString widgetsMimeText(const std::vector<const Widget*>& widgets);

// Veusz convertImgtoWidgetMime(): an image (PNG or other bitmap data, or
// SVG if `svg`) as the mime text of an embedded image widget
QString imageWidgetMimeText(const QByteArray& data, bool svg);

struct MimeWidget {
    QString type, name, path;
};
// The widgets in mime text; nullopt if the text is not in the format
std::optional<std::vector<MimeWidget>> mimeWidgets(const QString& text);

// Veusz getSuitableParent(): `initial` or its nearest ancestor that can
// hold a widget of `type`, or null
Widget* suitableParent(const Document& doc, const QString& type, Widget* initial);

// Veusz isWidgetMimePastable()
bool isWidgetMimePastable(const Document& doc, Widget* parent, const QString& text);

// Veusz isMimeDropable(): may `parent` hold every widget of `text`
// directly (not through an ancestor, as for pasting)?
bool isWidgetMimeDropable(const Document& doc, const Widget* parent, const QString& text);

// Veusz WidgetTreeView.handleInternalMove(): the widgets at `paths` moved
// into `parentPath`, in order from `row` (counted among its children
// before the move; -1: at the end), one undoable step ("move"). A widget
// whose name is taken there is renamed (Veusz chooseName()); one inside
// another moved goes with it. Null if `parentPath` cannot hold them all
// directly or is inside one of them.
std::unique_ptr<Operation> dropMoveOperation(const Document& doc, const QStringList& paths,
                                             const QString& parentPath, int row);

// Veusz OperationWidgetPaste: the widgets of `text` added under `parent`
// (or the nearest ancestor that can hold each), named as copied unless
// that name is taken, at `index` if not -1 (later ones after it); else
// (Feusz, Veusz #338) in an ancestor, just after the branch holding
// `parent`, and at the end of `parent` itself. One
// undoable step ("paste widget"), or part of the batch being made.
// `newNames` (Veusz newnames) name the widgets instead, where given and
// free. Returns the paths of the new widgets. Throws feusz::Error (the
// document is then unchanged, unless in a batch).
QStringList pasteWidgets(Document& doc, const QString& parentPath, const QString& text,
                         int index = -1, const QStringList& newNames = {});

// Veusz datamime: datasets copied (as their unlinked values)
inline constexpr char kDataMimeType[] = "text/x-vnd.veusz-data-1";

// Veusz generateDatasetsMime(): the commands making unlinked copies of
// datasets `names` (the datamime text), and (Veusz datasetAsText()) their
// values as plain text: numbers a row each, tab-separated with their
// errors, or the texts a line each (other kinds give no text)
QString datasetsMimeText(const Document& doc, const QStringList& names);
QString datasetsPlainText(const Document& doc, const QStringList& names);

// (Feusz, Veusz #622) the 1D, text and date datasets `names` as CSV, side
// by side: a header of their names ("+-", "+" and "-" columns for
// errors, "(text)" and "(date)" types, as the CSV import reads them), then
// their values in full precision, a shorter column's rows left empty.
// Datasets of other kinds are left out.
QString datasetsCsv(const Document& doc, const QStringList& names);

// Veusz OperationDataPaste ("paste data"): the datasets made by `text`
// (datamime text) added to `doc`, a name taken getting "_2", "_3", ...
// Returns the names given. The text is read with the command reader,
// never run as Python. Throws feusz::Error (the document is unchanged).
QStringList pasteDatasets(Document& doc, const QString& text);

// Veusz OperationWidgetMoveUpDown / Widget.moveChild(): the operation
// moving `widget` one place up (-1) or down (+1) in the flattened tree,
// into the next place that can hold it (possibly in another parent,
// renamed if its name is taken there); null if there is none.
std::unique_ptr<Operation> moveUpDownOperation(const Document& doc, const Widget& widget,
                                               int direction);

} // namespace feusz
