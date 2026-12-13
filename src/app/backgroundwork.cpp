// SPDX-License-Identifier: GPL-3.0-or-later
#include "backgroundwork.h"

#include "core/expression.h"

#include <QEventLoop>
#include <QProgressDialog>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace feusz::app {

bool runInBackground(QWidget* parent, const QString& label, int total,
                     const std::function<void(const std::atomic<bool>& cancel,
                                              std::atomic<int>& done)>& work) {
    std::atomic<bool> cancel{false};
    std::atomic<int> done{0};
    QThread* worker = QThread::create([&] {
        const CancelScope scope(&cancel);
        work(cancel, done);
    });
    {
        QProgressDialog progress(label, QProgressDialog::tr("Cancel"), 0, std::max(total, 1),
                                 parent);
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(500);
        QObject::connect(&progress, &QProgressDialog::canceled, [&] { cancel = true; });
        QEventLoop loop;
        QObject::connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
        QTimer tick;
        QObject::connect(&tick, &QTimer::timeout, [&] {
            if (!cancel)
                progress.setValue(std::min(int(done), std::max(total, 1)));
        });
        tick.start(100);
        worker->start();
        if (!worker->isFinished())
            loop.exec();
        worker->wait();
    }
    delete worker;
    return !cancel;
}

} // namespace feusz::app
