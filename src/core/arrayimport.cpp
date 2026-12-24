// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/arrayimport.h"

#include "core/datapath.h"
#include "core/dates.h"
#include "core/error.h"
#include "core/linkedfile.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>

namespace feusz {

namespace {

struct SliceError {};

// Python slice.indices(): the indices selected in 0..n-1
std::vector<qsizetype> sliceIndices(const QVariantList& s, qsizetype n) {
    auto opt = [&](int i) -> std::optional<qsizetype> {
        if (i >= s.size() || !s[i].isValid())
            return std::nullopt;
        return qsizetype(s[i].toLongLong());
    };
    // (a step longer than the array takes one value: such a one, so that
    // adding it does not overflow)
    const qsizetype step = std::clamp(opt(2).value_or(1), -n - 1, n + 1);
    if (step == 0)
        throw SliceError{};
    const qsizetype lower = step > 0 ? 0 : -1, upper = step > 0 ? n : n - 1;
    auto bound = [&](std::optional<qsizetype> v, qsizetype def) {
        if (!v)
            return def;
        // (n >= 0, so that v + n does not overflow)
        return *v < 0 ? std::max(*v + n, lower) : std::min(*v, upper);
    };
    const qsizetype start = bound(opt(0), step > 0 ? lower : upper);
    const qsizetype stop = bound(opt(1), step > 0 ? upper : lower);
    std::vector<qsizetype> out;
    for (qsizetype i = start; step > 0 ? i < stop : i > stop; i += step)
        out.push_back(i);
    return out;
}

std::optional<Dataset2D::Range> range(const QVariant& v) {
    QVariantList items;
    if (!pySequence(v, &items) || items.size() != 2)
        return std::nullopt;
    return Dataset2D::Range(items[0].toDouble(), items[1].toDouble());
}

std::optional<Column> column(const QVariant& v) {
    QVariantList items;
    if (!pySequence(v, &items))
        return std::nullopt;
    Column c;
    for (const QVariant& i : items)
        c.push_back(i.toDouble());
    return c;
}

// Veusz floatUnixToVeusz(): seconds since 1970 as seconds since 2009
constexpr double kUnixToVeusz = -1230768000.0;

} // namespace

ImportArray applySlices(const ImportArray& a, const QVariant& slices) {
    QVariantList parts;
    if (!pySequence(slices, &parts))
        return a;
    try {
        if (size_t(parts.size()) > a.ndim())
            throw SliceError{}; // too many indices
        std::vector<std::vector<qsizetype>> index(a.ndim());
        std::vector<qsizetype> shape;
        for (size_t d = 0; d < a.ndim(); ++d) {
            QVariantList s;
            if (qsizetype(d) >= parts.size()) {
                index[d].resize(size_t(a.shape[d]));
                std::iota(index[d].begin(), index[d].end(), qsizetype(0));
                shape.push_back(a.shape[d]);
            } else if (pySequence(parts[qsizetype(d)], &s)) {
                index[d] = sliceIndices(s, a.shape[d]);
                shape.push_back(qsizetype(index[d].size()));
            } else {
                qsizetype i = qsizetype(parts[qsizetype(d)].toLongLong());
                if (i < 0)
                    i += a.shape[d];
                if (i < 0 || i >= a.shape[d])
                    throw SliceError{};
                index[d] = {i}; // the dimension goes
            }
        }
        ImportArray out;
        out.shape = shape;
        if (a.texts)
            out.texts = QStringList();
        std::vector<qsizetype> strides(a.ndim(), 1);
        for (size_t d = a.ndim(); d-- > 1;)
            strides[d - 1] = strides[d] * a.shape[d];
        std::function<void(size_t, qsizetype)> gather = [&](size_t d, qsizetype flat) {
            if (d == a.ndim()) {
                if (a.texts)
                    *out.texts << (*a.texts)[flat];
                else
                    out.values.push_back(a.values[size_t(flat)]);
                return;
            }
            for (qsizetype i : index[d])
                gather(d + 1, flat + i * strides[d]);
        };
        gather(0, 0);
        return out;
    } catch (const SliceError&) {
        ImportArray empty;
        empty.shape = {0};
        return empty;
    }
}

std::optional<QVariant> textToSlice(const QString& text, size_t ndim) {
    if (text.trimmed().isEmpty())
        return QVariant();
    const QStringList parts = text.split(QLatin1Char(','));
    if (size_t(parts.size()) != ndim)
        return std::nullopt;
    QVariantList out;
    bool allEmpty = true;
    for (const QString& part : parts) {
        const QStringList bits = part.trimmed().split(QLatin1Char(':'));
        if (bits.size() == 1) {
            bool ok = false;
            const qlonglong i = bits[0].trimmed().toLongLong(&ok);
            if (!ok)
                return std::nullopt;
            out << i;
            allEmpty = false;
        } else if (bits.size() > 3) {
            return std::nullopt;
        } else {
            QVariantList s;
            for (const QString& b : bits) {
                if (b.trimmed().isEmpty()) {
                    s << QVariant();
                    continue;
                }
                bool ok = false;
                const qlonglong i = b.trimmed().toLongLong(&ok);
                if (!ok)
                    return std::nullopt;
                s << i;
                allEmpty = false;
            }
            if (s.size() == 2)
                s << QVariant();
            out << QVariant::fromValue(PyTuple{s});
        }
    }
    if (allEmpty)
        return QVariant();
    return QVariant::fromValue(PyTuple{out});
}

QVariant literalOrText(const QString& text) {
    try {
        const auto st = parseCommandScript(QStringLiteral("f(%1)\n").arg(text));
        if (st.size() == 1 && st[0].isLiteralCall && st[0].args.size() == 1 &&
            st[0].args[0].keyword.isEmpty())
            return st[0].args[0].value;
    } catch (const ScriptSyntaxError&) {
    } catch (const Error&) {
    }
    return text;
}

ArrayImport::DataRead* ArrayImport::find(const QString& name) {
    for (auto& [n, dr] : m_read)
        if (n == name)
            return &dr;
    return nullptr;
}

void ArrayImport::add(ImportArray data, const QVariantMap& options, const QString& dsname,
                      std::optional<double> fillValue) {
    QString name;
    if (m_params.namemap.contains(dsname))
        name = m_params.namemap.value(dsname).toString();
    else if (options.contains(QStringLiteral("name")))
        name = options.value(QStringLiteral("name")).toString();
    else
        name = m_params.groupFolders ? datapath::canonical(dsname)
                                     : dsname.section(QLatin1Char('/'), -1).trimmed();
    if (find(name))
        name = dsname.trimmed();

    std::optional<QVariant> slice;
    if (options.contains(QStringLiteral("slice"))) {
        const auto s =
            textToSlice(options.value(QStringLiteral("slice")).toString(), data.ndim());
        if (s)
            slice = *s;
    }
    if (m_params.slices.contains(dsname))
        slice = m_params.slices.value(dsname);
    if (slice && slice->isValid())
        data = applySlices(data, *slice);

    // Veusz convertDatasetToObject()
    if (data.texts ? data.ndim() != 1 : data.ndim() == 0)
        return; // (ConvertError)
    if (fillValue && !data.texts)
        for (double& v : data.values)
            if (v == *fillValue)
                v = std::numeric_limits<double>::quiet_NaN();
    if (DataRead* existing = find(name))
        *existing = DataRead{dsname, std::move(data), options};
    else
        m_read.emplace_back(name, DataRead{dsname, std::move(data), options});
}

void ArrayImport::collectErrorBarDatasets() {
    const auto names = m_read;
    for (const auto& [name, dr] : names) {
        if (dr.data.texts || dr.data.ndim() != 1)
            continue;
        for (const char* err : {"+", "-", "+-"}) {
            const QString suffix = QStringLiteral(" (%1)").arg(QLatin1String(err));
            if (!name.endsWith(suffix))
                continue;
            const QString ref = name.chopped(suffix.size()).trimmed();
            if (find(ref)) {
                m_errors[ref][QLatin1String(err)] = dr.data.values;
                std::erase_if(m_read, [&](const auto& e) { return e.first == name; });
                break;
            }
        }
    }
}

ImportedDatasets ArrayImport::finish() {
    collectErrorBarDatasets();
    ImportedDatasets out;
    for (const auto& [name, dr] : m_read) {
        auto ds = dr.data.texts ? textDataToDataset(dr) : numericDataToDataset(name, dr);
        if (ds)
            out[name] = std::move(ds);
    }
    return out;
}

// HDF5: the convert_datetime of the dataset, given or as an attribute
std::optional<QString> ArrayImport::dateMode(const DataRead& dr) const {
    if (!m_params.dateTimes)
        return std::nullopt;
    if (m_params.convertDatetime.contains(dr.origname))
        return m_params.convertDatetime.value(dr.origname).toString();
    if (dr.options.contains(QStringLiteral("convert_datetime")))
        return dr.options.value(QStringLiteral("convert_datetime")).toString();
    return std::nullopt;
}

std::shared_ptr<const Dataset> ArrayImport::numericDataToDataset(const QString& name,
                                                                 const DataRead& dr) {
    const ImportArray& a = dr.data;
    if (a.ndim() == 1) {
        if (const auto mode = dateMode(dr)) {
            Column data = a.values;
            if (*mode == QLatin1String("unix"))
                for (double& v : data)
                    v += kUnixToVeusz;
            return std::make_shared<DatasetDateTime>(std::move(data));
        }
        const auto errs = m_errors[name];
        auto part = [&](const char* k) -> std::optional<Column> {
            auto it = errs.find(QLatin1String(k));
            if (it == errs.end())
                return std::nullopt;
            return it->second;
        };
        Column data = a.values;
        std::optional<Column> serr = part("+-"), nerr = part("-"), perr = part("+");
        size_t minlen = data.size();
        for (const auto* e : {&serr, &nerr, &perr})
            if (*e)
                minlen = std::min(minlen, (*e)->size());
        data.resize(minlen);
        for (auto* e : {&serr, &nerr, &perr})
            if (*e)
                (*e)->resize(minlen);
        return std::make_shared<Dataset1D>(std::move(data), serr, nerr, perr);
    }
    if (a.ndim() == 2) {
        const qsizetype rows = a.shape[0], cols = a.shape[1];
        const bool asOned = m_params.twodAsOned.contains(dr.origname) ||
                            pyTruth(dr.options.value(QStringLiteral("twod_as_oned")));
        auto col = [&](qsizetype c) {
            Column out(static_cast<size_t>(rows));
            for (qsizetype r = 0; r < rows; ++r)
                out[size_t(r)] = a.values[size_t(r * cols + c)];
            return out;
        };
        if (asOned && cols == 2)
            return std::make_shared<Dataset1D>(col(0), col(1));
        if (asOned && cols == 3)
            return std::make_shared<Dataset1D>(col(0), std::nullopt, col(2), col(1));
        std::optional<Dataset2D::Range> xr, yr;
        auto fourRange = [&](const QVariant& v) {
            QVariantList r;
            if (!pySequence(v, &r) || r.size() != 4)
                return;
            xr = Dataset2D::Range(r[0].toDouble(), r[2].toDouble());
            yr = Dataset2D::Range(r[1].toDouble(), r[3].toDouble());
        };
        const QVariantMap& o = dr.options;
        if (o.contains(QStringLiteral("range")))
            fourRange(o.value(QStringLiteral("range")));
        if (o.contains(QStringLiteral("xrange")))
            xr = range(o.value(QStringLiteral("xrange")));
        if (o.contains(QStringLiteral("yrange")))
            yr = range(o.value(QStringLiteral("yrange")));
        if (m_params.twodranges.contains(dr.origname))
            fourRange(m_params.twodranges.value(dr.origname));
        std::vector<Column> out;
        for (qsizetype r = 0; r < rows; ++r)
            out.emplace_back(a.values.begin() + r * cols, a.values.begin() + (r + 1) * cols);
        return std::make_shared<Dataset2D>(
            std::move(out), xr, yr, column(o.value(QStringLiteral("xedge"))),
            column(o.value(QStringLiteral("yedge"))), column(o.value(QStringLiteral("xcent"))),
            column(o.value(QStringLiteral("ycent"))));
    }
    return std::make_shared<DatasetND>(a.shape, a.values);
}

// Veusz OperationDataImportHDF5.textDataToDataset() (FITS: text only)
std::shared_ptr<const Dataset> ArrayImport::textDataToDataset(const DataRead& dr) const {
    const auto mode = dateMode(dr);
    if (!mode)
        return std::make_shared<DatasetText>(*dr.data.texts);
    QString fmt = *mode;
    if (fmt.trimmed() == QLatin1String("iso"))
        fmt = QStringLiteral("YYYY-MM-DD|T|hh:mm:ss");
    const QRegularExpression re = dateFormatToRegex(fmt);
    if (!re.isValid())
        throw Error(QStringLiteral("Could not interpret date-time syntax '%1'").arg(fmt));
    Column out;
    for (const QString& t : *dr.data.texts)
        out.push_back(
            dateFromFormatMatch(re.match(t)).value_or(std::numeric_limits<double>::quiet_NaN()));
    return std::make_shared<DatasetDateTime>(std::move(out));
}

} // namespace feusz
