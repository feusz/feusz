// SPDX-License-Identifier: GPL-3.0-or-later
// Creating 1D datasets from ranges, parametric expressions or
// expressions of other datasets (Veusz dialogs/datacreate.py), and
// re-editing datasets made so.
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

class DataCreateDialog : public QDialog {
    Q_OBJECT

public:
    explicit DataCreateDialog(Document* doc, QWidget* parent = nullptr);
    ~DataCreateDialog() override;

    // Veusz reEditDataset(): the settings that made dataset `name` (an
    // expression or range dataset); false for other datasets
    bool reEdit(const QString& name);
    // Veusz recreate_register: datasets this dialog can re-edit
    static bool canReEdit(const Document& doc, const QString& name);

private:
    enum Method { Value, Parametric, Expression };
    Method method() const;
    void methodChanged();
    void updateButtons();
    void reset();
    void create();

    Document* m_doc;
    QComboBox* m_name;
    std::array<QRadioButton*, 3> m_methods{};
    QComboBox *m_numSteps, *m_tStart, *m_tEnd, *m_tSteps;
    // value, symmetric, positive and negative errors (Veusz dsedits)
    std::array<QComboBox*, 4> m_parts{};
    std::array<QLabel*, 3> m_helpers{};
    QCheckBox* m_link;
    QLabel* m_status;
    QPushButton *m_create, *m_replace;
};

} // namespace feusz::app
