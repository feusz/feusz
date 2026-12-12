// SPDX-License-Identifier: GPL-3.0-or-later
// What the import dialog shows of an HDF5 or FITS file: its groups,
// tables and datasets (Veusz dataimport/fits_hdf5_tree.py nodes, as
// dialog_hdf5.py constructTree() and dialog_fits.py build them).
#pragma once

#include <QString>
#include <QVariantMap>

#include <vector>

namespace feusz {

struct ImportTreeNode {
    enum class Type {
        Group, // Veusz FileGroupNode (the root is one, named "/")
        Table, // FileCompoundNode: a table, its columns as children
        Data,  // FileDataNode
        Empty, // EmptyDataNode
    };
    Type type = Type::Group;
    QString name;     // as shown
    QString fullName; // the item's name in imports (items, namemap, ...)
    // Data: "numeric", "text" or "invalid" (Veusz computedatatype()), and
    // the file's own type, for tool tips
    QString dataType, rawType;
    std::vector<qsizetype> shape; // Data and Table
    QVariantMap attrs;            // Data: the vsz_ attributes, as Python values
    std::vector<ImportTreeNode> children;
};

} // namespace feusz
