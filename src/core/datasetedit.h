// SPDX-License-Identifier: GPL-3.0-or-later
// Editing datasets by hand, as Veusz' dataset editor does
// (dialogs/dataeditdialog.py and the dataset operations of
// document/operations.py): which datasets can be edited or unlinked,
// what they are linked to, and edited copies of them. Datasets are
// immutable in Feusz, so an edit replaces the dataset with a new one.
#pragma once

#include "core/dataset.h"
#include "core/operations.h"

#include <QString>
#include <QVariant>

#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace feusz {

// Veusz Dataset.editable: plain 1D, text, date/time and 2D datasets
// (not ranges, n-D or derived datasets)
bool datasetEditable(const Dataset& ds);

// Veusz canUnlink(): linked to a file, or derived from something
// (expressions, ranges, filters, plugins; not histograms, as in Veusz)
bool datasetCanUnlink(const DatasetEntry& entry);

// Veusz linkedInformation(): what dataset `name` is linked to, for the
// user, e.g. "Linked file: data.csv" or "Linked file: None"
QString datasetLinkedInformation(const Document& doc, const QString& name);

// Feusz (dataset_editor.md §5): what the Data pane shows of dataset
// `name`: its kind (the icon) and the marks on it
struct DatasetAppearance {
    enum class Kind { Numeric, Text, Date, Grid, ND };
    Kind kind = Kind::Numeric;
    bool linked = false;  // read from a file it stays linked to
    bool derived = false; // made by an expression, range, histogram, filter or plugin
    bool errors = false;  // 1D numbers with error bars
    bool broken = false;  // derived, and it could not be computed
    bool used = false;    // something refers to it (datasetReferences())
};
// (a default DatasetAppearance if there is no such dataset). `used`:
// referencedDatasets(doc), if known (to show many datasets)
DatasetAppearance datasetAppearance(const Document& doc, const QString& name,
                                    const std::set<QString>* used = nullptr);

// Veusz returnCopy(): the values of dataset `name` as a plain dataset.
// nullptr if there is no such dataset.
std::shared_ptr<const Dataset> datasetCopy(const Document& doc, const QString& name);

// Edited copies of editable datasets. Throw feusz::Error if the dataset
// cannot be edited so.
namespace datasetedit {

// The columns of a 1D dataset (Veusz columns): data, serr, nerr and perr
// for numbers, only data for text and date/times
int columnCount(const Dataset& ds);

// Veusz OperationDatasetSetVal: `value` (a double, or a QString for
// text) at `row` of `column`, adding the column (Veusz
// OperationDatasetAddColumn: zeros) or a row at the end (row == size)
// if needed. Error values are stored as Feusz stores them when reading
// a file (positive, or negative for negative errors), where Veusz keeps
// them as typed until the document is reloaded. (Feusz, Veusz #640) An
// error column edited to only zeros (or NaN) is taken away.
struct CellEdit {
    int column;
    qsizetype row;
    QVariant value;
};
std::shared_ptr<const Dataset> withValues(const Dataset& ds, const std::vector<CellEdit>& edits);

std::shared_ptr<const Dataset> withValue(const Dataset& ds, int column, qsizetype row,
                                         const QVariant& value);
// Veusz insertRows(): `count` rows of zeros (or empty texts) at `row`
std::shared_ptr<const Dataset> withRowsInserted(const Dataset& ds, qsizetype row, qsizetype count);
// Veusz deleteRows()
std::shared_ptr<const Dataset> withRowsDeleted(const Dataset& ds, qsizetype row, qsizetype count);
// Feusz (dataset_editor.md E8): the order of the rows sorting column
// `column` of 1D dataset `key` (numbers, NaN last; texts as the locale
// compares them; date/times), stable
std::vector<qsizetype> sortOrder(const Dataset& key, int column, bool descending);
// the rows of `ds` in `order` (as sortOrder() gives, of the same length)
std::shared_ptr<const Dataset> withRowsOrdered(const Dataset& ds,
                                               const std::vector<qsizetype>& order);
// Feusz: the kinds of plain 1D dataset the editor makes and converts
// between
enum class Kind1D { Numeric, Text, Date };
// the kind of a plain editable 1D dataset, or nullopt
std::optional<Kind1D> kindOf(const Dataset& ds);
// Feusz: 1D dataset `ds` as one of `kind`, row by row: numbers as text
// (as the editor shows them) and back (NaN where a text is no number),
// date/times as ISO text and back (NaN where a text is no date), numbers
// and date/times keeping their values (seconds since 2009). Error
// columns are dropped. NaN becomes an empty text.
std::shared_ptr<const Dataset> withKind(const Dataset& ds, Kind1D kind);
// Veusz OperationDatasetSetVal2D (row 0 has the lowest y)
std::shared_ptr<const Dataset> with2DValue(const Dataset2D& ds, qsizetype row, qsizetype column,
                                           double value);

} // namespace datasetedit

// Replace the values of a dataset, keeping its tags and linked file
// (Veusz edits datasets in place: OperationDatasetSetVal, ...SetVal2D,
// ...AddColumn, ...InsertRow and ...DeleteRow)
class OperationDatasetEdit final : public Operation {
public:
    OperationDatasetEdit(QString name, std::shared_ptr<const Dataset> ds, QString descr)
        : m_name(std::move(name)), m_new(std::move(ds)), m_descr(std::move(descr)) {}
    QString description() const override { return m_descr; }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override {
        out.push_back(m_new.get());
        if (m_old)
            out.push_back(m_old->dataset.get());
    }

private:
    QString m_name;
    std::shared_ptr<const Dataset> m_new;
    QString m_descr;
    std::optional<DatasetEntry> m_old;
};

// Veusz OperationDatasetUnlinkFile (forget the file a dataset was read
// from) or, for derived datasets, OperationDatasetUnlinkRelation (keep
// only the values). Tags are kept.
class OperationDatasetUnlink final : public Operation {
public:
    explicit OperationDatasetUnlink(QString name) : m_name(std::move(name)) {}
    QString description() const override { return QStringLiteral("unlink dataset"); }
    QVariant apply(Document& doc) override;
    void revert(Document& doc) override;
    void heldDatasets(std::vector<const Dataset*>& out) const override {
        if (m_old)
            out.push_back(m_old->dataset.get());
    }

private:
    QString m_name;
    std::optional<DatasetEntry> m_old;
};

} // namespace feusz
