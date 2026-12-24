// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6) The Functions mode: the document's functions, with the
// old ones (AddCustom) among them. Those stay as they are written, for
// Veusz, until they are given something only a function has (parameters, a
// domain, coordinates, ...).
//
// A name in an expression that nothing else has becomes a parameter, and one
// no longer in it is taken away: the user writes "a*x + b" and gives a and
// b their values.
#pragma once

#include "partspane.h"

#include <array>

class QComboBox;
class QTableWidget;
class QTimer;

namespace feusz {
struct Function;
}

namespace feusz::app {

class FunctionsPane final : public PartsPane {
    Q_OBJECT

public:
    explicit FunctionsPane(Document* doc, QWidget* parent = nullptr);

    // The picture of the function shown, made when it is needed
    const QImage& preview();

signals:
    // (the definitions that are no function are edited there)
    void customDefinitionsRequested();
    // function `name` to be plotted, or its equation written
    void plotRequested(const QString& name);
    void equationRequested(const QString& name);

protected:
    QList<Row> rows() const override;
    void load(const QString& name) override;
    QString create() override;
    void copy(const QString& name, const QString& copy) override;
    void remove(const QString& name) override;
    void rename(const QString& from, const QString& to) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void commit();
    void kindChosen(int index);
    void apply(const Function& f);
    void drawPreview();

    QComboBox* m_kind;
    QLineEdit* m_over;
    std::array<QLineEdit*, 3> m_exprs{};
    std::array<QLabel*, 3> m_exprLabels{};
    QTableWidget *m_params, *m_domain;
    QLineEdit* m_format;
    QLabel *m_picture, *m_other;
    QPushButton *m_custom, *m_plot, *m_equation;
    QTimer* m_timer;
    QImage m_image;
};

} // namespace feusz::app
