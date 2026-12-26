// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/analysis.h"

#include "core/curves.h"
#include "core/datapath.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/pyrepr.h"

#include <QCryptographicHash>
#include <QDataStream>

#include <algorithm>
#include <cmath>

namespace feusz {

namespace {

using Field = ExpressionEvaluator::PluginField;
using What = AnalysisOutput::What;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Field field(const char* type, const char* name, const char* descr, QVariant def,
            QVariantMap options = {}) {
    Field f;
    f.type = QLatin1String(type);
    f.name = QLatin1String(name);
    f.descr = QString::fromUtf8(descr);
    f.defaultValue = std::move(def);
    f.options = std::move(options);
    return f;
}

AnalysisOutput variable(const QString& name) { return {name}; }

AnalysisOutput dataset(const QString& name, const QString& kind = QStringLiteral("1d")) {
    return {name, What::Dataset, Variable::Kind::Number, {}, kind};
}

VariableValue number(double value, double error = kNaN) {
    VariableValue v;
    v.ok = true;
    v.number = value;
    v.error = error;
    return v;
}

QString kindOfDataset(const Dataset& ds) {
    if (ds.dimensions() < 0 || ds.dimensions() > 2)
        return QStringLiteral("nd");
    if (ds.dimensions() == 2)
        return QStringLiteral("2d");
    if (ds.dataType() == QLatin1String("text"))
        return QStringLiteral("text");
    return ds.dataType() == QLatin1String("date") ? QStringLiteral("date") : QStringLiteral("1d");
}

// --------------------------------------------------------------------------
// Statistics

// numpy.percentile() of sorted values
double quantile(const Column& sorted, double q) {
    const double at = q * double(sorted.size() - 1);
    const size_t i = size_t(at);
    return i + 1 < sorted.size() ? sorted[i] + (at - double(i)) * (sorted[i + 1] - sorted[i])
                                 : sorted.back();
}

AnalysisResult statistics(const Document& doc, const QVariantMap& settings) {
    AnalysisResult out;
    const QString expr = settings.value(QStringLiteral("data")).toString();
    if (expr.trimmed().isEmpty())
        throw Error(QStringLiteral("no data is chosen"));
    const auto ds = evaluateDataset1D(doc, expr, out.log);
    if (!ds)
        throw Error(out.log.isEmpty() ? QStringLiteral("'%1' gives no numbers").arg(expr)
                                      : out.problem());
    if (const QString why = doc.inputProblem(expr); !why.isEmpty())
        throw Error(why);
    const bool weighted = settings.value(QStringLiteral("weighted")).toBool();
    if (weighted && !ds->serr() && !(ds->perr() && ds->nerr()))
        throw Error(QStringLiteral("the data has no errors to weight it by"));
    Column v, w;
    for (size_t i = 0; i < ds->data().size(); ++i) {
        if (!std::isfinite(ds->data()[i]))
            continue;
        if (weighted) {
            const double e = ds->serr() ? (*ds->serr())[i]
                                      : std::sqrt(0.5 * ((*ds->perr())[i] * (*ds->perr())[i] +
                                                         (*ds->nerr())[i] * (*ds->nerr())[i]));
            if (!(e > 0) || !std::isfinite(e))
                continue;
            w.push_back(1 / (e * e));
        }
        v.push_back(ds->data()[i]);
    }
    if (v.empty())
        throw Error(QStringLiteral("there are no values"));
    const double n = double(v.size());
    double sum = 0, weights = 0, products = 0, squares = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        sum += v[i];
        if (weighted) {
            weights += w[i];
            products += w[i] * v[i];
        }
    }
    const double plain = sum / n;
    for (double x : v)
        squares += (x - plain) * (x - plain);
    // (of one value there is none)
    const double deviation = v.size() > 1 ? std::sqrt(squares / (n - 1)) : kNaN;
    const double mean = weighted ? products / weights : plain;
    const double error = weighted ? 1 / std::sqrt(weights) : deviation / std::sqrt(n);
    Column sorted = v;
    std::sort(sorted.begin(), sorted.end());
    const auto put = [&](const char* name, double value, double err = kNaN) {
        if (std::isfinite(value))
            out.variables[QLatin1String(name)] = number(value, err);
    };
    put("n", n);
    put("mean", mean, error);
    put("std", deviation);
    put("sem", error);
    put("median", quantile(sorted, 0.5));
    put("q1", quantile(sorted, 0.25));
    put("q3", quantile(sorted, 0.75));
    put("min", sorted.front());
    put("max", sorted.back());
    put("sum", sum);
    out.ok = true;
    return out;
}

// --------------------------------------------------------------------------
// Filter and Histogram: as FilterDatasets() and CreateHistogram() make them

QStringList names(const QVariant& v) {
    QVariantList items;
    if (!pySequence(v, &items))
        items = {v};
    QStringList out;
    for (const QVariant& i : std::as_const(items))
        if (!i.toString().trimmed().isEmpty())
            out << i.toString();
    return out;
}

// what each input dataset is called in the folder of the filter
std::vector<std::pair<QString, QString>> filterOutputs(const QVariantMap& settings) {
    std::vector<std::pair<QString, QString>> out;
    const QStringList inputs = names(settings.value(QStringLiteral("datasets")));
    QStringList leaves;
    for (const QString& in : inputs)
        leaves << datapath::leafOf(datapath::canonical(in));
    const QVariantMap kept = settings.value(QStringLiteral("names")).toMap();
    for (qsizetype i = 0; i < inputs.size(); ++i)
        if (kept.contains(inputs[i]))
            out.emplace_back(inputs[i], kept.value(inputs[i]).toString());
        else if (inputs.indexOf(inputs[i]) == i)
            out.emplace_back(inputs[i], leaves.count(leaves[i]) == 1
                                            ? leaves[i]
                                            : datapath::canonical(inputs[i])
                                                  .replace(datapath::kSeparator, QLatin1Char('_')));
    return out;
}

AnalysisResult filter(const Document& doc, const QVariantMap& settings) {
    auto params = std::make_shared<FilterParams>();
    params->expr = settings.value(QStringLiteral("expr")).toString();
    params->invert = settings.value(QStringLiteral("invert")).toBool();
    params->replaceblanks = settings.value(QStringLiteral("replaceblanks")).toBool();
    params->datasets = names(settings.value(QStringLiteral("datasets")));
    if (params->expr.trimmed().isEmpty() || params->datasets.isEmpty())
        throw Error(QStringLiteral("no condition or no dataset is given"));
    AnalysisResult out;
    for (const auto& [input, output] : filterOutputs(settings)) {
        const auto in = doc.dataset(input);
        if (!in)
            throw Error(QStringLiteral("there is no dataset '%1'").arg(input));
        QStringList log;
        out.datasets[output] = DatasetFiltered(params, input, in->dataType()).compute(doc, log);
        if (const QString why = doc.inputProblem(input); !why.isEmpty())
            throw Error(why);
        for (const QString& l : std::as_const(log))
            if (!out.log.contains(l))
                out.log << l;
    }
    out.ok = out.log.isEmpty();
    return out;
}

AnalysisResult histogram(const Document& doc, const QVariantMap& settings) {
    auto params = std::make_shared<HistogramParams>();
    params->expr = settings.value(QStringLiteral("expr")).toString();
    if (params->expr.trimmed().isEmpty())
        throw Error(QStringLiteral("no data is chosen"));
    QVariantList edges;
    for (const QString& e : names(settings.value(QStringLiteral("edges")))) {
        double v = 0;
        if (!plainNumber(e, &v))
            throw Error(QStringLiteral("the edge '%1' is not a number").arg(e));
        edges << v;
    }
    if (edges.isEmpty())
        params->binparams = QVariant::fromValue(
            PyTuple{{settings.value(QStringLiteral("bins")), settings.value(QStringLiteral("min")),
                     settings.value(QStringLiteral("max")), settings.value(QStringLiteral("log"))}});
    else
        params->binmanual = edges;
    params->method = settings.value(QStringLiteral("method")).toString();
    params->cumulative = settings.value(QStringLiteral("cumulative")).toString();
    params->errors = settings.value(QStringLiteral("errors")).toBool();
    AnalysisResult out;
    out.datasets[QStringLiteral("bins")] = DatasetHistoBins(params).compute(doc, out.log);
    QStringList log;
    out.datasets[QStringLiteral("values")] = DatasetHistoValues(params).compute(doc, log);
    if (const QString why = doc.inputProblem(params->expr); !why.isEmpty())
        throw Error(why);
    for (const QString& l : std::as_const(log))
        if (!out.log.contains(l))
            out.log << l;
    out.ok = out.log.isEmpty();
    return out;
}

// --------------------------------------------------------------------------
// The dataset plugins

// Fields that name what a plugin makes: "out", "yout" unless given
QVariantMap pluginSettings(const AnalysisKind& kind, QVariantMap settings) {
    for (const Field& f : kind.fields)
        if (namesOutput(f) && settings.value(f.name).toString().trimmed().isEmpty())
            settings[f.name] = f.name.startsWith(QLatin1String("ds_")) ? f.name.mid(3) : f.name;
    return settings;
}

// (`why`: if it cannot be read)
std::shared_ptr<const AnalysisKind> pluginKind(const QString& name, QString* why = nullptr) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        return nullptr;
    auto kind = std::make_shared<AnalysisKind>();
    try {
        for (const auto& p : evaluator->datasetPlugins())
            if (p.name == name && !p.problem.isEmpty()) {
                if (why)
                    *why = p.problem;
            } else if (p.name == name) {
                kind->name = name;
                kind->description = p.descriptionFull;
                kind->fields = p.fields;
            }
    } catch (const Error& e) {
        if (why)
            *why = e.message();
        return nullptr;
    }
    if (kind->name.isEmpty())
        return nullptr;
    kind->plugin = true;
    const auto run = [name, fields = kind->fields](const Document& doc, const QVariantMap& settings,
                                                   bool compute, QStringList& log) {
        AnalysisKind k;
        k.fields = fields;
        ExpressionEvaluator* e = expressionEvaluator();
        if (!e)
            throw Error(QStringLiteral("'%1' needs Python").arg(name));
        return e->datasetPlugin(doc, name, pluginSettings(k, settings), compute, log);
    };
    kind->outputs = [run](const Document& doc, const QVariantMap& settings) {
        QStringList log;
        std::vector<AnalysisOutput> out;
        for (const auto& o : run(doc, settings, false, log).outputs)
            out.push_back(o.kind == QLatin1String("constant") ? variable(o.name)
                                                              : dataset(o.name, o.kind));
        return out;
    };
    kind->run = [run](const Document& doc, const QVariantMap& settings) {
        AnalysisResult out;
        for (auto& o : run(doc, settings, true, out.log).outputs) {
            if (o.kind != QLatin1String("constant")) {
                if (o.values)
                    out.datasets[o.name] = o.values;
            } else if (!o.text.isEmpty() && out.log.isEmpty()) {
                // (a constant as an import plugin gives it: an expression)
                Variable v;
                v.value = o.text;
                v.error = o.error;
                VariableValue value = computeVariable(doc, v);
                // (kept as it was then: its error is its own)
                value.shares.clear();
                if (value.ok)
                    out.variables[o.name] = value;
                else
                    out.log << QStringLiteral("%1: %2").arg(o.name, value.problem());
            }
        }
        out.ok = out.log.isEmpty();
        return out;
    };
    return kind;
}

std::vector<std::shared_ptr<const AnalysisKind>>& registry() {
    static std::vector<std::shared_ptr<const AnalysisKind>> kinds = [] {
        std::vector<std::shared_ptr<const AnalysisKind>> out;
        const QVariantMap any{{QStringLiteral("dims"), 1},
                              {QStringLiteral("datatype"), QStringLiteral("all")}};
        AnalysisKind s;
        s.name = QStringLiteral("Statistics");
        s.description = QStringLiteral("The mean, its error, the spread and the range of data");
        s.fields = {field("FieldData", "data", "Data", QString()),
                    field("FieldBool", "weighted", "Weight by the errors", false)};
        s.outputs = [](const Document&, const QVariantMap&) {
            std::vector<AnalysisOutput> o;
            for (const char* n : {"n", "mean", "std", "sem", "median", "q1", "q3", "min", "max", "sum"})
                o.push_back(variable(QLatin1String(n)));
            return o;
        };
        s.run = statistics;
        out.push_back(std::make_shared<AnalysisKind>(std::move(s)));

        AnalysisKind f;
        f.name = QStringLiteral("Filter");
        f.description = QStringLiteral("The points of datasets where a condition is true");
        f.fields = {field("FieldData", "expr", "Condition", QString()),
                    field("FieldDatasetMulti", "datasets", "Datasets", QVariantList{}, any),
                    field("FieldBool", "invert", "The others instead", false),
                    field("FieldBool", "replaceblanks", "Blanks in place of what is left out",
                          false),
                    // (what the outputs are called that are not named as the
                    // inputs: these have got other names since)
                    field("FieldHidden", "names", "Names", QVariantMap{})};
        f.inputRenamed = [](const QVariantMap& was, QVariantMap& now, const QString& from,
                            const QString& to) {
            QVariantMap kept = was.value(QStringLiteral("names")).toMap();
            for (const auto& [input, output] : filterOutputs(was))
                if (datapath::canonical(input) == from) {
                    kept.remove(input);
                    if (output != datapath::leafOf(to))
                        kept[to] = output;
                }
            now[QStringLiteral("names")] = kept;
        };
        f.outputs = [](const Document& doc, const QVariantMap& settings) {
            std::vector<AnalysisOutput> o;
            for (const auto& [input, output] : filterOutputs(settings)) {
                const auto in = doc.dataset(input);
                o.push_back(dataset(output, in ? kindOfDataset(*in) : QStringLiteral("1d")));
            }
            return o;
        };
        f.run = filter;
        out.push_back(std::make_shared<AnalysisKind>(std::move(f)));

        AnalysisKind h;
        h.name = QStringLiteral("Histogram");
        h.description = QStringLiteral("How many values are in each bin");
        const auto items = [](const QStringList& i) {
            return QVariantMap{{QStringLiteral("items"), i}, {QStringLiteral("editable"), false}};
        };
        h.fields = {field("FieldData", "expr", "Data", QString()),
                    field("FieldInt", "bins", "Number of bins", 10,
                          {{QStringLiteral("minval"), 1}, {QStringLiteral("maxval"), 100000}}),
                    field("FieldFloatOrAuto", "min", "From", QStringLiteral("Auto")),
                    field("FieldFloatOrAuto", "max", "To", QStringLiteral("Auto")),
                    field("FieldBool", "log", "Logarithmic bins", false),
                    field("FieldTextMulti", "edges", "Edges instead of these", QVariantList{}),
                    field("FieldCombo", "method", "Gives", QStringLiteral("counts"),
                          items({QStringLiteral("counts"), QStringLiteral("density"),
                                 QStringLiteral("fractions")})),
                    field("FieldCombo", "cumulative", "Cumulative", QStringLiteral("none"),
                          items({QStringLiteral("none"), QStringLiteral("smalltolarge"),
                                 QStringLiteral("largetosmall")})),
                    field("FieldBool", "errors", "Poisson errors", false)};
        h.outputs = [](const Document&, const QVariantMap&) {
            return std::vector<AnalysisOutput>{dataset(QStringLiteral("bins")),
                                               dataset(QStringLiteral("values"))};
        };
        h.run = histogram;
        h.picture = AnalysisKind::Picture::Bars;
        out.push_back(std::make_shared<AnalysisKind>(std::move(h)));
        for (AnalysisKind& k : curveKinds())
            out.push_back(std::make_shared<AnalysisKind>(std::move(k)));
        return out;
    }();
    return kinds;
}

} // namespace

bool namesOutput(const ExpressionEvaluator::PluginField& field) {
    return field.type == QLatin1String("FieldDataset") && field.name.contains(QLatin1String("out"));
}

QVariantMap AnalysisKind::defaults() const {
    QVariantMap out;
    for (const Field& f : fields)
        out[f.name] = f.defaultValue;
    return plugin ? pluginSettings(*this, out) : out;
}

const Field* AnalysisKind::field(const QString& wanted) const {
    for (const Field& f : fields)
        if (f.name == wanted)
            return &f;
    return nullptr;
}

void registerAnalysisKind(AnalysisKind kind) {
    auto made = std::make_shared<AnalysisKind>(std::move(kind));
    for (auto& k : registry())
        if (k->name == made->name) {
            k = std::move(made);
            return;
        }
    registry().push_back(std::move(made));
}

const std::vector<std::shared_ptr<const AnalysisKind>>& analysisKinds() { return registry(); }

std::shared_ptr<const AnalysisKind> analysisKind(const QString& name) {
    for (const auto& k : registry())
        if (k->name == name)
            return k;
    return pluginKind(name);
}

QString analysisKindProblem(const QString& name) {
    QString why;
    pluginKind(name, &why);
    const QString text = QStringLiteral("There is no kind of operation '%1'").arg(name);
    return why.isEmpty()
               ? text
               : QStringLiteral("The kind of operation '%1' cannot be used: %2").arg(name, why);
}

double errorCorrelation(const Document& doc, const QString& a, const QString& b) {
    if (a == b)
        return 1;
    const Variable* va = doc.variable(a);
    const Variable* vb = doc.variable(b);
    if (!va || !vb || va->from.isEmpty() || va->from != vb->from)
        return 0;
    const auto result = doc.analysisResult(va->from);
    if (!result || !result->ok)
        return 0;
    QVariantList names, covariance;
    pySequence(result->extra.value(QStringLiteral("free")), &names);
    pySequence(result->extra.value(QStringLiteral("covariance")), &covariance);
    const qsizetype n = names.size();
    if (covariance.size() != n * n)
        return 0;
    const auto place = [&](const QString& key) {
        for (qsizetype i = 0; i < n; ++i)
            if (names[i].toString() == datapath::canonical(key).mid(va->from.size() + 1))
                return i;
        return qsizetype(-1);
    };
    const qsizetype i = place(a), j = place(b);
    if (i < 0 || j < 0)
        return 0;
    const double r = covariance[i * n + j].toDouble() /
                     std::sqrt(covariance[i * n + i].toDouble() * covariance[j * n + j].toDouble());
    return std::isfinite(r) ? std::clamp(r, -1., 1.) : 0;
}

QVariantMap completeSettings(const AnalysisKind& kind, const QVariantMap& settings) {
    QVariantMap out = kind.defaults();
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        if (!kind.field(it.key()))
            throw Error(QStringLiteral("Operation '%1' has no setting '%2'").arg(kind.name, it.key()));
        out[it.key()] = it.value();
    }
    return kind.plugin ? pluginSettings(kind, out) : out;
}

// --------------------------------------------------------------------------

int DatasetAnalysisOutput::dimensions() const {
    return m_kind == QLatin1String("2d") ? 2 : m_kind == QLatin1String("nd") ? -1 : 1;
}

QString DatasetAnalysisOutput::dataType() const {
    return m_kind == QLatin1String("text") || m_kind == QLatin1String("date")
               ? m_kind
               : QStringLiteral("numeric");
}

std::shared_ptr<const Dataset> DatasetAnalysisOutput::compute(const Document& doc,
                                                              QStringList& log) const {
    const auto result = doc.analysisResult(m_analysis);
    if (result) {
        const auto it = result->datasets.find(m_output);
        if (it != result->datasets.end() && (result->ok || it->second->size() > 0)) {
            if (!result->ok)
                log << result->log;
            return it->second;
        }
    }
    log << (!result ? QStringLiteral("there is no operation '%1'").arg(m_analysis)
            : result->ok ? QStringLiteral("operation '%1' did not give it").arg(m_analysis)
                         : result->problem());
    return emptyDatasetOfKind(m_kind);
}

std::unique_ptr<Operation> analysisResultOperation(const Document& doc, const QString& name,
                                                   const Document::AnalysisRun& run) {
    const Analysis* a = doc.analysis(name);
    if (!a)
        throw Error(QStringLiteral("There is no operation '%1'").arg(name));
    Analysis now = *a;
    now.results = run.result;
    now.inputs = run.inputs;
    return OperationPartsSet::one(name, now, QStringLiteral("calculate"));
}

QString madeBy(const Document& doc, const QString& name) {
    if (const Part* p = doc.part(name)) {
        if (const auto* v = std::get_if<Variable>(p))
            return v->from;
        if (const auto* f = std::get_if<Function>(p))
            return f->from;
        return {};
    }
    const auto ds = doc.dataset(name);
    const auto* out = dynamic_cast<const DatasetAnalysisOutput*>(ds.get());
    return out && doc.analysis(out->analysis()) ? out->analysis() : QString();
}

QStringList analysisOutputs(const Document& doc, const QString& name) {
    QStringList out;
    const QString key = datapath::canonical(name), folder = key + datapath::kSeparator;
    const auto within = [&](const auto& all) {
        for (auto it = all.lower_bound(folder); it != all.end() && it->first.startsWith(folder); ++it)
            if (madeBy(doc, it->first) == key)
                out << it->first;
    };
    within(doc.parts());
    within(doc.datasetsByName());
    out.sort();
    return out;
}

QString analysisSummary(const Document& doc, const QString& name) {
    const Analysis* a = doc.analysis(name);
    if (!a)
        throw Error(QStringLiteral("There is no operation '%1'").arg(name));
    const auto result = doc.analysisResult(name);
    if (!result->ok)
        throw Error(QStringLiteral("Operation '%1': %2").arg(name, result->problem()));
    const auto kind = analysisKind(a->kind);
    if (kind && kind->summary)
        return kind->summary(doc, datapath::canonical(name));
    QStringList lines;
    std::vector<AnalysisOutput> outputs;
    if (kind)
        outputs = kind->outputs(doc, a->settings);
    for (const AnalysisOutput& o : outputs)
        if (const auto v = o.what == What::Variable
                               ? doc.variableValue(datapath::joined(name, o.name))
                               : nullptr;
            v && v->ok)
            lines << QStringLiteral("%1 = %2").arg(o.name,
                                                   variableText(*v, o.kind, a->formats.value(o.name)));
    return lines.join(QStringLiteral("\\\\"));
}

// --------------------------------------------------------------------------

QString contentDigest(const QByteArray& bytes) {
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex().left(12));
}

namespace {

void add(QCryptographicHash& h, const Column& c) {
    const quint64 n = c.size();
    h.addData(QByteArrayView(reinterpret_cast<const char*>(&n), sizeof n));
    for (double v : c) {
        // (one kind of NaN and of 0: as a file gives them back)
        const double w = std::isnan(v) ? kNaN : v + 0.0;
        h.addData(QByteArrayView(reinterpret_cast<const char*>(&w), sizeof w));
    }
}

void add(QCryptographicHash& h, const std::optional<Column>& c) {
    h.addData(QByteArrayView(c ? "+" : "-", 1));
    if (c)
        add(h, *c);
}

} // namespace

QString contentDigest(const Dataset& ds) {
    QCryptographicHash h(QCryptographicHash::Sha1);
    if (const auto* d = dynamic_cast<const Dataset1D*>(&ds)) {
        add(h, d->data());
        add(h, d->serr());
        add(h, d->perr());
        add(h, d->nerr());
    } else if (const auto* t = dynamic_cast<const DatasetText*>(&ds)) {
        for (const QString& s : t->data()) {
            h.addData(s.toUtf8());
            h.addData(QByteArrayView("\0", 1));
        }
    } else if (const auto* date = dynamic_cast<const DatasetDateTime*>(&ds)) {
        add(h, date->data());
    } else if (const auto* d2 = dynamic_cast<const Dataset2D*>(&ds)) {
        for (const Column& row : d2->rows())
            add(h, row);
        for (const Dataset2D::Axis* axis : {&d2->xAxis(), &d2->yAxis()}) {
            add(h, axis->range ? std::optional<Column>(Column{axis->range->first, axis->range->second})
                               : std::nullopt);
            add(h, axis->edge);
            add(h, axis->cent);
        }
    } else {
        // (as it is written)
        h.addData(ds.saveText(QStringLiteral("d")).toUtf8());
    }
    return QString::fromLatin1(h.result().toHex().left(12));
}

QString settingsDigest(const Analysis& a) {
    return contentDigest((a.kind + QLatin1Char('\n') + pyRepr(a.settings)).toUtf8());
}

QString resultsSaveText(const AnalysisResult& result) {
    // (a number that is none has no text that is read again)
    const auto text = [](double v) {
        return std::isfinite(v) ? pyRepr(v) : QStringLiteral("None");
    };
    QStringList items;
    for (const auto& [name, v] : result.variables)
        items << pyReprString(name) + QStringLiteral(": ") +
                     (!v.text.isEmpty() ? pyReprString(v.text)
                                        : QStringLiteral("[%1, %2]").arg(text(v.number), text(v.error)));
    QString out = QStringLiteral("{'variables': {%1}").arg(items.join(QStringLiteral(", ")));
    if (!result.extra.isEmpty())
        out += QStringLiteral(", 'extra': ") + pyRepr(result.extra);
    return out + QLatin1Char('}');
}

std::shared_ptr<AnalysisResult> resultsFromMap(const QVariantMap& saved) {
    auto out = std::make_shared<AnalysisResult>();
    out->ok = true;
    const QVariantMap variables = saved.value(QStringLiteral("variables")).toMap();
    for (auto it = variables.begin(); it != variables.end(); ++it) {
        VariableValue v;
        v.ok = true;
        QVariantList items;
        if (pySequence(it.value(), &items)) {
            const auto part = [&](qsizetype i) {
                return i < items.size() && items[i].isValid() && !items[i].isNull()
                           ? items[i].toDouble()
                           : kNaN;
            };
            v.number = part(0);
            v.error = part(1);
        } else {
            v.text = it.value().toString();
        }
        out->variables[it.key()] = v;
    }
    out->extra = saved.value(QStringLiteral("extra")).toMap();
    return out;
}

} // namespace feusz
