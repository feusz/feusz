// SPDX-License-Identifier: GPL-3.0-or-later
#include "olelink/editlink.h"

#include <QDataStream>
#include <QDeadlineTimer>
#include <QIODevice>
#include <QLocalSocket>
#include <QPointer>
#include <QtEndian>

namespace feusz::ole {

QByteArray encodeEditMessage(const EditMessage& message) {
    QByteArray bytes(4, '\0');
    QDataStream output(&bytes, QIODevice::Append);
    output.setVersion(QDataStream::Qt_6_8);
    output << quint32(message.type) << message.text << message.presentation << message.value
           << message.note;
    qToBigEndian(quint32(bytes.size() - 4), bytes.data());
    return bytes;
}

EditChannel::EditChannel(QLocalSocket* socket, QObject* parent)
    : QObject(parent), m_socket(socket) {
    m_socket->setParent(this);
    connect(m_socket, &QLocalSocket::readyRead, this, &EditChannel::read);
    connect(m_socket, &QLocalSocket::disconnected, this, &EditChannel::lost);
    connect(m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (m_socket->state() != QLocalSocket::ConnectedState)
            lost();
    });
}

EditChannel::~EditChannel() {
    m_closed = true;
    m_socket->disconnect(this);
}

bool EditChannel::isOpen() const {
    return !m_closed && m_socket->state() == QLocalSocket::ConnectedState;
}

bool EditChannel::send(const EditMessage& message) {
    if (!isOpen())
        return false;
    const QByteArray bytes = encodeEditMessage(message);
    if (bytes.size() - 4 > maxEditMessageBytes || m_socket->write(bytes) != bytes.size())
        return false;
    m_socket->flush();
    return true;
}

void EditChannel::readPending() {
    // (what is in the pipe, too: its readyRead is handled by read())
    const QPointer<EditChannel> self(this);
    while (self && !m_closed && m_socket->waitForReadyRead(0)) {
    }
    if (self && !m_closed)
        read();
}

void EditChannel::close() {
    if (m_closed)
        return;
    m_closed = true;
    m_socket->disconnect(this);
    m_socket->disconnectFromServer();
}

void EditChannel::lost() {
    if (m_closed)
        return;
    m_closed = true;
    m_socket->disconnect(this);
    m_socket->abort();
    emit closed();
}

void EditChannel::read() {
    if (m_socket->isOpen())
        m_buffer += m_socket->readAll();
    std::deque<EditMessage> messages;
    while (m_buffer.size() >= 4) {
        const quint32 size = qFromBigEndian<quint32>(m_buffer.constData());
        if (size > m_limit) {
            lost();
            return;
        }
        if (m_buffer.size() < 4 + qsizetype(size))
            break;
        QDataStream input(m_buffer.sliced(4, size));
        input.setVersion(QDataStream::Qt_6_8);
        quint32 type = 0;
        EditMessage message;
        input >> type >> message.text >> message.presentation >> message.value >> message.note;
        if (input.status() != QDataStream::Ok || !input.atEnd() || type < EditMessage::Hello ||
            type > EditMessage::Saved) {
            lost();
            return;
        }
        message.type = EditMessage::Type(type);
        messages.push_back(std::move(message));
        m_buffer.remove(0, 4 + size);
    }
    const QPointer<EditChannel> self(this);
    for (EditMessage& message : messages) {
        if (m_waiting)
            m_held.push_back(std::move(message));
        else
            emit received(message);
        // (a receiver may have closed the link, or deleted it)
        if (!self || m_closed)
            return;
    }
}

std::optional<EditMessage> EditChannel::waitForMessage(int msecs) {
    const QDeadlineTimer deadline(msecs);
    m_waiting = true;
    while (m_held.empty() && !m_closed) {
        read();
        if (!m_held.empty() || m_closed)
            break;
        if (!m_socket->waitForReadyRead(int(deadline.remainingTime()))) {
            // (the readyRead it emits is handled by read(), above)
            if (m_socket->state() != QLocalSocket::ConnectedState) {
                read();
                m_waiting = false;
                if (m_held.empty())
                    lost();
                break;
            }
            if (deadline.hasExpired())
                break;
        }
    }
    m_waiting = false;
    if (m_held.empty())
        return std::nullopt;
    EditMessage message = std::move(m_held.front());
    m_held.pop_front();
    return message;
}

} // namespace feusz::ole
