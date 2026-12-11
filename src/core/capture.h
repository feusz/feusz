// SPDX-License-Identifier: GPL-3.0-or-later
// Data capture (Veusz dataimport/capture.py CaptureStream and
// OperationDataCaptureSet): lines of text in Veusz' standard format
// received while capturing, read with a descriptor into datasets.
#pragma once

#include "core/dataset.h"

#include <QString>

#include <map>
#include <memory>
#include <optional>

namespace feusz {

class DataCapture {
public:
    // `descriptor` as for ImportString (Veusz SimpleRead)
    explicit DataCapture(QString descriptor);

    // Veusz CaptureStream.readLine(): text received, read up to its last
    // complete line; no more lines are taken once `maxLines` have been
    // (Veusz "Maximum number of lines read")
    void addData(const QString& data);
    void setMaxLines(std::optional<qsizetype> maxLines) { m_maxLines = maxLines; }
    bool maxLinesRead() const { return m_maxLines && m_lines >= *m_maxLines; }
    qsizetype linesRead() const { return m_lines; }
    // Veusz SimpleRead.tail: only the last `tail` values of each dataset
    // are kept by datasets()
    void setTail(std::optional<qsizetype> tail) { m_tail = tail; }

    // Veusz OperationDataCaptureSet.do(): the datasets read so far
    std::map<QString, std::shared_ptr<const Dataset>> datasets() const;
    // Veusz SimpleRead.getDatasetCounts(): the number of values of each
    // (all of them, before `tail`)
    std::map<QString, qsizetype> counts() const;

private:
    QString m_descriptor;
    QString m_text;    // the complete lines taken
    QString m_partial; // after the last of them
    qsizetype m_lines = 0;
    std::optional<qsizetype> m_maxLines, m_tail;
};

// The last `n` values of a 1D dataset (numeric with its errors, text or
// dates); others are returned as they are
std::shared_ptr<const Dataset> lastValues(const std::shared_ptr<const Dataset>& ds, qsizetype n);

} // namespace feusz
