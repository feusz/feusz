// SPDX-License-Identifier: GPL-3.0-or-later
#include "dataeditor.h"

#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/datasetedit.h"
#include "core/datasetrename.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/preferences.h"
#include "core/pastedata.h"
#include "core/pyrepr.h"
#include "databrowser.h"
#include "datacreate2ddialog.h"
#include "datacreatedialog.h"
#include "filterdialog.h"
#include "histodatadialog.h"
#include "plugindialog.h"
#include "render/data2d.h"
#include "tabletext.h"
#include "uicolors.h"

#include <QAbstractTableModel>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyleOption>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTableView>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>
#include <climits>
#include <cmath>
#include <functional>
#include <tuple>

namespace feusz::app {

namespace {

// Veusz uiConvertToDataItem() for numbers: text in the user's locale
// (Feusz: or as Python writes it, as the editors and the formula bar
// show values with all their digits)
std::optional<double> uiNumber(const QVariant& value) {
    if (value.metaType().id() == QMetaType::QString) {
        bool ok = false;
        double v = QLocale().toDouble(value.toString(), &ok);
        if (!ok)
            v = QLocale::c().toDouble(value.toString().trimmed(), &ok);
        return ok ? std::optional(v) : std::nullopt;
    }
    bool ok = false;
    const double v = value.toDouble(&ok);
    return ok ? std::optional(v) : std::nullopt;
}

// Veusz DatasetDateTimeBase.uiConvertToDataItem(): a date, or else a
// number of seconds, or else NaN
double uiDate(const QVariant& value) {
    const QString text = value.toString();
    double v = dateStringToDate(text);
    if (!std::isfinite(v)) {
        bool ok = false;
        const double d = QLocale::c().toDouble(text.trimmed(), &ok);
        if (ok)
            v = d;
    }
    return v;
}

// a cell's value as the formula bar shows it (numbers with all digits)
QString cellText(const QVariant& v) {
    if (!v.isValid())
        return {};
    return v.metaType().id() == QMetaType::Double ? pyReprFloat(v.toDouble()) : v.toString();
}

std::optional<QVariant> uiValue(const Dataset& ds, const QVariant& value, int column = 0);

} // namespace

// The base of the editor's table models: the document's changes as
// layout changes, so that the view keeps its current cell (as Veusz'
// models emit layoutChanged)
class DataTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit DataTableModel(Document* doc, QObject* parent)
        : QAbstractTableModel(parent), m_doc(doc) {
        connect(doc, &Document::aboutToChange, this, [this] { emit layoutAboutToBeChanged(); });
        connect(doc, &Document::changed, this, &DataTableModel::finishChange);
        connect(doc, &Document::changeAborted, this, &DataTableModel::finishChange);
    }

    // `value` (as typed, or a cell's value) into the cell at `row` and
    // `column`, which may be the row after the last (or further, where
    // the model adds rows up to it), in a batch of the document (pasting,
    // filling)
    bool setCell(int row, int column, const QVariant& value) {
        if (column < 0 || column >= columnCount() || row < 0)
            return false;
        const auto cell = source(createIndex(row, column));
        const auto ds = stored(cell.name);
        if (!ds || !editable(cell.name))
            return false;
        if (const auto* grid = dynamic_cast<const Dataset2D*>(ds.get())) {
            const auto number = uiNumber(value);
            if (!number || row >= grid->rowCount())
                return false;
            m_edits[cell.name].push_back({column, gridRow(*grid, row), *number});
        } else {
            const auto converted = uiValue(*ds, value, cell.column);
            if (!converted || cell.column < 0)
                return false;
            m_edits[cell.name].push_back({cell.column, row, *converted});
        }
        return true;
    }

    void commitCells(const QString& description) {
        auto edits = std::exchange(m_edits, {});
        if (edits.empty())
            return;
        auto op = std::make_unique<OperationMultiple>(description);
        for (const auto& [name, cells] : edits)
            op->add(std::make_unique<OperationDatasetEdit>(
                name, datasetedit::withValues(*stored(name), cells), description));
        m_doc->applyOperation(std::move(op));
    }

    // Feusz (dataset_editor.md §6): the dataset shown at `index` and
    // which of its columns (0 data, 1-3 errors; -1 for 2D and n-D)
    struct Source {
        QString name;
        int column = -1;
    };
    virtual Source source(const QModelIndex& index) const = 0;
    // whether the cell is past the end of its dataset (where typing
    // makes it longer)
    virtual bool pastEnd(const QModelIndex&) const { return false; }

    QVariant data(const QModelIndex& index, int role) const override {
        // Feusz (dataset_editor.md §6.1): read-only columns on grey,
        // cells past a dataset's end hatched
        if (role == Qt::BackgroundRole && index.isValid()) {
            const auto ds = stored(source(index).name);
            if (ds && !datasetEditable(*ds))
                return QApplication::palette().brush(QPalette::Window);
            if (pastEnd(index))
                return QBrush(QApplication::palette().color(QPalette::Mid), Qt::BDiagPattern);
            return {};
        }
        if (role != Qt::DisplayRole && role != Qt::EditRole)
            return {};
        return value(index);
    }
    // the value at `index`, or an invalid QVariant
    virtual QVariant value(const QModelIndex& index) const = 0;

protected:
    // apply an operation, false if it failed
    bool apply(std::unique_ptr<Operation> op) {
        try {
            m_doc->applyOperation(std::move(op));
            return true;
        } catch (const Error&) {
            return false;
        }
    }
    std::shared_ptr<const Dataset> stored(const QString& name) const {
        return m_doc->dataset(name);
    }
    std::shared_ptr<const Dataset> values(const QString& name) const {
        return m_doc->evaluated(name);
    }
    Qt::ItemFlags editFlags(const QModelIndex& index, const QString& name) const {
        Qt::ItemFlags f = QAbstractTableModel::flags(index);
        if (editable(name))
            f |= Qt::ItemIsEditable;
        return f;
    }
    // Veusz Dataset.editable, and Feusz (dataset_editor.md E6): not
    // linked to a file (reading it again would undo the edits; the
    // editor offers to unlink first)
    bool editable(const QString& name) const {
        const auto it = m_doc->datasets().find(name);
        return it != m_doc->datasets().end() && !it->second.link &&
               datasetEditable(*it->second.dataset);
    }
    virtual void refresh() {}
    // Feusz (dataset_editor.md §6.1): the dataset of column `section`
    // (with "ƒ " if it is read only) and its type, over its columns
    QVariant bandData(int section, Qt::Orientation orientation, int role) const {
        if (orientation != Qt::Horizontal || section < 0 || section >= columnCount())
            return {};
        const QString name = source(createIndex(0, section)).name;
        const auto ds = stored(name);
        if (!ds)
            return {};
        return role == DatasetHeaderRole ? QVariant(derivedMark(name) + name)
                                         : QVariant(DataBrowser::typeName(*ds));
    }
    static bool bandRole(int role) { return role == DatasetHeaderRole || role == DatasetTypeRole; }
    // Feusz (dataset_editor.md §6.1): "ƒ " before a read-only column
    QString derivedMark(const QString& name) const {
        const auto ds = stored(name);
        return ds && !datasetEditable(*ds) ? QStringLiteral("ƒ ") : QString();
    }

    virtual int gridRow(const Dataset2D&, int row) const { return row; }
    std::map<QString, std::vector<datasetedit::CellEdit>> m_edits;
    Document* m_doc;

private:
    void finishChange() {
        refresh();
        // indexes beyond the new size are dropped
        const int rows = rowCount(), columns = columnCount();
        for (const QModelIndex& i : persistentIndexList())
            if (i.row() >= rows || i.column() >= columns)
                changePersistentIndex(i, QModelIndex());
        emit layoutChanged();
    }
};

namespace {

// A column's value of a 1D dataset's values, for display
QVariant cell(const Dataset& ds, int column, qsizetype row) {
    if (row < 0 || row >= ds.size())
        return {};
    if (const auto* d = dynamic_cast<const Dataset1D*>(&ds)) {
        const std::optional<Column>* cols[] = {nullptr, &d->serr(), &d->nerr(), &d->perr()};
        if (column == 0)
            return d->data()[size_t(row)];
        if (column < 4 && *cols[column])
            return (**cols[column])[size_t(row)];
        return {};
    }
    if (column != 0)
        return {};
    if (const auto* t = dynamic_cast<const DatasetText*>(&ds))
        return t->data()[row];
    if (const auto* t = dynamic_cast<const DatasetDateTime*>(&ds))
        return dateFloatToString(t->data()[size_t(row)]);
    return {};
}

QString columnLabel(const Dataset& ds, int column) {
    static const char* const labels[] = {"Data", "Sym. errors", "Neg. errors", "Pos. errors"};
    return dynamic_cast<const Dataset1D*>(&ds) && column < 4 ? QObject::tr(labels[column])
                                                             : QObject::tr("Data");
}

// Veusz uiConvertToDataItem(): the value typed for a cell of `ds`
std::optional<QVariant> uiValue(const Dataset& ds, const QVariant& value, int column) {
    // (Feusz, Veusz #640) an error cleared: no error there, 0; a column of
    // no errors is taken away (datasetedit::withValues())
    if (column >= 1 && column <= 3 && dynamic_cast<const Dataset1D*>(&ds) &&
        value.metaType().id() == QMetaType::QString && value.toString().trimmed().isEmpty())
        return 0.0;
    if (dynamic_cast<const DatasetText*>(&ds))
        return value.toString();
    if (dynamic_cast<const DatasetDateTime*>(&ds))
        return uiDate(value);
    if (const auto v = uiNumber(value))
        return *v;
    return std::nullopt;
}

// Veusz DatasetTableModel1D: the columns of one 1D dataset, with a
// blank row at the end for adding values
class Model1D final : public DataTableModel {
    Q_OBJECT

public:
    Model1D(Document* doc, QString name, QObject* parent)
        : DataTableModel(doc, parent), m_name(std::move(name)) {}

    int rowCount(const QModelIndex& parent = {}) const override {
        const auto ds = values(m_name);
        return parent.isValid() || !ds ? 0 : int(ds->size()) + 1;
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        const auto ds = values(m_name);
        return parent.isValid() || !ds ? 0 : datasetedit::columnCount(*ds);
    }
    QVariant value(const QModelIndex& index) const override {
        const auto ds = values(m_name);
        return ds ? cell(*ds, index.column(), index.row()) : QVariant();
    }
    Source source(const QModelIndex& index) const override { return {m_name, index.column()}; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (bandRole(role))
            return bandData(section, orientation, role);
        const auto ds = values(m_name);
        if (ds && orientation == Qt::Horizontal && role == ColumnHeaderRole)
            return columnLabel(*ds, section);
        if (!ds || role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Horizontal)
            return derivedMark(m_name) + columnLabel(*ds, section);
        return section == ds->size() ? QVariant(QStringLiteral("+")) : QVariant(section + 1);
    }
    Qt::ItemFlags flags(const QModelIndex& index) const override {
        return index.isValid() ? editFlags(index, m_name) : Qt::ItemIsEnabled;
    }
    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        // Veusz setData(): adds the column or row if needed
        const auto ds = stored(m_name);
        if (!index.isValid() || role != Qt::EditRole || !ds || !editable(m_name))
            return false;
        const auto v = uiValue(*ds, value, index.column());
        if (!v)
            return false;
        try {
            return apply(std::make_unique<OperationDatasetEdit>(
                m_name, datasetedit::withValue(*ds, index.column(), index.row(), *v),
                tr("set value")));
        } catch (const Error&) {
            return false;
        }
    }
    bool insertRows(int row, int count, const QModelIndex& = {}) override {
        const auto ds = stored(m_name);
        try {
            return ds && editable(m_name) &&
                   apply(std::make_unique<OperationDatasetEdit>(
                       m_name, datasetedit::withRowsInserted(*ds, row, count),
                       tr("insert dataset row")));
        } catch (const Error&) {
            return false;
        }
    }
    bool removeRows(int row, int count, const QModelIndex& = {}) override {
        const auto ds = stored(m_name);
        try {
            return ds && editable(m_name) &&
                   apply(std::make_unique<OperationDatasetEdit>(
                       m_name, datasetedit::withRowsDeleted(*ds, row, count),
                       tr("delete dataset row")));
        } catch (const Error&) {
            return false;
        }
    }

private:
    QString m_name;
};

// Veusz DatasetTableModelMulti: the columns of several 1D datasets side
// by side
class ModelMulti final : public DataTableModel {
    Q_OBJECT

public:
    ModelMulti(Document* doc, QStringList names, QObject* parent)
        : DataTableModel(doc, parent), m_names(std::move(names)) {
        refresh();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : m_rows;
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(m_columns.size());
    }
    QVariant value(const QModelIndex& index) const override {
        if (!valid(index))
            return {};
        const Col& c = m_columns[size_t(index.column())];
        const auto ds = values(c.name);
        return ds ? cell(*ds, c.column, index.row()) : QVariant();
    }
    Source source(const QModelIndex& index) const override {
        if (!valid(index))
            return {};
        const Col& c = m_columns[size_t(index.column())];
        return {c.name, c.column};
    }
    bool pastEnd(const QModelIndex& index) const override {
        // (the last row adds to all)
        const auto ds = valid(index) ? values(m_columns[size_t(index.column())].name) : nullptr;
        return ds && index.row() >= ds->size() && index.row() < m_rows - 1;
    }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role == DatasetTypeRole)
            return bandData(section, orientation, role);
        if (orientation == Qt::Horizontal && role == Qt::ToolTipRole && section >= 0 &&
            section < int(m_columns.size()))
            return m_columns[size_t(section)].name; // (Veusz #430: the whole name)
        if (orientation == Qt::Horizontal &&
            (role == DatasetHeaderRole || role == ColumnHeaderRole) && section >= 0 &&
            section < int(m_columns.size())) {
            const Col& c = m_columns[size_t(section)];
            const auto ds = values(c.name);
            if (!ds)
                return {};
            return role == DatasetHeaderRole ? derivedMark(c.name) + c.name
                                             : columnLabel(*ds, c.column);
        }
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Horizontal) {
            if (section < 0 || section >= int(m_columns.size()))
                return {};
            const Col& c = m_columns[size_t(section)];
            const auto ds = values(c.name);
            return ds ? derivedMark(c.name) + c.name + QLatin1Char('\n') +
                            columnLabel(*ds, c.column)
                      : QVariant();
        }
        return section == m_rows - 1 ? QVariant(QStringLiteral("+")) : QVariant(section + 1);
    }
    Qt::ItemFlags flags(const QModelIndex& index) const override {
        return valid(index) ? editFlags(index, m_columns[size_t(index.column())].name)
                            : Qt::ItemIsEnabled;
    }
    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        // Veusz setData(): rows are added up to the one edited
        if (!valid(index) || role != Qt::EditRole)
            return false;
        const Col& c = m_columns[size_t(index.column())];
        auto ds = stored(c.name);
        if (!ds || !editable(c.name))
            return false;
        const auto v = uiValue(*ds, value, c.column);
        if (!v)
            return false;
        try {
            if (index.row() > ds->size())
                ds = datasetedit::withRowsInserted(*ds, ds->size(), index.row() - ds->size());
            return apply(std::make_unique<OperationDatasetEdit>(
                c.name, datasetedit::withValue(*ds, c.column, index.row(), *v), tr("set value")));
        } catch (const Error&) {
            return false;
        }
    }
    bool insertRows(int row, int count, const QModelIndex& = {}) override {
        return editRows(row, count, true);
    }
    bool removeRows(int row, int count, const QModelIndex& = {}) override {
        return editRows(row, count, false);
    }

protected:
    // Veusz updateCounts()
    void refresh() override {
        m_columns.clear();
        m_rows = 0;
        for (const QString& name : m_names) {
            const auto ds = values(name);
            if (!ds || ds->dimensions() != 1)
                continue;
            m_rows = std::max(m_rows, int(ds->size()) + 1);
            // (the columns that exist)
            m_columns.push_back({name, 0});
            if (const auto* d = dynamic_cast<const Dataset1D*>(ds.get())) {
                const bool has[] = {bool(d->serr()), bool(d->nerr()), bool(d->perr())};
                for (int c = 1; c < 4; ++c)
                    if (has[c - 1])
                        m_columns.push_back({name, c});
            }
        }
    }

private:
    struct Col {
        QString name;
        int column;
    };
    bool valid(const QModelIndex& index) const {
        return index.isValid() && index.column() < int(m_columns.size());
    }
    // Veusz insertRows(), removeRows(): the datasets reaching `row`
    bool editRows(int row, int count, bool insert) {
        auto op =
            std::make_unique<OperationMultiple>(insert ? tr("insert rows") : tr("delete rows"));
        for (const QString& name : m_names) {
            const auto ds = stored(name);
            if (!ds || ds->dimensions() != 1 || !editable(name) || ds->size() < row)
                continue;
            op->add(std::make_unique<OperationDatasetEdit>(
                name,
                insert ? datasetedit::withRowsInserted(*ds, row, count)
                       : datasetedit::withRowsDeleted(*ds, row, count),
                op->description()));
        }
        return !op->isEmpty() && apply(std::move(op));
    }

    QStringList m_names;
    std::vector<Col> m_columns;
    int m_rows = 0;
};

// Veusz DatasetTableModel2D: the grid with the highest y at the top; the
// headers give pixel numbers and centres, tool tips the pixels' edges
class Model2D final : public DataTableModel {
    Q_OBJECT

public:
    Model2D(Document* doc, QString name, QObject* parent)
        : DataTableModel(doc, parent), m_name(std::move(name)) {
        refresh();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        const auto d = grid();
        return parent.isValid() || !d ? 0 : int(d->rowCount());
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        const auto d = grid();
        return parent.isValid() || !d ? 0 : int(d->columnCount());
    }
    QVariant value(const QModelIndex& index) const override {
        const auto d = grid();
        if (!d || !index.isValid())
            return {};
        return d->rows()[size_t(gridRow(*d, index.row()))][size_t(index.column())];
    }
    Source source(const QModelIndex&) const override { return {m_name, -1}; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (bandRole(role))
            return bandData(section, orientation, role);
        if (role == ColumnHeaderRole)
            role = Qt::DisplayRole;
        const bool x = orientation == Qt::Horizontal;
        const std::vector<double>& cent = x ? m_xcent : m_ycent;
        const std::vector<double>& edge = x ? m_xedge : m_yedge;
        const int n = int(cent.size());
        if (section < 0 || section >= n || edge.size() != cent.size() + 1)
            return {};
        // (y upside down: high y at the top)
        const int i = x || m_lowFirst ? section : n - section - 1;
        // (Veusz numbers the x pixels as it does the y ones, from the
        // right: len(ycent)-section; here they are counted from the left)
        if (role == Qt::DisplayRole)
            return QStringLiteral("%1 (%2)").arg(i + 1).arg(uiFloatToString(cent[size_t(i)], 4));
        if (role == Qt::ToolTipRole)
            return QStringLiteral("%1–%2").arg(uiFloatToString(edge[size_t(i)]),
                                               uiFloatToString(edge[size_t(i) + 1]));
        return {};
    }
    Qt::ItemFlags flags(const QModelIndex& index) const override {
        return index.isValid() ? editFlags(index, m_name) : Qt::ItemIsEnabled;
    }
    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        const auto d = std::dynamic_pointer_cast<const Dataset2D>(stored(m_name));
        const auto v = uiNumber(value);
        if (!index.isValid() || role != Qt::EditRole || !d || !v || !editable(m_name))
            return false;
        try {
            return apply(std::make_unique<OperationDatasetEdit>(
                m_name, datasetedit::with2DValue(*d, gridRow(*d, index.row()), index.column(), *v),
                tr("change 2D dataset value")));
        } catch (const Error&) {
            return false;
        }
    }

protected:
    // Veusz updatePixelCoords()
    void refresh() override {
        m_xcent.clear();
        m_ycent.clear();
        m_xedge.clear();
        m_yedge.clear();
        if (const auto d = grid()) {
            m_xcent = render::pixelCentres(d->xAxis(), d->columnCount());
            m_ycent = render::pixelCentres(d->yAxis(), d->rowCount());
            m_xedge = render::pixelEdges(d->xAxis(), d->columnCount());
            m_yedge = render::pixelEdges(d->yAxis(), d->rowCount());
        }
    }

private:
    std::shared_ptr<const Dataset2D> grid() const {
        return std::dynamic_pointer_cast<const Dataset2D>(values(m_name));
    }
    // the dataset's row (0 lowest y) shown at table row `row`
    int gridRow(const Dataset2D& d, int row) const override {
        return m_lowFirst ? row : int(d.rowCount()) - row - 1;
    }

public:
    // Feusz (dataset_editor.md §6.1, Veusz #69): the lowest y at the top
    void setLowFirst(bool low) {
        beginResetModel();
        m_lowFirst = low;
        endResetModel();
    }

private:
    bool m_lowFirst = false;

    QString m_name;
    std::vector<double> m_xcent, m_ycent, m_xedge, m_yedge;
};

// Veusz DatasetTableModelND: the values in order, with their indices
class ModelND final : public DataTableModel {
    Q_OBJECT

public:
    ModelND(Document* doc, QString name, QObject* parent)
        : DataTableModel(doc, parent), m_name(std::move(name)) {}

    int rowCount(const QModelIndex& parent = {}) const override {
        const auto d = array();
        return parent.isValid() || !d ? 0 : int(d->size());
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() || !array() ? 0 : 1;
    }
    QVariant value(const QModelIndex& index) const override {
        const auto d = array();
        if (!d || !index.isValid() || index.row() >= d->size())
            return {};
        return d->data()[size_t(index.row())];
    }
    Source source(const QModelIndex&) const override { return {m_name, -1}; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (bandRole(role))
            return bandData(section, orientation, role);
        const auto d = array();
        if (role == ColumnHeaderRole && d && orientation == Qt::Horizontal)
            return tr("Value");
        if (role != Qt::DisplayRole || !d)
            return {};
        if (orientation == Qt::Horizontal)
            return tr("Value");
        // N.unravel_index(), counted from 1
        QStringList idx;
        qsizetype rest = section;
        for (auto it = d->shape().rbegin(); it != d->shape().rend(); ++it) {
            const qsizetype n = std::max<qsizetype>(*it, 1);
            idx.prepend(QString::number(rest % n + 1));
            rest /= n;
        }
        return idx.join(QLatin1Char(','));
    }

private:
    std::shared_ptr<const DatasetND> array() const {
        return std::dynamic_pointer_cast<const DatasetND>(values(m_name));
    }

    QString m_name;
};

// Feusz (dataset_editor.md §6.2): the editor's table, moving as
// spreadsheets do: Enter goes down (Shift+Enter up), also after typing
// Feusz (dataset_editor.md §6.1): the header in two levels, each
// dataset's name and type above its columns, what each column is below;
// the name or type double-clicked to change it, and a "+" after the last
// column for new datasets
class GroupHeader final : public QHeaderView {
public:
    explicit GroupHeader(QWidget* parent) : QHeaderView(Qt::Horizontal, parent) {
        m_plus = new QToolButton(this);
        m_plus->setObjectName(QStringLiteral("HeaderNewColumn"));
        m_plus->setText(QStringLiteral("+"));
        m_plus->setAutoRaise(true);
        m_plus->setPopupMode(QToolButton::InstantPopup);
        // (a "+" alone, without the arrow of a menu under it)
        m_plus->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
        m_plus->setToolTip(QObject::tr("New dataset beside those shown"));
        connect(this, &QHeaderView::sectionResized, this, [this] { placePlus(); });
        connect(this, &QHeaderView::sectionCountChanged, this, [this] { placePlus(); });
        connect(this, &QHeaderView::geometriesChanged, this, [this] { placePlus(); });
    }

    QToolButton* plus() const { return m_plus; }
    // the name (0) or type (1) of the dataset over section `logical`
    // double-clicked
    std::function<void(int logical, int line)> m_edit;

    // the band of the dataset names and types, and its lines
    int lineHeight() const { return fontMetrics().height(); }
    int smallHeight() const { return QFontMetrics(smallFont()).height(); }
    int margin() const { return style()->pixelMetric(QStyle::PM_HeaderMargin, nullptr, this) + 1; }
    int bandHeight() const { return lineHeight() + smallHeight() + 2 * margin(); }
    bool grouped() const { return model() && count() > 0 && !group(logicalIndex(0)).isEmpty(); }
    // the band over section `logical`, across its dataset's sections
    // (viewport coordinates)
    QRect bandRect(int logical) const {
        const QString name = group(logical);
        int first = visualIndex(logical), last = first;
        while (first > 0 && group(logicalIndex(first - 1)) == name)
            --first;
        while (last + 1 < count() && group(logicalIndex(last + 1)) == name)
            ++last;
        const int left = sectionViewportPosition(logicalIndex(first));
        const int l = logicalIndex(last);
        return QRect(left, 0, sectionViewportPosition(l) + sectionSize(l) - left, bandHeight());
    }
    // the rectangle of the name line of the band `band`
    QRect nameRect(const QRect& band) const {
        return QRect(band.left() + 4, band.top() + margin(), band.width() - 8, lineHeight());
    }

    // the name editor (editDatasetName()) over its dataset's band, as the
    // columns scroll and change width
    void placeEditor() {
        auto* e = findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        if (!e || !e->isVisible())
            return;
        const QString name = e->property("group").toString();
        for (int v = 0; v < count(); ++v)
            if (const int logical = logicalIndex(v); group(logical) == name) {
                const QRect r = nameRect(bandRect(logical)).adjusted(-2, -2, 2, 2);
                if (e->geometry() != r)
                    e->setGeometry(r);
                return;
            }
    }

    QSize sizeHint() const override {
        QSize s = QHeaderView::sizeHint();
        // (the band, then a line for the columns: tall enough for the
        // descenders of "y" and "g")
        s.setHeight(bandHeight() + lineHeight() + 2 * margin());
        return s;
    }

protected:
    QFont smallFont() const {
        QFont f = font();
        f.setPointSizeF(f.pointSizeF() * 0.85);
        return f;
    }
    QString group(int logical) const {
        return model() ? model()->headerData(logical, Qt::Horizontal, DatasetHeaderRole).toString()
                       : QString();
    }
    // the band whose name is being edited (its editor shown), if any
    QString editedName() const {
        const auto* e = findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
        return e && e->isVisible() ? e->property("group").toString() : QString();
    }
    void paintSection(QPainter* painter, const QRect& rect, int logical) const override {
        if (group(logical).isEmpty()) {
            QHeaderView::paintSection(painter, rect, logical);
            return;
        }
        // (the lower part; the band is painted across the dataset)
        QStyleOptionHeader opt;
        initStyleOption(&opt);
        opt.rect = rect.adjusted(0, bandHeight(), 0, 0);
        opt.section = logical;
        opt.text = model()->headerData(logical, Qt::Horizontal, ColumnHeaderRole).toString();
        opt.textAlignment = Qt::AlignCenter;
        if (selectionModel() && selectionModel()->columnIntersectsSelection(logical, rootIndex()))
            opt.state |= QStyle::State_On;
        style()->drawControl(QStyle::CE_Header, &opt, painter, this);
    }
    void paintEvent(QPaintEvent* event) override {
        QHeaderView::paintEvent(event);
        placePlus();
        if (!grouped())
            return;
        placeEditor();
        QPainter painter(viewport());
        const QFont small = smallFont();
        for (int v = 0; v < count();) {
            const int logical = logicalIndex(v);
            const QString name = group(logical);
            const QRect band = bandRect(logical);
            int end = v + 1;
            while (end < count() && group(logicalIndex(end)) == name)
                ++end;
            v = end;
            if (!band.intersects(event->rect()))
                continue;
            QStyleOptionHeader opt;
            initStyleOption(&opt);
            opt.rect = band;
            opt.position = QStyleOptionHeader::Middle;
            style()->drawControl(QStyle::CE_HeaderSection, &opt, &painter, this);
            painter.save();
            painter.setClipRect(band);
            const QRect line = nameRect(band);
            // (not under its editor while the name is edited)
            if (name != editedName()) {
                painter.setPen(palette().color(QPalette::ButtonText));
                painter.drawText(line, Qt::AlignCenter,
                                 fontMetrics().elidedText(name, Qt::ElideMiddle, line.width()));
            }
            painter.setFont(small);
            painter.setPen(palette().color(QPalette::PlaceholderText));
            const QRect typeLine(line.left(), line.bottom() + 1, line.width(), smallHeight());
            painter.drawText(typeLine, Qt::AlignCenter,
                             QFontMetrics(small).elidedText(
                                 model()->headerData(logical, Qt::Horizontal, DatasetTypeRole)
                                     .toString(),
                                 Qt::ElideRight, typeLine.width()));
            painter.restore();
        }
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        const int logical = logicalIndexAt(e->pos());
        if (m_edit && logical >= 0 && grouped() && e->pos().y() < bandHeight()) {
            m_edit(logical, e->pos().y() < margin() + lineHeight() ? 0 : 1);
            return;
        }
        QHeaderView::mouseDoubleClickEvent(e);
    }

private:
    // the "+" just after the last column (at the right edge while the
    // columns are wider than the table)
    void placePlus() {
        const int h = std::max(height(), lineHeight() + 2 * margin());
        const int w = lineHeight() + 8;
        int x = 0;
        if (count() > 0) {
            const int last = logicalIndex(count() - 1);
            x = sectionViewportPosition(last) + sectionSize(last);
        }
        x = std::max(0, std::min(x, viewport()->width() - w));
        const QRect r(viewport()->x() + x, 0, w, h);
        if (m_plus->geometry() != r)
            m_plus->setGeometry(r);
        m_plus->raise();
        m_plus->show();
    }

    QToolButton* m_plus;
};

class DataTable final : public QTableView {
public:
    explicit DataTable(QWidget* parent) : QTableView(parent) {
        setHorizontalHeader(new GroupHeader(this));
        connect(&m_dragScroll, &QTimer::timeout, this, [this] { dragScrollStep(); });
    }

    // the header laid out again for a new model: Qt keeps its height
    // when the number of columns stays (one dataset with errors, then
    // two datasets: one line of header text, then two)
    void relayoutHeader() {
        horizontalHeader()->updateGeometry();
        updateGeometries();
    }

    void moveBy(int rows) {
        const QModelIndex i = currentIndex();
        if (!i.isValid() || !model())
            return;
        const int row = i.row() + rows;
        if (row >= 0 && row < model()->rowCount())
            setCurrentIndex(model()->index(row, i.column()));
    }
    // set while an editor is closed to fill the selection (Ctrl+Enter)
    bool m_noMove = false;
    // Feusz (dataset_editor.md §6.2): the selection's bottom right corner
    // dragged down to row `to`, to continue its columns
    std::function<void(int to)> m_extend;

    // the handle at the bottom right of the selection (viewport
    // coordinates), or an empty rectangle
    QRect handleRect() const {
        const QRect cells = selectionBounds();
        if (cells.isEmpty())
            return {};
        const QRect r = visualRect(model()->index(cells.bottom(), cells.right()));
        if (!r.isValid())
            return {};
        return QRect(r.right() - 3, r.bottom() - 3, 7, 7);
    }
    // the rows (y) and columns (x) of the selected cells, or an empty
    // rectangle
    QRect selectionBounds() const {
        if (!selectionModel() || !model())
            return {};
        // (from the selection's ranges: a whole column selected is one
        // range, not a cell each, as this runs at every repaint)
        const QItemSelection selection = selectionModel()->selection();
        int top = INT_MAX, left = INT_MAX, bottom = -1, right = -1;
        for (const QItemSelectionRange& r : selection) {
            if (!r.isValid())
                continue;
            top = std::min(top, r.top());
            left = std::min(left, r.left());
            bottom = std::max(bottom, r.bottom());
            right = std::max(right, r.right());
        }
        if (bottom < 0)
            return {};
        return QRect(QPoint(left, top), QPoint(right, bottom));
    }
    // (while the corner is dragged) the cells it will fill, or an empty
    // rectangle (viewport coordinates)
    QRect dragRect() const {
        const QRect cells = selectionBounds();
        if (!m_dragging || cells.isEmpty() || m_dragTo <= cells.bottom())
            return {};
        const QRect from = visualRect(model()->index(cells.bottom() + 1, cells.left()));
        const QRect to = visualRect(model()->index(m_dragTo, cells.right()));
        return from.united(to);
    }

protected:
    void paintEvent(QPaintEvent* e) override {
        QTableView::paintEvent(e);
        if (!m_extend)
            return;
        QPainter p(viewport());
        // Feusz: the cells the drag will fill, shaded and outlined with the
        // selection, so that it shows how far it goes
        if (const QRect fill = dragRect(); fill.isValid()) {
            QColor shade = palette().color(QPalette::Highlight);
            shade.setAlpha(60);
            p.fillRect(fill, shade);
            const QRect cells = selectionBounds();
            const QRect all =
                visualRect(model()->index(cells.top(), cells.left())).united(fill);
            p.setPen(QPen(palette().color(QPalette::Highlight), 2, Qt::DashLine));
            p.drawRect(all.adjusted(1, 1, -1, -1));
        }
        if (const QRect h = handleRect(); h.isValid()) {
            p.fillRect(h, palette().color(QPalette::Highlight));
            p.setPen(palette().color(QPalette::Base));
            p.drawRect(h.adjusted(0, 0, -1, -1));
        }
    }
    void mousePressEvent(QMouseEvent* e) override {
        // (a drag whose release the table did not hear: given up, so that
        // this click fills nothing)
        cancelDrag();
        if (e->button() == Qt::LeftButton && m_extend && handleRect().contains(e->pos())) {
            m_dragging = true;
            m_dragTo = -1;
            viewport()->setCursor(Qt::CrossCursor);
            return;
        }
        QTableView::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!m_dragging) {
            viewport()->setCursor(m_extend && handleRect().contains(e->pos()) ? Qt::CrossCursor
                                                                              : Qt::ArrowCursor);
            QTableView::mouseMoveEvent(e);
            return;
        }
        // (the button let go where the table did not hear it: no fill)
        if (!(e->buttons() & Qt::LeftButton)) {
            cancelDrag();
            QTableView::mouseMoveEvent(e);
            return;
        }
        m_dragY = e->pos().y();
        dragTarget();
        // (below the table: it scrolls down, a step at a time, while the
        // pointer stays there)
        if (m_dragY >= viewport()->height() && !m_dragScroll.isActive())
            m_dragScroll.start(50);
        else if (m_dragY < viewport()->height())
            m_dragScroll.stop();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (!m_dragging) {
            QTableView::mouseReleaseEvent(e);
            return;
        }
        m_dragging = false;
        m_dragScroll.stop();
        viewport()->setCursor(Qt::ArrowCursor);
        viewport()->update();
        if (m_dragTo >= 0)
            m_extend(m_dragTo);
    }

    void focusOutEvent(QFocusEvent* e) override {
        // (another window, a dialog: the drag given up)
        cancelDrag();
        QTableView::focusOutEvent(e);
    }

private:
    void cancelDrag() {
        if (!m_dragging)
            return;
        m_dragging = false;
        m_dragScroll.stop();
        viewport()->setCursor(Qt::ArrowCursor);
        viewport()->update();
    }
    // the row the corner is dragged to, from the pointer's height: the
    // last row shown while it is below them (not the last of the data)
    void dragTarget() {
        if (!model())
            return;
        const int y = std::min(m_dragY, viewport()->height() - 1);
        const int row = rowAt(y);
        m_dragTo = row >= 0 ? row : (y > 0 ? model()->rowCount() - 1 : -1);
        viewport()->update();
    }
    void dragScrollStep() {
        // (the button let go elsewhere: the drag given up)
        if (!m_dragging || !(QGuiApplication::mouseButtons() & Qt::LeftButton)) {
            cancelDrag();
            m_dragScroll.stop();
            return;
        }
        QScrollBar* bar = verticalScrollBar();
        bar->setValue(bar->value() + bar->singleStep());
        dragTarget();
    }

    bool m_dragging = false;
    int m_dragTo = -1;
    int m_dragY = 0;
    QTimer m_dragScroll{this};

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && state() != EditingState &&
            !(e->modifiers() & Qt::ControlModifier)) {
            moveBy(e->modifiers() & Qt::ShiftModifier ? -1 : 1);
            return;
        }
        QTableView::keyPressEvent(e);
    }
    void closeEditor(QWidget* editor, QAbstractItemDelegate::EndEditHint hint) override {
        QTableView::closeEditor(editor, hint);
        if (hint == QAbstractItemDelegate::SubmitModelCache && !m_noMove)
            moveBy(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier ? -1 : 1);
    }
};

// Feusz: a dataset's name edited in the header; Escape gives up
class NameEdit final : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    bool m_done = false;

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape) {
            m_done = true;
            hide();
            deleteLater();
            return;
        }
        QLineEdit::keyPressEvent(e);
    }
};

// Veusz ViewDelegate: numbers edited as text, as uiFloatToString() gives
// them (not with a spin box). Feusz (dataset_editor.md §6.2): Ctrl+Enter
// puts what is typed in all the selected cells (`fill`).
class ViewDelegate final : public QStyledItemDelegate {
public:
    ViewDelegate(DataTable* table, std::function<void(const QString&)> fill)
        : QStyledItemDelegate(table), m_table(table), m_fill(std::move(fill)) {}

    bool eventFilter(QObject* object, QEvent* event) override {
        auto* editor = qobject_cast<QLineEdit*>(object);
        if (editor && event->type() == QEvent::KeyPress) {
            const auto* k = static_cast<QKeyEvent*>(event);
            if ((k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) &&
                (k->modifiers() & Qt::ControlModifier)) {
                const QString text = editor->text();
                m_table->m_noMove = true;
                emit closeEditor(editor, QAbstractItemDelegate::NoHint);
                m_table->m_noMove = false;
                m_fill(text);
                return true;
            }
        }
        return QStyledItemDelegate::eventFilter(object, event);
    }
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override {
        if (index.data().metaType().id() == QMetaType::Double)
            return new QLineEdit(parent);
        return QStyledItemDelegate::createEditor(parent, option, index);
    }
    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        const QVariant v = index.data();
        if (auto* e = qobject_cast<QLineEdit*>(editor); e && v.metaType().id() == QMetaType::Double)
            e->setText(uiFloatToString(v.toDouble()));
        else
            QStyledItemDelegate::setEditorData(editor, index);
    }

private:
    DataTable* m_table;
    std::function<void(const QString&)> m_fill;
};

} // namespace

DataEditor::DataEditor(Document* doc, DataBrowser* browser, QWidget* parent)
    : QWidget(parent), m_doc(doc), m_browser(browser), m_table(new DataTable(this)),
      m_panel(new QWidget(this)) {
    setObjectName(QStringLiteral("DataEditor"));
    m_table->setObjectName(QStringLiteral("DataTable"));
    auto* table = static_cast<DataTable*>(m_table);
    table->m_extend = [this](int to) { extendSelection(to); };
    m_table->setItemDelegate(
        new ViewDelegate(table, [this](const QString& text) { fillSelection(text); }));

    // actions for the table
    const std::tuple<QString, QKeySequence, std::function<void()>> actions[] = {
        {tr("Copy"), QKeySequence::Copy, [this] { copyCells(); }},
        {tr("Copy with names"), {}, [this] { copyCells(true); }},
        // (Feusz, dataset_editor.md §8.1)
        {tr("Copy as CSV"), {}, [this] { copyCellsAs(CopyFormat::Csv); }},
        {tr("Copy as Markdown"), {}, [this] { copyCellsAs(CopyFormat::Markdown); }},
        {tr("Copy as LaTeX"), {}, [this] { copyCellsAs(CopyFormat::Latex); }},
        {tr("Paste"), QKeySequence::Paste, [this] { pasteCells(); }},
        {{}, {}, {}},
        // (Feusz, dataset_editor.md §6.2: the rows of the selection)
        {tr("Insert row"), QKeySequence(Qt::CTRL | Qt::Key_Plus), [this] { insertRow(); }},
        {tr("Delete row"), QKeySequence(Qt::CTRL | Qt::Key_Minus), [this] { deleteRow(); }},
        {tr("Clear"), QKeySequence::Delete, [this] { clearCells(); }},
        {{}, {}, {}},
        // (Feusz, dataset_editor.md §6.2, E10)
        {tr("Fill down"), QKeySequence(Qt::CTRL | Qt::Key_D), [this] { fillDown(); }},
        {tr("Fill series"), {}, [this] { fillSeries(); }},
        {tr("Fill blanks from above"), {}, [this] { fillBlanks(); }},
        {{}, {}, {}},
        // (Feusz, dataset_editor.md §6.3)
        {tr("Find…"), QKeySequence::Find, [this] { showFind(); }},
#ifdef Q_OS_MACOS // (Cmd+H hides the application)
        {tr("Replace…"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F), [this] { showFind(true); }},
#else
        {tr("Replace…"), QKeySequence(Qt::CTRL | Qt::Key_H), [this] { showFind(true); }},
#endif
        {{}, {}, {}},
        // (Feusz, dataset_editor.md E8)
        {tr("Sort ascending"), {}, [this] { sortRows(false); }},
        {tr("Sort descending"), {}, [this] { sortRows(true); }},
    };
    for (const auto& [text, key, slot] : actions) {
        auto* a = new QAction(text, m_table);
        a->setSeparator(!slot);
        a->setShortcut(key);
        a->setShortcutContext(Qt::WidgetShortcut);
        if (slot)
            connect(a, &QAction::triggered, this, slot);
        m_table->addAction(a);
    }
    // (Feusz, dataset_editor.md §8.3: a table from elsewhere, as new
    // datasets; with Paste too when nothing is shown, so both stay on)
    for (QAction* a : m_table->actions())
        if (a->text() == tr("Paste"))
            a->setObjectName(QStringLiteral("TablePaste"));
    auto* pasteNew = new QAction(tr("Paste as new datasets…"), m_table);
    pasteNew->setObjectName(QStringLiteral("PasteNew"));
    pasteNew->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_V));
    pasteNew->setShortcutContext(Qt::WidgetShortcut);
    connect(pasteNew, &QAction::triggered, this, [this] {
        if (!pasteAsNew())
            emit message(tr("The clipboard has no table to paste."));
    });
    m_table->addAction(pasteNew);
    // (Feusz, dataset_editor.md §6.1, Veusz #69: 2D grids either way up)
    auto* lowFirst = new QAction(tr("Lowest y at top"), m_table);
    lowFirst->setObjectName(QStringLiteral("LowestFirst"));
    lowFirst->setCheckable(true);
    connect(lowFirst, &QAction::toggled, this, [this](bool on) {
        m_lowFirst = on;
        if (auto* m = dynamic_cast<Model2D*>(m_table->model()))
            m->setLowFirst(on);
    });
    m_table->addAction(lowFirst);
    m_table->setContextMenuPolicy(Qt::ActionsContextMenu);

    // Feusz (dataset_editor.md §4): the buttons under the Data pane
    // (Veusz' dataset dialog had them beside its list); deleting,
    // unlinking and re-editing are in the Data pane's menu
    m_duplicate = new QPushButton(tr("D&uplicate"), m_panel);
    m_duplicate->setObjectName(QStringLiteral("DuplicateButton"));
    connect(m_duplicate, &QPushButton::clicked, this, &DataEditor::duplicateDatasets);
    auto* newButton = new QPushButton(tr("New"), m_panel);
    newButton->setObjectName(QStringLiteral("NewButton"));
    auto* newMenu = new QMenu(newButton);
    const QString kinds[] = {tr("Numerical dataset"), tr("Text dataset"), tr("Date/time dataset")};
    for (int k = 0; k < 3; ++k)
        connect(newMenu->addAction(kinds[k]), &QAction::triggered, this,
                [this, k] { newDataset(k); });
    newButton->setMenu(newMenu);
    auto* createButton = new QPushButton(tr("Crea&te…"), m_panel);
    createButton->setObjectName(QStringLiteral("CreateButton"));
    connect(createButton, &QPushButton::clicked, this, &DataEditor::createRequested);
    auto* importButton = new QPushButton(tr("&Import…"), m_panel);
    importButton->setObjectName(QStringLiteral("ImportButton"));
    connect(importButton, &QPushButton::clicked, this, &DataEditor::importRequested);

    // the panel (under the Data pane): where the selected datasets are
    // used, small, then the buttons
    m_panel->setObjectName(QStringLiteral("DatasetPanel"));
    auto* pl = new QVBoxLayout(m_panel);
    pl->setContentsMargins(0, 2, 0, 0);
    pl->setSpacing(2);
    QFont small = m_panel->font();
    small.setPointSizeF(small.pointSizeF() * 0.85);
    auto* usedBy = new QLabel(tr("Used by"), m_panel);
    usedBy->setObjectName(QStringLiteral("UsagesLabel"));
    usedBy->setFont(small);
    usedBy->setForegroundRole(QPalette::PlaceholderText);
    m_usages = new QListWidget(m_panel);
    m_usages->setObjectName(QStringLiteral("UsageList"));
    m_usages->setFont(small);
    m_usages->setToolTip(tr("Click a widget to show it in the Plot mode"));
    m_usages->setMaximumHeight(QFontMetrics(small).height() * 4 + 6);
    connect(m_usages, &QListWidget::itemClicked, this, &DataEditor::usageClicked);
    pl->addWidget(usedBy);
    pl->addWidget(m_usages);
    auto* grid = new QGridLayout;
    grid->setSpacing(2);
    QPushButton* order[] = {m_duplicate, newButton, createButton, importButton};
    for (int i = 0; i < int(std::size(order)); ++i)
        grid->addWidget(order[i], i / 2, i % 2);
    pl->addLayout(grid);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    // Feusz (dataset_editor.md §6.2): the formula bar above the table
    m_formula = new QLineEdit(this);
    m_formula->setObjectName(QStringLiteral("FormulaBar"));
    connect(m_formula, &QLineEdit::returnPressed, this, &DataEditor::commitFormula);
    // (§6.3) beside it, the rows to show
    m_rowFilter = new QLineEdit(this);
    m_rowFilter->setObjectName(QStringLiteral("RowFilter"));
    m_rowFilter->setPlaceholderText(tr("Filter rows"));
    m_rowFilter->setClearButtonEnabled(true);
    m_rowFilter->setToolTip(tr("Show only the rows with a value containing this text"));
    connect(m_rowFilter, &QLineEdit::textChanged, this, &DataEditor::applyRowFilter);
    // (§6.2) the "+": a new dataset beside those shown
    auto* plus = new QToolButton(this);
    plus->setObjectName(QStringLiteral("NewColumnButton"));
    plus->setText(QStringLiteral("+"));
    plus->setToolTip(tr("New dataset: a name, and a value or =expression"));
    // Feusz: the "+" after the last column, and the arrow of this one: new
    // datasets of a type, of a value, or made by an operation
    m_newMenu = new QMenu(this);
    m_newMenu->setObjectName(QStringLiteral("NewColumnMenu"));
    const char* const typeNames[] = {QT_TR_NOOP("Numerical dataset"), QT_TR_NOOP("Text dataset"),
                                     QT_TR_NOOP("Date/time dataset")};
    const char* const typeIds[] = {"NewNumeric", "NewText", "NewDate"};
    for (int k = 0; k < 3; ++k) {
        QAction* a = m_newMenu->addAction(tr(typeNames[k]), this, [this, k] { addDataset(k); });
        a->setObjectName(QLatin1String(typeIds[k]));
    }
    QAction* valueAction = m_newMenu->addAction(tr("Value or =expression…"), this, [this] {
        m_newBar->show();
        m_newName->setFocus();
    });
    valueAction->setObjectName(QStringLiteral("NewValue"));
    m_newMenu->addSeparator();
    m_opsMenu = m_newMenu->addMenu(tr("From an operation"));
    m_opsMenu->setObjectName(QStringLiteral("NewFromOperation"));
    connect(m_opsMenu, &QMenu::aboutToShow, this, [this] {
        if (m_opsMenu->isEmpty() && m_fillOps)
            m_fillOps(m_opsMenu);
    });
    connect(m_newMenu, &QMenu::aboutToShow, this, [this] {
        // (what there is before an operation makes new datasets)
        m_menuBefore.clear();
        for (const auto& [name, entry] : m_doc->datasets())
            m_menuBefore.insert(name);
        m_menuSteps = m_doc->undoDescriptions().size();
        m_menuWindows = QApplication::topLevelWidgets();
        m_menuTag = sheetTag();
        m_menuShown = true;
    });
    connect(m_opsMenu, &QMenu::triggered, this, &DataEditor::operationChosen);
    plus->setMenu(m_newMenu);
    plus->setPopupMode(QToolButton::MenuButtonPopup);
    auto* header = static_cast<GroupHeader*>(m_table->horizontalHeader());
    header->plus()->setMenu(m_newMenu);
    header->m_edit = [this](int logical, int line) { editBand(logical, line); };
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(header, &QHeaderView::customContextMenuRequested, this, &DataEditor::headerMenu);
    connect(m_doc, &Document::changed, this, &DataEditor::documentChangedWhileAdopting);
    auto* top = new QHBoxLayout;
    top->addWidget(m_formula, 3);
    top->addWidget(m_rowFilter, 1);
    top->addWidget(plus);
    layout->addLayout(top);
    m_newBar = new QWidget(this);
    m_newBar->setObjectName(QStringLiteral("NewColumnBar"));
    m_newName = new QLineEdit(m_newBar);
    m_newName->setObjectName(QStringLiteral("NewColumnName"));
    m_newName->setPlaceholderText(tr("Name"));
    m_newValue = new QLineEdit(m_newBar);
    m_newValue->setObjectName(QStringLiteral("NewColumnValue"));
    m_newValue->setPlaceholderText(tr("Value, or =expression"));
    auto* add = new QPushButton(tr("Add"), m_newBar);
    add->setObjectName(QStringLiteral("NewColumnAdd"));
    auto* nl = new QHBoxLayout(m_newBar);
    nl->setContentsMargins(0, 0, 0, 0);
    nl->addWidget(new QLabel(tr("New dataset:"), m_newBar));
    nl->addWidget(m_newName, 1);
    nl->addWidget(m_newValue, 2);
    nl->addWidget(add);
    auto addNow = [this] {
        if (newColumn(m_newName->text(), m_newValue->text())) {
            m_newName->clear();
            m_newValue->clear();
            m_newBar->hide();
            m_table->setFocus();
        }
    };
    connect(add, &QPushButton::clicked, this, addNow);
    connect(m_newValue, &QLineEdit::returnPressed, this, addNow);
    connect(m_newName, &QLineEdit::returnPressed, m_newValue, qOverload<>(&QWidget::setFocus));
    connect(plus, &QToolButton::clicked, this, [this] {
        m_newBar->setVisible(!m_newBar->isVisible());
        if (m_newBar->isVisible())
            m_newName->setFocus();
    });
    m_newBar->hide();
    layout->addWidget(m_newBar);

    // (§6.3) find and replace, under the formula bar when asked for
    m_findBar = new QWidget(this);
    m_findBar->setObjectName(QStringLiteral("FindBar"));
    m_findText = new QLineEdit(m_findBar);
    m_findText->setObjectName(QStringLiteral("FindText"));
    m_findText->setPlaceholderText(tr("Find"));
    m_replaceText = new QLineEdit(m_findBar);
    m_replaceText->setObjectName(QStringLiteral("ReplaceText"));
    m_replaceText->setPlaceholderText(tr("Replace with"));
    auto* next = new QPushButton(tr("Find next"), m_findBar);
    next->setObjectName(QStringLiteral("FindNextButton"));
    auto* replace = new QPushButton(tr("Replace"), m_findBar);
    replace->setObjectName(QStringLiteral("ReplaceButton"));
    auto* replaceAllButton = new QPushButton(tr("Replace all"), m_findBar);
    replaceAllButton->setObjectName(QStringLiteral("ReplaceAllButton"));
    auto* close = new QPushButton(tr("Close"), m_findBar);
    auto findNow = [this] {
        if (!findNext(m_findText->text()))
            emit message(tr("'%1' not found").arg(m_findText->text()));
    };
    connect(m_findText, &QLineEdit::returnPressed, this, findNow);
    connect(next, &QPushButton::clicked, this, findNow);
    connect(replace, &QPushButton::clicked, this, &DataEditor::replaceOne);
    connect(replaceAllButton, &QPushButton::clicked, this, [this] {
        const int n = replaceAll(m_findText->text(), m_replaceText->text());
        emit message(tr("%n cell(s) replaced", nullptr, n));
    });
    connect(close, &QPushButton::clicked, this, [this] {
        m_findBar->hide();
        m_table->setFocus();
    });
    auto* closeKey = new QAction(m_findBar);
    closeKey->setShortcut(QKeySequence(Qt::Key_Escape));
    closeKey->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(closeKey, &QAction::triggered, close, &QPushButton::click);
    m_findBar->addAction(closeKey);
    m_replaceRow = new QWidget(m_findBar);
    auto* rl = new QHBoxLayout(m_replaceRow);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->addWidget(m_replaceText, 1);
    rl->addWidget(replace);
    rl->addWidget(replaceAllButton);
    auto* fl = new QGridLayout(m_findBar);
    fl->setContentsMargins(0, 0, 0, 0);
    fl->addWidget(m_findText, 0, 0);
    fl->addWidget(next, 0, 1);
    fl->addWidget(close, 0, 2);
    fl->addWidget(m_replaceRow, 1, 0, 1, 3);
    m_findBar->hide();
    layout->addWidget(m_findBar);

    // (E6) datasets linked to files: edited only once unlinked
    m_linkBanner = new QWidget(this);
    m_linkBanner->setObjectName(QStringLiteral("LinkBanner"));
    m_linkBanner->setAutoFillBackground(true);
    m_linkBanner->setBackgroundRole(QPalette::ToolTipBase);
    m_linkText = new QLabel(m_linkBanner);
    m_linkText->setWordWrap(true);
    m_linkText->setForegroundRole(QPalette::ToolTipText);
    auto* unlinkEdit = new QPushButton(tr("Unlink and edit"), m_linkBanner);
    unlinkEdit->setObjectName(QStringLiteral("UnlinkEditButton"));
    connect(unlinkEdit, &QPushButton::clicked, this, [this] {
        auto op = std::make_unique<OperationMultiple>(tr("unlink datasets"));
        for (const QString& n : m_names)
            if (const auto it = m_doc->datasets().find(n);
                it != m_doc->datasets().end() && it->second.link)
                op->add(std::make_unique<OperationDatasetUnlink>(n));
        if (!op->isEmpty())
            apply(std::move(op));
    });
    auto* bl = new QHBoxLayout(m_linkBanner);
    bl->addWidget(m_linkText, 1);
    bl->addWidget(unlinkEdit);
    m_linkBanner->hide();
    layout->addWidget(m_linkBanner);

    // (§8.3) the paste draft, in place of the table while shown
    m_draft = new QWidget(this);
    m_draft->setObjectName(QStringLiteral("PasteDraft"));
    m_draftHeader = new QCheckBox(tr("First row has the names"), m_draft);
    m_draftHeader->setObjectName(QStringLiteral("PasteHeader"));
    auto* create = new QPushButton(tr("Create datasets"), m_draft);
    create->setObjectName(QStringLiteral("PasteCreate"));
    create->setDefault(true);
    auto* cancel = new QPushButton(tr("Cancel"), m_draft);
    cancel->setObjectName(QStringLiteral("PasteCancel"));
    m_draftColumns = new QTableWidget(m_draft);
    m_draftColumns->setObjectName(QStringLiteral("PasteColumns"));
    m_draftError = new QLabel(m_draft);
    m_draftError->setObjectName(QStringLiteral("PasteError"));
    m_draftError->setWordWrap(true);
    connect(m_draftHeader, &QCheckBox::toggled, this, &DataEditor::fillDraft);
    connect(create, &QPushButton::clicked, this, &DataEditor::createFromDraft);
    connect(cancel, &QPushButton::clicked, this, &DataEditor::closeDraft);
    auto* dl = new QVBoxLayout(m_draft);
    dl->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("<b>New datasets from the clipboard</b>"), m_draft));
    row->addWidget(m_draftHeader);
    row->addStretch();
    row->addWidget(create);
    row->addWidget(cancel);
    dl->addLayout(row);
    dl->addWidget(m_draftColumns, 1);
    dl->addWidget(m_draftError);
    m_draft->hide();
    layout->addWidget(m_draft, 1);
    layout->addWidget(m_table, 1);
    // (E7) the sheets
    m_sheets = new QTabBar(this);
    m_sheets->setObjectName(QStringLiteral("SheetTabs"));
    m_sheets->setShape(QTabBar::RoundedSouth);
    m_sheets->setExpanding(false);
    m_sheets->addTab(tr("Selection"));
    m_sheets->setTabToolTip(0, tr("The datasets selected in the Data pane"));
    // (Feusz, dataset hierarchy H2) sheets by folder or by tag
    m_sheetsByFolder = Preferences::instance().value(QStringLiteral("dataeditor_sheets")) !=
                       QStringLiteral("tag");
    m_sheets->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_sheets, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QMenu menu;
        QAction* folders = menu.addAction(tr("Sheets by folder"));
        QAction* tags = menu.addAction(tr("Sheets by tag"));
        folders->setCheckable(true);
        tags->setCheckable(true);
        folders->setChecked(m_sheetsByFolder);
        tags->setChecked(!m_sheetsByFolder);
        if (QAction* a = menu.exec(m_sheets->mapToGlobal(pos)))
            setSheetsByFolder(a == folders);
    });
    connect(m_sheets, &QTabBar::currentChanged, this, &DataEditor::sheetChosen);
    layout->addWidget(m_sheets);
    layout->addWidget(m_panel);

    // (knowledge.md §3.1) nothing yet: what to begin with
    m_begin = new QLabel(m_table->viewport());
    m_begin->setObjectName(QStringLiteral("BeginHere"));
    m_begin->setAlignment(Qt::AlignCenter);
    m_begin->setText(tr("<p>There are no data yet.</p>"
                        "<p><a href=\"import\">Import a file…</a></p>"
                        "<p><a href=\"new\">Make new datasets…</a></p>"
                        "<p>or paste cells copied from a spreadsheet</p>"));
    connect(m_begin, &QLabel::linkActivated, this, [this](const QString& link) {
        if (link == QLatin1String("import"))
            emit importRequested();
        else
            this->newMenu()->popup(QCursor::pos());
    });
    auto* begin = new QVBoxLayout(m_table->viewport());
    begin->addWidget(m_begin, 0, Qt::AlignCenter);
    const auto empty = [this] { m_begin->setVisible(m_doc->datasets().empty()); };
    connect(m_doc, &Document::changed, this, empty);
    empty();
    connect(m_browser, &DataBrowser::selectedChanged, this, &DataEditor::datasetsSelected);
    // (§6.1) a header dragged: its dataset moved among those shown
    m_table->horizontalHeader()->setSectionsMovable(true);
    connect(m_table->horizontalHeader(), &QHeaderView::sectionMoved, this,
            &DataEditor::columnMoved);
    connect(m_doc, &Document::changed, this, &DataEditor::updateButtons);
    connect(m_doc, &Document::changed, this, &DataEditor::updateSheets);
    connect(m_doc, &Document::changed, this, &DataEditor::updateFormula);
    connect(m_doc, &Document::changed, this, [this] {
        applyRowFilter();
        emit summaryChanged(selectionSummary());
    });
    // (Feusz: those the Data pane has selected, where Veusz shows the
    // first dataset)
    datasetsSelected(m_browser->selectedNames());
    updateSheets();
}

DataEditor::~DataEditor() = default;

bool DataEditor::canRecreate(const Document& doc, const QString& name) {
    return DataCreateDialog::canReEdit(doc, name) || DataCreate2DDialog::canReEdit(doc, name) ||
           HistoDataDialog::canReEdit(doc, name) || FilterDialog::canReEdit(doc, name) ||
           !PluginDialog::pluginOf(doc, name).isEmpty();
}

void DataEditor::selectDatasets(const QStringList& names) {
    m_browser->select(names);
    datasetsSelected(m_browser->selectedNames());
}

void DataEditor::datasetsSelected(const QStringList& names) {
    // (choosing datasets in the Data pane goes back to its sheet)
    if (m_sheets->currentIndex() > 0) {
        const QSignalBlocker block(m_sheets);
        m_sheets->setCurrentIndex(0);
    }
    showDatasets(names);
}

void DataEditor::setSheetsByFolder(bool byFolder) {
    if (byFolder == m_sheetsByFolder)
        return;
    m_sheetsByFolder = byFolder;
    Preferences::instance().setValue(QStringLiteral("dataeditor_sheets"),
                                     byFolder ? QStringLiteral("folder") : QStringLiteral("tag"));
    {
        const QSignalBlocker block(m_sheets);
        m_sheets->setCurrentIndex(0);
        while (m_sheets->count() > 1)
            m_sheets->removeTab(1);
    }
    updateSheets();
    showDatasets(m_browser->selectedNames());
}

QString DataEditor::sheetFolder() const {
    return m_sheetsByFolder && m_sheets->currentIndex() > 0
               ? m_sheets->tabData(m_sheets->currentIndex()).toString()
               : QString();
}

void DataEditor::updateSheets() {
    // Feusz (dataset_editor.md E7): a sheet for each tag, in order; or
    // (dataset hierarchy H2) for each folder with datasets
    QStringList tags, folders;
    for (const auto& [name, entry] : m_doc->datasets()) {
        for (const QString& t : entry.tags)
            if (!tags.contains(t))
                tags << t;
        if (const QString f = datapath::folderOf(name); !f.isEmpty() && !folders.contains(f))
            folders << f;
    }
    std::sort(tags.begin(), tags.end());
    std::sort(folders.begin(), folders.end());
    // (the bar shown while either has sheets: its menu chooses)
    const bool any = !tags.isEmpty() || !folders.isEmpty();
    if (m_sheetsByFolder)
        tags = folders;
    QStringList now;
    for (int i = 1; i < m_sheets->count(); ++i)
        now << m_sheets->tabData(i).toString();
    if (tags != now) {
        const QString current = m_sheets->tabData(m_sheets->currentIndex()).toString();
        const QSignalBlocker block(m_sheets);
        while (m_sheets->count() > 1)
            m_sheets->removeTab(1);
        for (const QString& t : tags) {
            const int i = m_sheets->addTab(t);
            m_sheets->setTabData(i, t);
            m_sheets->setTabToolTip(i, m_sheetsByFolder
                                           ? tr("The datasets in the folder '%1'").arg(t)
                                           : tr("The datasets tagged '%1'").arg(t));
        }
        m_sheets->setCurrentIndex(current.isEmpty() ? 0
                                                    : std::max(0, int(tags.indexOf(current)) + 1));
    }
    m_sheets->setVisible(any);
    // (the sheet's datasets may have changed)
    if (m_sheets->currentIndex() > 0)
        sheetChosen(m_sheets->currentIndex());
    else if (tags != now)
        showDatasets(m_browser->selectedNames());
}

void DataEditor::sheetChosen(int index) {
    if (index <= 0) {
        showDatasets(m_browser->selectedNames());
        return;
    }
    const QString tag = m_sheets->tabData(index).toString();
    QStringList names;
    for (const auto& [name, entry] : m_doc->datasets())
        if (m_sheetsByFolder ? datapath::folderOf(name) == tag : entry.tags.contains(tag))
            names << name;
    showDatasets(names);
}

bool DataEditor::sortRows(bool descending) {
    // Feusz (dataset_editor.md E8): the rows stay together, so every
    // dataset shown is sorted the same way
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    const QModelIndex at = m_table->currentIndex();
    if (!model || !at.isValid())
        return false;
    QStringList shown;
    for (int c = 0; c < model->columnCount(); ++c) {
        const QString n = model->source(model->index(0, c)).name;
        if (!n.isEmpty() && !shown.contains(n))
            shown << n;
    }
    qsizetype length = -1;
    for (const QString& n : shown) {
        const auto ds = m_doc->dataset(n);
        if (!ds || ds->dimensions() != 1 || !datasetEditable(*ds) || m_doc->datasets().at(n).link) {
            emit message(tr("Not sorted: '%1' cannot be edited.").arg(n));
            return false;
        }
        if (length >= 0 && ds->size() != length) {
            emit message(tr("Not sorted: the datasets shown differ in length."));
            return false;
        }
        length = ds->size();
    }
    const DataTableModel::Source key = model->source(at);
    try {
        const auto order =
            datasetedit::sortOrder(*m_doc->dataset(key.name), key.column, descending);
        auto op = std::make_unique<OperationMultiple>(tr("sort rows"));
        for (const QString& n : shown)
            op->add(std::make_unique<OperationDatasetEdit>(
                n, datasetedit::withRowsOrdered(*m_doc->dataset(n), order), op->description()));
        m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit message(tr("Not sorted: %1").arg(e.message()));
        return false;
    }
    return true;
}

void DataEditor::showDatasets(const QStringList& names) {
    // Veusz slotDatasetsSelected(): a model for the datasets' kind
    if (names == m_names && m_table->model())
        return;
    m_names = names;
    QAbstractItemModel* model = nullptr;
    if (names.size() == 1) {
        const auto ds = m_doc->dataset(names[0]);
        if (ds && ds->dimensions() == 1)
            model = new Model1D(m_doc, names[0], this);
        else if (ds && ds->dimensions() == 2) {
            auto* m2 = new Model2D(m_doc, names[0], this);
            m2->setLowFirst(m_lowFirst);
            model = m2;
        } else if (ds && ds->dimensions() == -1)
            model = new ModelND(m_doc, names[0], this);
    } else if (names.size() > 1) {
        model = new ModelMulti(m_doc, names, this);
    }
    for (QAction* a : m_table->actions())
        a->setEnabled(model != nullptr || a->objectName() == QLatin1String("TablePaste") ||
                      a->objectName() == QLatin1String("PasteNew"));
    if (auto* low = m_table->findChild<QAction*>(QStringLiteral("LowestFirst")))
        low->setVisible(dynamic_cast<Model2D*>(model) != nullptr);
    // (a name being edited in the header goes with its datasets, unrenamed,
    // as Escape leaves it)
    if (auto* edit = static_cast<NameEdit*>(m_table->horizontalHeader()->findChild<QLineEdit*>(
            QStringLiteral("HeaderNameEditor")));
        edit && !edit->m_done) {
        edit->m_done = true;
        edit->hide();
        edit->deleteLater();
    }
    QAbstractItemModel* old = m_table->model();
    m_table->setModel(model);
    static_cast<DataTable*>(m_table)->relayoutHeader();
    if (model) {
        connect(m_table->selectionModel(), &QItemSelectionModel::currentChanged, this,
                &DataEditor::updateFormula);
        connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
                [this] { emit summaryChanged(selectionSummary()); });
    }
    updateFormula();
    applyRowFilter();
    emit summaryChanged(selectionSummary());
    if (old)
        old->deleteLater();
    updateButtons();
}

void DataEditor::updateButtons() {
    // Feusz (dataset_editor.md E6): those linked to files are edited only
    // once unlinked (reading the file again would undo the edits)
    QStringList linked;
    for (const QString& name : m_names)
        if (const auto it = m_doc->datasets().find(name); it != m_doc->datasets().end() &&
                                                          it->second.link &&
                                                          datasetEditable(*it->second.dataset))
            linked << name;
    m_linkBanner->setVisible(!linked.isEmpty());
    m_linkText->setText(
        tr("%1 linked to a file: reading it again would undo changes. Unlink to edit.")
            .arg(linked.size() == 1 ? tr("'%1' is").arg(linked.front())
                                    : tr("%n datasets are", nullptr, int(linked.size()))));
    m_duplicate->setEnabled(!m_browser->selectedNames().isEmpty());
    updateUsages();
}

void DataEditor::columnMoved(int logical, int oldVisual, int newVisual) {
    // Feusz (dataset_editor.md §6.1): the table keeps its columns in the
    // model's order (copying, pasting and filling go by it), so the
    // header is put back and the datasets are shown in the new order,
    // each with all its columns
    QHeaderView* header = m_table->horizontalHeader();
    {
        const QSignalBlocker block(header);
        header->moveSection(newVisual, oldVisual);
    }
    auto* model = qobject_cast<DataTableModel*>(m_table->model());
    if (!model || m_names.size() < 2 || oldVisual == newVisual)
        return;
    const QString moved = model->source(model->index(0, logical)).name;
    const int at = header->logicalIndex(newVisual);
    const QString target = model->source(model->index(0, at)).name;
    if (moved.isEmpty() || target.isEmpty() || moved == target)
        return;
    QStringList names = m_names;
    names.removeAll(moved);
    // (to the right: after the target; to the left: before it)
    const int t = int(names.indexOf(target));
    names.insert(newVisual > oldVisual ? t + 1 : t, moved);
    const QModelIndex current = m_table->currentIndex();
    const DataTableModel::Source was =
        current.isValid() ? model->source(current) : DataTableModel::Source{};
    const int row = current.row();
    showDatasets(names);
    // (the same cell current again)
    if (auto* now = qobject_cast<DataTableModel*>(m_table->model()); now && !was.name.isEmpty())
        for (int c = 0; c < now->columnCount(); ++c) {
            const DataTableModel::Source s = now->source(now->index(0, c));
            if (s.name == was.name && s.column == was.column) {
                m_table->setCurrentIndex(now->index(row, c));
                break;
            }
        }
}

void DataEditor::updateUsages() {
    // Feusz (dataset_editor.md §4, §7.1): the usages of the datasets
    // shown, found as for a rename; for a sheet of many, the first ones
    // (each costs a walk of the document)
    constexpr int maxNames = 20;
    m_usages->clear();
    int searched = 0;
    const QStringList names = m_browser->selectedNames();
    for (const QString& name : names) {
        if (!m_doc->dataset(name))
            continue;
        if (++searched > maxNames) {
            auto* more = new QListWidgetItem(tr("(only the first %1 datasets shown)").arg(maxNames),
                                             m_usages);
            more->setFlags(Qt::NoItemFlags);
            break;
        }
        for (const DatasetReference& r : datasetReferences(*m_doc, name)) {
            QString target, text;
            if (r.where.startsWith(QLatin1String("dataset "))) {
                // (a dataset made from it: shown in the Data mode)
                text = tr("dataset %1 (%2)").arg(r.where.mid(8), r.what);
            } else {
                // (the widget holding the setting: the setting may be in
                // a group of it)
                QString path = r.where;
                while (path.lastIndexOf(QLatin1Char('/')) > 0) {
                    path.truncate(path.lastIndexOf(QLatin1Char('/')));
                    if (m_doc->findWidget(path)) {
                        target = path;
                        break;
                    }
                }
                text = QStringLiteral("%1 — %2").arg(
                    target.isEmpty() ? r.where : target.section(QLatin1Char('/'), -1), r.what);
            }
            if (names.size() > 1)
                text = QStringLiteral("%1: %2").arg(name, text);
            auto* item = new QListWidgetItem(text, m_usages);
            item->setData(Qt::UserRole, target);
            item->setData(Qt::UserRole + 1, r.where.startsWith(QLatin1String("dataset "))
                                                ? r.where.mid(8)
                                                : QString());
            item->setToolTip(r.where);
        }
    }
    if (m_usages->count() == 0 && !names.isEmpty()) {
        auto* none = new QListWidgetItem(tr("(not used)"), m_usages);
        none->setFlags(Qt::NoItemFlags);
    }
}

void DataEditor::usageClicked(QListWidgetItem* item) {
    if (!item)
        return;
    if (const QString path = item->data(Qt::UserRole).toString(); !path.isEmpty())
        emit widgetRequested(path);
    else if (const QString ds = item->data(Qt::UserRole + 1).toString(); !ds.isEmpty())
        selectDatasets({ds});
}

void DataEditor::apply(std::unique_ptr<Operation> op) {
    try {
        m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Feusz"), e.message());
    }
}

void DataEditor::duplicateDatasets() {
    // Veusz slotDatasetDuplicate(): copies named name_2, name_3, ...
    // without links or tags
    OperationDatasetsSet::Datasets sets;
    for (const QString& n : m_browser->selectedNames()) {
        QString copy;
        for (int i = 2;; ++i) {
            copy = QStringLiteral("%1_%2").arg(n).arg(i);
            if (!m_doc->datasets().count(copy))
                break;
        }
        sets[copy] = datasetCopy(*m_doc, n);
    }
    if (!sets.empty())
        apply(std::make_unique<OperationDatasetsSet>(std::move(sets), tr("duplicate datasets")));
}

void DataEditor::newDataset(int kind) {
    // Veusz newDataset(): "new dataset", "new dataset 1", ...
    // ((Feusz, dataset hierarchy H2) in the folder of the sheet shown)
    const QString folder = sheetFolder();
    QString name = datapath::joined(folder, tr("new dataset"));
    for (int i = 1; m_doc->datasets().count(name); ++i)
        name = datapath::joined(folder, tr("new dataset %1").arg(i));
    std::shared_ptr<const Dataset> ds;
    if (kind == 0)
        ds = std::make_shared<Dataset1D>(Column{0.0});
    else if (kind == 1)
        ds = std::make_shared<DatasetText>(QStringList{QString()});
    else
        ds = std::make_shared<DatasetDateTime>(Column{});
    apply(OperationDatasetsSet::one(name, ds));
    if (!m_doc->datasets().count(name))
        return;
    // (Feusz) shown in the editor, its name to type in the sheet's header
    emit editorRequested();
    selectDatasets({name});
    QMetaObject::invokeMethod(
        this, [this, name] { editDatasetName(name); }, Qt::QueuedConnection);
}

TableCells DataEditor::selectedCells(bool names) const {
    // Veusz slotCopy(): the selected cells by rows, numbers as Python
    // str() gives them (all their digits). Feusz leaves empty cells blank
    // where Veusz writes None, so that spreadsheets see no value.
    QAbstractItemModel* model = m_table->model();
    if (!model)
        return {};
    QModelIndexList indexes = m_table->selectionModel()->selectedIndexes();
    if (indexes.isEmpty())
        return {};
    std::sort(indexes.begin(), indexes.end(), [](const QModelIndex& a, const QModelIndex& b) {
        return std::pair(a.row(), a.column()) < std::pair(b.row(), b.column());
    });
    TableCells rows;
    int last = -1;
    for (const QModelIndex& i : indexes) {
        if (i.row() != last)
            rows << QStringList();
        last = i.row();
        rows.last() << cellText(i.data());
    }
    if (names) {
        // the columns of the first row's cells (without the read-only mark)
        const QString mark = QStringLiteral("ƒ ");
        QStringList header;
        for (const QModelIndex& i : indexes)
            if (i.row() == indexes.front().row()) {
                QString h = model->headerData(i.column(), Qt::Horizontal)
                                .toString()
                                .replace(QLatin1Char('\n'), QLatin1Char(' '));
                if (h.startsWith(mark))
                    h.remove(0, mark.size());
                header << h;
            }
        rows.prepend(header);
    }
    return rows;
}

void DataEditor::copyCells(bool names) {
    // (rows by lines, cells by tabs) and Feusz: an HTML table too (E12)
    const TableCells rows = selectedCells(names);
    if (rows.isEmpty())
        return;
    auto* mime = new QMimeData;
    mime->setText(tableToText(rows));
    mime->setHtml(tableToHtml(rows));
    QApplication::clipboard()->setMimeData(mime);
}

void DataEditor::copyCellsAs(CopyFormat format) {
    // Feusz (dataset_editor.md §8.1): the selected cells with their
    // columns' names, as text in another format
    const TableCells rows = selectedCells(true);
    if (rows.isEmpty())
        return;
    QApplication::clipboard()->setText(format == CopyFormat::Csv ? tableToCsv(rows)
                                       : format == CopyFormat::Markdown
                                           ? tableToMarkdown(rows, true)
                                           : tableToLatex(rows, true));
}

void DataEditor::pasteCells() {
    // (Feusz, dataset_editor.md §8.3: with nothing shown, as new datasets)
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    if (!model) {
        pasteAsNew();
        return;
    }
    const TableCells rows =
        tableFromText(QApplication::clipboard()->text(), QLocale().decimalPoint().front());
    if (rows.isEmpty())
        return;
    // where: the current cell; one value fills the selected cells
    QModelIndexList targets;
    const QModelIndexList selected = m_table->selectionModel()->selectedIndexes();
    if (rows.size() == 1 && rows.front().size() == 1 && selected.size() > 1)
        targets = selected;
    QModelIndex at = m_table->currentIndex();
    if (!at.isValid() && !selected.isEmpty())
        at = selected.front();
    if (!at.isValid() && targets.isEmpty())
        return;
    int refused = 0;
    if (!targets.isEmpty()) {
        for (const QModelIndex& i : targets)
            if (!m_table->isRowHidden(i.row()))
                refused += !model->setCell(i.row(), i.column(), rows.front().front());
    } else {
        int dest = at.row();
        for (qsizetype r = 0; r < rows.size(); ++r, ++dest) {
            while (dest < model->rowCount() && m_table->isRowHidden(dest))
                ++dest;
            for (qsizetype c = 0; c < rows[r].size(); ++c)
                if (!rows[r][c].isEmpty()) // (an empty cell leaves the value)
                    refused += !model->setCell(dest, at.column() + int(c), rows[r][c]);
        }
    }
    try {
        model->commitCells(tr("paste values"));
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Feusz"), e.message());
    }
    // (Feusz: in passing, as the other edits of many cells)
    if (refused)
        emit message(tr("%n value(s) could not be pasted (read only, not a number, or no "
                        "column there).",
                        nullptr, refused));
}

namespace {

// the part of an expression dataset a column shows (0 data, 1-3 errors)
QString* expressionPart(DatasetExpression::Parts& parts, int column) {
    QString* p[] = {&parts.data, &parts.serr, &parts.nerr, &parts.perr};
    return column >= 0 && column < 4 ? p[column] : nullptr;
}

} // namespace

void DataEditor::updateFormula() {
    // Feusz (dataset_editor.md §6.2, Veusz #696): the value with all its
    // digits; for an expression dataset, "=" and its expression
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    const QModelIndex at = m_table->currentIndex();
    m_formula->clear();
    m_formula->setReadOnly(true);
    if (!model || !at.isValid())
        return;
    const DataTableModel::Source src = model->source(at);
    const auto ds = m_doc->dataset(src.name);
    if (const auto* e = dynamic_cast<const DatasetExpression*>(ds.get())) {
        DatasetExpression::Parts parts = e->parts();
        if (const QString* part = expressionPart(parts, src.column)) {
            m_formula->setText(QLatin1Char('=') + *part);
            m_formula->setReadOnly(false);
        }
        return;
    }
    const QVariant v = at.data(Qt::EditRole);
    m_formula->setText(!v.isValid()                             ? QString()
                       : v.metaType().id() == QMetaType::Double ? pyReprFloat(v.toDouble())
                                                                : v.toString());
    m_formula->setReadOnly(!(model->flags(at) & Qt::ItemIsEditable));
}

void DataEditor::commitFormula() {
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    const QModelIndex at = m_table->currentIndex();
    if (!model || !at.isValid() || m_formula->isReadOnly())
        return;
    const QString text = m_formula->text();
    const DataTableModel::Source src = model->source(at);
    const auto ds = m_doc->dataset(src.name);
    if (const auto* e = dynamic_cast<const DatasetExpression*>(ds.get())) {
        // a new expression, evaluated as any expression dataset is (the
        // document's trust decides)
        DatasetExpression::Parts parts = e->parts();
        QString* part = expressionPart(parts, src.column);
        if (!part || !text.startsWith(QLatin1Char('=')))
            return updateFormula();
        *part = text.mid(1).trimmed();
        if (src.column == 0 && part->isEmpty())
            return updateFormula();
        try {
            apply(std::make_unique<OperationDatasetEdit>(
                src.name, std::make_shared<DatasetExpression>(parts, e->parametric()),
                tr("edit expression")));
        } catch (const Error& err) {
            QMessageBox::warning(this, tr("Feusz"), err.message());
        }
        return;
    }
    if (!model->setData(at, text, Qt::EditRole)) {
        emit message(tr("'%1' is not a value for this cell.").arg(text));
        updateFormula();
    }
}

QString DataEditor::selectionSummary() const {
    // Feusz (dataset_editor.md §6.3), as spreadsheets show it: the cells
    // with a value counted, the statistics of the finite numbers
    if (!m_table->model())
        return {};
    const QModelIndexList cells = m_table->selectionModel()->selectedIndexes();
    if (cells.size() < 2)
        return {};
    int count = 0;
    std::vector<double> numbers;
    for (const QModelIndex& i : cells) {
        const QVariant v = i.data(Qt::EditRole);
        if (!v.isValid() || cellText(v).isEmpty())
            continue;
        ++count;
        if (v.metaType().id() == QMetaType::Double && std::isfinite(v.toDouble()))
            numbers.push_back(v.toDouble());
    }
    if (numbers.empty())
        return tr("Count: %1").arg(count);
    double sum = 0;
    for (double v : numbers)
        sum += v;
    const auto [lo, hi] = std::minmax_element(numbers.begin(), numbers.end());
    const QLocale loc;
    auto num = [&](double v) { return loc.toString(v, 'g', 10); };
    return tr("Sum: %1  Average: %2  Min: %3  Max: %4  Count: %5")
        .arg(num(sum), num(sum / double(numbers.size())), num(*lo), num(*hi))
        .arg(count);
}

void DataEditor::showFind(bool replace) {
    m_replaceRow->setVisible(replace);
    m_findBar->show();
    // (what is selected to look for, as editors do)
    if (const QModelIndex at = m_table->currentIndex();
        at.isValid() && m_findText->text().isEmpty())
        m_findText->setText(cellText(at.data(Qt::EditRole)));
    m_findText->setFocus();
    m_findText->selectAll();
}

bool DataEditor::findNext(const QString& text) {
    // Feusz (dataset_editor.md §6.3): row by row from the current cell,
    // round to the start; the rows filtered out are skipped
    QAbstractItemModel* model = m_table->model();
    if (!model || text.isEmpty())
        return false;
    const int rows = model->rowCount(), columns = model->columnCount();
    const int cells = rows * columns;
    if (cells == 0)
        return false;
    const QModelIndex at = m_table->currentIndex();
    const int start = at.isValid() ? at.row() * columns + at.column() : -1;
    for (int k = 1; k <= cells; ++k) {
        const int n = (start + k) % cells;
        const QModelIndex i = model->index(n / columns, n % columns);
        if (m_table->isRowHidden(i.row()))
            continue;
        if (cellText(i.data(Qt::EditRole)).contains(text, Qt::CaseInsensitive)) {
            m_table->setCurrentIndex(i);
            m_table->scrollTo(i);
            return true;
        }
    }
    return false;
}

int DataEditor::replaceAll(const QString& text, const QString& with) {
    // one undo step; read-only cells are left
    QAbstractItemModel* model = m_table->model();
    if (!model || text.isEmpty())
        return 0;
    int done = 0;
    editCells(tr("replace"), [&](DataTableModel& m) {
        int refused = 0;
        for (int r = 0; r < m.rowCount(); ++r)
            for (int c = 0; c < m.columnCount(); ++c) {
                const QModelIndex i = m.index(r, c);
                QString value = cellText(i.data(Qt::EditRole));
                if (m_table->isRowHidden(r) || !value.contains(text, Qt::CaseInsensitive) ||
                    !(m.flags(i) & Qt::ItemIsEditable))
                    continue;
                value.replace(text, with, Qt::CaseInsensitive);
                if (m.setCell(r, c, value))
                    ++done;
                else
                    ++refused;
            }
        return refused;
    });
    return done;
}

void DataEditor::replaceOne() {
    // the current cell if it has the text, then the next one found
    const QString text = m_findText->text();
    const QModelIndex at = m_table->currentIndex();
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    if (model && at.isValid()) {
        QString value = cellText(at.data(Qt::EditRole));
        if (!text.isEmpty() && value.contains(text, Qt::CaseInsensitive)) {
            value.replace(text, m_replaceText->text(), Qt::CaseInsensitive);
            if (!model->setData(at, value, Qt::EditRole))
                emit message(tr("'%1' is not a value for this cell.").arg(value));
        }
    }
    findNext(text);
}

void DataEditor::setRowFilter(const QString& text) {
    m_rowFilter->setText(text);
}

void DataEditor::applyRowFilter() {
    // Feusz (dataset_editor.md §6.3): shown, not changed; the "+" row
    // (adding values) stays
    QAbstractItemModel* model = m_table->model();
    if (!model)
        return;
    const QString text = m_rowFilter->text();
    const int rows = model->rowCount();
    const bool plusRow = model->headerData(rows - 1, Qt::Vertical).toString() == QLatin1String("+");
    for (int r = 0; r < rows; ++r) {
        bool show = text.isEmpty() || (plusRow && r == rows - 1);
        for (int c = 0; !show && c < model->columnCount(); ++c)
            show =
                cellText(model->index(r, c).data(Qt::EditRole)).contains(text, Qt::CaseInsensitive);
        m_table->setRowHidden(r, !show);
    }
}

namespace {

QChar decimalPoint() {
    return QLocale().decimalPoint().front();
}

} // namespace

bool DataEditor::pasteAsNew() {
    // Feusz (dataset_editor.md §8.3): no dialog; the draft replaces the
    // table until the datasets are made or it is cancelled. The cells are
    // only read as text (§8.4).
    const TableCells rows = tableFromText(QApplication::clipboard()->text(), decimalPoint());
    if (rows.isEmpty())
        return false;
    m_pasteRows = rows;
    {
        const QSignalBlocker block(m_draftHeader);
        m_draftHeader->setChecked(guessPaste(rows, *m_doc, decimalPoint()).header);
    }
    fillDraft();
    m_findBar->hide();
    m_table->hide();
    m_draft->show();
    m_draftColumns->setFocus();
    return true;
}

void DataEditor::fillDraft() {
    // a column of the table for each pasted column: its name, type and
    // use, then the first values
    const PastePlan plan =
        guessPaste(m_pasteRows, *m_doc, decimalPoint(), m_draftHeader->isChecked());
    const qsizetype first = plan.header ? 1 : 0;
    const int preview = int(std::min<qsizetype>(m_pasteRows.size() - first, 50));
    QTableWidget* t = m_draftColumns;
    t->clear();
    t->setColumnCount(int(plan.columns.size()));
    t->setRowCount(3 + preview);
    QStringList rowNames{tr("Name"), tr("Type"), tr("Use as")};
    for (int r = 1; r <= preview; ++r)
        rowNames << QString::number(r);
    t->setVerticalHeaderLabels(rowNames);
    for (int c = 0; c < int(plan.columns.size()); ++c) {
        const PastedColumn& col = plan.columns[size_t(c)];
        t->setItem(0, c, new QTableWidgetItem(col.name));
        auto* type = new QComboBox(t);
        type->addItems({tr("Numbers"), tr("Text"), tr("Dates")});
        type->setCurrentIndex(int(col.type));
        t->setCellWidget(1, c, type);
        auto* role = new QComboBox(t);
        role->addItems({tr("Dataset"), tr("Symmetric errors (+-)"), tr("Positive errors (+)"),
                        tr("Negative errors (-)")});
        role->setCurrentIndex(int(col.role));
        role->setToolTip(tr("Errors are those of the nearest numeric dataset to the left"));
        t->setCellWidget(2, c, role);
        for (int r = 0; r < preview; ++r) {
            const QStringList& row = m_pasteRows[first + r];
            auto* item = new QTableWidgetItem(c < row.size() ? row[c] : QString());
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            t->setItem(3 + r, c, item);
        }
    }
    m_draftError->clear();
}

void DataEditor::createFromDraft() {
    PastePlan plan;
    plan.header = m_draftHeader->isChecked();
    QTableWidget* t = m_draftColumns;
    for (int c = 0; c < t->columnCount(); ++c) {
        PastedColumn col;
        col.name = t->item(0, c) ? t->item(0, c)->text() : QString();
        col.type = PastedColumn::Type(static_cast<QComboBox*>(t->cellWidget(1, c))->currentIndex());
        col.role = PastedColumn::Role(static_cast<QComboBox*>(t->cellWidget(2, c))->currentIndex());
        plan.columns.push_back(col);
    }
    try {
        auto sets = pastedDatasets(m_pasteRows, plan, *m_doc, decimalPoint());
        QStringList names;
        for (const auto& [name, ds] : sets)
            names << name;
        // (plain datasets, saved in the document: Veusz #305)
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(
            OperationDatasetsSet::Datasets(sets.begin(), sets.end()), tr("paste datasets")));
        closeDraft();
        m_browser->select(names);
    } catch (const Error& e) {
        m_draftError->setStyleSheet(QStringLiteral("color: ") + errorTextColor().name());
        m_draftError->setText(e.message());
    }
}

void DataEditor::closeDraft() {
    m_draft->hide();
    m_table->show();
    m_pasteRows.clear();
    m_table->setFocus();
}

bool DataEditor::newColumn(const QString& name, const QString& value) {
    // Veusz validateDatasetName(), and (Feusz) the names of folders
    if (!datapath::nameProblem(name).isEmpty()) {
        emit message(tr("'%1' is not a valid dataset name.").arg(name));
        return false;
    }
    // (Feusz, dataset hierarchy H2) in the folder of the sheet shown
    const QString n = datapath::resolve(name, sheetFolder()).value_or(QString());
    if (n.isEmpty()) {
        emit message(tr("'%1' is not a valid dataset name.").arg(name));
        return false;
    }
    if (m_doc->datasets().count(n)) {
        emit message(tr("A dataset '%1' exists already.").arg(n));
        return false;
    }
    const QString tag = sheetTag();
    m_doc->beginBatch(tr("new dataset"));
    try {
        const QString v = value.trimmed();
        if (v.startsWith(QLatin1Char('='))) {
            // evaluated as any expression dataset is (the trust model)
            CommandInterface(*m_doc).SetDataExpression(n, v.mid(1).trimmed(), {}, {}, {}, true);
            // (refused rather than made empty; without Python none can be
            // evaluated, but the expression is kept)
            if (const QStringList log = m_doc->evaluationLog(n);
                expressionEvaluator() && !log.isEmpty())
                throw Error(log.join(QLatin1Char('\n')));
        } else {
            qsizetype length = 1;
            for (const QString& s : m_names)
                if (const auto ds = m_doc->evaluated(s); ds && ds->dimensions() == 1)
                    length = std::max(length, ds->size());
            std::shared_ptr<const Dataset> ds;
            if (const auto x = uiNumber(v); x || v.isEmpty())
                ds = std::make_shared<Dataset1D>(Column(size_t(length), x ? *x : 0.0));
            else
                ds = std::make_shared<DatasetText>(QStringList(length, v));
            m_doc->applyOperation(OperationDatasetsSet::one(n, ds));
        }
        // (Feusz: on the sheet shown)
        if (!tag.isEmpty())
            m_doc->applyOperation(std::make_unique<OperationDataTag>(tag, QStringList{n}));
        m_doc->endBatch();
    } catch (const Error& e) {
        m_doc->abortBatch();
        emit message(e.message());
        return false;
    }
    showAdded({n});
    return true;
}

QString DataEditor::sheetTag() const {
    return !m_sheetsByFolder && m_sheets->currentIndex() > 0
               ? m_sheets->tabData(m_sheets->currentIndex()).toString()
               : QString();
}

void DataEditor::showAdded(const QStringList& names) {
    // (a tag's sheet shows them already: they have its tag)
    if (m_sheets->currentIndex() > 0)
        return;
    QStringList shown = m_names;
    for (const QString& n : names)
        if (!shown.contains(n))
            shown << n;
    m_browser->select(shown);
    datasetsSelected(m_browser->selectedNames());
}

void DataEditor::finishNameEdit() {
    // (as leaving it would: the header takes no focus, so a click there
    // does not)
    if (auto* edit = static_cast<NameEdit*>(m_table->horizontalHeader()->findChild<QLineEdit*>(
            QStringLiteral("HeaderNameEditor")));
        edit && !edit->m_done)
        emit edit->editingFinished();
}

QString DataEditor::addDataset(int kind) {
    finishNameEdit();
    // (named as Veusz newDataset() names them)
    // ((Feusz, dataset hierarchy H2) in the folder of the sheet shown)
    const QString folder = sheetFolder();
    QString name = datapath::joined(folder, tr("new dataset"));
    for (int i = 1; m_doc->datasets().count(name); ++i)
        name = datapath::joined(folder, tr("new dataset %1").arg(i));
    qsizetype length = 1;
    for (const QString& s : m_names)
        if (const auto ds = m_doc->evaluated(s); ds && ds->dimensions() == 1)
            length = std::max(length, ds->size());
    std::shared_ptr<const Dataset> ds;
    if (kind == 1)
        ds = std::make_shared<DatasetText>(QStringList(length, QString()));
    else if (kind == 2)
        ds = std::make_shared<DatasetDateTime>(Column(size_t(length), std::nan("")));
    else
        ds = std::make_shared<Dataset1D>(Column(size_t(length), 0.0));
    const QString tag = sheetTag();
    try {
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(
            OperationDatasetsSet::Datasets{{name, ds}}, tr("new dataset"),
            tag.isEmpty() ? QStringList() : QStringList{tag}));
    } catch (const Error& e) {
        emit message(e.message());
        return {};
    }
    showAdded({name});
    editDatasetName(name);
    return name;
}

bool DataEditor::renameDataset(const QString& from, const QString& to) {
    const QString name = to.trimmed();
    const int sheet = m_sheets->currentIndex();
    QStringList shown = m_names;
    // (the Data pane renames, then selects the dataset alone)
    if (name.isEmpty() || !m_browser->renameDataset(from, name))
        return false;
    if (sheet > 0) {
        // (the sheet back: the dataset keeps its tags)
        const QString tag = m_sheets->tabData(sheet).toString();
        for (int i = 1; i < m_sheets->count(); ++i)
            if (m_sheets->tabData(i).toString() == tag)
                m_sheets->setCurrentIndex(i);
        return true;
    }
    for (QString& n : shown)
        if (n == from)
            n = name;
    m_browser->select(shown);
    datasetsSelected(m_browser->selectedNames());
    return true;
}

void DataEditor::editDatasetName(const QString& name) {
    // (a name being typed in another band renamed first)
    finishNameEdit();
    auto* header = static_cast<GroupHeader*>(m_table->horizontalHeader());
    auto* model = qobject_cast<DataTableModel*>(m_table->model());
    if (!model || !header->grouped())
        return;
    int logical = -1;
    for (int c = 0; c < model->columnCount() && logical < 0; ++c)
        if (model->source(model->index(0, c)).name == name)
            logical = c;
    if (logical < 0)
        return;
    m_table->scrollTo(model->index(m_table->rowAt(0) < 0 ? 0 : m_table->rowAt(0), logical));
    delete header->findChild<QLineEdit*>(QStringLiteral("HeaderNameEditor"));
    auto* edit = new NameEdit(name, header->viewport());
    edit->setObjectName(QStringLiteral("HeaderNameEditor"));
    // (in place of the name painted in the band, centred as it is, and
    // kept there as the columns scroll: GroupHeader::placeEditor())
    edit->setProperty("group", model->headerData(logical, Qt::Horizontal, DatasetHeaderRole));
    edit->setAlignment(Qt::AlignCenter);
    edit->show();
    header->placeEditor();
    edit->selectAll();
    edit->setFocus();
    header->viewport()->update();
    // (Enter or leaving it renames; Escape does not)
    connect(edit, &QLineEdit::editingFinished, this, [this, edit, name] {
        if (edit->m_done)
            return;
        edit->m_done = true;
        const QString to = edit->text();
        edit->hide();
        edit->deleteLater();
        if (to.trimmed() != name)
            renameDataset(name, to);
        m_table->setFocus();
    });
}

void DataEditor::editBand(int logical, int line) {
    auto* model = qobject_cast<DataTableModel*>(m_table->model());
    if (!model)
        return;
    const QString name = model->source(model->index(0, logical)).name;
    if (name.isEmpty())
        return;
    if (line == 0) {
        editDatasetName(name);
        return;
    }
    auto* header = static_cast<GroupHeader*>(m_table->horizontalHeader());
    QMenu* menu = typeMenu(name, this);
    const QRect band = header->bandRect(logical);
    menu->exec(header->viewport()->mapToGlobal(QPoint(band.left(), band.bottom())));
    delete menu;
}

QMenu* DataEditor::typeMenu(const QString& name, QWidget* parent) {
    // Feusz: the type of a plain 1D dataset changed (others have theirs)
    auto* menu = new QMenu(tr("Type"), parent);
    const auto ds = m_doc->dataset(name);
    const auto kind = ds ? datasetedit::kindOf(*ds) : std::nullopt;
    const QString kinds[] = {tr("Numerical"), tr("Text"), tr("Date/time")};
    for (int k = 0; k < 3; ++k) {
        QAction* a = menu->addAction(kinds[k], this, [this, name, k] { setDatasetType(name, k); });
        a->setCheckable(true);
        a->setChecked(kind && int(*kind) == k);
        a->setEnabled(kind.has_value());
    }
    return menu;
}

void DataEditor::headerMenu(const QPoint& pos) {
    auto* model = qobject_cast<DataTableModel*>(m_table->model());
    QHeaderView* header = m_table->horizontalHeader();
    const int logical = header->logicalIndexAt(pos);
    if (!model || logical < 0)
        return;
    const QString name = model->source(model->index(0, logical)).name;
    if (name.isEmpty())
        return;
    QMenu menu(this);
    menu.addAction(tr("Rename dataset…"), this, [this, name] { editDatasetName(name); });
    menu.addMenu(typeMenu(name, &menu));
    menu.addSeparator();
    menu.addMenu(m_newMenu)->setText(tr("New dataset"));
    menu.exec(header->mapToGlobal(pos));
}

bool DataEditor::setDatasetType(const QString& name, int kind) {
    const auto it = m_doc->datasets().find(name);
    if (it == m_doc->datasets().end())
        return false;
    if (it->second.link) {
        emit message(tr("'%1' is linked to a file: unlink it to change its type.").arg(name));
        return false;
    }
    if (!datasetedit::kindOf(*it->second.dataset)) {
        emit message(tr("The type of '%1' cannot be changed.").arg(name));
        return false;
    }
    try {
        const auto converted =
            datasetedit::withKind(*it->second.dataset, datasetedit::Kind1D(kind));
        if (converted)
            m_doc->applyOperation(std::make_unique<OperationDatasetEdit>(
                name, converted, tr("change dataset type")));
    } catch (const Error& e) {
        emit message(e.message());
        return false;
    }
    return true;
}

void DataEditor::beginAdoption() {
    // (once for each operation chosen, from what there was as the menu
    // opened; the dialog of an earlier one no longer followed)
    if (!m_menuShown)
        return;
    m_menuShown = false;
    m_before = m_menuBefore;
    m_stepsBefore = m_menuSteps;
    m_adoptTag = m_menuTag;
    m_adopting = false;
    m_opDialog.clear();
}

void DataEditor::operationChosen() {
    beginAdoption();
    // (after the event loop has run: a dialog is shown; a modal one has
    // run already)
    QTimer::singleShot(0, this, [this] {
        // what it made at once, or in its modal dialog: one undo step
        // with it if it made them in one
        if (const QStringList added = newSince(); !added.isEmpty())
            adopt(added, m_doc->undoDescriptions().size() == m_stepsBefore + 1);
        if (m_opDialog)
            return; // (named by watchOperation())
        for (QWidget* w : QApplication::topLevelWidgets())
            if (qobject_cast<QDialog*>(w) && w->isVisible() && !m_menuWindows.contains(w)) {
                watchOperation(w);
                break;
            }
    });
}

void DataEditor::watchOperation(QWidget* dialog) {
    beginAdoption();
    if (!dialog)
        return;
    m_opDialog = dialog;
    m_adopting = true;
    // (the datasets it makes until it closes; deleted, m_opDialog is null.
    // Not destroyed(): a dialog of the editor's own goes as it does.)
    if (auto* d = qobject_cast<QDialog*>(dialog))
        connect(d, &QDialog::finished, this, &DataEditor::stopAdopting, Qt::UniqueConnection);
}

void DataEditor::stopAdopting() {
    // (a dialog followed before closing: not the one followed now)
    if (m_opDialog && sender() != m_opDialog.data())
        return;
    m_adopting = false;
    m_opDialog.clear();
}

QStringList DataEditor::newSince() {
    QStringList added;
    for (const auto& [name, entry] : m_doc->datasets())
        if (!m_before.contains(name))
            added << name;
    for (const QString& n : added)
        m_before.insert(n);
    return added;
}

void DataEditor::documentChangedWhileAdopting() {
    if (!m_adopting || !m_opDialog)
        return;
    const QStringList added = newSince();
    // (only those made from the dialog: not those made meanwhile in the
    // main window, by an import, ...)
    if (added.isEmpty() || QApplication::activeWindow() != m_opDialog.data())
        return;
    // (once the change is over; the step that made them is the last one
    // then, unless another change came first)
    const quint64 change = m_doc->changeset();
    QTimer::singleShot(0, this,
                       [this, added, change] { adopt(added, m_doc->changeset() == change); });
}

void DataEditor::adopt(const QStringList& names, bool join) {
    QStringList live;
    for (const QString& n : names)
        if (m_doc->datasets().count(n))
            live << n;
    if (live.isEmpty())
        return;
    if (m_adoptTag.isEmpty()) {
        showAdded(live);
        return;
    }
    // Feusz: tagged in the step that made them, so that one undo takes
    // them away
    auto op = std::make_unique<OperationDataTag>(m_adoptTag, live);
    try {
        if (join && !m_doc->canRedo())
            m_doc->applyOperationJoined(std::move(op));
        else
            m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit message(e.message());
    }
}

void DataEditor::extendSelection(int toRow) {
    // Feusz (dataset_editor.md §6.2): the selection's corner dragged down
    // to `toRow`: each column's numbers continued in equal steps (the
    // mean step of those selected), other values repeated; one undo step
    const auto columns = selectedColumns();
    std::vector<int> added;
    editCells(tr("extend series"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns) {
            std::vector<QVariant> values;
            for (int r : rows)
                values.push_back(model.index(r, column).data(Qt::EditRole));
            bool numbers = true;
            for (const QVariant& v : values)
                numbers = numbers && v.metaType().id() == QMetaType::Double &&
                          std::isfinite(v.toDouble());
            const int last = rows.back();
            const double step = numbers && values.size() > 1
                                    ? (values.back().toDouble() - values.front().toDouble()) /
                                          double(rows.back() - rows.front())
                                    : 0;
            for (int r = last + 1; r <= toRow; ++r) {
                const QVariant v =
                    numbers ? QVariant(values.back().toDouble() + double(r - last) * step)
                            : values[size_t(r - last - 1) % values.size()];
                if (!v.isValid())
                    continue;
                refused += !model.setCell(r, column, v);
            }
        }
        return refused;
    });
    // the cells filled selected
    if (QAbstractItemModel* m = m_table->model(); m && !columns.empty()) {
        const int top = columns.begin()->second.front();
        const int bottom = std::min(toRow, m->rowCount() - 1);
        if (bottom >= top)
            m_table->selectionModel()->select(
                QItemSelection(m->index(top, columns.begin()->first),
                               m->index(bottom, columns.rbegin()->first)),
                QItemSelectionModel::ClearAndSelect);
    }
}

QList<int> DataEditor::selectedRows() const {
    // the rows of the selected cells, or the current cell's
    QList<int> rows;
    for (const QModelIndex& i : m_table->selectionModel()->selectedIndexes())
        if (!rows.contains(i.row()))
            rows << i.row();
    if (rows.isEmpty() && m_table->currentIndex().isValid())
        rows << m_table->currentIndex().row();
    std::sort(rows.begin(), rows.end());
    return rows;
}

void DataEditor::deleteRow() {
    // Veusz slotDeleteRow(), for the rows selected (Feusz: #186): each
    // run of rows from the bottom, one undo step
    QAbstractItemModel* model = m_table->model();
    const QList<int> rows = selectedRows();
    if (!model || rows.isEmpty())
        return;
    m_doc->beginBatch(tr("delete rows"));
    for (qsizetype i = rows.size() - 1; i >= 0;) {
        qsizetype j = i;
        while (j > 0 && rows[j - 1] == rows[j] - 1)
            --j;
        model->removeRows(rows[j], int(i - j + 1));
        i = j - 1;
    }
    m_doc->endBatch();
}

void DataEditor::insertRow() {
    // Veusz slotInsertRow(): as many rows as are selected, above them
    QAbstractItemModel* model = m_table->model();
    const QList<int> rows = selectedRows();
    if (model && !rows.isEmpty())
        model->insertRows(rows.front(), int(rows.size()));
}

std::map<int, std::vector<int>> DataEditor::selectedColumns() const {
    // the selected rows of each column, in order; the current cell if
    // nothing is selected
    std::map<int, std::vector<int>> out;
    QModelIndexList cells = m_table->selectionModel()->selectedIndexes();
    if (cells.isEmpty() && m_table->currentIndex().isValid())
        cells << m_table->currentIndex();
    for (const QModelIndex& i : cells)
        if (!m_table->isRowHidden(i.row()))
            out[i.column()].push_back(i.row());
    for (auto& [column, rows] : out)
        std::sort(rows.begin(), rows.end());
    return out;
}

void DataEditor::editCells(const QString& description,
                           const std::function<int(DataTableModel&)>& edit) {
    // (one undo step; tells how many cells refused their value)
    auto* model = dynamic_cast<DataTableModel*>(m_table->model());
    if (!model)
        return;
    const int refused = edit(*model);
    try {
        model->commitCells(description);
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Feusz"), e.message());
    }
    if (refused)
        emit message(
            tr("%n cell(s) could not be changed (read only, or not a number).", nullptr, refused));
}

void DataEditor::fillSelection(const QString& text) {
    // Feusz (dataset_editor.md §6.2): Ctrl+Enter, what was typed in every
    // selected cell (and the current one)
    auto columns = selectedColumns();
    if (const QModelIndex cur = m_table->currentIndex(); cur.isValid()) {
        auto& rows = columns[cur.column()];
        if (std::find(rows.begin(), rows.end(), cur.row()) == rows.end())
            rows.push_back(cur.row());
    }
    editCells(tr("fill cells"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns)
            for (int row : rows)
                refused += !model.setCell(row, column, text);
        return refused;
    });
}

void DataEditor::clearCells() {
    // Feusz (dataset_editor.md §6.2, Veusz #186): Del empties the cells:
    // numbers and dates become NaN, text empty (the rows stay)
    const auto columns = selectedColumns();
    editCells(tr("clear cells"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns)
            for (int row : rows) {
                const QVariant v = model.index(row, column).data(Qt::EditRole);
                if (!v.isValid())
                    continue; // (no value there)
                const QVariant blank = v.metaType().id() == QMetaType::Double
                                           ? QVariant(std::nan(""))
                                           : QVariant(QString());
                refused += !model.setCell(row, column, blank);
            }
        return refused;
    });
}

namespace {

// a cell without a value: NaN, an empty text, or past the end
bool blankCell(const QVariant& v) {
    if (!v.isValid())
        return true;
    if (v.metaType().id() == QMetaType::Double)
        return std::isnan(v.toDouble());
    return v.toString().isEmpty();
}

} // namespace

void DataEditor::fillDown() {
    // Feusz (dataset_editor.md §6.2, E10): Ctrl+D, as in spreadsheets: the
    // top selected cell's value down the selection, or the value above a
    // single cell
    const auto columns = selectedColumns();
    editCells(tr("fill down"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns) {
            const int from = rows.size() == 1 ? rows.front() - 1 : rows.front();
            if (from < 0)
                continue;
            const QVariant v = model.index(from, column).data(Qt::EditRole);
            if (!v.isValid())
                continue;
            for (int row : rows)
                if (row != from)
                    refused += !model.setCell(row, column, v);
        }
        return refused;
    });
}

void DataEditor::fillSeries() {
    // Feusz (dataset_editor.md §6.2): numbers down the selection from the
    // first, in steps of the difference of the first two (or 1)
    const auto columns = selectedColumns();
    editCells(tr("fill series"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns) {
            const QVariant first = model.index(rows.front(), column).data(Qt::EditRole);
            if (first.metaType().id() != QMetaType::Double || std::isnan(first.toDouble()))
                continue;
            const double v0 = first.toDouble();
            double step = 1;
            if (rows.size() > 2) {
                const QVariant second = model.index(rows[1], column).data(Qt::EditRole);
                if (second.metaType().id() == QMetaType::Double &&
                    std::isfinite(second.toDouble()) && second.toDouble() != v0)
                    step = second.toDouble() - v0;
            }
            for (size_t i = 1; i < rows.size(); ++i)
                refused += !model.setCell(rows[i], column, v0 + double(i) * step);
        }
        return refused;
    });
}

void DataEditor::fillBlanks() {
    // Feusz (dataset_editor.md §6.2): each empty cell (NaN or no text) in
    // the selection given the value above it; cells past a dataset's end
    // are left
    const auto columns = selectedColumns();
    editCells(tr("fill blanks"), [&](DataTableModel& model) {
        int refused = 0;
        for (const auto& [column, rows] : columns) {
            QVariant above;
            if (rows.front() > 0)
                above = model.index(rows.front() - 1, column).data(Qt::EditRole);
            for (int row : rows) {
                const QVariant v = model.index(row, column).data(Qt::EditRole);
                if (!v.isValid())
                    continue;
                if (blankCell(v)) {
                    if (!blankCell(above))
                        refused += !model.setCell(row, column, above);
                } else {
                    above = v;
                }
            }
        }
        return refused;
    });
}

} // namespace feusz::app

#include "dataeditor.moc"
