// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/capture.h"

#include "core/simpleread.h"

#include <QStringList>

namespace feusz {

DataCapture::DataCapture(QString descriptor) : m_descriptor(std::move(descriptor).trimmed()) {}

void DataCapture::addData(const QString& data) {
    m_partial += data;
    qsizetype start = 0;
    while (!maxLinesRead()) {
        const qsizetype end = m_partial.indexOf(QLatin1Char('\n'), start);
        if (end < 0)
            break;
        // (Python's universal newlines, as Veusz reads files and commands)
        const bool crlf = end > start && m_partial[end - 1] == QLatin1Char('\r');
        m_text += QStringView(m_partial).mid(start, end - start - (crlf ? 1 : 0));
        m_text += QLatin1Char('\n');
        start = end + 1;
        ++m_lines;
    }
    m_partial.remove(0, start);
}

std::map<QString, std::shared_ptr<const Dataset>> DataCapture::datasets() const {
    auto out = simpleRead(m_descriptor, m_text).datasets;
    if (m_tail)
        for (auto& [name, ds] : out)
            ds = lastValues(ds, *m_tail);
    return out;
}

std::map<QString, qsizetype> DataCapture::counts() const {
    std::map<QString, qsizetype> out;
    for (const auto& [name, ds] : simpleRead(m_descriptor, m_text).datasets)
        out[name] = ds->size();
    return out;
}

std::shared_ptr<const Dataset> lastValues(const std::shared_ptr<const Dataset>& ds, qsizetype n) {
    if (!ds || n < 0 || ds->size() <= n)
        return ds;
    const size_t from = size_t(ds->size() - n);
    auto tail = [&](const Column& c) { return Column(c.begin() + ptrdiff_t(from), c.end()); };
    auto tailOpt = [&](const std::optional<Column>& c) -> std::optional<Column> {
        if (!c)
            return std::nullopt;
        return tail(*c);
    };
    if (const auto* d = dynamic_cast<const Dataset1D*>(ds.get()))
        return std::make_shared<Dataset1D>(tail(d->data()), tailOpt(d->serr()), tailOpt(d->nerr()),
                                           tailOpt(d->perr()));
    if (const auto* t = dynamic_cast<const DatasetText*>(ds.get()))
        return std::make_shared<DatasetText>(t->data().mid(qsizetype(from)));
    if (const auto* d = dynamic_cast<const DatasetDateTime*>(ds.get()))
        return std::make_shared<DatasetDateTime>(tail(d->data()));
    return ds;
}

} // namespace feusz
