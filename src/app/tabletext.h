// SPDX-License-Identifier: GPL-3.0-or-later
// Tables of cells on the clipboard, as spreadsheets and CSV editors put
// them there and read them (Feusz addition, plan §8.2 and
// docs/plan/dataset_editor.md E5, E12).
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace feusz::app {

using TableCells = QList<QStringList>;

// The rows of `text`: lines split at tabs (spreadsheets). Without any
// tab, lines split at commas if every line has the same number of them
// and commas are not the decimal separator (CSV), else one cell a line.
// A last empty line (the final newline) is dropped; "\r\n" ends lines too.
// Quoted cells holding tabs or newlines are not handled.
TableCells tableFromText(const QString& text, QChar decimalPoint = QLatin1Char('.'));

// Rows by lines and cells by tabs, each line ended by a newline
QString tableToText(const TableCells& rows);

// An HTML table, which spreadsheets read cell by cell
QString tableToHtml(const TableCells& rows);

// Feusz (dataset_editor.md §8.1): "copy as" formats. `header`: the
// first row is the columns' names.
// CSV (RFC 4180)
QString tableToCsv(const TableCells& rows);
// A Markdown (GitHub) table
QString tableToMarkdown(const TableCells& rows, bool header);
// A LaTeX tabular
QString tableToLatex(const TableCells& rows, bool header);

} // namespace feusz::app
