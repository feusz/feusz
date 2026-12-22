// SPDX-License-Identifier: GPL-3.0-or-later
// What the FITS and HDF5 imports share (Veusz
// dataimport/fits_hdf5_helpers.py, and the parts of
// OperationDataImportFITS and OperationDataImportHDF5 that are the same):
// arrays read from a file are named, sliced, paired with their error bar
// arrays and made into datasets.
#pragma once

#include "core/dataset.h"
#include "core/importplugins.h"

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {

// A numeric or text array, in C order (as numpy gives it).
struct ImportArray {
    std::vector<qsizetype> shape;
    Column values;
    std::optional<QStringList> texts;
    size_t ndim() const { return shape.size(); }
};

// Veusz applySlices(): numpy indexing with a tuple of ints and (start,
// stop, step) slices. An index out of range gives an empty array.
ImportArray applySlices(const ImportArray& a, const QVariant& slices);

// Veusz convertTextToSlice(): "start:stop:step,..." as slices; an invalid
// QVariant for none, nullopt for an invalid text.
std::optional<QVariant> textToSlice(const QString& text, size_t ndim);

// Python ast.literal_eval(), or the text itself.
QVariant literalOrText(const QString& text);

// The import parameters both formats have (Python values, as given).
struct ArrayImportParams {
    QVariantMap namemap, slices, twodranges;
    QStringList twodAsOned;
    // HDF5 only: convert_datetime (name to 'veusz', 'unix' or a format)
    bool dateTimes = false;
    QVariantMap convertDatetime = {};
    // (Feusz, dataset hierarchy H2) HDF5 only: datasets named by their
    // paths, "grp/x", groups as folders (not their leaves, "x")
    bool groupFolders = false;
};

class ArrayImport {
public:
    explicit ArrayImport(const ArrayImportParams& params) : m_params(params) {}

    // Veusz convertDataset() (FITS), readDataset() (HDF5): name the array
    // read for `dsname`, slice it and keep it. `options` are Veusz'
    // attributes without "vsz_": name, slice, range, xrange, yrange,
    // xcent, ycent, xedge, yedge, twod_as_oned, convert_datetime. Values
    // equal to `fillValue` become NaN (NetCDF).
    void add(ImportArray data, const QVariantMap& options, const QString& dsname,
             std::optional<double> fillValue = std::nullopt);

    // collectErrorBarDatasets(), then the datasets by name
    // (numericDataToDataset(), textDataToDataset()). Throws feusz::Error
    // for an invalid date format.
    ImportedDatasets finish();

private:
    struct DataRead {
        QString origname;
        ImportArray data;
        QVariantMap options;
    };
    DataRead* find(const QString& name);
    void collectErrorBarDatasets();
    std::shared_ptr<const Dataset> numericDataToDataset(const QString& name, const DataRead& dr);
    std::shared_ptr<const Dataset> textDataToDataset(const DataRead& dr) const;
    std::optional<QString> dateMode(const DataRead& dr) const;

    const ArrayImportParams& m_params;
    std::vector<std::pair<QString, DataRead>> m_read; // in the order read
    std::map<QString, std::map<QString, Column>> m_errors;
};

} // namespace feusz
