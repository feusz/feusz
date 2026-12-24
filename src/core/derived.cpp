// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/derived.h"

#include "core/document.h"
#include "core/error.h"
#include "core/pyrepr.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace feusz {

namespace {

constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

bool isNumber(const QVariant& v) {
    switch (v.typeId()) {
    case QMetaType::Bool:
    case QMetaType::LongLong:
    case QMetaType::Int:
    case QMetaType::Double:
        return true;
    default:
        return false;
    }
}

// Python truth of a value
bool truthy(const QVariant& v) {
    if (!v.isValid() || v.isNull())
        return false;
    if (isNumber(v))
        return v.toDouble() != 0.0;
    if (v.typeId() == QMetaType::QString)
        return !v.toString().isEmpty();
    QVariantList items;
    if (pySequence(v, &items))
        return !items.isEmpty();
    return true;
}

// --------------------------------------------------------------------------
// Veusz DatasetHistoGenerator

struct Histogram {
    const HistogramParams& p;
    const Document& doc;
    QStringList& log;

    // getData(): the finite values of the input expression, or none
    std::optional<Column> data() const {
        const qsizetype logged = log.size();
        std::optional<Column> d = evaluateExpression1D(doc, p.expr, log);
        if (!d) {
            if (log.size() == logged)
                log << QStringLiteral("'%1' is not a numeric dataset").arg(p.expr);
            return std::nullopt;
        }
        d->erase(std::remove_if(d->begin(), d->end(), [](double v) { return !std::isfinite(v); }),
                 d->end());
        if (d->empty())
            return std::nullopt;
        return d;
    }

    bool logBins() const {
        QVariantList bp;
        return !p.binmanual.isValid() && pySequence(p.binparams, &bp) && bp.size() == 4 &&
               truthy(bp[3]);
    }

    // binLocations(): the N+1 bin edges
    Column edges(const Column& data) const {
        QVariantList items;
        if (p.binmanual.isValid() && !p.binmanual.isNull()) {
            if (!pySequence(p.binmanual, &items))
                throw Error(QStringLiteral("Manual bins must be a list of numbers"));
            Column out;
            for (const QVariant& v : items) {
                if (!isNumber(v))
                    throw Error(QStringLiteral("Manual bins must be a list of numbers"));
                if (std::isnan(v.toDouble()))
                    throw Error(QStringLiteral("An edge of the manual bins is not a number"));
                out.push_back(v.toDouble());
            }
            return out;
        }
        QVariantList bp{qlonglong(10), QStringLiteral("Auto"), QStringLiteral("Auto"), false};
        if (p.binparams.isValid() && !p.binparams.isNull() &&
            (!pySequence(p.binparams, &bp) || bp.size() != 4))
            throw Error(QStringLiteral("binparams must be (numbins, minval, maxval, islog)"));
        // (a file may ask for any number; the dialog allows 999999)
        constexpr qlonglong maxBins = 10000000;
        if (isNumber(bp[0]) && bp[0].toDouble() > double(maxBins))
            throw Error(QStringLiteral("The number of bins must be at most %1").arg(maxBins));
        if (!isNumber(bp[0]) || !(bp[0].toDouble() >= 1))
            throw Error(QStringLiteral("The number of bins must be a positive integer"));
        const qlonglong numbins = bp[0].toLongLong();
        auto limit = [&](const QVariant& v, bool isMax) {
            if (isNumber(v))
                return v.toDouble();
            if (v.toString() == QLatin1String("Auto"))
                return isMax ? *std::max_element(data.begin(), data.end())
                             : *std::min_element(data.begin(), data.end());
            throw Error(QStringLiteral("Bin limits must be numbers or 'Auto'"));
        };
        double minval = limit(bp[1], false);
        double maxval = limit(bp[2], true);
        Column out;
        if (!truthy(bp[3])) {
            const double delta = (maxval - minval) / double(numbins);
            for (qlonglong i = 0; i <= numbins; ++i)
                out.push_back(double(i) * delta + minval);
        } else {
            if (minval <= 0)
                minval = 1e-99;
            if (maxval <= 0)
                maxval = 1e99;
            const double lmin = std::log(minval), lmax = std::log(maxval);
            const double delta = (lmax - lmin) / double(numbins);
            for (qlonglong i = 0; i <= numbins; ++i)
                out.push_back(std::exp(double(i) * delta + lmin));
        }
        // (as numpy.linspace: the ends exactly, or rounding can leave the
        // largest value outside the last bin, which drops it)
        out.front() = minval;
        out.back() = maxval;
        return out;
    }

    // numpy.histogram(): bin i holds edges[i] <= v < edges[i+1], the last
    // bin also its right edge
    static Column counts(const Column& data, const Column& edges) {
        if (edges.size() < 2)
            throw Error(QStringLiteral("At least two bin edges are needed"));
        for (size_t i = 1; i < edges.size(); ++i)
            if (edges[i] < edges[i - 1])
                throw Error(QStringLiteral("bins must increase monotonically"));
        const size_t n = edges.size() - 1;
        Column hist(n, 0.0);
        for (double v : data) {
            if (v < edges.front() || v > edges.back())
                continue;
            size_t i = size_t(std::upper_bound(edges.begin(), edges.end(), v) - edges.begin());
            i = i == 0 ? 0 : i - 1;
            hist[std::min(i, n - 1)] += 1.0;
        }
        return hist;
    }

    void accumulate(Column& hist) const {
        if (p.cumulative == QLatin1String("smalltolarge")) {
            for (size_t i = 1; i < hist.size(); ++i)
                hist[i] += hist[i - 1];
        } else if (p.cumulative == QLatin1String("largetosmall")) {
            for (size_t i = hist.size(); i-- > 1;)
                hist[i - 1] += hist[i];
        }
    }
};

std::shared_ptr<const Dataset> emptyDataset() {
    return Dataset1D::raw({}, std::nullopt, std::nullopt, std::nullopt);
}

} // namespace

Column histogramBinLocations(const Document& doc, const HistogramParams& params,
                             QStringList& log) {
    // Veusz binLocations(): data are needed for "Auto" limits only
    const Histogram h{params, doc, log};
    QVariantList bp;
    const bool manual = params.binmanual.isValid() && !params.binmanual.isNull();
    const bool needData = !manual && (!pySequence(params.binparams, &bp) || bp.size() != 4 ||
                                      !isNumber(bp[1]) || !isNumber(bp[2]));
    std::optional<Column> data;
    if (needData) {
        data = h.data();
        if (!data)
            return {};
    }
    return h.edges(data ? *data : Column());
}

// Veusz DatasetHistoGenerator.getBinLocations()
std::shared_ptr<const Dataset> DatasetHistoBins::compute(const Document& doc,
                                                         QStringList& log) const {
    Histogram h{*m_params, doc, log};
    try {
        const std::optional<Column> data = h.data();
        if (!data)
            return emptyDataset();
        const Column edges = h.edges(*data);
        if (edges.size() < 2)
            return emptyDataset();
        const size_t n = edges.size() - 1;
        Column centre(n), nerr(n), perr(n);
        for (size_t i = 0; i < n; ++i) {
            centre[i] = h.logBins()
                            ? std::exp(0.5 * (std::log(edges[i]) + std::log(edges[i + 1])))
                            : 0.5 * (edges[i] + edges[i + 1]);
            nerr[i] = edges[i] - centre[i];
            perr[i] = edges[i + 1] - centre[i];
        }
        return Dataset1D::raw(std::move(centre), std::nullopt, std::move(nerr), std::move(perr));
    } catch (const Error& e) {
        log << e.message();
        return emptyDataset();
    }
}

// Veusz DatasetHistoGenerator.getBinVals() and getErrors()
std::shared_ptr<const Dataset> DatasetHistoValues::compute(const Document& doc,
                                                           QStringList& log) const {
    const HistogramParams& p = *m_params;
    Histogram h{p, doc, log};
    try {
        const std::optional<Column> data = h.data();
        if (!data)
            return emptyDataset();
        const Column edges = h.edges(*data);
        const Column counts = Histogram::counts(*data, edges);
        const size_t n = counts.size();

        Column hist = counts;
        double total = 0; // (the values in the bins)
        for (double c : counts)
            total += c;
        // (D23) a cumulative density is its integral, which ends at 1; Veusz
        // adds the densities without the widths of the bins
        const bool integral = p.cumulative == QLatin1String("smalltolarge") ||
                              p.cumulative == QLatin1String("largetosmall");
        const auto width = [&](size_t i) { return integral ? 1.0 : edges[i + 1] - edges[i]; };
        if (p.method == QLatin1String("density")) {
            // numpy: counts / bin width / total
            for (size_t i = 0; i < n; ++i)
                hist[i] = counts[i] / width(i) / total;
        } else if (p.method == QLatin1String("fractions")) {
            for (double& v : hist)
                v *= 1.0 / double(data->size());
        }
        h.accumulate(hist);
        if (!p.errors)
            return Dataset1D::raw(std::move(hist), std::nullopt, std::nullopt, std::nullopt);

        // Gehrels' approximations to Poisson errors on the counts, scaled
        // as the counts are. (D23: for densities Veusz divides by the number
        // of bins instead of values.) Without values both are NaN.
        Column c = counts;
        h.accumulate(c);
        Column nerr(n), perr(n);
        for (size_t i = 0; i < n; ++i) {
            double ratio = 1.0;
            if (p.method == QLatin1String("density"))
                ratio = total > 0 ? 1.0 / (total * width(i)) : qQNaN();
            else if (p.method == QLatin1String("fractions"))
                ratio = 1.0 / double(data->size());
            perr[i] = (1.0 + std::sqrt(c[i] + 0.75)) * ratio;
            nerr[i] = -(c[i] > 0 ? std::sqrt(c[i] - 0.25) : 0.0) * ratio;
        }
        return Dataset1D::raw(std::move(hist), std::nullopt, std::move(nerr), std::move(perr));
    } catch (const Error& e) {
        log << e.message();
        return emptyDataset();
    }
}

// Veusz DatasetHistoGenerator.saveToFile()
QString DatasetHistoValues::saveTextIn(const Document& doc, const QString& name) const {
    QString bins;
    for (const auto& [other, entry] : doc.datasets()) {
        const auto* b = dynamic_cast<const DatasetHistoBins*>(entry.dataset.get());
        if (b && b->params() == m_params)
            bins = other;
    }
    const HistogramParams& p = *m_params;
    return QStringLiteral("CreateHistogram(%1, %2, %3, binparams=%4, binmanual=%5, method=%6, "
                          "cumulative=%7, errors=%8)\n")
        .arg(pyReprString(p.expr), pyReprString(bins), pyReprString(name),
             pyRepr(p.binparams.isValid()
                        ? p.binparams
                        : QVariant::fromValue(PyTuple{{qlonglong(10), QStringLiteral("Auto"),
                                                       QStringLiteral("Auto"), false}})),
             pyRepr(p.binmanual), pyReprString(p.method), pyReprString(p.cumulative),
             p.errors ? QStringLiteral("True") : QStringLiteral("False"));
}

// --------------------------------------------------------------------------
// Veusz DatasetFilterGenerator.evaluateFilter() for one dataset

std::shared_ptr<const Dataset> DatasetFiltered::compute(const Document& doc,
                                                        QStringList& log) const {
    const FilterParams& p = *m_params;
    const std::optional<Column> values = evaluateExpression1D(doc, p.expr, log);
    if (!values) {
        log << QStringLiteral("Invalid filter expression: '%1'").arg(p.expr);
        return emptyDataset();
    }
    std::vector<bool> keep;
    for (double v : *values)
        keep.push_back((v != 0.0) != p.invert); // NaN is true, as in numpy

    const auto ds = doc.scopedEvaluated(m_input);
    if (!ds) {
        log << QStringLiteral("Dataset '%1' is not defined").arg(m_input);
        return emptyDataset();
    }
    if (ds->dimensions() != 1) {
        log << QStringLiteral("Filtered dataset '%1' has more than 1 dimension").arg(m_input);
        return emptyDataset();
    }

    auto filter = [&](const Column& c, size_t minlen) {
        Column out;
        for (size_t i = 0; i < minlen; ++i) {
            if (keep[i])
                out.push_back(c[i]);
            else if (p.replaceblanks)
                out.push_back(kNan);
        }
        return out;
    };
    if (const auto* d = dynamic_cast<const Dataset1D*>(ds.get())) {
        const size_t minlen = std::min(d->data().size(), keep.size());
        auto part = [&](const std::optional<Column>& c) -> std::optional<Column> {
            if (!c)
                return std::nullopt;
            // Veusz chops each part to the length of the filter
            return filter(*c, std::min(minlen, c->size()));
        };
        return Dataset1D::raw(filter(d->data(), minlen), part(d->serr()), part(d->nerr()),
                              part(d->perr()));
    }
    if (const auto* d = dynamic_cast<const DatasetDateTime*>(ds.get()))
        return std::make_shared<DatasetDateTime>(
            filter(d->data(), std::min(d->data().size(), keep.size())));
    if (const auto* d = dynamic_cast<const DatasetText*>(ds.get())) {
        QStringList out;
        const size_t minlen = std::min(size_t(d->data().size()), keep.size());
        for (size_t i = 0; i < minlen; ++i) {
            if (keep[i])
                out << d->data()[qsizetype(i)];
            else if (p.replaceblanks)
                out << QString();
        }
        return std::make_shared<DatasetText>(std::move(out));
    }
    log << QStringLiteral("Could not filter dataset '%1'").arg(m_input);
    return emptyDataset();
}

// Veusz DatasetFiltered.saveToFile(): the first dataset (by name) of a
// filter saves the filter, with the inputs of the outputs still there
QString DatasetFiltered::saveTextIn(const Document& doc, const QString& name) const {
    QVariantList inputs;
    bool first = true;
    for (const auto& [other, entry] : doc.datasets()) {
        const auto* f = dynamic_cast<const DatasetFiltered*>(entry.dataset.get());
        if (!f || f->params() != m_params)
            continue;
        if (inputs.isEmpty() && other != name)
            first = false;
        inputs << f->input();
    }
    if (!first)
        return {};
    const FilterParams& p = *m_params;
    QStringList args{pyReprString(p.expr), pyRepr(inputs)};
    if (!p.prefix.isEmpty())
        args << QStringLiteral("prefix=") + pyReprString(p.prefix);
    if (!p.suffix.isEmpty())
        args << QStringLiteral("suffix=") + pyReprString(p.suffix);
    if (p.invert)
        args << QStringLiteral("invert=True");
    if (p.replaceblanks)
        args << QStringLiteral("replaceblanks=True");
    return QStringLiteral("FilterDatasets(%1)\n").arg(args.join(QStringLiteral(", ")));
}

// --------------------------------------------------------------------------
// Dataset plugins

QString DatasetPluginOutput::veuszClass() const {
    const QString& k = kind();
    return k == QLatin1String("2d")     ? QStringLiteral("Dataset2DPlugin")
           : k == QLatin1String("nd")   ? QStringLiteral("DatasetNDPlugin")
           : k == QLatin1String("text") ? QStringLiteral("DatasetTextPlugin")
           : k == QLatin1String("date") ? QStringLiteral("DatasetDateTimePlugin")
                                        : QStringLiteral("Dataset1DPlugin");
}

int DatasetPluginOutput::dimensions() const {
    const QString& k = kind();
    return k == QLatin1String("2d") ? 2 : k == QLatin1String("nd") ? -1 : 1;
}

QString DatasetPluginOutput::dataType() const {
    const QString& k = kind();
    return k == QLatin1String("text")   ? QStringLiteral("text")
           : k == QLatin1String("date") ? QStringLiteral("date")
                                        : QStringLiteral("numeric");
}

namespace {

std::shared_ptr<const Dataset> emptyOfKind(const QString& kind) {
    if (kind == QLatin1String("2d"))
        return std::make_shared<Dataset2D>(std::vector<Column>{}, Dataset2D::Range{0.0, 1.0},
                                           Dataset2D::Range{0.0, 1.0}, std::nullopt,
                                           std::nullopt, std::nullopt, std::nullopt);
    if (kind == QLatin1String("nd"))
        return std::make_shared<DatasetND>(std::vector<qsizetype>{0}, Column{});
    if (kind == QLatin1String("text"))
        return std::make_shared<DatasetText>(QStringList{});
    if (kind == QLatin1String("date"))
        return std::make_shared<DatasetDateTime>(Column{});
    return emptyDataset();
}

} // namespace

// Veusz DatasetPluginManager.update(): the plugin runs once for all its
// outputs after each change of the document
std::shared_ptr<const Dataset> DatasetPluginOutput::compute(const Document& doc,
                                                            QStringList& log) const {
    const PluginCall& c = *m_call;
    std::shared_ptr<const PluginValues> result = doc.pluginValues(m_call);
    if (!result) {
        auto made = std::make_shared<PluginValues>();
        made->values.assign(size_t(c.kinds.size()), nullptr);
        ExpressionEvaluator* evaluator = expressionEvaluator();
        if (!evaluator) {
            made->log << QStringLiteral("Dataset plugin '%1' not run: this build of Feusz has no Python")
                             .arg(c.plugin);
        } else {
            try {
                ExpressionEvaluator::PluginResult r =
                    evaluator->datasetPlugin(doc, c.plugin, c.fields, true, made->log);
                for (size_t i = 0; i < r.outputs.size() && i < made->values.size(); ++i)
                    if (r.outputs[i].kind == c.kinds[qsizetype(i)])
                        made->values[i] = std::move(r.outputs[i].values);
            } catch (const Error& e) {
                made->log << e.message();
            }
        }
        result = std::move(made);
        doc.keepPluginValues(m_call, result);
    }
    log << result->log;
    const auto& v = result->values[size_t(m_index)];
    return v ? v : emptyOfKind(kind());
}

// Veusz _DatasetPlugin.saveDataRelationToText() and
// DatasetPluginManager.saveToFile()
QString DatasetPluginOutput::saveTextIn(const Document& doc, const QString& name) const {
    const PluginCall& c = *m_call;
    auto currentName = [&](const Dataset* ds) -> std::optional<QString> {
        if (!ds) // (it is gone)
            return std::nullopt;
        for (const auto& [other, entry] : doc.datasets())
            if (entry.dataset.get() == ds)
                return other;
        return std::nullopt;
    };
    for (const auto& output : c.outputs) {
        const auto ds = output.lock();
        if (!currentName(ds.get()))
            continue;
        if (ds.get() != this)
            return {};
        break;
    }
    Q_UNUSED(name);
    QVariantMap renamed;
    for (size_t i = 0; i < c.outputs.size(); ++i) {
        const std::optional<QString> now = currentName(c.outputs[i].lock().get());
        if (now != c.names[qsizetype(i)])
            renamed[c.names[qsizetype(i)]] = now ? QVariant(*now) : QVariant();
    }
    QStringList args{pyReprString(c.plugin), pyRepr(c.fields)};
    if (!renamed.isEmpty())
        args << QStringLiteral("datasetnames=") + pyRepr(renamed);
    return QStringLiteral("DatasetPlugin(%1)\n").arg(args.join(QStringLiteral(", ")));
}

} // namespace feusz
