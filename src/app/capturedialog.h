// SPDX-License-Identifier: GPL-3.0-or-later
// Data > Capture (Veusz dialogs/capturedialog.py CaptureDialog and
// CapturingDialog, dataimport/capture.py streams): data in Veusz' standard
// format read as it arrives from a file or named pipe, a TCP socket or
// the output of a command the user types, into datasets named by a
// descriptor.
#pragma once

#include "core/capture.h"

#include <QDialog>
#include <QElapsedTimer>
#include <QStringDecoder>

#include <memory>
#include <optional>

class QButtonGroup;
class QCheckBox;
class QLabel;
class QLineEdit;
class QTimer;
class QTreeWidget;

namespace feusz {
class Document;
}

namespace feusz::app {

// Veusz CaptureStream: where captured text comes from
class CaptureSource {
public:
    virtual ~CaptureSource() = default;
    // what it is read from (Veusz stream.name)
    QString name() const { return m_name; }
    // Veusz getMoreData(): the text received since, without waiting; at
    // the end, why (Veusz CaptureFinishException) in `finished`
    virtual QString read(QString& finished) = 0;

    // Veusz FileCaptureStream: a file or named pipe, read on as it grows
    static std::unique_ptr<CaptureSource> file(const QString& filename, QString& error);
    // Veusz SocketCaptureStream: a TCP connection
    static std::unique_ptr<CaptureSource> socket(const QString& host, quint16 port, QString& error);
    // Veusz CommandCaptureStream: the standard output of `commandLine`,
    // run by the shell (killed when capturing stops)
    static std::unique_ptr<CaptureSource> command(const QString& commandLine, QString& error);

protected:
    QString m_name;
    QStringDecoder m_decoder{QStringDecoder::Utf8};
};

// Veusz CapturingDialog: shows what has been read; Finish sets the
// datasets (one undoable step), Cancel drops them
class CapturingDialog : public QDialog {
    Q_OBJECT

public:
    // `updateInterval` (s): the document updated as data arrive;
    // `timeout` (s): capturing stops then
    CapturingDialog(Document* doc, std::unique_ptr<DataCapture> capture,
                    std::unique_ptr<CaptureSource> source, std::optional<double> updateInterval,
                    std::optional<int> timeout, QWidget* parent = nullptr);
    ~CapturingDialog() override;

    const DataCapture& capture() const { return *m_capture; }
    bool isReading() const { return m_source != nullptr; }

    // Veusz slotFinish(), slotCancel()
    void finish();
    void cancel();
    // (Esc and closing the window: as Cancel)
    void reject() override;

private:
    void readMore();
    void showProgress();
    void updateDocument();
    // Veusz streamCaptureFinished(): reading stopped, and why
    void stop(const QString& message);
    // the datasets set by updateDocument() taken back (if still the last
    // change)
    void revertUpdate();

    Document* m_doc;
    std::unique_ptr<DataCapture> m_capture;
    std::unique_ptr<CaptureSource> m_source;
    QElapsedTimer m_started;
    qint64 m_charsRead = 0;
    std::optional<int> m_timeout; // (s)
    QTimer* m_readTimer;
    QTimer* m_displayTimer;
    QTimer* m_updateTimer;
    std::optional<quint64> m_updated; // the changeset after the last update
    QLabel* m_status;
    QTreeWidget* m_tree;
};

// Veusz CaptureDialog: what to capture and when to stop
class CaptureDialog : public QDialog {
    Q_OBJECT

public:
    explicit CaptureDialog(Document* doc, QWidget* parent = nullptr);

    // Veusz slotCaptureClicked(): the capturing dialog shown, or nullptr
    // (a message says why)
    CapturingDialog* startCapture();

private:
    void methodChanged(int id);
    void stopChanged(int id);

    Document* m_doc;
    QLineEdit* m_descriptor;
    QButtonGroup* m_method;
    QLineEdit* m_filename;
    QWidget* m_browse;
    QLineEdit* m_host;
    QLineEdit* m_port;
    QLineEdit* m_command;
    QButtonGroup* m_stop;
    QLineEdit* m_lines;
    QLineEdit* m_time;
    QCheckBox* m_updateCheck;
    QLineEdit* m_update;
    QCheckBox* m_tailCheck;
    QLineEdit* m_tail;
};

} // namespace feusz::app
