// SPDX-License-Identifier: GPL-3.0-or-later
// HDF5 files (Veusz dataimport/defn_hdf5.py, which reads them with h5py):
// datasets and the columns of compound datasets as Veusz datasets. Feusz
// reads them with the HDF5 C library, when it is built with it
// (FEUSZ_WITH_HDF5).
#pragma once

#include "core/arrayimport.h"
#include "core/importplugins.h"
#include "core/importtree.h"

#include <QIODevice>
#include <QString>
#include <QStringList>

namespace feusz {

// The parameters of Veusz ImportFileHDF5() (Python values, as given).
struct Hdf5ImportParams {
    QStringList items; // groups, datasets or "dataset/column"
    ArrayImportParams array; // with dateTimes set
};

// Was Feusz built with the HDF5 library?
bool hdf5Supported();

// Veusz OperationDataImportHDF5.doImport() for `filename` (found already):
// the datasets by name (before prefix, suffix and renames). Throws
// feusz::Error if the file cannot be read, an item is not in it, or Feusz
// was built without HDF5.
ImportedDatasets importHdf5(const QString& filename, const Hdf5ImportParams& params);

// Veusz dialog_hdf5.constructTree(): the groups, tables and datasets of
// `filename`. Throws feusz::Error if it cannot be read, or Feusz was
// built without HDF5.
ImportTreeNode hdf5Tree(const QString& filename);

// Does the file start with the HDF5 signature? (Needs no HDF5 library.)
bool isHdf5File(const QString& filename);

// A document Veusz saved as HDF5 (.vszh5, Veusz Document.saveToHDF5File()):
// its script, then the data of the datasets it does not define, and tags.
struct Vszh5Document {
    QString script;
    QString veuszVersion;
    std::map<QString, std::shared_ptr<const Dataset>> datasets;
    std::map<QString, QStringList> tags; // tag -> dataset names
    // on reading: what was not UTF-8 (and is now U+FFFD), for the user
    QStringList invalidText;
};

// Veusz loadHDF5Doc() without running the script. Throws feusz::Error if
// the file is not a Veusz document, is of a newer format, cannot be read,
// or Feusz was built without HDF5.
Vszh5Document readVszh5Document(const QString& filename);

void writeVszh5Document(const Vszh5Document& doc, QIODevice& output);

// (Feusz, dataset hierarchy H5) `datasets` (by their names) as a plain
// HDF5 file, as ImportFileHDF5 reads it back: folders as groups ("a/x" is
// /a/x), errors as "x (+-)", "x (+)" and "x (-)", dates converted from
// Veusz' ("vsz_convert_datetime"), 2D ranges as vsz_ attributes. Throws
// feusz::Error if one cannot be written, or without HDF5.
void writeDatasetsHdf5(const std::map<QString, std::shared_ptr<const Dataset>>& datasets,
                       QIODevice& output);

} // namespace feusz
