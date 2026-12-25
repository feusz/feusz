// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6, D27-D30) The Analysis mode: the operations of the
// document (core/analysis.h), their settings, and what they give. The
// datasets made by the older commands (FilterDatasets(), CreateHistogram(),
// DatasetPlugin()) are listed too, and edited in their dialogs.
#pragma once

#include "partspane.h"

#include <QList>
#include <QVariantMap>

#include <optional>
#include <utility>

class QCheckBox;
class QTableWidget;
class QTimer;

namespace feusz {
struct AnalysisKind;
} // namespace feusz

namespace feusz::app {

class PluginFields;

class AnalysisPane final : public PartsPane {
    Q_OBJECT

public:
    explicit AnalysisPane(Document* doc, QWidget* parent = nullptr);

    // a new operation of a kind, chosen in the editor; its name
    QString addOperation(const QString& kind, const QVariantMap& settings = {});
    // the operation shown calculated now, on another thread
    void calculate();
    // the function it gives (empty: none)
    QString curve() const;
    // the settings of an xy plot of the curve it gives, if it does
    std::optional<QList<std::pair<QString, QVariant>>> plotted() const;
    // the picture of a fit, made when it is needed
    const QImage& preview();

signals:
    // the dialog of the command that made dataset `name`
    void editDatasetRequested(const QString& name);

protected:
    QList<Row> rows() const override;
    void load(const QString& name) override;
    void pictureShown() override;
    QString create() override;
    void copy(const QString& name, const QString& copy) override;
    void remove(const QString& name) override;
    void rename(const QString& from, const QString& to) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void commit();
    void commitFormat(int row);
    void fillNewMenu();
    void loadOutputs(const QString& name);
    void drawPreview();
    QVariantMap settingsShown() const;

    PluginFields* m_fields = nullptr;
    QString m_fieldsOf; // the kind these are of
    QLabel *m_kind, *m_state, *m_log, *m_picture, *m_other;
    QTableWidget *m_params, *m_outputs;
    QCheckBox* m_auto;
    QPushButton* m_edit;
    QTimer* m_timer = nullptr;
    bool m_undrawn = false; // (while it was not shown)
    QImage m_image;
};

} // namespace feusz::app
