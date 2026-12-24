// SPDX-License-Identifier: GPL-3.0-or-later
#include "backgroundwork.h"

#include "core/expression.h"

#include <QApplication>
#include <QEvent>
#include <QEventLoop>
#include <QKeyEvent>
#include <QProgressDialog>
#include <QPushButton>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace feusz::app {

namespace {

// While the work runs, the window it is for takes no input and is not
// closed, whether the progress dialog is shown yet or not: `parent` (and
// with it the dialog) stays until the worker is done. Closing the dialog
// or Escape in it cancels, but leaves it open until then.
class WaitFilter : public QObject {
public:
    WaitFilter(QWidget* parent, QProgressDialog* progress, std::function<void()> cancel)
        : m_top(top(parent)), m_progress(progress), m_cancel(std::move(cancel)) {
        qApp->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        switch (event->type()) {
        case QEvent::Close:
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::Shortcut:
        case QEvent::ShortcutOverride:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
        case QEvent::ContextMenu:
        case QEvent::DragEnter:
        case QEvent::Drop:
        case QEvent::TabletPress:
        case QEvent::TouchBegin:
            break;
        default:
            return false;
        }
        auto* w = qobject_cast<QWidget*>(watched);
        if (!w || !m_top || top(w) != m_top)
            return false;
        if (w == m_progress || m_progress->isAncestorOf(w)) {
            const bool escape = event->type() == QEvent::KeyPress &&
                                static_cast<QKeyEvent*>(event)->matches(QKeySequence::Cancel);
            if (event->type() != QEvent::Close && !escape)
                return false;
            m_cancel();
        }
        event->ignore();
        return true;
    }

private:
    static QWidget* top(QWidget* w) {
        while (w && w->parentWidget())
            w = w->parentWidget();
        return w;
    }
    QWidget* m_top;
    QProgressDialog* m_progress;
    std::function<void()> m_cancel;
};

} // namespace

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
        auto* button = new QPushButton(QProgressDialog::tr("Cancel"));
        progress.setCancelButton(button);
        // (it is not hidden by cancelling: the worker may need a moment)
        QObject::disconnect(&progress, &QProgressDialog::canceled, &progress,
                            &QProgressDialog::cancel);
        const auto stop = [&] {
            cancel = true;
            button->setEnabled(false);
        };
        QObject::connect(&progress, &QProgressDialog::canceled, &progress, stop);
        const WaitFilter filter(parent, &progress, stop);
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
