// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Datasets: the data plotted by widgets (veusz/datasets).
//
// Datasets are immutable once created and shared between the document
// and its undo history; "changing" a dataset replaces it with a new
// object. Tags are stored by the document next to the dataset.

#include <QString>
#include <QStringList>
#include <QVariant>

#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {

using Column = std::vector<double>;

class Dataset {
public:
    virtual ~Dataset() = default;

    // Veusz class name, e.g. "Dataset", "DatasetText", "DatasetRange".
    virtual QString veuszClass() const = 0;
    // 1 for one-dimensional data
    virtual int dimensions() const = 0;
    // "numeric", "text" or "date" (Veusz datatype / displaytype)
    virtual QString dataType() const = 0;
    virtual qsizetype size() const = 0;

    // Veusz saveToFile(): the commands that recreate the dataset, i.e.
    // saveDataRelationToText() followed by saveDataDumpToText().
    virtual QString saveText(const QString& name) const = 0;

protected:
    Dataset() = default;
};

// Numeric 1D data with optional error columns (Veusz Dataset).
// Symmetric and positive errors are stored as absolute values, negative
// errors as minus absolute values, as Veusz convertNumpy(Neg)Abs does.
class Dataset1D : public Dataset {
public:
    // Throws feusz::Error if the error columns differ in length.
    Dataset1D(Column data, std::optional<Column> serr = {}, std::optional<Column> nerr = {},
              std::optional<Column> perr = {});

    QString veuszClass() const override { return QStringLiteral("Dataset"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    qsizetype size() const override { return qsizetype(m_data.size()); }
    QString saveText(const QString& name) const override;

    const Column& data() const { return m_data; }
    const std::optional<Column>& serr() const { return m_serr; }
    const std::optional<Column>& nerr() const { return m_nerr; }
    const std::optional<Column>& perr() const { return m_perr; }

    // Columns stored as given, without making errors absolute (values of
    // Veusz DatasetExpression). Throws feusz::Error if lengths differ.
    static std::shared_ptr<const Dataset1D> raw(Column data, std::optional<Column> serr,
                                                std::optional<Column> nerr,
                                                std::optional<Column> perr);

protected:
    struct Raw {};
    // columns are stored as given (DatasetRange)
    Dataset1D(Raw, Column data, std::optional<Column> serr, std::optional<Column> nerr,
              std::optional<Column> perr);

    Column m_data;
    std::optional<Column> m_serr, m_nerr, m_perr;
};

// Evenly spaced values (Veusz DatasetRange, SetDataRange(..., linked=True)).
// Ranges keep the Python values given, for saving.
class DatasetRange final : public Dataset1D {
public:
    struct Ranges {
        QVariant data; // (start, stop) tuples; serr etc. may be invalid
        QVariant serr, nerr, perr;
    };
    // Throws feusz::Error for malformed ranges.
    DatasetRange(int numsteps, Ranges ranges);

    QString veuszClass() const override { return QStringLiteral("DatasetRange"); }
    QString saveText(const QString& name) const override;

    int numSteps() const { return m_numsteps; }
    const Ranges& ranges() const { return m_ranges; }
    // Values of a range part, or nullopt if `range` is None.
    static std::optional<Column> evaluate(int numsteps, const QVariant& range);

private:
    // ... of the data, which has to be given
    static Column dataRange(int numsteps, const QVariant& range);

    int m_numsteps;
    Ranges m_ranges;
};

// Strings (Veusz DatasetText).
class DatasetText final : public Dataset {
public:
    explicit DatasetText(QStringList data) : m_data(std::move(data)) {}

    QString veuszClass() const override { return QStringLiteral("DatasetText"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("text"); }
    qsizetype size() const override { return m_data.size(); }
    QString saveText(const QString& name) const override;

    const QStringList& data() const { return m_data; }

private:
    QStringList m_data;
};

// Dates and times as seconds since 2009-01-01T00:00:00 (Veusz
// DatasetDateTime).
class DatasetDateTime final : public Dataset {
public:
    explicit DatasetDateTime(Column data) : m_data(std::move(data)) {}

    QString veuszClass() const override { return QStringLiteral("DatasetDateTime"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("date"); }
    qsizetype size() const override { return qsizetype(m_data.size()); }
    QString saveText(const QString& name) const override;

    const Column& data() const { return m_data; }

private:
    Column m_data;
};

// A 2D grid of numbers (Veusz Dataset2D). Row 0 has the lowest y. Each
// axis has either a (min, max) range, cell edges (n+1 values) or cell
// centres (n values); evenly spaced edges and centres are turned into
// ranges, as Veusz does.
class Dataset2D final : public Dataset {
public:
    using Range = std::pair<double, double>;
    struct Axis {
        std::optional<Range> range;
        std::optional<Column> edge, cent;
    };

    // Throws feusz::Error if the rows differ in length. Lengths and order
    // of edges and centres are checked by the callers (as in Veusz).
    Dataset2D(std::vector<Column> rows, std::optional<Range> xrange, std::optional<Range> yrange,
              std::optional<Column> xedge, std::optional<Column> yedge,
              std::optional<Column> xcent, std::optional<Column> ycent);

    QString veuszClass() const override { return QStringLiteral("Dataset2D"); }
    int dimensions() const override { return 2; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    qsizetype size() const override { return rowCount() * columnCount(); }
    QString saveText(const QString& name) const override;

    qsizetype rowCount() const { return qsizetype(m_rows.size()); }
    qsizetype columnCount() const { return m_rows.empty() ? 0 : qsizetype(m_rows[0].size()); }
    const std::vector<Column>& rows() const { return m_rows; }
    const Axis& xAxis() const { return m_x; }
    const Axis& yAxis() const { return m_y; }

private:
    std::vector<Column> m_rows;
    Axis m_x, m_y;
};

// An n-dimensional array of numbers (Veusz DatasetND), stored in
// row-major order.
class DatasetND final : public Dataset {
public:
    // Throws feusz::Error if the data do not fill the shape.
    DatasetND(std::vector<qsizetype> shape, Column data);

    QString veuszClass() const override { return QStringLiteral("DatasetND"); }
    int dimensions() const override { return -1; } // Veusz: any number
    QString dataType() const override { return QStringLiteral("numeric"); }
    qsizetype size() const override { return qsizetype(m_data.size()); }
    QString saveText(const QString& name) const override;

    const std::vector<qsizetype>& shape() const { return m_shape; }
    const Column& data() const { return m_data; }

private:
    std::vector<qsizetype> m_shape;
    Column m_data;
};

class LinkedFile;

// A dataset in a document with its tags (sorted, unique) and the file
// it is linked to, if any (shared by the datasets read from it).
struct DatasetEntry {
    std::shared_ptr<const Dataset> dataset;
    QStringList tags;
    std::shared_ptr<const LinkedFile> link;
};

// Round-trip scientific notation with at least six decimal places.
QString pyFormatE(double v);

// Veusz datasetNameToDescriptorName(): back-quote names that are not
// plain identifiers.
QString datasetNameToDescriptorName(const QString& name);

} // namespace feusz
