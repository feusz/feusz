// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Reading data in Veusz' "standard" text format with a descriptor
// (veusz/dataimport/simpleread.py), used by ImportString and ImportFile.
//
// A descriptor such as "x y,+- z(text) a[1:3]" names the columns: data
// columns with optional error columns (+-, +, -), data types (numeric,
// text, date), skipped columns (,) and repeated columns ([1:3]).

#include "core/dataset.h"

#include <QHash>
#include <QString>

#include <map>
#include <memory>

namespace feusz {

struct SimpleReadOptions {
    bool useBlocks = false;  // blank lines / "no" separate numbered blocks
    // (Feusz, dataset hierarchy H2) each block's datasets in a folder of
    // its own, "block1/x", where Veusz names them "x_1"
    bool blockFolders = false;
    bool ignoreText = false; // skip lines starting with text
    QString prefix, suffix;  // added to dataset names
};

struct SimpleReadResult {
    // datasets by final name (sorted, as Veusz reports them)
    std::map<QString, std::shared_ptr<const Dataset>> datasets;
    // number of values that could not be converted, by descriptor name
    QHash<QString, int> invalidConversions;
};

// Read `text` according to `descriptor` (empty: one numeric dataset per
// column, named col1, col2, ...). Never throws for bad data: values that
// cannot be converted become NaN and are counted.
SimpleReadResult simpleRead(const QString& descriptor, const QString& text,
                            const SimpleReadOptions& options = {});

// Where 2D and nD data are read from: text in Veusz' standard format, or
// CSV (Veusz CSVStream: empty cells on the left are dropped, numbers in
// other locales are converted).
struct DataSource {
    QString text;
    bool csv = false;
    QString delimiter = QStringLiteral(",");
    QString textDelimiter = QStringLiteral("\"");
    QString locale = QStringLiteral("en_US");
};

struct Read2DOptions {
    std::optional<Dataset2D::Range> xrange, yrange;
    bool invertRows = false, invertCols = false, transpose = false, gridAtEdge = false;
    QString prefix, suffix;
};

// Veusz SimpleRead2D: read one matrix per name from `text`, each ended by
// a blank line. Lines such as "xrange 0 1", "xedge ...", "ycent ...",
// "invertrows", "transpose" and "gridatedge" set options. Throws
// feusz::Error for data that cannot be read.
std::map<QString, std::shared_ptr<const Dataset>> read2D(const QStringList& names,
                                                         const QString& text,
                                                         const Read2DOptions& options = {});

std::map<QString, std::shared_ptr<const Dataset>> read2D(const QStringList& names,
                                                         const DataSource& source,
                                                         const Read2DOptions& options = {});

struct ReadNDOptions {
    std::optional<std::vector<qsizetype>> shape; // reshape (one entry may be -1)
    bool transpose = false;
    QString prefix, suffix;
};

// Veusz SimpleReadND: lines of numbers, one more blank line between
// blocks for each higher dimension; "shape a b ..." and "transpose"
// lines set options. Throws feusz::Error for data that cannot be read.
std::map<QString, std::shared_ptr<const Dataset>> readND(const QString& name,
                                                         const DataSource& source,
                                                         const ReadNDOptions& options = {});

// Veusz utils.checkOrder(): 1 ascending, -1 descending, 0 neither (or
// not finite).
int checkOrder(const Column& values);

// Python float() applied to a string; nullopt if Python would raise.
std::optional<double> pyFloatFromString(const QString& text);

} // namespace feusz
