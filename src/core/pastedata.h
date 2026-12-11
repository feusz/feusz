// SPDX-License-Identifier: GPL-3.0-or-later
// Pasting a table as new datasets (Feusz addition, plan §8.2 and
// docs/plan/dataset_editor.md §8.3): a guess of what the columns of a
// table copied from a spreadsheet or a CSV editor are (names in the
// first row or not, numbers, dates or text, error bars of the column
// before), which the user can change, then the datasets it makes.
// The cells are only read as text, never evaluated (§8.4).
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace feusz {

class Dataset;
class Document;

struct PastedColumn {
    enum class Type { Numeric, Text, Date };
    // Data: a dataset of its own. The others: error bars of the nearest
    // Data column before it (numbers only), as Veusz' descriptors write
    // them: "+-" symmetric, "+" positive, "-" negative.
    enum class Role { Data, SymErr, PosErr, NegErr };
    QString name;
    Type type = Type::Numeric;
    Role role = Role::Data;
};

struct PastePlan {
    bool header = false; // the first row has the names
    std::vector<PastedColumn> columns;
};

// A number as pasted: in the C locale, or with `decimalPoint` (",")
// instead of "."; "nan" and "inf" too. Empty cells are not numbers.
bool pastedNumber(const QString& cell, QChar decimalPoint, double* value = nullptr);

// The guess for `rows` (as tableFromText() splits the clipboard):
// - names in the first row if none of its cells is a number or date
//   and some column below has numbers or dates;
// - a column's type: numbers if all its (non-empty) cells are, dates if
//   all are dates (Veusz dateStringToDate()), else text;
// - error bars: a numeric column named "+-" or "±", "+" or "-", or
//   NAME_err, "NAME err" or NAME_error after the column NAME;
// - names from the header (or "pasted"), made unique among themselves
//   and the datasets of `doc` (NAME_2, NAME_3, ...).
// `header`: whether the first row has the names, if the user said
PastePlan guessPaste(const QList<QStringList>& rows, const Document& doc,
                     QChar decimalPoint = QLatin1Char('.'),
                     std::optional<bool> header = std::nullopt);

// The datasets `plan` makes from `rows`, by name: numbers (NaN where a
// cell is not one), date/times, texts; error columns join their data
// column (an error column with no data column before it, or of text or
// dates, is left out). Throws feusz::Error if a name is blank, has a
// back-quote, is used twice or names a dataset of `doc`.
std::map<QString, std::shared_ptr<const Dataset>>
pastedDatasets(const QList<QStringList>& rows, const PastePlan& plan, const Document& doc,
               QChar decimalPoint = QLatin1Char('.'));

} // namespace feusz
