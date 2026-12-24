// SPDX-License-Identifier: GPL-3.0-or-later
// Histograms and filtered datasets (Veusz datasets/histo.py and
// datasets/filtered.py): datasets computed from an expression and shared
// between several output datasets.
#pragma once

#include "core/expression.h"

#include <QString>
#include <QStringList>
#include <QVariant>

#include <memory>

namespace feusz {

// Veusz DatasetHistoGenerator: the parameters shared by the bins and
// values datasets of one CreateHistogram().
struct HistogramParams {
    QString expr;      // input dataset expression
    QVariant binparams; // None / (numbins, minval, maxval, islog); min/max may be 'Auto'
    QVariant binmanual; // None / list of bin edges
    QString method = QStringLiteral("counts"); // counts, density, fractions
    QString cumulative = QStringLiteral("none"); // none, smalltolarge, largetosmall
    bool errors = false; // Poisson error bars on the values
};

// Veusz DatasetHistoGenerator.binLocations(): the N+1 bin edges (empty
// if limits are "Auto" and the input has no values). Throws
// feusz::Error for bad parameters.
Column histogramBinLocations(const Document& doc, const HistogramParams& params,
                             QStringList& log);

// Bin centres, with the bin edges as negative and positive errors
// (Veusz DatasetHistoBins). Saved by its values dataset.
class DatasetHistoBins final : public DerivedDataset {
public:
    explicit DatasetHistoBins(std::shared_ptr<const HistogramParams> params)
        : m_params(std::move(params)) {}
    QString veuszClass() const override { return QStringLiteral("DatasetHistoBins"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    QString saveText(const QString&) const override { return {}; }
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;
    const std::shared_ptr<const HistogramParams>& params() const { return m_params; }

private:
    std::shared_ptr<const HistogramParams> m_params;
};

// The heights of the bins (Veusz DatasetHistoValues).
class DatasetHistoValues final : public DerivedDataset {
public:
    explicit DatasetHistoValues(std::shared_ptr<const HistogramParams> params)
        : m_params(std::move(params)) {}
    QString veuszClass() const override { return QStringLiteral("DatasetHistoValues"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    // CreateHistogram() needs the name of the bins dataset: saveTextIn()
    QString saveText(const QString&) const override { return {}; }
    QString saveTextIn(const Document& doc, const QString& name) const override;
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;
    const std::shared_ptr<const HistogramParams>& params() const { return m_params; }

private:
    std::shared_ptr<const HistogramParams> m_params;
};

// Veusz DatasetFilterGenerator: one FilterDatasets() call.
struct FilterParams {
    QString expr;          // filter expression
    QStringList datasets;  // input dataset names
    QString prefix, suffix; // output names: prefix + input + suffix
    bool invert = false;
    bool replaceblanks = false; // NaN or "" instead of dropping values
};

// An input dataset filtered by an expression (Veusz DatasetFiltered).
// The first output dataset in name order saves the FilterDatasets() call.
class DatasetFiltered final : public DerivedDataset {
public:
    // `dataType` is that of the input when the filter was made (Veusz
    // looks it up on access; Feusz datasets do not see the document).
    DatasetFiltered(std::shared_ptr<const FilterParams> params, QString input, QString dataType)
        : m_params(std::move(params)), m_input(std::move(input)), m_type(std::move(dataType)) {}
    QString veuszClass() const override { return QStringLiteral("DatasetFiltered"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return m_type; }
    QString saveText(const QString&) const override { return {}; }
    QString saveTextIn(const Document& doc, const QString& name) const override;
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

    const std::shared_ptr<const FilterParams>& params() const { return m_params; }
    const QString& input() const { return m_input; }

private:
    std::shared_ptr<const FilterParams> m_params;
    QString m_input;
    QString m_type;
};

// A dataset without values: 1d, 2d, nd, text or date
std::shared_ptr<const Dataset> emptyDatasetOfKind(const QString& kind);

// Veusz DatasetPluginManager: one DatasetPlugin() call, shared by its
// output datasets.
struct PluginValues {
    std::vector<std::shared_ptr<const Dataset>> values;
    QStringList log;
};
struct PluginCall {
    QString plugin;
    QVariantMap fields;   // complete, as saved
    QStringList names;    // the outputs' names as the plugin gave them
    QStringList kinds;    // 1d, 2d, nd, text or date
    // the output datasets, in order (those still kept somewhere)
    std::vector<std::weak_ptr<const Dataset>> outputs;
    // (the values are the document's: Document::pluginValues(). The call is
    // shared with the document's snapshots, which other threads use)
};

// An output of a dataset plugin (Veusz Dataset1DPlugin, Dataset2DPlugin,
// DatasetNDPlugin, DatasetTextPlugin, DatasetDateTimePlugin). The first
// output still in the document saves the DatasetPlugin() call.
class DatasetPluginOutput final : public DerivedDataset {
public:
    DatasetPluginOutput(std::shared_ptr<PluginCall> call, int index)
        : m_call(std::move(call)), m_index(index) {}
    QString veuszClass() const override;
    int dimensions() const override;
    QString dataType() const override;
    QString saveText(const QString&) const override { return {}; }
    QString saveTextIn(const Document& doc, const QString& name) const override;
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

    const PluginCall& call() const { return *m_call; }
    int index() const { return m_index; }

private:
    const QString& kind() const { return m_call->kinds[m_index]; }
    std::shared_ptr<PluginCall> m_call;
    int m_index;
};

} // namespace feusz
