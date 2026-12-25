// SPDX-License-Identifier: GPL-3.0-or-later
// Datasets computed from other datasets (Veusz derived datasets), and the
// interface to the expression evaluator (embedded Python, src/python).
#pragma once

#include "core/dataset.h"
#include "core/error.h"

#include <QString>
#include <QStringList>
#include <QVariant>

#include <atomic>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {

class Document;
class Setting;
class Widget;

// A dataset whose values are computed from the document, e.g. from an
// expression. Document::evaluated() gives its values, recomputed after
// every change of the document (Veusz evaluates them on access).
class DerivedDataset : public Dataset {
public:
    // Unknown until computed: use Document::evaluated().
    qsizetype size() const override { return 0; }
    // The values, as a concrete dataset. Problems are added to `log`; on
    // failure the result is empty (Veusz shows an empty dataset).
    virtual std::shared_ptr<const Dataset> compute(const Document& doc,
                                                   QStringList& log) const = 0;
    // saveText() for datasets that need the document, e.g. to find the
    // other datasets made by the same command.
    virtual QString saveTextIn(const Document&, const QString& name) const {
        return saveText(name);
    }
};

// Veusz utils.id_re: a Python identifier (a name, not an expression)
bool isIdentifier(const QString& s);

// (Feusz, Veusz #362) the 1D numeric datasets of one value that `expr`
// names, as constants for ExpressionEvaluator::evaluateFunction(): a
// function widget's expression may use them (Veusz' functions see no
// datasets). Only names that are identifiers.
std::vector<std::pair<QString, double>> scalarDatasetConstants(const Document& doc,
                                                               const QString& expr);

// (Feusz, Veusz #498) the widget whose expressions this thread evaluates,
// set while it is drawn: SETTING() takes paths relative to it. Scopes
// nest; the path is empty outside them.
// (Feusz, dataset hierarchy H3) and the data scope its dataset
// references are resolved in (Document::scopedKey()): `widget`'s
// effective one; for a path only, the one in force.
class ExpressionWidgetScope {
public:
    explicit ExpressionWidgetScope(const QString& widgetPath);
    explicit ExpressionWidgetScope(const Widget& widget);
    ~ExpressionWidgetScope();
    ExpressionWidgetScope(const ExpressionWidgetScope&) = delete;
    ExpressionWidgetScope& operator=(const ExpressionWidgetScope&) = delete;
};
QString expressionWidgetPath();

// (Feusz, dataset hierarchy H3) the scope of the widget `setting` is
// one of (none for nullptr): a setting's data read as its widget's,
// wherever it is read (a key, a colour bar, an axis's range)
class SettingWidgetScope {
public:
    explicit SettingWidgetScope(const Setting* setting);
    SettingWidgetScope(const SettingWidgetScope&) = delete;
    SettingWidgetScope& operator=(const SettingWidgetScope&) = delete;

private:
    std::optional<ExpressionWidgetScope> m_scope;
};

// (Feusz, dataset hierarchy H3) the data scope of the expressions this
// thread evaluates: a folder ("" the top level, outside widgets), or
// kNoDataScope if a widget's names a folder above the top level
QString expressionDataScope();
// a data scope that nothing is in (no name has a backquote)
inline constexpr QLatin1String kNoDataScope{"`"};
// Sets the data scope alone (the widget path kept): the top level for
// derived datasets, which are resolved there as in Veusz
class DataScopeGuard {
public:
    explicit DataScopeGuard(const QString& scope);
    ~DataScopeGuard();
    DataScopeGuard(const DataScopeGuard&) = delete;
    DataScopeGuard& operator=(const DataScopeGuard&) = delete;
};
// `widget`'s effective data scope: its dataScope settings and its
// ancestors', from the top ("" inherits, "/a" is absolute, "b" and ".."
// relative to the parent's)
QString effectiveDataScope(const Widget& widget);
// how dataset `name` (canonical) is written in `widget`'s settings:
// relative to its data scope if in it, else from the top level ("/a/x")
QString scopedReference(const Widget& widget, const QString& name);

// Veusz evalDatasetExpression(doc, expr).data for 1D numeric data: a
// dataset name gives its values, an identifier that is not a dataset
// gives nothing, anything else is evaluated. Problems go to `log`.
std::optional<Column> evaluateExpression1D(const Document& doc, const QString& expr,
                                           QStringList& log);

// Veusz evalDatasetExpression(doc, expr) for 1D numeric data, with the
// error bars: a dataset name gives the dataset, an expression the values
// of evaluating it (a tuple gives errors). nullptr if nothing.
std::shared_ptr<const Dataset1D> evaluateDataset1D(const Document& doc, const QString& expr,
                                                   QStringList& log);

// Evaluates dataset expressions. Feusz' core has no Python: src/python
// installs one with setExpressionEvaluator().
class ExpressionEvaluator {
public:
    virtual ~ExpressionEvaluator() = default;

    // (Feusz) Runs `wait`, a wait for work on other threads that may
    // evaluate expressions, letting them: Python's evaluator releases the
    // GIL during it if this thread holds it (as in the console)
    virtual void allowingOtherThreads(const std::function<void()>& wait) { wait(); }

    struct Result1D {
        Column values;
        bool scalar = false; // the expression gave a single number
        // with part "dataset": the error bars of a tuple (data, serr) or
        // (data, perr, nerr)
        std::optional<Column> serr, nerr, perr;
    };
    // Veusz DatasetExpression._evaluatePart(): evaluate `expr` with the
    // names of datasets replaced by their part `part` (data, serr, nerr or
    // perr; "x_serr" selects a part explicitly; "dataset" is Veusz
    // evalDatasetExpression(), where a tuple gives errors). `parametric` is
    // (min, max, steps) for the variable t. Messages (e.g. definitions
    // that failed) are added to `log`. Throws feusz::Error.
    virtual Result1D evaluate1D(const Document& doc, const QString& expr, const QString& part,
                                const QVariant& parametric, QStringList& log) = 0;

    // (Feusz, plan §7.6) A variable: one value, and its error: that of
    // expression `error`, or if it is empty those of what `expr` uses
    // carried through it (NaN: none). Throws feusz::Error, also if `expr`
    // gives several values.
    struct Scalar {
        double value = 0, error = 0;
        std::map<QString, double> shares = {}; // as VariableValue::shares
    };
    virtual Scalar evaluateScalar(const Document& doc, const QString& expr, const QString& error,
                                  QStringList& log) {
        (void)doc;
        (void)expr;
        (void)error;
        (void)log;
        throw Error(QStringLiteral("Expressions need Python"));
    }

    // (Feusz, plan §7.6) `outputs` coordinates for each point (of a
    // function or a list of so many), the variables having `rows` values
    // each. A function alone is called with them. Throws feusz::Error.
    virtual std::vector<Column>
    evaluatePoints(const Document& doc, const QString& expr,
                   const std::vector<std::pair<QString, Column>>& variables, int outputs,
                   QStringList& log) {
        (void)doc;
        (void)expr;
        (void)variables;
        (void)outputs;
        (void)log;
        throw Error(QStringLiteral("Expressions need Python"));
    }
    // (Feusz, plan §7.6) Whether `expr` is a straight line of `variable`,
    // as far as its text tells (nothing is evaluated), and how a label
    // writes name `name`: "x_0" as "x_{0}", "tau" as the Greek letter
    virtual bool isStraightLine(const QString& expr, const QString& variable) {
        (void)expr;
        (void)variable;
        return false;
    }
    virtual QString nameMarkup(const QString& name) { return name; }
    // Whether an expression can use `name` without a dataset or part of
    // that name: numpy's, Python's, or one of the old definitions
    virtual bool knowsName(const Document& doc, const QString& name) {
        (void)doc;
        (void)name;
        return false;
    }
    // `expr` with the functions in it written out and the parts as Veusz
    // can name them ("a_b" for "a/b"), but not the names `own`. Throws
    // feusz::Error if Veusz could not evaluate it.
    virtual QString expandedForVeusz(const Document& doc, const QString& expr,
                                     const QStringList& own) {
        (void)doc;
        (void)own;
        return expr;
    }

    // Veusz FunctionPlotter: `expr` evaluated in the document's context
    // (imports and definitions, no datasets) and `constants` (Veusz
    // Fit.initEnviron(): the fit's parameters) with `variable` set to
    // `values`, broadcast to their length. Throws feusz::Error.
    virtual Column evaluateFunction(const Document& doc, const QString& expr,
                                    const QString& variable, const Column& values,
                                    QStringList& log,
                                    const std::vector<std::pair<QString, double>>& constants = {}) = 0;

    // Veusz Function3D: `expr` evaluated in the document's context with
    // each variable set to its values (rows * cols, in row order) as an
    // array of shape (rows, cols); the result broadcast to that shape, in
    // row order. Throws feusz::Error.
    virtual Column evaluateGrid(const Document& doc, const QString& expr,
                                const std::vector<std::pair<QString, Column>>& variables,
                                int rows, int cols, QStringList& log) = 0;

    struct Grid {
        std::vector<Column> rows; // row 0 has the lowest y
        std::optional<Dataset2D::Range> xrange, yrange;
        QStringList substituted; // datasets used, in order ("expression")
    };
    // 2D datasets: `kind` is "xyfunc" (Veusz Dataset2DXYFunc: args xstep,
    // ystep, expr), "expression" (Dataset2DExpression: expr) or "xyz"
    // (Dataset2DXYZExpression: x, y and z expressions). Throws
    // feusz::Error.
    virtual Grid evaluate2D(const Document& doc, const QString& kind, const QVariantList& args,
                            QStringList& log) = 0;

    // Veusz _StdRenderer._expandExpr(): the text of `expr` (from
    // "%{{ expr }}%" in a label) evaluated in the document's context with
    // Veusz' text functions (DATA, SETTING, BASENAME, ...), or Veusz'
    // "* Evaluation error ... *" text.
    virtual QString evaluateText(const Document& doc, const QString& expr) = 0;

    // (Feusz, a binding's Values) The items of `expr`, giving texts (or
    // anything shown as text), evaluated in the document's context; a
    // text is one item. `withData`: it can name datasets too. Throws
    // feusz::Error.
    virtual QStringList evaluateTexts(const Document& doc, const QString& expr,
                                      bool withData = false) {
        (void)doc;
        (void)expr;
        (void)withData;
        throw Error(QStringLiteral("Expressions need Python"));
    }

    // Dataset plugins (Veusz DatasetPlugin and DatasetPluginManager).
    virtual bool hasDatasetPlugin(const QString& name) = 0;
    struct PluginOutput {
        QString name;
        QString kind; // 1d, 2d, nd, text or date; (Feusz) or constant
        std::shared_ptr<const Dataset> values; // null unless computed
        QString text, error; // of a constant: expressions of its value and error
    };
    struct PluginResult {
        QVariantMap fields; // with defaults for those not given
        std::vector<PluginOutput> outputs;
    };
    // Runs plugin `name` with `fields`; without `compute` only the fields
    // and the names and kinds of the outputs. Problems while computing go
    // to `log` (the outputs are then empty); throws feusz::Error if the
    // plugin is unknown or rejects its fields.
    virtual PluginResult datasetPlugin(const Document& doc, const QString& name,
                                       const QVariantMap& fields, bool compute,
                                       QStringList& log) = 0;

    // An input of a plugin (Veusz plugins/field.py): `type` is the class
    // name (FieldInt, FieldDataset, ...), `options` its options (items,
    // editable, minval, maxval, dims, datatype, ...); fields sharing a
    // row are shown side by side.
    struct PluginField {
        QString type, name, descr;
        QVariant defaultValue;
        QVariantMap options;
        int row = 0, column = 0;
    };
    struct PluginInfo {
        QString name;
        QStringList menu; // the menu path, ending with the item text
        QString descriptionShort, descriptionFull, author;
        bool hasParameters = true;
        std::vector<PluginField> fields;
        QString problem; // why it cannot be used (it has only its name then)
    };
    // The dataset plugins in their registry order. Throws feusz::Error.
    virtual std::vector<PluginInfo> datasetPlugins() { return {}; }

    // Tools plugins (Veusz ToolsPlugin): the plugins in registry order,
    // and (Veusz OperationToolsPlugin) running one on `doc` with `fields`
    // (and "currentwidget", the path of the widget selected) as one
    // undoable step named after it. Throws feusz::Error with the problem
    // (the document is then unchanged). Both throw feusz::Error. Returns
    // the warnings of its commands (CommandInterface::takeWarnings()).
    virtual std::vector<PluginInfo> toolsPlugins() { return {}; }
    virtual QStringList toolsPlugin(Document& doc, const QString& name, const QVariantMap& fields);

    // Veusz minuitFit(): minimise `chi2` over the parameters `names` from
    // `start` with iminuit (migrad, hesse, minos), (Feusz) those not
    // `vary`ing fixed and each within `lower` and `upper` (+-inf for no
    // bound). nullopt if iminuit is not installed. Throws feusz::Error if
    // it fails.
    struct MinuitResult {
        std::vector<double> values, errors;
        std::vector<double> covariance; // n * n, row order; empty if unknown
        double chi2 = 0;
        bool valid = false;
        QStringList log;
    };
    virtual std::optional<MinuitResult>
    minuitFit(const std::function<double(const std::vector<double>&)>& chi2,
              const QStringList& names, const std::vector<double>& start,
              const std::vector<bool>& vary, const std::vector<double>& lower,
              const std::vector<double>& upper) {
        (void)chi2;
        (void)names;
        (void)start;
        (void)vary;
        (void)lower;
        (void)upper;
        return std::nullopt;
    }
};

// The evaluator of the process, set once as Feusz starts (Python's).
void setExpressionEvaluator(ExpressionEvaluator* evaluator);
// The evaluator for this thread: an EvaluatorScope's, else the process's
ExpressionEvaluator* expressionEvaluator();

// (Feusz) Another evaluator (or none: nullptr) for the work of this thread
// while it lives, leaving the process's and other threads' as they are
class EvaluatorScope {
public:
    explicit EvaluatorScope(ExpressionEvaluator* evaluator);
    ~EvaluatorScope();
    EvaluatorScope(const EvaluatorScope&) = delete;
    EvaluatorScope& operator=(const EvaluatorScope&) = delete;

private:
    bool m_wasOverridden;
    ExpressionEvaluator* m_previous;
};

// (Feusz, review 9eb892f #12) Cancelling the work of a thread: while a
// CancelScope lives, rendering and expression evaluation on its thread
// stop soon after `*flag` becomes true (set from another thread).
class CancelScope {
public:
    explicit CancelScope(const std::atomic<bool>* flag);
    ~CancelScope();
    CancelScope(const CancelScope&) = delete;
    CancelScope& operator=(const CancelScope&) = delete;

private:
    const std::atomic<bool>* m_previous;
};
// Whether the work of this thread can be cancelled (a CancelScope with a
// flag lives), and whether it has been
bool cancellable();
bool cancelRequested();

// A 1D dataset given by expressions (Veusz DatasetExpression,
// SetDataExpression(..., linked=True)).
class DatasetExpression final : public DerivedDataset {
public:
    struct Parts {
        QString data;
        QString serr, nerr, perr; // empty for none
    };
    // `parametric` is None or the (min, max, steps) tuple as given.
    DatasetExpression(Parts parts, QVariant parametric = {});

    QString veuszClass() const override { return QStringLiteral("DatasetExpression"); }
    int dimensions() const override { return 1; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    QString saveText(const QString& name) const override;
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

    const Parts& parts() const { return m_parts; }
    const QVariant& parametric() const { return m_parametric; }

private:
    Parts m_parts;
    QVariant m_parametric;
};

// Base of the 2D datasets computed by evaluate2D().
class Derived2D : public DerivedDataset {
public:
    int dimensions() const override { return 2; }
    QString dataType() const override { return QStringLiteral("numeric"); }
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

protected:
    virtual QString kind() const = 0;
    virtual QVariantList args() const = 0;
    // The dataset made of an evaluated grid.
    virtual std::shared_ptr<const Dataset> makeDataset(const Document& doc,
                                                       ExpressionEvaluator::Grid grid) const;
};

// z = f(x, y) on a grid (Veusz Dataset2DXYFunc). Steps are the
// (min, max, step) tuples as given.
class Dataset2DXYFunc final : public Derived2D {
public:
    Dataset2DXYFunc(QVariant xstep, QVariant ystep, QString expr);
    QString veuszClass() const override { return QStringLiteral("Dataset2DXYFunc"); }
    QString saveText(const QString& name) const override;
    const QVariant& xstep() const { return m_xstep; }
    const QVariant& ystep() const { return m_ystep; }
    const QString& expr() const { return m_expr; }

protected:
    QString kind() const override { return QStringLiteral("xyfunc"); }
    QVariantList args() const override { return {m_xstep, m_ystep, m_expr}; }

private:
    QVariant m_xstep, m_ystep;
    QString m_expr;
};

// An expression of 2D datasets (Veusz Dataset2DExpression).
class Dataset2DExpression final : public Derived2D {
public:
    explicit Dataset2DExpression(QString expr) : m_expr(std::move(expr)) {}
    QString veuszClass() const override { return QStringLiteral("Dataset2DExpression"); }
    QString saveText(const QString& name) const override;
    const QString& expr() const { return m_expr; }
    std::shared_ptr<const Dataset> compute(const Document& doc, QStringList& log) const override;

protected:
    QString kind() const override { return QStringLiteral("expression"); }
    QVariantList args() const override { return {m_expr}; }
    std::shared_ptr<const Dataset> makeDataset(const Document& doc,
                                               ExpressionEvaluator::Grid grid) const override;

private:
    QString m_expr;
};

// A grid from x, y and z expressions (Veusz Dataset2DXYZExpression).
class Dataset2DXYZExpression final : public Derived2D {
public:
    Dataset2DXYZExpression(QString x, QString y, QString z)
        : m_x(std::move(x)), m_y(std::move(y)), m_z(std::move(z)) {}
    QString veuszClass() const override { return QStringLiteral("Dataset2DXYZExpression"); }
    QString saveText(const QString& name) const override;
    const QString& exprX() const { return m_x; }
    const QString& exprY() const { return m_y; }
    const QString& exprZ() const { return m_z; }

protected:
    QString kind() const override { return QStringLiteral("xyz"); }
    QVariantList args() const override { return {m_x, m_y, m_z}; }

private:
    QString m_x, m_y, m_z;
};

} // namespace feusz
