// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6, D26) The Variables mode: the document's variables,
// with the old constants (AddCustom) among them. Those stay as they are
// written, for Veusz, until they are given something only a variable has
// (an error, a dataset in its expression, ...).
#pragma once

#include "partspane.h"

class QComboBox;
class QPushButton;

namespace feusz::app {

class VariablesPane final : public PartsPane {
    Q_OBJECT

public:
    // whether the one shown can be written in a label
    bool hasValue() const;
    explicit VariablesPane(Document* doc, QWidget* parent = nullptr);

signals:
    // (the definitions that are no variable are edited there)
    void customDefinitionsRequested();

protected:
    QList<Row> rows() const override;
    void load(const QString& name) override;
    QString create() override;
    void copy(const QString& name, const QString& copy) override;
    void remove(const QString& name) override;
    void rename(const QString& from, const QString& to) override;

private:
    void commit();

    QComboBox* m_kind;
    QLineEdit *m_value, *m_error;
    QComboBox* m_format;
    QLabel *m_shown, *m_other;
    QPushButton* m_custom;
};

} // namespace feusz::app
