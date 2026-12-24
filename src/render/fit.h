// SPDX-License-Identifier: GPL-3.0-or-later
// Fitting functions to data: the fit widget's Fit action (Veusz
// widgets/fit.py actionFit()) with Veusz' Levenberg-Marquardt fitter
// (utils/fitlm.py).
#pragma once

#include <QString>
#include <QStringList>

#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace feusz {
class Document;
class Operation;
}

namespace feusz::render {

// The model's values for parameters `params` at `x`
using FitFunction = std::function<std::vector<double>(const std::vector<double>& params,
                                                      const std::vector<double>& x)>;

struct FitLMResult {
    std::vector<double> params;
    double chi2 = 0;
    int dof = 0;
    bool converged = false; // (else the maximum number of iterations)
};

// Veusz utils.fitLM(): minimise chi2 = sum(((func - y) / errors)^2) by the
// Marquardt method of Bevington & Robinson, from `params`. Each accepted
// step is logged as Veusz prints it. (Feusz: the steps for the derivatives
// follow the scale of the parameters. With `relative` it stops at changes
// of chi2 below stopdeltalambda times it.)
FitLMResult fitLM(const FitFunction& func, std::vector<double> params, const std::vector<double>& x,
                  const std::vector<double>& y, const std::vector<double>& errors, QStringList& log,
                  double stopdeltalambda = 1e-5, int maxiters = 20, double lambda = 1e-4,
                  bool relative = false);

// What a fit found, beyond the settings Veusz writes (plan §8.4: not
// saved in the document)
struct FitReport {
    QStringList names; // the parameters, sorted
    std::vector<double> values, errors;
    std::vector<double> covariance; // n * n, row order
    double chi2 = 0;
    int dof = 0;
    bool converged = false;
    int points = 0; // the data points fitted
};

// Veusz Fit.actionFit(): fit the fit widget at `path` to its data and set
// its values, chi2, dof, redchi2 and outExpr (and its output label's
// text) in one undoable operation. Throws feusz::Error if it cannot fit.
FitReport fitWidget(Document& doc, const QString& path, QStringList& log);
// (Feusz) The same, without changing the document: the operation that
// sets the fit's results (its report in `report`, if given). It only reads
// `doc`, so it can fit on another thread from a snapshot.
std::unique_ptr<Operation> fitOperation(const Document& doc, const QString& path,
                                        QStringList& log, FitReport* report = nullptr);

// (Feusz, plan §8.4) The statistics of a fit at its current values, as
// lmfit's ModelResult names them: computed when asked, from the document's
// values and data (not saved in it). Weights are 1 / the errors Veusz
// assumes; covar is scaled by redchi (lmfit's scale_covar).
struct FitStatistics {
    QStringList names;                   // the parameters, sorted
    std::vector<double> values, stderrs; // (stderr NaN for fixed ones)
    std::vector<bool> vary;              // (Feusz: not fixed)
    std::vector<double> lower, upper;    // (Feusz: their bounds, if any)
    QStringList varNames;                // those that vary (lmfit var_names)
    // of varNames (nvarys * nvarys, row order); empty if singular
    std::vector<double> covar, correl;
    int ndata = 0, nvarys = 0, nfree = 0;
    double chisqr = 0, redchi = 0, rsquared = 0, aic = 0, bic = 0;
    // the data fitted: x, y (data), weights, the model there (best_fit)
    // and (best_fit - data) * weights (residual)
    std::vector<double> x, data, weights, best_fit, residual;
    FitFunction func; // the model of the parameters (needs the document)
};
// `range` gives the range of the data on an axis for fitRange (by default, from
// drawing the fit's page). Throws feusz::Error.
FitStatistics fitStatistics(const Document& doc, const QString& path,
                            const std::function<std::array<double, 2>(const QString&)>& range = {},
                            QStringList* log = nullptr);

// lmfit ModelResult.eval_uncertainty(sigma): the half-widths at `x` of
// the band of the model (confidence) or of new data (prediction: adding
// redchi times the data's mean squared error)
std::vector<double> fitBand(const FitStatistics& stats, const std::vector<double>& x, double sigma,
                            bool prediction);

// (plan §7.6) The same for a function plotted by name that fit operation
// "Fit" makes ("fit1.model"); empty for any other
std::vector<double> modelBand(const Document& doc, const QString& function,
                              const std::vector<double>& x, double sigma, bool prediction);

// (plan §7.6, D27) Fit widget `path` made a fit operation with its present
// results and, in its place and by its name, a plot of the function that
// gives; its output label shows the operation's results. The range of a
// plotted axis is fixed as numbers. One undo step. Returns the operation's
// name; throws feusz::Error.
QString convertFit(Document& doc, const QString& path);

// scipy.stats.t.ppf(p, dof): Student's t quantile
double studentTQuantile(double p, double dof);

// Registers the renderer's widget actions (the fit's "fit") with the
// command interface, and the operation "Fit" (core/analysis.h)
void registerWidgetActions();

} // namespace feusz::render
