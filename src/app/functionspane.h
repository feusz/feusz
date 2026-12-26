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
class QToolButton;

namespace feusz {
struct Function;
class CommandInterface;
}

namespace feusz::app {

class FunctionsPane final : public PartsPane {
    Q_OBJECT

public:
    explicit FunctionsPane(Document* doc, QWidget* parent = nullptr);

    // The picture of the function shown, made when it is needed
    const QImage& preview();
    // how long one unit of x is on it, for one of y (0: no such picture)
    double previewScales();

    // what can be done with the one shown: plotted (as a widget of
    // plotType(), empty if not), its equation written, fitted to data
    bool canPlot() const;
    QString plotType() const;
    bool isFunction() const;
    bool canFit() const;

signals:
    // (the definitions that are no function are edited there)
    void customDefinitionsRequested();

protected:
    QList<Row> rows() const override;
    void load(const QString& name) override;
    void pictureShown() override;
    bool hasPicture() const override;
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
    // the graph of the preview in `doc`, made with `ci`: its axes to one
    // scale. `along`: the axis whose range stays (empty: neither)
    void setEqualScales(const Document& doc, CommandInterface& ci, const QString& along) const;

    QComboBox* m_kind;
    QLineEdit* m_over;
    std::array<QLineEdit*, 3> m_exprs{};
    std::array<QLabel*, 3> m_exprLabels{};
    QTableWidget *m_params, *m_domain;
    QLineEdit* m_format;
    QLabel *m_picture, *m_other;
    QPushButton* m_custom;
    QTimer* m_timer = nullptr;
    QToolButton* m_equal = nullptr;
    bool m_undrawn = false; // (while it was not shown)
    QImage m_image;
    double m_scales = 0;
};

} // namespace feusz::app
