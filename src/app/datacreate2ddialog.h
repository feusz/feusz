// SPDX-License-Identifier: GPL-3.0-or-later
// Creating 2D datasets (Veusz dialogs/datacreate2d.py): from x, y and z
// values of 1D datasets or expressions, from an expression of 2D
// datasets, or from a function of x and y; and re-editing them.
#pragma once

#include <QDialog>

#include <array>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class DatasetPicker;

class DataCreate2DDialog : public QDialog {
    Q_OBJECT

public:
    explicit DataCreate2DDialog(Document* doc, QWidget* parent = nullptr);
    ~DataCreate2DDialog() override;

    // Veusz reEditDataset(): false if `name` is not a 2D dataset made so
    bool reEdit(const QString& name);
    static bool canReEdit(const Document& doc, const QString& name);

private:
    enum Mode { XYZExpr, TwoDExpr, XYFunc };
    Mode mode() const;
    void updateDatasetLists();
    void updateButtons();
    void create();

    Document* m_doc;
    DatasetPicker *m_name, *m_x, *m_y, *m_z;
    std::array<QRadioButton*, 3> m_modes{};
    QCheckBox* m_link;
    QLabel* m_notify;
    QPushButton* m_create;
};

} // namespace feusz::app
