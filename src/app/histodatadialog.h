// SPDX-License-Identifier: GPL-3.0-or-later
// Making a histogram of a dataset expression (Veusz
// dialogs/histodata.py): bins from parameters or given by hand, counts,
// densities or fractions, cumulative or not; and re-editing histograms.
#pragma once

#include <QDialog>
#include <QVariantMap>

#include <array>

class QCheckBox;
class QComboBox;
class QLabel;
class QListView;
class QRadioButton;
class QSpinBox;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class ManualBinModel;

class HistoDataDialog : public QDialog {
    Q_OBJECT

public:
    explicit HistoDataDialog(Document* doc, QWidget* parent = nullptr);
    ~HistoDataDialog() override;

    // Veusz reEditDataset(): the parameters of the histogram that made
    // dataset `name`; false for other datasets
    bool reEdit(const QString& name);
    static bool canReEdit(const Document& doc, const QString& name);

signals:
    // (Feusz, plan §7.6) an operation of the Analysis mode with what is
    // chosen here, in place of datasets of their own
    void operationRequested(const QString& kind, const QVariantMap& settings);

private:
    void makeOperation();
    struct Params;
    // Veusz HistoDataDialog.Params; throws feusz::Error with the problem
    Params params() const;
    void updateDatasetLists();
    void generateBins();
    void reset();
    void apply();

    Document* m_doc;
    QComboBox *m_in, *m_out, *m_outBins, *m_min, *m_max;
    QSpinBox* m_numBins;
    QCheckBox *m_log, *m_errors;
    QListView* m_binView;
    ManualBinModel* m_bins;
    std::array<QRadioButton*, 3> m_methods{}, m_cumulative{};
    QLabel* m_status;
};

} // namespace feusz::app
