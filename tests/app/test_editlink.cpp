// SPDX-License-Identifier: GPL-3.0-or-later
// The link between the OLE server and the Feusz editing one of its plots
// (olelink/editlink.h): messages across a local socket, whole however they
// arrive, and the link closed on what is not a message.
#include "olelink/editlink.h"

#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTest>
#include <QtEndian>

#include <memory>
#include <vector>

using feusz::ole::EditChannel;
using feusz::ole::EditMessage;

namespace {
// The two ends of a link: `raw`, a bare socket, and `channel`
struct Link {
    Link() {
        server.setSocketOptions(QLocalServer::UserAccessOption);
        static int count = 0;
        server.listen(QStringLiteral("feusz-editlink-test-%1-%2")
                          .arg(QCoreApplication::applicationPid())
                          .arg(++count));
        raw = new QLocalSocket;
        raw->setParent(&server);
        raw->connectToServer(server.serverName());
        raw->waitForConnected(5000);
        server.waitForNewConnection(5000);
        channel = std::make_unique<EditChannel>(server.nextPendingConnection());
        QObject::connect(channel.get(), &EditChannel::received,
                         [this](const EditMessage& m) { received.push_back(m); });
        QObject::connect(channel.get(), &EditChannel::closed, [this] { ++closed; });
    }
    QLocalServer server;
    QLocalSocket* raw = nullptr;
    std::unique_ptr<EditChannel> channel;
    std::vector<EditMessage> received;
    int closed = 0;
};
} // namespace

class TestEditLink : public QObject {
    Q_OBJECT

private slots:
    void wholeMessages() {
        Link link;
        QVERIFY(link.channel->isOpen());
        const EditMessage save{EditMessage::Save, QStringLiteral("Add('page')\n"),
                               QByteArray(70000, 'e'), 0, QStringLiteral("é")};
        // (one byte at a time, then two at once)
        const QByteArray bytes = feusz::ole::encodeEditMessage(save);
        for (qsizetype i = 0; i < 9; ++i) {
            link.raw->write(bytes.sliced(i, 1));
            link.raw->flush();
            QTest::qWait(5);
        }
        link.raw->write(bytes.sliced(9) + feusz::ole::encodeEditMessage({}));
        QTRY_COMPARE(link.received.size(), size_t(2));
        QCOMPARE(link.received[0].type, EditMessage::Save);
        QCOMPARE(link.received[0].text, save.text);
        QCOMPARE(link.received[0].presentation, save.presentation);
        QCOMPARE(link.received[0].note, save.note);
        QCOMPARE(link.received[1].type, EditMessage::Hello);
        QCOMPARE(link.closed, 0);
    }

    // What is not a message closes the link: too large, a type unknown,
    // more or less than a message holds
    void notMessages_data() {
        QTest::addColumn<QByteArray>("bytes");
        QByteArray large(4, '\0');
        qToBigEndian(quint32(feusz::ole::maxEditMessageBytes + 1), large.data());
        QTest::newRow("too large") << large;
        QByteArray unknown = feusz::ole::encodeEditMessage({});
        unknown[7] = 9; // (the type)
        QTest::newRow("unknown") << unknown;
        QByteArray more = feusz::ole::encodeEditMessage({});
        more.append('x');
        qToBigEndian(quint32(more.size() - 4), more.data());
        QTest::newRow("more") << more;
        QByteArray less = feusz::ole::encodeEditMessage({});
        less.chop(1);
        qToBigEndian(quint32(less.size() - 4), less.data());
        QTest::newRow("less") << less;
    }
    void notMessages() {
        QFETCH(QByteArray, bytes);
        Link link;
        link.raw->write(bytes);
        link.raw->flush();
        QTRY_COMPARE(link.closed, 1);
        QVERIFY(!link.channel->isOpen());
        QCOMPARE(link.received.size(), size_t(0));
        QVERIFY(!link.channel->send({}));
    }

    // Waiting for a message: what arrives first, and nothing once closed;
    // what arrives meanwhile is held for the next wait
    void waiting() {
        Link link;
        link.raw->write(feusz::ole::encodeEditMessage({EditMessage::Saved, {}, {}, 1, {}}) +
                        feusz::ole::encodeEditMessage({EditMessage::Saved, {}, {}, 0, {}}));
        link.raw->flush();
        std::optional<EditMessage> first = link.channel->waitForMessage(5000);
        QVERIFY(first);
        QCOMPARE(first->value, 1u);
        std::optional<EditMessage> second = link.channel->waitForMessage(5000);
        QVERIFY(second);
        QCOMPARE(second->value, 0u);
        QVERIFY(link.received.empty());
        QVERIFY(!link.channel->waitForMessage(100));
        link.raw->disconnectFromServer();
        QVERIFY(!link.channel->waitForMessage(5000));
        QCOMPARE(link.closed, 1);
    }

    // Closing here: the other end is told, closed() is not emitted
    void closing() {
        Link link;
        QVERIFY(link.channel->send({EditMessage::Plot, QStringLiteral("x"), {}, 0, {}}));
        link.channel->close();
        QVERIFY(!link.channel->isOpen());
        QTRY_COMPARE(link.raw->state(), QLocalSocket::UnconnectedState);
        QCOMPARE(link.closed, 0);
    }
};

QTEST_GUILESS_MAIN(TestEditLink)
#include "test_editlink.moc"
