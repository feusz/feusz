// SPDX-License-Identifier: GPL-3.0-or-later
#include "capturedialog.h"

#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QTcpSocket>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#include <fcntl.h>
#ifdef Q_OS_WIN
#include <io.h>
#include <share.h>
#else
#include <unistd.h>
#endif

namespace feusz::app {

namespace {

const QString kDescr = QStringLiteral("data capture"); // Veusz OperationDataCaptureSet.descr

class FileSource final : public CaptureSource {
public:
    explicit FileSource(const QString& filename) : m_file(filename) { m_name = filename; }
    bool open(QString& error) {
        if (m_file.open(QIODevice::ReadOnly))
            return true;
        error = m_file.errorString();
        return false;
    }
    QString read(QString&) override {
        // (Veusz NonBlockingReaderThread with exiteof False: at the end
        // of the file, waits for more; a large file in parts, so that the
        // window answers meanwhile)
        return m_decoder(m_file.read(1 << 20));
    }

private:
    QFile m_file;
};

// A named pipe, or another file that waits when it is opened or read: read
// in a thread. That may never return, so it is left to end by itself; it
// has its own share of the data, and nothing of the dialog.
class PipeSource final : public CaptureSource {
public:
    explicit PipeSource(const QString& filename) {
        m_name = filename;
        std::thread(&PipeSource::run, m_shared, filename).detach();
    }
    ~PipeSource() override {
        const std::lock_guard lock(m_shared->mutex);
        m_shared->stop = true;
    }
    QString read(QString& finished) override {
        QByteArray data;
        {
            const std::lock_guard lock(m_shared->mutex);
            data = std::exchange(m_shared->data, QByteArray());
            finished = m_shared->finished;
        }
        return m_decoder(data);
    }

private:
    struct Shared {
        std::mutex mutex;
        QByteArray data;
        QString finished;
        bool stop = false;
    };

    static void run(std::shared_ptr<Shared> shared, QString filename) {
        const auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(10)); };
#ifdef Q_OS_WIN
        const auto readSome = [](int f, char* to, unsigned n) { return qint64(_read(f, to, n)); };
        int file = -1;
        _wsopen_s(&file, reinterpret_cast<const wchar_t*>(filename.utf16()), _O_RDONLY | _O_BINARY,
                  _SH_DENYNO, 0);
#else
        const auto readSome = [](int f, char* to, size_t n) { return qint64(::read(f, to, n)); };
        const int file = ::open(QFile::encodeName(filename).constData(), O_RDONLY | O_CLOEXEC);
#endif
        const auto problem = [] {
            return QString::fromStdString(std::generic_category().message(errno));
        };
        if (file < 0) {
            const QString why = problem();
            const std::lock_guard lock(shared->mutex);
            shared->finished = why;
            return;
        }
        std::vector<char> buffer(1 << 16);
        for (;;) {
            const qint64 n = readSome(file, buffer.data(), unsigned(buffer.size()));
            if (n < 0 && errno == EINTR)
                continue;
            const QString why = n < 0 ? problem() : QString();
            std::unique_lock lock(shared->mutex);
            if (n > 0)
                shared->data.append(buffer.data(), qsizetype(n));
#ifdef Q_OS_WIN
            if (n == 0) // (the pipe is gone)
                shared->finished = QObject::tr("Pipe closed");
#endif
            if (n < 0)
                shared->finished = why;
            // (not more than is taken; and at the end, as a file's, for the
            // next program that writes)
            while (!shared->stop && (shared->data.size() > (16 << 20))) {
                lock.unlock();
                pause();
                lock.lock();
            }
            if (shared->stop || !shared->finished.isEmpty())
                break;
            lock.unlock();
            if (n == 0)
                pause();
        }
#ifdef Q_OS_WIN
        _close(file);
#else
        ::close(file);
#endif
    }

    std::shared_ptr<Shared> m_shared = std::make_shared<Shared>();
};

// (without looking at a Windows pipe, which would connect to it)
bool isPipe(const QString& filename) {
#ifdef Q_OS_WIN
    const QString path = QDir::fromNativeSeparators(filename);
    if (path.startsWith(QLatin1String("//./")) ||
        path.startsWith(QLatin1String("//?/pipe/"), Qt::CaseInsensitive))
        return true;
#endif
    const QFileInfo info(filename);
    return info.exists() && !info.isFile() && !info.isDir();
}

class SocketSource final : public CaptureSource {
public:
    SocketSource(const QString& host, quint16 port) {
        m_name = QStringLiteral("%1:%2").arg(host).arg(port);
        m_socket.connectToHost(host, port);
    }
    QString read(QString& finished) override {
        if (m_socket.state() == QAbstractSocket::ConnectingState ||
            m_socket.state() == QAbstractSocket::HostLookupState) {
            if (m_deadline.hasExpired())
                finished = QObject::tr("Connection timed out");
            return {};
        }
        const QByteArray data = m_socket.readAll();
        if (data.isEmpty() && m_socket.state() == QAbstractSocket::UnconnectedState)
            finished = m_socket.error() == QAbstractSocket::RemoteHostClosedError
                           ? QObject::tr("Remote socket closed")
                           : m_socket.errorString();
        return m_decoder(data);
    }

private:
    QTcpSocket m_socket;
    QDeadlineTimer m_deadline{10000};
};

class CommandSource final : public CaptureSource {
public:
    explicit CommandSource(const QString& commandLine) {
        m_name = commandLine;
        // Veusz Popen(shell=True); errors go where Feusz' own do
        m_process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
#ifdef Q_OS_WIN
        m_process->setProgram(QStringLiteral("cmd.exe"));
        m_process->setNativeArguments(QStringLiteral("/c ") + commandLine);
#else
        m_process->setProgram(QStringLiteral("/bin/sh"));
        m_process->setArguments({QStringLiteral("-c"), commandLine});
#endif
        m_process->start(QIODevice::ReadOnly);
    }
    ~CommandSource() override {
        // Let Qt reap the process without blocking destruction of the dialog.
        if (m_process->state() == QProcess::NotRunning) {
            delete m_process;
        } else {
            QObject::connect(m_process, &QProcess::finished, m_process, &QObject::deleteLater);
            QObject::connect(m_process, &QProcess::errorOccurred, m_process,
                             [process = m_process](QProcess::ProcessError error) {
                                 if (error == QProcess::FailedToStart)
                                     process->deleteLater();
                             });
            m_process->kill();
        }
    }
    QString read(QString& finished) override {
        if (m_process->state() == QProcess::Starting) {
            if (m_deadline.hasExpired())
                finished = QObject::tr("Command startup timed out");
            return {};
        }
        if (m_process->error() == QProcess::FailedToStart) {
            finished = m_process->errorString();
            return {};
        }
        const QByteArray data = m_process->readAllStandardOutput();
        if (data.isEmpty() && m_process->state() == QProcess::NotRunning)
            finished = QObject::tr("Process ended (status code %1)").arg(m_process->exitCode());
        return m_decoder(data);
    }

private:
    QProcess* m_process = new QProcess;
    QDeadlineTimer m_deadline{10000};
};

// Veusz int() and float() of a field
std::optional<int> toInt(const QLineEdit* e) {
    bool ok = false;
    const int v = e->text().trimmed().toInt(&ok);
    return ok ? std::optional<int>(v) : std::nullopt;
}

} // namespace

std::unique_ptr<CaptureSource> CaptureSource::file(const QString& filename, QString& error) {
    if (isPipe(filename)) {
        error.clear();
        return std::make_unique<PipeSource>(filename);
    }
    auto s = std::make_unique<FileSource>(filename);
    return s->open(error) ? std::move(s) : nullptr;
}

std::unique_ptr<CaptureSource> CaptureSource::socket(const QString& host, quint16 port,
                                                     QString& error) {
    error.clear();
    return std::make_unique<SocketSource>(host, port);
}

std::unique_ptr<CaptureSource> CaptureSource::command(const QString& commandLine, QString& error) {
    error.clear();
    return std::make_unique<CommandSource>(commandLine);
}

CapturingDialog::CapturingDialog(Document* doc, std::unique_ptr<DataCapture> capture,
                                 std::unique_ptr<CaptureSource> source,
                                 std::optional<double> updateInterval, std::optional<int> timeout,
                                 QWidget* parent)
    : QDialog(parent), m_doc(doc), m_capture(std::move(capture)), m_source(std::move(source)) {
    setObjectName(QStringLiteral("CapturingDialog"));
    setWindowTitle(tr("Capturing data - Feusz"));
    auto* sourceLabel = new QLabel(tr("Reading from: %1").arg(m_source->name()), this);
    sourceLabel->setObjectName(QStringLiteral("SourceLabel"));
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("StatusLabel"));
    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("DatasetTree"));
    m_tree->setHeaderLabels({tr("Dataset"), tr("Items")});
    m_tree->setRootIsDecorated(false);
    m_tree->setSortingEnabled(true);
    m_tree->sortItems(0, Qt::AscendingOrder);
    auto* finishButton = new QPushButton(tr("&Finish"), this);
    finishButton->setObjectName(QStringLiteral("FinishButton"));
    auto* cancelButton = new QPushButton(tr("&Cancel"), this);
    cancelButton->setObjectName(QStringLiteral("CancelButton"));
    connect(finishButton, &QPushButton::clicked, this, &CapturingDialog::finish);
    connect(cancelButton, &QPushButton::clicked, this, &CapturingDialog::cancel);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(finishButton);
    buttons->addWidget(cancelButton);
    auto* l = new QVBoxLayout(this);
    l->addWidget(sourceLabel);
    l->addWidget(m_status);
    l->addWidget(m_tree, 1);
    l->addLayout(buttons);

    m_started.start();
    m_readTimer = new QTimer(this);
    connect(m_readTimer, &QTimer::timeout, this, &CapturingDialog::readMore);
    m_displayTimer = new QTimer(this);
    connect(m_displayTimer, &QTimer::timeout, this, &CapturingDialog::showProgress);
    m_updateTimer = new QTimer(this);
    connect(m_updateTimer, &QTimer::timeout, this, &CapturingDialog::updateDocument);
    if (updateInterval)
        m_updateTimer->start(
            int(std::min(*updateInterval * 1000, double(std::numeric_limits<int>::max()))));
    m_timeout = timeout;
    showProgress();
    m_displayTimer->start(1000);
    m_readTimer->start(10);
}

CapturingDialog::~CapturingDialog() = default;

void CapturingDialog::readMore() {
    // Veusz slotReadTimer() and CaptureStream.readLine()
    if (!m_source)
        return;
    if (m_capture->maxLinesRead())
        return stop(tr("Maximum number of lines read"));
    if (m_timeout && m_started.elapsed() >= qint64(*m_timeout) * 1000)
        return stop(tr("Maximum time period occurred"));
    QString finished;
    const QString text = m_source->read(finished);
    m_charsRead += text.size();
    m_capture->addData(text);
    if (m_capture->maxLinesRead())
        stop(tr("Maximum number of lines read"));
    else if (!finished.isEmpty())
        stop(finished);
}

void CapturingDialog::showProgress() {
    // Veusz slotDisplayTimer()
    if (m_source)
        m_status->setText(
            tr("%1 bytes read in %2 seconds").arg(m_charsRead).arg(m_started.elapsed() / 1000));
    for (const auto& [name, count] : m_capture->counts()) {
        const auto found = m_tree->findItems(name, Qt::MatchExactly, 0);
        if (!found.isEmpty())
            found.front()->setText(1, QString::number(count));
        else
            m_tree->addTopLevelItem(new QTreeWidgetItem({name, QString::number(count)}));
    }
}

void CapturingDialog::revertUpdate() {
    // (only if nothing else has changed the document since; Veusz undoes
    // it outside the history)
    if (m_updated && m_doc->changeset() == *m_updated && m_doc->undoDescription() == kDescr)
        m_doc->undo();
    m_updated.reset();
}

void CapturingDialog::updateDocument() {
    // Veusz slotUpdateTimer(): the datasets so far, replacing the last
    // update
    revertUpdate();
    auto datasets = m_capture->datasets();
    if (datasets.empty())
        return;
    try {
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(std::move(datasets), kDescr));
        m_updated = m_doc->changeset();
    } catch (const Error&) {
    }
}

void CapturingDialog::stop(const QString& message) {
    // Veusz streamCaptureFinished()
    m_readTimer->stop();
    m_displayTimer->stop();
    m_updateTimer->stop();
    if (m_source) {
        showProgress();
        m_source.reset();
    }
    m_status->setText(message);
}

void CapturingDialog::finish() {
    stop(QString());
    revertUpdate();
    auto datasets = m_capture->datasets();
    if (!datasets.empty()) {
        try {
            m_doc->applyOperation(
                std::make_unique<OperationDatasetsSet>(std::move(datasets), kDescr));
        } catch (const Error& e) {
            QMessageBox::warning(this, tr("Capture data"), e.message());
        }
    }
    close();
}

void CapturingDialog::cancel() {
    reject();
}

void CapturingDialog::reject() {
    // (also after finish(), which has nothing left to take back)
    stop(QString());
    revertUpdate();
    QDialog::reject();
}

CaptureDialog::CaptureDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("CaptureDialog"));
    setWindowTitle(tr("Capture data - Feusz"));
    auto edit = [this](const char* name) {
        auto* e = new QLineEdit(this);
        e->setObjectName(QLatin1String(name));
        return e;
    };
    m_descriptor = edit("Descriptor");
    m_descriptor->setToolTip(
        tr("Enter a descriptor to describe the format of the incoming data, e.g. \"x,+,- y,+-\" "
           "(see the Data->Import dialog box for details)"));

    // Veusz methodBG: 0 file, 1 socket, 2 program
    auto* methodBox = new QGroupBox(tr("Capture method"), this);
    m_method = new QButtonGroup(this);
    auto radio = [](const QString& text, const char* name, QWidget* parentWidget) {
        auto* r = new QRadioButton(text, parentWidget);
        r->setObjectName(QLatin1String(name));
        return r;
    };
    auto* fileButton = radio(tr("&File or named pipe"), "CaptureFile", methodBox);
    auto* socketButton = radio(tr("Connect to &socket"), "CaptureSocket", methodBox);
    auto* programButton = radio(tr("E&xternal program"), "CaptureProgram", methodBox);
    m_method->addButton(fileButton, 0);
    m_method->addButton(socketButton, 1);
    m_method->addButton(programButton, 2);
    m_filename = edit("Filename");
    auto* browse = new QPushButton(tr("…"), methodBox);
    browse->setToolTip(tr("Browse for file"));
    m_browse = browse;
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Browse data file or socket"),
                                                       m_filename->text());
        if (!f.isEmpty())
            m_filename->setText(f);
    });
    m_host = edit("Host");
    m_port = edit("Port");
    m_port->setToolTip(tr("TCP port to connect to"));
    m_port->setValidator(new QIntValidator(1, 65535, this));
    m_command = edit("CommandLine");
    auto* mg = new QGridLayout(methodBox);
    mg->addWidget(fileButton, 0, 0, 1, 4);
    mg->addWidget(new QLabel(tr("Filename:"), methodBox), 1, 0);
    mg->addWidget(m_filename, 1, 1, 1, 2);
    mg->addWidget(browse, 1, 3);
    mg->addWidget(socketButton, 2, 0, 1, 4);
    mg->addWidget(new QLabel(tr("Host:"), methodBox), 3, 0);
    mg->addWidget(m_host, 3, 1);
    auto* portRow = new QHBoxLayout;
    portRow->addWidget(new QLabel(tr("Port:"), methodBox));
    portRow->addWidget(m_port);
    mg->addLayout(portRow, 3, 2, 1, 2);
    mg->addWidget(programButton, 4, 0, 1, 4);
    mg->addWidget(new QLabel(tr("Command line:"), methodBox), 5, 0);
    mg->addWidget(m_command, 5, 1, 1, 3);

    // Veusz stopBG: 0 clicking finish, 1 lines, 2 time
    auto* stopBox = new QGroupBox(tr("Stop after"), this);
    m_stop = new QButtonGroup(this);
    auto* clickingButton = radio(tr("Clicking fi&nish button"), "StopClicking", stopBox);
    auto* linesButton = radio(tr("Number of input &lines"), "StopLines", stopBox);
    auto* timeButton = radio(tr("Total &time period (s)"), "StopTime", stopBox);
    m_stop->addButton(clickingButton, 0);
    m_stop->addButton(linesButton, 1);
    m_stop->addButton(timeButton, 2);
    m_lines = edit("Lines");
    m_time = edit("Time");
    for (QLineEdit* e : {m_lines, m_time})
        e->setValidator(new QIntValidator(1, 1000000000, this));
    auto* sg = new QGridLayout(stopBox);
    sg->addWidget(clickingButton, 0, 0, 1, 2);
    sg->addWidget(linesButton, 1, 0);
    sg->addWidget(m_lines, 1, 1);
    sg->addWidget(timeButton, 2, 0);
    sg->addWidget(m_time, 2, 1);

    m_updateCheck = new QCheckBox(tr("Update document at intervals (s)"), this);
    m_updateCheck->setObjectName(QStringLiteral("UpdateCheck"));
    m_update = edit("UpdateInterval");
    m_update->setValidator(new QDoubleValidator(1e-2, 10000000, 2, this));
    m_tailCheck = new QCheckBox(tr("Only retain latest N values"), this);
    m_tailCheck->setObjectName(QStringLiteral("TailCheck"));
    m_tail = edit("Tail");
    m_tail->setToolTip(tr("Maximum number of values to retain"));
    m_tail->setValidator(new QIntValidator(1, 1000000000, this));
    connect(m_updateCheck, &QCheckBox::toggled, m_update, &QWidget::setEnabled);
    connect(m_tailCheck, &QCheckBox::toggled, m_tail, &QWidget::setEnabled);
    m_update->setEnabled(false);
    m_tail->setEnabled(false);
    auto* og = new QGridLayout;
    og->addWidget(m_updateCheck, 0, 0);
    og->addWidget(m_update, 0, 1);
    og->addWidget(m_tailCheck, 1, 0);
    og->addWidget(m_tail, 1, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton* captureButton = buttons->addButton(tr("Ca&pture"), QDialogButtonBox::ApplyRole);
    captureButton->setObjectName(QStringLiteral("CaptureButton"));
    connect(captureButton, &QPushButton::clicked, this, [this] { startCapture(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* descriptorRow = new QHBoxLayout;
    auto* descriptorLabel = new QLabel(tr("&Datasets:"), this);
    descriptorLabel->setBuddy(m_descriptor);
    descriptorRow->addWidget(descriptorLabel);
    descriptorRow->addWidget(m_descriptor);
    // Veusz CaptureDialog: how to write the descriptor, under it
    auto* descriptorHelp = new QLabel(m_descriptor->toolTip(), this);
    descriptorHelp->setWordWrap(true);
    auto* l = new QVBoxLayout(this);
    l->addLayout(descriptorRow);
    l->addWidget(descriptorHelp);
    l->addWidget(methodBox);
    l->addWidget(stopBox);
    l->addLayout(og);
    l->addStretch();
    l->addWidget(buttons);

    connect(m_method, &QButtonGroup::idClicked, this, &CaptureDialog::methodChanged);
    connect(m_stop, &QButtonGroup::idClicked, this, &CaptureDialog::stopChanged);
    fileButton->setChecked(true);
    methodChanged(0);
    clickingButton->setChecked(true);
    stopChanged(0);
}

void CaptureDialog::methodChanged(int id) {
    // Veusz slotMethodChanged()
    m_filename->setEnabled(id == 0);
    m_browse->setEnabled(id == 0);
    m_host->setEnabled(id == 1);
    m_port->setEnabled(id == 1);
    m_command->setEnabled(id == 2);
}

void CaptureDialog::stopChanged(int id) {
    // Veusz slotStopChanged()
    m_lines->setEnabled(id == 1);
    m_time->setEnabled(id == 2);
}

CapturingDialog* CaptureDialog::startCapture() {
    // Veusz slotCaptureClicked()
    auto capture = std::make_unique<DataCapture>(m_descriptor->text());
    std::optional<int> timeout;
    std::optional<double> update;
    bool ok = true;
    const int stop = m_stop->checkedId();
    if (stop == 1) {
        const auto n = toInt(m_lines);
        ok = n.has_value();
        if (n)
            capture->setMaxLines(*n);
    } else if (stop == 2) {
        timeout = toInt(m_time);
        ok = timeout.has_value();
    }
    if (ok && m_updateCheck->isChecked()) {
        // (in the user's language, as its validator)
        const QString text = m_update->text().trimmed();
        double v = QLocale().toDouble(text, &ok);
        if (!ok)
            v = text.toDouble(&ok);
        ok = ok && v >= 0.01;
        if (ok)
            update = v;
    }
    if (ok && m_tailCheck->isChecked()) {
        const auto n = toInt(m_tail);
        ok = n.has_value();
        if (n)
            capture->setTail(*n);
    }
    std::optional<int> port;
    if (ok && m_method->checkedId() == 1) {
        port = toInt(m_port);
        ok = port && *port >= 1 && *port <= 65535;
    }
    if (!ok) {
        QMessageBox::critical(this, tr("Invalid number"), tr("Invalid number"));
        return nullptr;
    }

    QString error;
    std::unique_ptr<CaptureSource> source;
    switch (m_method->checkedId()) {
    case 1:
        source = CaptureSource::socket(m_host->text().trimmed(), quint16(*port), error);
        break;
    case 2:
        source = CaptureSource::command(m_command->text(), error);
        break;
    default:
        source = CaptureSource::file(m_filename->text(), error);
        break;
    }
    if (!source) {
        QMessageBox::critical(this, tr("Cannot open input"),
                              tr("Cannot open input:\n %1").arg(error));
        return nullptr;
    }
    auto* d = new CapturingDialog(m_doc, std::move(capture), std::move(source), update, timeout,
                                  parentWidget());
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->show();
    return d;
}

} // namespace feusz::app
