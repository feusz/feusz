// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6, D27-D30) Operations: calculations of a document that
// make datasets, variables and functions, several at once, from inputs and
// settings. (An "Analysis" in the code, which has other Operations: those
// that change documents.)
//
// What operation "fit1" makes is in the folder of its name: "fit1/a", which
// expressions write "fit1.a". An automatic one follows what it uses. A
// manual one keeps the results of its last run, which are saved, and is out
// of date once what it used has changed.
//
// The kinds are those registered here ("Statistics", "Filter", ...; "Fit" and
// "Fit peaks" by the renderer) and the dataset plugins, by their names.
#pragma once

#include "core/document.h"
#include "core/expression.h"
#include "core/parts.h"

#include <functional>
#include <map>
#include <memory>

namespace feusz {

class Operation;

// What an operation gave
struct AnalysisResult {
    bool ok = false;
    // by the names of the outputs
    std::map<QString, VariableValue> variables;
    std::map<QString, std::shared_ptr<const Dataset>> datasets;
    QVariantMap extra; // what else its kind keeps (a fit's covariance)
    QStringList log;   // why it failed, and what it tells
    QString problem() const { return log.join(QStringLiteral("; ")); }
};

// One of the things an operation makes, named in its folder
struct AnalysisOutput {
    enum class What { Variable, Dataset, Function };
    QString name;
    What what = What::Variable;
    Variable::Kind kind = Variable::Kind::Number;
    Function function = {};
    QString datasetKind = QStringLiteral("1d"); // 1d, 2d, nd, text or date
    // parameters of `function` worth the outputs so named
    QStringList params = {};
};

// Whether a dataset plugin's field names what it makes ("ds_out", "ds_yout"),
// not something it uses
bool namesOutput(const ExpressionEvaluator::PluginField& field);

struct AnalysisKind {
    QString name;        // as AddOperation() takes it
    QString description; // what it does, for the user
    // its settings. Types beside those of the plugins' fields: "FieldData",
    // a dataset or an expression of datasets; "FieldFunction", a function or
    // an expression with parameters; "FieldNumbers", numbers by name.
    std::vector<ExpressionEvaluator::PluginField> fields;
    bool manual = false; // unless told otherwise
    bool plugin = false;
    // how its datasets "x" and "y" are drawn, if they are a curve; Bars: its
    // "bins" and "values"
    enum class Picture { None, Line, LineOverData, PointsOverData, Bars };
    Picture picture = Picture::None;
    // both throw feusz::Error; `outputs` calculates nothing
    std::function<std::vector<AnalysisOutput>(const Document&, const QVariantMap& settings)> outputs;
    std::function<AnalysisResult(const Document&, const QVariantMap& settings)> run;
    // `text` for SUMMARY(name) after the lines of the variables, or instead
    // of them; nullptr: one line for each variable
    std::function<QString(const Document&, const QString& name)> summary;
    // `settings` with what follows from them in the document (the
    // parameters of a fit's model)
    // Those named that it does not have are left out, or if
    // `strict` an error is thrown.
    std::function<QVariantMap(const Document&, QVariantMap settings, bool strict)> complete;
    // the parameters it fits, in order, where those not in its setting "start"
    // start from values found in the data; nullptr: those in it are all
    std::function<QStringList(const QVariantMap& settings)> parameters;
    // names in a "FieldFunction" that are its own (parameters)
    std::function<QStringList(const QVariantMap& settings)> ownNames;
    // what else changes in the settings `was` as dataset `from` in them is
    // now `to` (those that keep the names of the outputs)
    std::function<void(const QVariantMap& was, QVariantMap& now, const QString& from,
                       const QString& to)>
        inputRenamed;

    QVariantMap defaults() const;
    const ExpressionEvaluator::PluginField* field(const QString& wanted) const;
};

void registerAnalysisKind(AnalysisKind kind);
// The kinds registered, in that order (not the dataset plugins)
const std::vector<std::shared_ptr<const AnalysisKind>>& analysisKinds();
// A kind by its name, or that of a dataset plugin; nullptr if there is none
std::shared_ptr<const AnalysisKind> analysisKind(const QString& name);
// Why there is no such kind: also that its plugin could not be read
QString analysisKindProblem(const QString& name);

// The correlation (-1 to 1) of the errors of two variables: of parameters of
// one fit, from its covariance; else 0
double errorCorrelation(const Document& doc, const QString& a, const QString& b);

// `settings` with the defaults of `kind` for those not given. Throws
// feusz::Error for one it does not have.
QVariantMap completeSettings(const AnalysisKind& kind, const QVariantMap& settings);

// A dataset an operation makes: its values are those of its result
class DatasetAnalysisOutput final : public DerivedDataset {
public:
    DatasetAnalysisOutput(QString analysis, QString output, QString kind)
        : m_analysis(std::move(analysis)), m_output(std::move(output)), m_kind(std::move(kind)) {}
    QString veuszClass() const override { return QStringLiteral("DatasetAnalysisOutput"); }
    int dimensions() const override;
    QString dataType() const override;
    // (made by the command of the operation)
    QString saveText(const QString&) const override { return {}; }
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

    const QString& analysis() const { return m_analysis; }
    const QString& output() const { return m_output; }
    const QString& kind() const { return m_kind; }

private:
    QString m_analysis, m_output, m_kind;
};

// The results of a run of manual operation `name` kept: its last ones
std::unique_ptr<Operation> analysisResultOperation(const Document& doc, const QString& name,
                                                   const Document::AnalysisRun& run);

// The name of the operation that makes dataset or part `name`, or empty
QString madeBy(const Document& doc, const QString& name);
// The full names of what operation `name` makes now, sorted
QStringList analysisOutputs(const Document& doc, const QString& name);
// "%1 = %2" for each variable operation `name` gives, or as its kind says
QString analysisSummary(const Document& doc, const QString& name);

// A short text that is another one for other values
QString contentDigest(const Dataset& ds);
QString contentDigest(const QByteArray& bytes);
// ... for the settings of an operation: AnalysisRun::inputs[kSettingsInput]
QString settingsDigest(const Analysis& a);
inline constexpr QLatin1String kSettingsInput{"settings"};

// The results of a manual operation as text (its datasets are saved as
// datasets), and from it
QString resultsSaveText(const AnalysisResult& result);
std::shared_ptr<AnalysisResult> resultsFromMap(const QVariantMap& saved);

} // namespace feusz
