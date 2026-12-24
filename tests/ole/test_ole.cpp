// SPDX-License-Identifier: GPL-3.0-or-later
// The OLE plot prototype (plan §7.5 stage 3), without COM: its document,
// drawing, and editing (by Feusz, linked to it: olelink/editlink.h).
#include "ole/oleplot.h"

#include <QDeadlineTimer>
#include <QImage>
#include <QLocalSocket>
#include <QPainter>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <memory>
#include <vector>

using feusz::ole::EditChannel;
using feusz::ole::editLinkVersion;
using feusz::ole::EditMessage;
using feusz::ole::OlePlot;

namespace {
// A stand-in Feusz: linked to a plot, it keeps what it receives
struct Feusz {
    explicit Feusz(const QString& name) : socket(new QLocalSocket) {
        socket->connectToServer(name);
        if (!socket->waitForConnected(5000)) {
            delete socket;
            socket = nullptr;
            return;
        }
        link = std::make_unique<EditChannel>(socket);
        QObject::connect(link.get(), &EditChannel::received,
                         [this](const EditMessage& m) { messages.push_back(m); });
        QObject::connect(link.get(), &EditChannel::closed, [this] { closed = true; });
    }
    QLocalSocket* socket;
    std::unique_ptr<EditChannel> link;
    std::vector<EditMessage> messages;
    bool closed = false;
};
} // namespace

class TestOle : public QObject {
    Q_OBJECT

    static int inkPixels(const OlePlot& plot) {
        QImage image(300, 200, QImage::Format_RGB32);
        QPainter painter(&image);
        plot.paintPlot(painter, QRectF(0, 0, 300, 200));
        painter.end();
        int ink = 0;
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                ink += image.pixel(x, y) != qRgb(255, 255, 255);
        return ink;
    }

private slots:
    // A presentation (the editing Feusz' EMF) is kept with the document
    // and drawn instead; one that is no EMF, or with no document, is not
    void presentation() {
        OlePlot drawn;
        drawn.setDocument(QStringLiteral("Add('page', name='page1')\n"));
        const QByteArray emf = drawn.enhancedMetafile();
        QVERIFY(feusz::ole::isPresentableMetafile(emf));
        QVERIFY(!feusz::ole::isPresentableMetafile(emf.left(emf.size() - 4)));
        QVERIFY(!feusz::ole::isPresentableMetafile(QByteArray(100, 'x')));
        QByteArray other = emf;
        other[40] = 'X'; // (not " EMF")
        QVERIFY(!feusz::ole::isPresentableMetafile(other));
        OlePlot plot;
        plot.setDocument(QStringLiteral("Add('page', name='page1')\nSet('width', '3cm')\n"), emf);
        QCOMPARE(plot.presentation(), emf);
        QCOMPARE(plot.enhancedMetafile(), emf);
        QCOMPARE(plot.pageExtent(), drawn.pageExtent());
        plot.setDocument(QStringLiteral("Add('page', name='page1')\n"), QByteArray(100, 'x'));
        QVERIFY(plot.presentation().isEmpty());
        plot.setDocument({}, emf);
        QVERIFY(plot.presentation().isEmpty());
    }

    // An edit read back replaces the document: what it changes, data and
    // settings alike, is drawn as a document read afresh would be
    void reloadReplaces() {
        const auto plot = [](const char* y, const char* marker) {
            return QString::fromLatin1(
                       "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                       "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                       "Add('axis', name='x', autoadd=False)\n"
                       "Add('axis', name='y', autoadd=False)\nSet('y/direction', 'vertical')\n"
                       "ImportString('x(numeric)','''\n1\n2\n3\n''')\n"
                       "ImportString('y(numeric)','''\n%1\n''')\n"
                       "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                       "Set('marker', '%2')\n")
                .arg(QString::fromLatin1(y), QString::fromLatin1(marker));
        };
        OlePlot edited;
        edited.setDocument(plot("2\n4\n8", "circle"));
        QVERIFY(edited.error().isEmpty());
        edited.setDocument(plot("1\n1\n5", "square"));
        QVERIFY2(edited.error().isEmpty(), qPrintable(edited.error()));
        OlePlot fresh;
        fresh.setDocument(plot("1\n1\n5", "square"));
        QCOMPARE(edited.enhancedMetafile(), fresh.enhancedMetafile());
        // (a widget the edit removed goes)
        const QString without = plot("1\n1\n5", "square").section(QStringLiteral("Add('xy'"), 0, 0);
        edited.setDocument(without);
        OlePlot none;
        none.setDocument(without);
        QCOMPARE(edited.enhancedMetafile(), none.enhancedMetafile());
    }

    void newPlot() {
        OlePlot plot;
        QVERIFY(plot.document().contains(QLatin1String("Add('graph'")));
        QVERIFY(plot.error().isEmpty());
        QVERIFY(inkPixels(plot) > 200); // (the graph's axes)
        QVERIFY(plot.sizeHint().width() > 100);
    }

    // the document comes from another program's file: commands only
    void untrustedText() {
        OlePlot plot;
        plot.setDocument(QStringLiteral("import os\nos.system('echo no')\n"));
        QVERIFY(!plot.error().isEmpty());
        plot.setDocument(QStringLiteral("Add('page', name='p')\n"));
        QVERIFY(plot.error().isEmpty());
    }

    // Editing: the plot listens for the Feusz started with its editor
    // arguments, which says who it is, gets the plot, and saves into it
    void editing() {
        OlePlot plot;
        plot.setHostName(QStringLiteral("Document1 - Microsoft Word"));
        QSignalSpy edited(&plot, &OlePlot::documentEdited);
        QVERIFY(plot.editorArguments().isEmpty());
        QVERIFY(plot.edit());
        const QStringList arguments = plot.editorArguments();
        QCOMPARE(arguments.size(), 4);
        QCOMPARE(arguments[0], QStringLiteral("--ole-edit"));
        QCOMPARE(arguments[2], QStringLiteral("--ole-key"));
        QVERIFY(plot.edit()); // (as it is)
        QCOMPARE(plot.editorArguments(), arguments);
        Feusz feusz(arguments[1]);
        QVERIFY(feusz.link);
        QVERIFY(feusz.link->send({EditMessage::Hello, arguments[3], {}, editLinkVersion, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(1));
        QCOMPARE(feusz.messages[0].type, EditMessage::Plot);
        QCOMPARE(feusz.messages[0].text, plot.document());
        QCOMPARE(feusz.messages[0].note, QStringLiteral("Document1 - Microsoft Word"));
        QVERIFY(plot.isLinked());
        QVERIFY(plot.editorArguments().isEmpty()); // (no longer listening)
        // a save: the document and its presentation
        OlePlot drawn;
        drawn.setDocument(QStringLiteral("Add('page', name='page1')\nSet('width', '3cm')\n"));
        const QString changed =
            plot.document() + QStringLiteral("Set('/page1/graph1/x/label', 'Time')\n");
        QVERIFY(feusz.link->send({EditMessage::Save, changed, drawn.enhancedMetafile(), 0, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(2));
        QCOMPARE(feusz.messages[1].type, EditMessage::Saved);
        QCOMPARE(feusz.messages[1].value, 1u);
        QCOMPARE(edited.count(), 1);
        QCOMPARE(plot.document(), changed);
        QCOMPARE(plot.presentation(), drawn.enhancedMetafile());
        // (the same again: taken, nothing changed)
        QVERIFY(feusz.link->send({EditMessage::Save, changed, drawn.enhancedMetafile(), 0, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(3));
        QCOMPARE(feusz.messages[2].value, 1u);
        QCOMPARE(edited.count(), 1);
        // refused, and why: what the plot cannot read again (plan §6), or
        // nothing
        QVERIFY(feusz.link->send({EditMessage::Save,
                                  QStringLiteral("import os\nos.system('echo unsafe')\n"),
                                  {},
                                  0,
                                  {}}));
        QVERIFY(feusz.link->send({EditMessage::Save, {}, {}, 0, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(5));
        for (size_t i : {3, 4}) {
            QCOMPARE(feusz.messages[i].type, EditMessage::Saved);
            QCOMPARE(feusz.messages[i].value, 0u);
            QVERIFY(!feusz.messages[i].note.isEmpty());
        }
        QCOMPARE(edited.count(), 1);
        QCOMPARE(plot.document(), changed);
        // Feusz closing ends the edit
        feusz.link->close();
        QTRY_VERIFY(!plot.isLinked());
    }

    // Only the Feusz with the key (and the link's version) is linked
    void strangersRefused() {
        OlePlot plot;
        QVERIFY(plot.edit());
        const QStringList arguments = plot.editorArguments();
        Feusz stranger(arguments[1]);
        QVERIFY(stranger.link->send(
            {EditMessage::Hello, QStringLiteral("guess"), {}, editLinkVersion, {}}));
        QTRY_VERIFY(stranger.closed);
        Feusz older(arguments[1]);
        QVERIFY(older.link->send({EditMessage::Hello, arguments[3], {}, editLinkVersion + 1, {}}));
        QTRY_VERIFY(older.closed);
        Feusz rude(arguments[1]); // (a save first)
        QVERIFY(rude.link->send({EditMessage::Save, plot.document(), {}, 0, {}}));
        QTRY_VERIFY(rude.closed);
        // a program that has not said who it is: no large message is waited
        // for, and only a few programs at a time
        Feusz large(arguments[1]);
        QByteArray half = feusz::ole::encodeEditMessage(
            {EditMessage::Hello, QString(100000, u'x'), {}, editLinkVersion, {}});
        half.chop(1);
        QCOMPARE(large.socket->write(half), half.size());
        QTRY_VERIFY(large.closed);
        {
            std::vector<std::unique_ptr<Feusz>> silent;
            for (int i = 0; i < 12; ++i) {
                silent.push_back(std::make_unique<Feusz>(arguments[1]));
                QTest::qWait(10);
            }
            const auto closed = [&] {
                return std::count_if(silent.begin(), silent.end(),
                                     [](const auto& f) { return f->closed; });
            };
            QTRY_COMPARE(closed(), 4);
        }
        QTest::qWait(100); // (those gone are noticed)
        QVERIFY(!plot.isLinked());
        QCOMPARE(stranger.messages.size(), size_t(0));
        Feusz feusz(arguments[1]);
        QVERIFY(feusz.link->send({EditMessage::Hello, arguments[3], {}, editLinkVersion, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(1));
        QVERIFY(plot.isLinked());
        // (and then no other)
        auto* socket = new QLocalSocket;
        socket->connectToServer(arguments[1]);
        QVERIFY(!socket->waitForConnected(1000));
        delete socket;
        // ending the edit closes the link: Feusz is told
        plot.endEdit();
        QTRY_VERIFY(feusz.closed);
        QVERIFY(!plot.isLinked());
    }

    // A save not yet handled when the container closes the plot is taken
    // first (readPendingEdits, without the event loop)
    void pendingSave() {
        OlePlot plot;
        QVERIFY(plot.edit());
        const QStringList arguments = plot.editorArguments();
        Feusz feusz(arguments[1]);
        QVERIFY(feusz.link->send({EditMessage::Hello, arguments[3], {}, editLinkVersion, {}}));
        QTRY_COMPARE(feusz.messages.size(), size_t(1));
        const QString changed =
            plot.document() + QStringLiteral("Set('/page1/graph1/x/label', 'Late')\n");
        QVERIFY(feusz.link->send({EditMessage::Save, changed, {}, 0, {}}));
        // (as it arrives, the event loop not running)
        const QDeadlineTimer deadline(5000);
        while (plot.document() != changed && !deadline.hasExpired()) {
            plot.readPendingEdits();
            QThread::msleep(10);
        }
        QCOMPARE(plot.document(), changed);
    }
};

QTEST_MAIN(TestOle)
#include "test_ole.moc"
