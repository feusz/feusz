// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6, D27-D30) The Analysis mode: the operations of the
// document (core/analysis.h), their settings, and what they give. The
// datasets made by the older commands (FilterDatasets(), CreateHistogram(),
// DatasetPlugin()) are listed too, and edited in their dialogs.
#pragma once

#include "partspane.h"

#include <QList>
#include <QVariantMap>

#include <functional>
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
    // the parts the function is a sum of, as expressions of x: the peaks of a
    // fit, on its baseline
    QStringList components() const;
    // the points of the lines of peaks, which may be narrow
    static constexpr int kPeakSteps = 500;
    // the widget that draws the curve or the bars it gives, if it does
    struct Plot {
        QString widget;
        QList<std::pair<QString, QVariant>> settings;
    };
    std::optional<Plot> plotted() const;
    // the kinds by what they are for, for the menu of "New" and the bar:
    // none named: all the others, the plugins too
    struct NewGroup {
        const char* name;
        const char* title;
        const char* tip;
        const char* icon;
        QStringList kinds;
    };
    static const QList<NewGroup>& newGroups();
    void addKinds(QMenu* menu, const QStringList& kinds);
    // what a new fit starts with (the data of the plot chosen)
    void setFitSettings(std::function<QVariantMap()> settings) { m_fitSettings = std::move(settings); }
    void addOtherKinds(QMenu* menu);
    // the picture of a fit, made when it is needed
    const QImage& preview();

signals:
    // the dialog of the command that made dataset `name`
    void editDatasetRequested(const QString& name);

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
    std::function<QVariantMap()> m_fitSettings;
    bool m_undrawn = false; // (while it was not shown)
    QImage m_image;
};

} // namespace feusz::app
