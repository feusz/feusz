// SPDX-License-Identifier: GPL-3.0-or-later
// How the OLE server and the Feusz editing one of its plots talk (plan
// §7.5 stage 3), over a local socket (on Windows a named pipe, open to
// this user only) that the server listens on for that edit alone:
// 1. Feusz, started with --ole-edit <name> --ole-key <key>, connects and
//    says Hello: the key, and the link's version;
// 2. the server answers with the Plot: its document, and what it is in;
// 3. each save in Feusz is a Save: the document and its first page as
//    Feusz drew it (an EMF), answered by Saved (taken or not, and why);
// 4. either end closing the link ends the edit.
// Unlike watching files, a save arrives whole (document and picture at
// once), is known to be taken, and either end knows when the other goes.
// Messages are framed: their size (quint32, big-endian), then, in
// QDataStream's Qt 6.8 form, the type, a text, bytes, a number and a note.
#pragma once
#include <QByteArray>
#include <QObject>
#include <QString>

#include <deque>
#include <optional>

class QLocalSocket;

namespace feusz::ole {

inline constexpr quint32 editLinkVersion = 1;
// the largest message: a document and a picture of 64 MiB each, and more
// (the document as UTF-16, so of up to twice its size in the plot's storage)
inline constexpr qint64 maxEditMessageBytes = 3 * 64 * 1024 * 1024 + 64 * 1024;

struct EditMessage {
    enum Type : quint32 { Hello = 1, Plot = 2, Save = 3, Saved = 4 };
    Type type = Hello;
    QString text;            // Hello: the key; Plot, Save: the document
    QByteArray presentation; // Save: the first page as an EMF, or empty
    quint32 value = 0;       // Hello: the link's version; Saved: 1 if taken
    QString note;            // Plot: what the plot is in; Saved: why not taken
};

// A link's end: messages sent, and received (as signals, or waited for)
class EditChannel : public QObject {
    Q_OBJECT

public:
    // (takes `socket`, connected)
    explicit EditChannel(QLocalSocket* socket, QObject* parent = nullptr);
    ~EditChannel() override;

    bool isOpen() const;
    bool send(const EditMessage& message);
    // The next message, waiting at most `msecs` without the event loop
    // (others received meanwhile wait for the next call); nothing if none
    // came or the link closed
    std::optional<EditMessage> waitForMessage(int msecs);
    // Reads what has arrived (when the event loop has not run since)
    void readPending();
    // The largest message taken (maxEditMessageBytes): the link is lost at a
    // larger one
    void setMessageLimit(qint64 bytes) { m_limit = bytes; }
    // Closes the link (the other end is told; closed() is not emitted)
    void close();

signals:
    void received(const feusz::ole::EditMessage& message);
    // the other end closed the link, or sent what is not a message
    void closed();

private:
    void read();
    void lost();

    QLocalSocket* m_socket;
    QByteArray m_buffer;
    std::deque<EditMessage> m_held; // (received while waiting)
    qint64 m_limit = maxEditMessageBytes;
    bool m_waiting = false;
    bool m_closed = false;
};

// Encodes a message as sent (for tests)
QByteArray encodeEditMessage(const EditMessage& message);

} // namespace feusz::ole
