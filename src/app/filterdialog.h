// SPDX-License-Identifier: GPL-3.0-or-later
// Filtering datasets by an expression (Veusz dialogs/filterdialog.py):
// the checked datasets copied, filtered, to names with a prefix and/or
// suffix; and re-editing filters.
#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class DataBrowser;

class FilterDialog : public QDialog {
    Q_OBJECT

public:
    explicit FilterDialog(Document* doc, QWidget* parent = nullptr);
    ~FilterDialog() override;

    // Veusz reEditDialog(): the settings of the filter that made `name`;
    // false for other datasets
    bool reEdit(const QString& name);
    static bool canReEdit(const Document& doc, const QString& name);

private:
    void status(const QString& text);
    void apply();
    void reset();

    Document* m_doc;
    QComboBox *m_expr, *m_prefix, *m_suffix;
    QCheckBox *m_invert, *m_replaceBlanks;
    DataBrowser* m_datasets;
    QLabel* m_status;
};

} // namespace feusz::app
