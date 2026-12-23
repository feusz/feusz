// SPDX-License-Identifier: GPL-3.0-or-later
// The plot Feusz puts on the clipboard for OLE containers (plan §7.5
// stage 3): its "Embed Source" is loaded by the OLE server's object as a
// container loads it, and its "Object Descriptor" says what it is.
#include "imageclipboard.h"
#include "ole/nativeserver.h"
#include "ole/oleplot.h"
#include "oleclipboard.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>
#include <QElapsedTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <crtdbg.h>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace feusz::ole;
using feusz::app::addOlePlot;
using feusz::app::olePlotFormats;
using feusz::app::renderOlePlot;

namespace {
const QString kDocument = QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                         "Set('width', '12cm')\nSet('height', '6cm')\n"
                                         "Add('label', name='label1', label='copied')\n");

// the EMF the object presents (IDataObject::GetData)
QByteArray presentationOf(IOleObject* object) {
    ComPtr<IDataObject> data;
    if (FAILED(object->QueryInterface(IID_PPV_ARGS(&data))))
        return {};
    FORMATETC format{CF_ENHMETAFILE, nullptr, DVASPECT_CONTENT, -1, TYMED_ENHMF};
    STGMEDIUM medium{};
    if (FAILED(data->GetData(&format, &medium)))
        return {};
    QByteArray bytes(GetEnhMetaFileBits(medium.hEnhMetaFile, 0, nullptr), Qt::Uninitialized);
    GetEnhMetaFileBits(medium.hEnhMetaFile, static_cast<UINT>(bytes.size()),
                       reinterpret_cast<BYTE*>(bytes.data()));
    ReleaseStgMedium(&medium);
    return bytes;
}
} // namespace

class TestOleClipboard : public QObject {
    Q_OBJECT

    // (as Feusz draws it: a picture this server cannot tell from its own)
    QByteArray m_presentation;

private slots:
    void initTestCase() {
        QVERIFY(SUCCEEDED(OleInitialize(nullptr)));
        OlePlot drawn;
        drawn.setDocument(kDocument);
        m_presentation = drawn.enhancedMetafile();
        QVERIFY(isPresentableMetafile(m_presentation));
    }
    void embedSource() {
        QMimeData mime;
        addOlePlot(&mime, kDocument, m_presentation);
        const QList<FORMATETC> formats = olePlotFormats();
        QCOMPARE(formats.size(), 2);
        STGMEDIUM medium{};
        QVERIFY(renderOlePlot(&mime, formats[0], &medium));
        QCOMPARE(medium.tymed, DWORD(TYMED_ISTORAGE));
        CLSID clsid{};
        QCOMPARE(ReadClassStg(medium.pstg, &clsid), S_OK);
        QVERIFY(IsEqualCLSID(clsid, plotClassId));
        // (loaded as a container loads an object it embeds)
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        QCOMPARE(persist->Load(medium.pstg), S_OK);
        SIZEL extent{};
        QCOMPARE(object->GetExtent(DVASPECT_CONTENT, &extent), S_OK);
        QVERIFY(std::abs(extent.cx - 12000) <= 1);
        QVERIFY(std::abs(extent.cy - 6000) <= 1);
        QCOMPARE(presentationOf(object.Get()), m_presentation);
        QCOMPARE(persist->HandsOffStorage(), S_OK);
        ReleaseStgMedium(&medium);
    }

    void objectDescriptor() {
        QMimeData mime;
        addOlePlot(&mime, kDocument, m_presentation);
        STGMEDIUM medium{};
        QVERIFY(renderOlePlot(&mime, olePlotFormats()[1], &medium));
        QCOMPARE(medium.tymed, DWORD(TYMED_HGLOBAL));
        const auto* bytes = static_cast<const char*>(GlobalLock(medium.hGlobal));
        QVERIFY(bytes);
        const auto* descriptor = reinterpret_cast<const OBJECTDESCRIPTOR*>(bytes);
        QCOMPARE(descriptor->cbSize, ULONG(GlobalSize(medium.hGlobal)));
        QVERIFY(IsEqualCLSID(descriptor->clsid, plotClassId));
        QCOMPARE(descriptor->dwDrawAspect, DWORD(DVASPECT_CONTENT));
        const SIZEL extent = metafileExtent(m_presentation);
        QCOMPARE(descriptor->sizel.cx, extent.cx);
        QCOMPARE(descriptor->sizel.cy, extent.cy);
        QCOMPARE(descriptor->dwStatus, plotMiscStatus);
        QCOMPARE(QString::fromWCharArray(
                     reinterpret_cast<const wchar_t*>(bytes + descriptor->dwFullUserTypeName)),
                 QStringLiteral("Feusz Plot"));
        QCOMPARE(QString::fromWCharArray(
                     reinterpret_cast<const wchar_t*>(bytes + descriptor->dwSrcOfCopy)),
                 QStringLiteral("Feusz"));
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }

    // Nothing without a plot, with a picture that cannot be presented, or
    // in a form not offered
    void refused() {
        STGMEDIUM medium{};
        const FORMATETC embed = olePlotFormats()[0];
        QMimeData none;
        QVERIFY(!renderOlePlot(&none, embed, &medium));
        QMimeData unpresentable;
        addOlePlot(&unpresentable, kDocument, QByteArray("not an EMF"));
        QVERIFY(!renderOlePlot(&unpresentable, embed, &medium));
        QMimeData mime;
        addOlePlot(&mime, kDocument, m_presentation);
        FORMATETC other = embed;
        other.tymed = TYMED_HGLOBAL;
        QVERIFY(!renderOlePlot(&mime, other, &medium));
        other = embed;
        other.dwAspect = DVASPECT_ICON;
        QVERIFY(!renderOlePlot(&mime, other, &medium));
        QCOMPARE(medium.tymed, DWORD(TYMED_NULL));
    }
    // A plot larger than OLE plots may be is not added (the copy says so)
    void tooLarge() {
        QMimeData mime;
        QVERIFY(feusz::app::addOlePlot(&mime, kDocument, m_presentation));
        QMimeData large;
        const QString huge = kDocument + QString(feusz::app::olePlotMaxBytes(), QLatin1Char('#'));
        QVERIFY(!feusz::app::addOlePlot(&large, huge, m_presentation));
        QVERIFY(!large.hasFormat(QLatin1String(feusz::app::kOlePlotMimeType)));
        QVERIFY(!feusz::app::addOlePlot(&large, kDocument, QByteArray("not an EMF")));
    }

    // a picture whose frame is wider than a number of 32 bits holds
    void extentLimits() {
        QByteArray emf = m_presentation;
        const auto frame = [&](qint32 left, qint32 top, qint32 right, qint32 bottom) {
            const qint32 f[4] = {left, top, right, bottom};
            std::memcpy(emf.data() + 24, f, sizeof f);
            return feusz::ole::metafileExtent(emf);
        };
        constexpr qint32 least = std::numeric_limits<qint32>::min();
        constexpr qint32 most = std::numeric_limits<qint32>::max();
        QCOMPARE(frame(0, 0, 99, 199).cx, 100);
        QCOMPARE(frame(least, least, most, 0).cx, most);
        QCOMPARE(frame(least, least, most, 0).cy, most);
        QCOMPARE(frame(most, 5, least, 4).cx, 1);
    }

    // What keeps a pasted plot from being edited: told from the server
    // registered, read without waiting
    void serverProblem() {
        using feusz::app::olePlotServerProblem;
        QString other;
        QVERIFY(olePlotServerProblem(QString(), &other).contains(QLatin1String("not registered")));
        QVERIFY(olePlotServerProblem(
                    QStringLiteral("\"C:/no such folder/feusz_ole.exe\" -Embedding"), &other)
                    .contains(QLatin1String("gone")));
        // (this program standing in for the server beside this Feusz)
        const QString self = QCoreApplication::applicationFilePath();
        QVERIFY(
            olePlotServerProblem('"' + self + QStringLiteral("\" -Embedding"), &other).isEmpty());
        QVERIFY(other.isEmpty());
        // another Feusz's server: told where
        const QString elsewhere = QDir(QString::fromLocal8Bit(qgetenv("WINDIR")))
                                      .filePath(QStringLiteral("System32/cmd.exe"));
        QVERIFY(olePlotServerProblem(elsewhere + QStringLiteral(" -Embedding"), &other).isEmpty());
        QCOMPARE(QDir(other), QFileInfo(elsewhere).absoluteDir());
        // a path with spaces, without quotes: as Windows reads it, the
        // first file there is
        QTemporaryDir folder(QDir::tempPath() + QStringLiteral("/feusz ole XXXXXX"));
        const QString spaced = folder.filePath(QStringLiteral("feusz_ole.exe"));
        QFile file(spaced);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        for (const char* rest : {"", " -Embedding"}) {
            other.clear();
            QCOMPARE(olePlotServerProblem(spaced + QLatin1String(rest), &other), QString());
            QCOMPARE(QDir(other), QDir(folder.path()));
        }
        // one that is gone is named whole, and so is one whose quote does
        // not end
        QVERIFY(olePlotServerProblem(QStringLiteral("C:/no such/feusz_ole.exe -Embedding"), &other)
                    .contains(QDir::toNativeSeparators(
                        QStringLiteral("server C:/no such/feusz_ole.exe is"))));
        QCOMPARE(olePlotServerProblem('"' + spaced + QStringLiteral(" -Embedding"), &other),
                 QString());
    }

    // Feusz exits with its plot on the clipboard: Windows keeps the plot
    // (the clipboard is flushed), and nothing fails on the way out (the
    // converters once were destroyed after the platform; Qt asserted).
    // Uses the real clipboard, so it replaces what is on it.
    void copiedThenExit() {
        QProcess feusz;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("windows"));
        feusz.setProcessEnvironment(env);
        feusz.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--copy-and-exit")});
        QVERIFY(feusz.waitForFinished(60000));
        QCOMPARE(feusz.exitStatus(), QProcess::NormalExit);
        QCOMPARE(feusz.exitCode(), 0);
        QVERIFY(IsClipboardFormatAvailable(RegisterClipboardFormatW(L"Embed Source")));
        QVERIFY(IsClipboardFormatAvailable(RegisterClipboardFormatW(L"Object Descriptor")));
        QVERIFY(IsClipboardFormatAvailable(CF_ENHMETAFILE));
    }

    // (also when another program, here this one, opens the clipboard as
    // soon as it changes, and has it open while Feusz exits)
    void copiedThenExitWhileOpen() {
        const auto open = [] {
            for (int i = 0; i < 200; ++i) {
                if (OpenClipboard(nullptr))
                    return true;
                Sleep(5);
            }
            return false;
        };
        QVERIFY(open());
        EmptyClipboard();
        CloseClipboard();
        QProcess feusz;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("windows"));
        feusz.setProcessEnvironment(env);
        const UINT source = RegisterClipboardFormatW(L"Embed Source");
        feusz.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--copy-and-exit")});
        QElapsedTimer timer;
        timer.start();
        while (!IsClipboardFormatAvailable(source) && timer.elapsed() < 30000)
            Sleep(1);
        QVERIFY(open());
        Sleep(600);
        CloseClipboard();
        QVERIFY(feusz.waitForFinished(60000));
        QCOMPARE(feusz.exitCode(), 0);
        QVERIFY(IsClipboardFormatAvailable(source));
        QVERIFY(IsClipboardFormatAvailable(CF_ENHMETAFILE));
    }
};

// As Feusz copies a plot and exits (the child of copiedThenExit)
int copyAndExit(int argc, char** argv) {
    // (a failure is told on stderr, not in a box nobody closes)
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    QApplication app(argc, argv);
    feusz::app::registerOlePlotClipboardFormats();
    feusz::app::registerEmfClipboardFormat();
    OlePlot drawn;
    drawn.setDocument(kDocument);
    auto* mime = new QMimeData;
    addOlePlot(mime, kDocument, drawn.enhancedMetafile());
    mime->setData(QStringLiteral("image/x-emf"), drawn.enhancedMetafile());
    QGuiApplication::clipboard()->setMimeData(mime);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--copy-and-exit") == 0)
        return copyAndExit(argc, argv);
    QApplication app(argc, argv);
    TestOleClipboard test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "test_ole_clipboard.moc"
