// SPDX-License-Identifier: GPL-3.0-or-later
// The tree the import dialog shows of an HDF5 or FITS file (Veusz
// dataimport/fits_hdf5_tree.py): datasets, or whole groups, are checked
// for importing, may be given names to import as (with error bar
// suffixes) and slices; options for the selected dataset are kept with it.
#pragma once

#include "core/importtree.h"

#include <QAbstractItemModel>
#include <QItemDelegate>
#include <QVariant>

#include <memory>
#include <optional>
#include <vector>

namespace feusz::app {

// Veusz convertTextToSlice(): "0:1:3, :, ::-1" as a tuple of (start,
// stop, step) tuples (None for missing) or indices; an empty slice (or
// one of only ":") is invalid; nullopt on error or for the wrong number
// of dimensions
std::optional<QVariant> textToSlice(const QString& text, int dims);
// Veusz convertSliceToText()
QString sliceToText(const QVariant& slice);

class ImportTreeModel : public QAbstractItemModel {
    Q_OBJECT

public:
    // (columns, as Veusz _ColName ... _ColSlice)
    enum Column { Name, DataType, Shape, ToImport, ImportName, Slice, ColumnCount };

    // A node of the tree, as the user has set it up
    struct Node {
        ImportTreeNode info; // (its children are in `children`)
        Node* parent = nullptr;
        std::vector<std::unique_ptr<Node>> children;
        bool groupImport = false; // groups: all imported
        bool toImport = false;    // data
        QString importName;
        QVariant slice;      // (invalid: none)
        QVariantMap options; // the tab's, e.g. "twodranges"

        bool isGroup() const {
            return info.type == ImportTreeNode::Type::Group ||
                   info.type == ImportTreeNode::Type::Table;
        }
        bool isData() const { return info.type == ImportTreeNode::Type::Data; }
        bool numeric() const { return info.dataType == QLatin1String("numeric"); }
        bool text() const { return info.dataType == QLatin1String("text"); }
        bool typeValid() const { return numeric() || text(); }
        // Veusz grpImport(): imported with a group above it
        bool inGroupImport() const;
        // Veusz getDims(): dimensions after slicing
        int dims() const;
        bool dimsOk() const { return dims() >= 1; }
    };

    explicit ImportTreeModel(const ImportTreeNode& root, QObject* parent = nullptr);
    // a tree showing only `message` (Veusz ErrorNode)
    explicit ImportTreeModel(const QString& message, QObject* parent = nullptr);
    ~ImportTreeModel() override;

    Node* root() const { return m_root.get(); }
    // the data nodes, in the tree's order
    const std::vector<Node*>& dataNodes() const { return m_data; }
    Node* node(const QModelIndex& index) const;
    QModelIndex indexOf(const Node* node, int column = 0) const;
    // Veusz recursiveitems(): the groups and datasets to import
    QStringList items() const;

    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& index) const override;
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    void updateAll();

    std::unique_ptr<Node> m_root;
    std::vector<Node*> m_data;
    QString m_message;
};

// Veusz ImportNameDeligate: names to import as, from those of the
// datasets imported, with error bar suffixes for those that fit
class ImportNameDelegate : public QItemDelegate {
    Q_OBJECT

public:
    using QItemDelegate::QItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option,
                          const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model,
                      const QModelIndex& index) const override;
};

} // namespace feusz::app
