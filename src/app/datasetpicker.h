// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, dataset hierarchy H4) A box to type or pick a dataset, or a
// folder: an editable combo box whose list is the document's folders as a
// tree, from the data scope it is in.
#pragma once

#include <QComboBox>
#include <QString>

#include <functional>

class QCheckBox;
class QFrame;
class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace feusz {
class Dataset;
class Document;
} // namespace feusz

namespace feusz::app {

class DatasetPicker : public QComboBox {
    Q_OBJECT

public:
    enum class Mode {
        Datasets, // datasets, in their folders
        Folders,  // folders only (a data scope)
    };

    explicit DatasetPicker(const Document* doc, QWidget* parent = nullptr);
    ~DatasetPicker() override;

    void setMode(Mode mode) { m_mode = mode; }
    // for a box of an expression: a name picked that is not an identifier
    // is back-quoted ("`run1/x`")
    void setForExpressions(bool on) { m_expressions = on; }
    // Some dialogs reuse an expression editor for literal ranges or examples.
    void setTreeEnabled(bool on) { m_treeEnabled = on; }
    Mode mode() const { return m_mode; }
    // the datasets offered (all by default)
    void setFilter(std::function<bool(const Dataset&)> filter) { m_filter = std::move(filter); }
    // the folder names are relative to ("" the top level; nothing is in
    // kNoDataScope); the tree's root unless the whole document is shown
    void setScope(const QString& scope);
    QString scope() const { return m_scope; }

    // the names offered, as typed in the scope: those in it relative to
    // it (for a combo box's items and its completion)
    QStringList names() const;
    // the completion: these names, those outside the scope from the top
    // level ("/a/x"), and the folders on the way ("a/")
    void updateCompleter();

    // the tree instead of the list
    void showPopup() override;
    void hidePopup() override;
    // (for tests) the popup's parts, while it is shown
    QTreeWidget* tree() const { return m_tree; }
    QCheckBox* wholeDocument() const { return m_whole; }
    // the value `item` of the tree stands for, as written in the scope
    static QString itemValue(const QTreeWidgetItem* item);
    // picks `value`: the box's text, as if chosen from the list
    // (activated() emitted)
    void pick(const QString& value);
    // (Veusz #758) several datasets can be chosen (Ctrl/Shift-click, then
    // Apply): pickedSeveral() rather than one picked
    void setMultiple(bool on) { m_multiple = on; }
    QPushButton* applyButton() const { return m_apply; }
    // the datasets selected in the tree (as pick() would write them), and
    // picked: one as pick(), several as pickedSeveral()
    void applySelected();

signals:
    void pickedSeveral(const QStringList& values);

private:
    void fillTree();
    bool offered(const QString& key) const;

    const Document* m_doc;
    Mode m_mode = Mode::Datasets;
    bool m_expressions = false;
    bool m_treeEnabled = true;
    bool m_multiple = false;
    QPushButton* m_apply = nullptr;
    std::function<bool(const Dataset&)> m_filter;
    QString m_scope;
    QFrame* m_popup = nullptr;
    QLabel* m_heading = nullptr;
    QTreeWidget* m_tree = nullptr;
    QCheckBox* m_whole = nullptr;
};

} // namespace feusz::app
