// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

#include <atomic>
#include <functional>

class QWidget;

namespace feusz::app {

// (Feusz, review 9eb892f #12) Runs `work` on a worker thread while the
// window stays responsive, showing `label` with a progress bar of `total`
// steps and Cancel after a short while. `work` gets the cancel flag (set
// by Cancel; also stops rendering and evaluation on its thread, see
// CancelScope) and the steps done so far, to update. It must not touch
// the GUI or the document shown: use a snapshot (Document::snapshot()).
// Returns false if it was cancelled.
bool runInBackground(QWidget* parent, const QString& label, int total,
                     const std::function<void(const std::atomic<bool>& cancel,
                                              std::atomic<int>& done)>& work);

} // namespace feusz::app
