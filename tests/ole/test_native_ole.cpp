// SPDX-License-Identifier: GPL-3.0-or-later
// The native OLE server (plan §7.5 stage 3), called as a container calls
// it, in this process: registration, storage, presentation, notices and
// editing (by a stand-in editor: this program, started with --copy, linked
// to the plot as Feusz is: olelink/editlink.h).
#include "ole/nativeserver.h"
#include "ole/oleplot.h"

#include <QThread>
#include <QApplication>
#include <QDataStream>
#include <QFile>
#include <QImage>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <functional>
#include <optional>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace feusz::ole;

class Sink final : public IAdviseSink {
public:
    ULONG refs = 1;
    int changes = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IAdviseSink)
            return E_NOINTERFACE;
        *out = static_cast<IAdviseSink*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    void STDMETHODCALLTYPE OnDataChange(FORMATETC*, STGMEDIUM*) override { ++changes; }
    void STDMETHODCALLTYPE OnViewChange(DWORD, LONG) override { ++changes; }
    void STDMETHODCALLTYPE OnRename(IMoniker*) override {}
    void STDMETHODCALLTYPE OnSave() override {}
    void STDMETHODCALLTYPE OnClose() override {}
};

// A container's site, counting what the object asks of it
class Site final : public IOleClientSite {
public:
    ULONG refs = 1;
    int saves = 0, shows = 0, hides = 0;
    bool failFirstSave = false;
    std::function<void()> onSave; // (what a container may do meanwhile)
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IOleClientSite)
            return E_NOINTERFACE;
        *out = static_cast<IOleClientSite*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs; }
    HRESULT STDMETHODCALLTYPE SaveObject() override {
        ++saves;
        if (onSave)
            std::exchange(onSave, nullptr)();
        return failFirstSave && saves == 1 ? E_FAIL : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMoniker(DWORD, DWORD, IMoniker**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetContainer(IOleContainer**) override { return E_NOINTERFACE; }
    HRESULT STDMETHODCALLTYPE ShowObject() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnShowWindow(BOOL show) override {
        ++(show ? shows : hides);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RequestNewObjectLayout() override { return E_NOTIMPL; }
};

namespace {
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

// the plot in `file`, as this server draws it
QByteArray drawnHere(const QString& file) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    feusz::ole::OlePlot plot;
    plot.setDocument(QString::fromUtf8(f.readAll()));
    return plot.enhancedMetafile();
}

ComPtr<IStorage> newStorage() {
    ComPtr<IStorage> storage;
    StgCreateDocfile(nullptr,
                     STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_DELETEONRELEASE, 0,
                     &storage);
    return storage;
}

// a plot of a 10 cm by 5 cm page, for the stand-in editor to save
QString smallPlot(const QTemporaryDir& dir) {
    const QString file = dir.filePath(QStringLiteral("small.fsz"));
    QFile f(file);
    if (f.open(QIODevice::WriteOnly))
        f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                "Set('width', '10cm')\nSet('height', '5cm')\n"
                "Add('graph', name='graph1')\n");
    return file;
}

// the file the stand-in editor of `source` makes when the plot closes its
// link (as Feusz tells the user)
QString closedMarker(const QString& source) {
    return source + QStringLiteral(".closed");
}

// The EMF of a plot of a 12 cm by 6 cm page with a label: a presentation
// Feusz could have drawn (not the 10 cm by 5 cm plot this server draws)
QByteArray editorsPresentation() {
    feusz::ole::OlePlot plot;
    plot.setDocument(QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Set('width', '12cm')\nSet('height', '6cm')\n"
                                    "Add('label', name='label1')\nSet('label1/label', 'X')\n"));
    return plot.enhancedMetafile();
}

// edits by the stand-in editor: after `delay` ms, `source` saved over the
// plot (and `source`.emf, if there is one, over its presentation first)
// The stand-in editor: linked to the plot, it waits `delay` ms, then saves
// `source` (and `source`.emf as its presentation, if there is one; "-":
// closes without saving) and stays open for 2 s.
void useStandInEditor(const QString& source, int delay) {
    setEditor(QCoreApplication::applicationFilePath(),
              {QStringLiteral("--copy"), source, QString::number(delay)});
}
} // namespace

class TestNativeOle : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QVERIFY(SUCCEEDED(OleInitialize(nullptr))); }
    void cleanupTestCase() { OleUninitialize(); }
    void registration() {
        QTemporaryDir directory;
        QSettings settings(directory.filePath("classes.ini"), QSettings::IniFormat);
        registerNativeServer(settings, QStringLiteral("test server.exe"));
        const QString key = "/CLSID/{070e864c-12a9-4515-838f-455fc402f887}";
        QCOMPARE(settings.value(key + "/LocalServer32/.").toString(),
                 QStringLiteral("\"test server.exe\" -Embedding"));
        QVERIFY(settings.contains(key + "/Insertable/."));
        QVERIFY(!settings.contains(key + "/Control/."));
        QCOMPARE(settings.value(key + "/InprocHandler32/.").toString(), "ole32.dll");
        QCOMPARE(settings.value(key + "/AuxUserType/3/.").toString(), "Feusz");
        // what OLE tells of the object while feusz_ole is not running
        QCOMPARE(settings.value(key + "/MiscStatus/.").toString(), QString::number(plotMiscStatus));
        QCOMPARE(settings.value(key + "/DataFormats/GetSet/0/.").toString(), "14,1,64,1");
        QCOMPARE(settings.value(key + "/DataFormats/GetSet/1/.").toString(), "3,1,32,1");
        unregisterNativeServer(settings);
        QVERIFY(settings.allKeys().isEmpty());
        // what the ActiveQt prototype registered (its class name was still
        // listed by Insert > Object) goes on registering and unregistering
        for (const QString& legacy :
             {QStringLiteral("/feusz_ole.feuszoleFeuszPlot.1/Insertable/."),
              QStringLiteral("/TypeLib/{0329cf94-1b59-4882-8a44-c52a312215fe}/1.0/."),
              QStringLiteral("/AppID/feusz_ole.EXE/AppID")}) {
            settings.setValue(legacy, QStringLiteral("x"));
            registerNativeServer(settings, QStringLiteral("test server.exe"));
            QVERIFY(!settings.contains(legacy));
            settings.setValue(legacy, QStringLiteral("x"));
            unregisterNativeServer(settings);
            QVERIFY(settings.allKeys().isEmpty());
        }
    }
    void roundTrip() {
        ComPtr<IOleObject> original;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&original)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(original.As(&persist), S_OK);
        ComPtr<IStorage> storage;
        QCOMPARE(StgCreateDocfile(nullptr,
                                  STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE |
                                      STGM_DELETEONRELEASE,
                                  0, &storage),
                 S_OK);
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        // the size is the page's (Veusz' default page: 15 cm square), and
        // fixed: a container scales the presentation instead
        SIZEL size{};
        QCOMPARE(original->GetExtent(DVASPECT_CONTENT, &size), S_OK);
        QCOMPARE(size.cx, 15000);
        QCOMPARE(size.cy, 15000);
        QCOMPARE(original->SetExtent(DVASPECT_CONTENT, &size), S_OK);
        SIZEL resized{12000, 8000};
        QCOMPARE(original->SetExtent(DVASPECT_CONTENT, &resized), E_FAIL);
        QCOMPARE(original->GetExtent(DVASPECT_CONTENT, &resized), S_OK);
        QCOMPARE(resized.cx, size.cx);
        QCOMPARE(persist->IsDirty(), S_OK);
        QCOMPARE(persist->Save(storage.Get(), TRUE), S_OK);
        QCOMPARE(persist->SaveCompleted(nullptr), S_OK);
        QCOMPARE(persist->IsDirty(), S_FALSE);
        ComPtr<IOleObject> restored;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&restored)), S_OK);
        ComPtr<IPersistStorage> other;
        QCOMPARE(restored.As(&other), S_OK);
        QCOMPARE(other->Load(storage.Get()), S_OK);
        SIZEL actual{};
        QCOMPARE(restored->GetExtent(DVASPECT_CONTENT, &actual), S_OK);
        QCOMPARE(actual.cx, size.cx);
        QCOMPARE(actual.cy, size.cy);
        ComPtr<IDataObject> data;
        QCOMPARE(restored.As(&data), S_OK);
        FORMATETC format{CF_ENHMETAFILE, nullptr, DVASPECT_CONTENT, -1, TYMED_ENHMF};
        STGMEDIUM medium{};
        QCOMPARE(data->GetData(&format, &medium), S_OK);
        QVERIFY(GetEnhMetaFileBits(medium.hEnhMetaFile, 0, nullptr) > 1000);
        ENHMETAHEADER header{};
        QVERIFY(GetEnhMetaFileHeader(medium.hEnhMetaFile, sizeof(header), &header));
        // (the frame inclusive: one less)
        QCOMPARE(header.rclFrame.right + 1, size.cx);
        QCOMPARE(header.rclFrame.bottom + 1, size.cy);
        // Exercise actual GDI playback, including the right edge. An inconsistent
        // frame/reference-device resolution silently crops the presentation.
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth = 400;
        bitmap.bmiHeader.biHeight = -300;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP dib = CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0);
        QVERIFY(dib);
        const HGDIOBJ previous = SelectObject(dc, dib);
        RECT rectangle{0, 0, 400, 300};
        FillRect(dc, &rectangle, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        QVERIFY(PlayEnhMetaFile(dc, medium.hEnhMetaFile, &rectangle));
        GdiFlush();
        QImage image(static_cast<uchar*>(pixels), 400, 300, QImage::Format_RGB32);
        int rightInk = 0;
        for (int y = 5; y < 260; ++y)
            for (int x = 390; x < 400; ++x)
                rightInk += qGray(image.pixel(x, y)) < 128;
        SelectObject(dc, previous);
        DeleteObject(dib);
        DeleteDC(dc);
        QVERIFY2(rightInk > 100, "Right axis was cropped during EMF playback");
        ReleaseStgMedium(&medium);
        format.cfFormat = CF_METAFILEPICT;
        format.tymed = TYMED_MFPICT;
        QCOMPARE(data->GetData(&format, &medium), S_OK);
        auto* picture = static_cast<METAFILEPICT*>(GlobalLock(medium.hMetaFilePict));
        QVERIFY(picture);
        QVERIFY(GetMetaFileBitsEx(picture->hMF, 0, nullptr) > 1000);
        QCOMPARE(picture->xExt, size.cx);
        GlobalUnlock(medium.hMetaFilePict);
        ReleaseStgMedium(&medium);
        format.tymed = TYMED_HGLOBAL;
        QCOMPARE(data->QueryGetData(&format), DV_E_TYMED);
        format.dwAspect = DVASPECT_ICON;
        QCOMPARE(data->QueryGetData(&format), DV_E_DVASPECT);
        QCOMPARE(persist->HandsOffStorage(), S_OK);
    }
    // The document's stream carries its format's version: plots stored
    // before there were versions are read, and ones of a newer format are
    // refused as such
    void formatVersions() {
        const QString document = QStringLiteral("Add('page', name='page1', autoadd=False)\n");
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(writePlot(storage.Get(), {document, {}, {9000, 4000}}), S_OK);
        const auto header = [&] {
            ComPtr<IStream> stream;
            QByteArray bytes(8, Qt::Uninitialized);
            if (FAILED(storage->OpenStream(L"FeuszDocument", nullptr,
                                           STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream)) ||
                FAILED(stream->Read(bytes.data(), 8, nullptr)))
                return QByteArray();
            return bytes;
        };
        QCOMPARE(header(), QByteArray("FSZV\0\0\0\x02", 8));
        StoredPlot read;
        QCOMPARE(readPlot(storage.Get(), read), S_OK);
        QCOMPARE(read.document, document);
        QCOMPARE(read.extent.cx, 9000);
        QCOMPARE(read.presentation, QByteArray());
        const auto store = [&](quint32 magic, std::optional<quint32> version) {
            QByteArray bytes;
            QDataStream output(&bytes, QIODevice::WriteOnly);
            output.setVersion(QDataStream::Qt_6_8);
            output << magic;
            if (version)
                output << *version;
            output << qint32(9000) << qint32(4000) << document.toUtf8();
            ComPtr<IStream> stream;
            return SUCCEEDED(storage->CreateStream(
                       L"FeuszDocument", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                       &stream)) &&
                   SUCCEEDED(stream->Write(bytes.constData(), ULONG(bytes.size()), nullptr));
        };
        QVERIFY(store(0x46535a31, std::nullopt)); // ("FSZ1", unversioned)
        read = {};
        QCOMPARE(readPlot(storage.Get(), read), S_OK);
        QCOMPARE(read.document, document);
        QVERIFY(store(0x46535a56, plotFormatVersion + 1));
        QCOMPARE(readPlot(storage.Get(), read), STG_E_OLDDLL);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&persist)), S_OK);
        QCOMPARE(persist->Load(storage.Get()), STG_E_OLDDLL);
        QVERIFY(store(0x46535a56, 1));
        QCOMPARE(readPlot(storage.Get(), read), STG_E_INVALIDHEADER);
    }
    void malformedStorage() {
        ComPtr<IPersistStorage> persist;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&persist)), S_OK);
        ComPtr<IStorage> storage;
        QCOMPARE(StgCreateDocfile(nullptr,
                                  STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE |
                                      STGM_DELETEONRELEASE,
                                  0, &storage),
                 S_OK);
        ComPtr<IStream> stream;
        QCOMPARE(storage->CreateStream(L"FeuszDocument",
                                       STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                       &stream),
                 S_OK);
        const char bad[] = "bad";
        QCOMPARE(stream->Write(bad, sizeof(bad), nullptr), S_OK);
        stream.Reset();
        QCOMPARE(persist->Load(storage.Get()), STG_E_INVALIDHEADER);
        // Valid framing must not turn embedded text into an executable Python program.
        QByteArray bytes;
        QDataStream output(&bytes, QIODevice::WriteOnly);
        output.setVersion(QDataStream::Qt_6_8);
        output << quint32(0x46535a31) << qint32(10000) << qint32(10000)
               << QByteArray("import os\nos.system('echo unsafe')\n");
        QCOMPARE(storage->CreateStream(L"FeuszDocument",
                                       STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                       &stream),
                 S_OK);
        QCOMPARE(stream->Write(bytes.constData(), static_cast<ULONG>(bytes.size()), nullptr), S_OK);
        stream.Reset();
        QCOMPARE(persist->Load(storage.Get()), STG_E_INVALIDHEADER);
        // A tiny file advertising a huge string must be rejected before allocation.
        bytes.resize(16);
        bytes[12] = char(0x7f);
        bytes[13] = bytes[14] = bytes[15] = char(-1);
        QCOMPARE(storage->CreateStream(L"FeuszDocument",
                                       STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                       &stream),
                 S_OK);
        QCOMPARE(stream->Write(bytes.constData(), static_cast<ULONG>(bytes.size()), nullptr), S_OK);
        stream.Reset();
        QCOMPARE(persist->Load(storage.Get()), STG_E_INVALIDHEADER);
        // A plot without its document (Feusz always writes one) is damaged:
        // refused, not shown as a new plot that the next save would keep
        QCOMPARE(writePlot(storage.Get(), {QString(), QByteArray(), {10000, 10000}}), S_OK);
        QCOMPARE(persist->Load(storage.Get()), STG_E_INVALIDHEADER);
        // and a stream of no bytes
        QCOMPARE(storage->CreateStream(L"FeuszDocument",
                                       STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                       &stream),
                 S_OK);
        stream.Reset();
        QCOMPARE(persist->Load(storage.Get()), STG_E_INVALIDHEADER);
    }
    void notifications() {
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IViewObject2> view;
        QCOMPARE(object.As(&view), S_OK);
        Sink sink;
        QCOMPARE(view->SetAdvise(DVASPECT_CONTENT, ADVF_PRIMEFIRST | ADVF_ONLYONCE, &sink), S_OK);
        QCOMPARE(sink.changes, 1);
        QCOMPARE(sink.refs, 1UL);
        ComPtr<IDataObject> data;
        QCOMPARE(object.As(&data), S_OK);
        FORMATETC format{CF_ENHMETAFILE, nullptr, DVASPECT_CONTENT, -1, TYMED_ENHMF};
        DWORD connection = 0;
        QCOMPARE(data->DAdvise(&format, ADVF_NODATA, &sink, &connection), S_OK);
        QCOMPARE(sink.refs, 2UL);
        QCOMPARE(data->DUnadvise(connection), S_OK);
        QCOMPARE(sink.refs, 1UL);
    }

    // Opening a plot starts its editor; each save there updates the
    // object (a new size included) and asks the container to save it, and
    // the editor's end does too
    // Editing again, the same object: each session's saves are read, and
    // the presentation with them
    void editingAgain() {
        QTemporaryDir dir;
        const QString first = smallPlot(dir);
        const QString second = dir.filePath(QStringLiteral("second.fsz"));
        {
            QFile f(second);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Set('width', '8cm')\nSet('height', '4cm')\n");
        }
        const QByteArray presentation = editorsPresentation();
        {
            QFile f(second + QStringLiteral(".emf"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(presentation);
        }
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        Site site;
        SIZEL size{};
        // (first: no presentation, drawn here; then the editor's, 12 cm)
        useStandInEditor(first, 300);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QTRY_COMPARE_WITH_TIMEOUT(site.hides, 1, 20000);
        QCOMPARE(object->GetExtent(DVASPECT_CONTENT, &size), S_OK);
        QCOMPARE(size.cx, 10000);
        const int saves = site.saves;
        useStandInEditor(second, 300);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        // (read when saved, while the editor is still open)
        QTRY_VERIFY_WITH_TIMEOUT(site.saves > saves, 20000);
        QCOMPARE(site.hides, 1);
        QCOMPARE(presentationOf(object.Get()), presentation);
        QTRY_COMPARE_WITH_TIMEOUT(site.hides, 2, 20000);
        QCOMPARE(object->GetExtent(DVASPECT_CONTENT, &size), S_OK);
        QCOMPARE(size.cx, 12000);
        QCOMPARE(object->Close(OLECLOSE_NOSAVE), S_OK);
        setEditor({});
    }

    void retryRejectedSave() {
        QTemporaryDir dir;
        const QString path = smallPlot(dir);
        Site site;
        site.failFirstSave = true;
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        QCOMPARE(persist->Save(storage.Get(), TRUE), S_OK);
        QCOMPARE(persist->SaveCompleted(nullptr), S_OK);
        QCOMPARE(persist->IsDirty(), S_FALSE);
        useStandInEditor(path, 0);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QTRY_COMPARE_WITH_TIMEOUT(site.hides, 1, 20000);
        setEditor({});
        QVERIFY(QFile::exists(path + QStringLiteral(".retried")));
        QVERIFY(site.saves >= 2);
        // The test site accepts the retry but has not called SaveCompleted.
        QCOMPARE(persist->IsDirty(), S_OK);
        QCOMPARE(object->Close(OLECLOSE_NOSAVE), S_OK);
    }

    void editing() {
        QTemporaryDir dir;
        useStandInEditor(smallPlot(dir), 0);
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        QCOMPARE(persist->Save(storage.Get(), TRUE), S_OK);
        Site site;
        Sink sink;
        DWORD connection = 0;
        QCOMPARE(object->Advise(&sink, &connection), S_OK);
        QCOMPARE(object->SetHostNames(L"Microsoft Word", L"Document1"), S_OK);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QCOMPARE(site.shows, 1);
        QTRY_COMPARE_WITH_TIMEOUT(site.hides, 1, 20000);
        QVERIFY(site.saves >= 1);
        SIZEL size{};
        QCOMPARE(object->GetExtent(DVASPECT_CONTENT, &size), S_OK);
        QCOMPARE(size.cx, 10000);
        QCOMPARE(size.cy, 5000);
        QCOMPARE(presentationOf(object.Get()), drawnHere(smallPlot(dir)));
        // (what the plot is in, told to the editor)
        QFile host(smallPlot(dir) + QStringLiteral(".host"));
        QVERIFY(host.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(host.readAll()), QStringLiteral("Document1 - Microsoft Word"));
        // (changed during the container's save, which still needs another)
        QCOMPARE(persist->SaveCompleted(nullptr), S_OK);
        QCOMPARE(persist->IsDirty(), S_OK);
        QCOMPARE(object->Unadvise(connection), S_OK);
        QCOMPARE(object->Close(OLECLOSE_NOSAVE), S_OK);
        object.Reset();
        persist.Reset();
        QCOMPARE(site.refs, 1UL);
        setEditor({});
    }

    // (plan §7.5, option A) The editor's presentation: what the plot
    // shows and keeps, at its size; Feusz' saves without one are drawn here
    void editorsPresentationShown() {
        QTemporaryDir dir;
        const QString source = smallPlot(dir);
        const QByteArray presentation = editorsPresentation();
        QVERIFY(feusz::ole::isPresentableMetafile(presentation));
        QFile emf(source + QStringLiteral(".emf"));
        QVERIFY(emf.open(QIODevice::WriteOnly));
        emf.write(presentation);
        emf.close();
        useStandInEditor(source, 0);
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        Site site;
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QTRY_COMPARE_WITH_TIMEOUT(site.hides, 1, 20000);
        QCOMPARE(presentationOf(object.Get()), presentation);
        SIZEL size{};
        QCOMPARE(object->GetExtent(DVASPECT_CONTENT, &size), S_OK);
        QCOMPARE(size.cx, 12000);
        QCOMPARE(size.cy, 6000);
        // kept in the container's storage
        QCOMPARE(persist->Save(storage.Get(), TRUE), S_OK);
        QCOMPARE(persist->SaveCompleted(nullptr), S_OK);
        QCOMPARE(object->Close(OLECLOSE_NOSAVE), S_OK);
        ComPtr<IOleObject> restored;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&restored)), S_OK);
        ComPtr<IPersistStorage> other;
        QCOMPARE(restored.As(&other), S_OK);
        QCOMPARE(other->Load(storage.Get()), S_OK);
        QCOMPARE(presentationOf(restored.Get()), presentation);
        // kept when edited, and when the editor is closed without saving
        useStandInEditor(QStringLiteral("-"), 1000);
        Site again;
        QCOMPARE(restored->DoVerb(OLEIVERB_PRIMARY, nullptr, &again, 0, nullptr, nullptr), S_OK);
        QTest::qWait(300);
        QCOMPARE(presentationOf(restored.Get()), presentation);
        QTRY_COMPARE_WITH_TIMEOUT(again.hides, 1, 20000);
        QCOMPARE(presentationOf(restored.Get()), presentation);
        // one that cannot be presented is drawn here instead
        ComPtr<IStream> stream;
        QCOMPARE(storage->CreateStream(L"FeuszPresentation",
                                       STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0,
                                       &stream),
                 S_OK);
        QCOMPARE(stream->Write("bad", 3, nullptr), S_OK);
        stream.Reset();
        QCOMPARE(other->Load(storage.Get()), S_OK);
        QCOMPARE(presentationOf(restored.Get()), drawnHere(smallPlot(dir)));
        // a plot without one keeps none
        QCOMPARE(other->Save(storage.Get(), TRUE), S_OK);
        QCOMPARE(storage->OpenStream(L"FeuszPresentation", nullptr,
                                     STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream),
                 STG_E_FILENOTFOUND);
        setEditor({});
    }

    // The container closing a plot while it is being edited: the object
    // lets go of the container, which later edits do not reach, and closes
    // the link (Feusz tells the user)
    void closedWhileEditing() {
        QTemporaryDir dir;
        useStandInEditor(smallPlot(dir), 1500);
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IPersistStorage> persist;
        QCOMPARE(object.As(&persist), S_OK);
        ComPtr<IStorage> storage = newStorage();
        QCOMPARE(persist->InitNew(storage.Get()), S_OK);
        Site site;
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        // (once the editor is linked)
        QTest::qWait(500);
        QVERIFY(!QFile::exists(closedMarker(smallPlot(dir))));
        QCOMPARE(object->Close(OLECLOSE_SAVEIFDIRTY), S_OK);
        const int saves = site.saves;
        QCOMPARE(saves, 1); // (new, so dirty)
        QCOMPARE(site.refs, 1UL);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(closedMarker(smallPlot(dir))), 10000);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr),
                 OLE_E_NOTRUNNING);
        object.Reset();
        persist.Reset();
        // (no save after the close, and no end)
        QTest::qWait(3000);
        QCOMPARE(site.saves, saves);
        QCOMPARE(site.hides, 0);
        setEditor({});
    }

    // A container that closes and lets go of the plot while it is asked to
    // save it: on an edit, and when the editor ends
    void closedDuringSave() {
        for (const bool atTheEnd : {false, true}) {
            QTemporaryDir dir;
            const QString source = smallPlot(dir);
            useStandInEditor(atTheEnd ? QStringLiteral("-") : source, 200);
            ComPtr<IOleObject> object;
            QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
            Site site;
            QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
            bool gone = false;
            site.onSave = [&] {
                object->Close(OLECLOSE_NOSAVE);
                object->SetClientSite(nullptr);
                object.Reset();
                gone = true;
            };
            QTRY_VERIFY_WITH_TIMEOUT(gone, 20000);
            QCOMPARE(site.saves, 1);
            QTRY_COMPARE_WITH_TIMEOUT(site.refs, 1UL, 5000);
            // (until the editor has ended too)
            QTest::qWait(2500);
            QCOMPARE(site.saves, 1);
            QCOMPARE(site.refs, 1UL);
        }
        setEditor({});
    }

    // Closed without saving: an edit that has arrived, not yet handled, is
    // not saved either
    void closedWithoutSaving() {
        QTemporaryDir dir;
        useStandInEditor(smallPlot(dir), 1000);
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        Site site;
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QTest::qWait(600);      // (linked)
        QThread::msleep(1500);  // (the save arrives)
        QCOMPARE(site.saves, 0);
        QCOMPARE(object->Close(OLECLOSE_NOSAVE), S_OK);
        QCOMPARE(site.saves, 0);
        QCOMPARE(site.refs, 1UL);
        object.Reset();
        QTest::qWait(300);
        QCOMPARE(site.saves, 0);
        setEditor({});
    }

    // A container ending while the plot is edited (it crashed, or was
    // ended): let go of at once, and the link closed (Feusz tells the
    // user), without waiting for COM to find the container gone
    void containerEnded() {
        QTemporaryDir dir;
        useStandInEditor(smallPlot(dir), 5000);
        QProcess container;
        container.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--wait")});
        QVERIFY(container.waitForStarted(5000));
        setContainerProcess(DWORD(container.processId()));
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        Site site;
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        setContainerProcess(0);
        QTest::qWait(500);
        QVERIFY(!QFile::exists(closedMarker(smallPlot(dir))));
        container.kill();
        QVERIFY(container.waitForFinished(5000));
        // (well before the editor would save, 5 s on)
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(closedMarker(smallPlot(dir))), 3000);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr),
                 OLE_E_NOTRUNNING);
        QCOMPARE(site.saves, 0);
        QCOMPARE(site.refs, 1UL);
        object.Reset();
        setEditor({});
    }

    // A container done with the plot without closing it: its last strong
    // connection going (IExternalConnection) is taken as closing
    void releasedWhileEditing() {
        QTemporaryDir dir;
        useStandInEditor(smallPlot(dir), 1500);
        ComPtr<IOleObject> object;
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        ComPtr<IExternalConnection> connection;
        QCOMPARE(object.As(&connection), S_OK);
        QCOMPARE(connection->AddConnection(EXTCONN_STRONG, 0), 1UL);
        Site site;
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr), S_OK);
        QCOMPARE(connection->AddConnection(EXTCONN_WEAK, 0), 1UL);
        QCOMPARE(connection->ReleaseConnection(EXTCONN_STRONG, 0, TRUE), 0UL);
        QCOMPARE(site.refs, 1UL);
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(closedMarker(smallPlot(dir))), 10000);
        QCOMPARE(object->DoVerb(OLEIVERB_PRIMARY, nullptr, &site, 0, nullptr, nullptr),
                 OLE_E_NOTRUNNING);
        connection.Reset();
        object.Reset();
        QTest::qWait(3000);
        QCOMPARE(site.saves, 0);
        // (not editing: the connections going changes nothing)
        QCOMPARE(createPlotObject(IID_PPV_ARGS(&object)), S_OK);
        QCOMPARE(object.As(&connection), S_OK);
        QCOMPARE(connection->AddConnection(EXTCONN_STRONG, 0), 1UL);
        QCOMPARE(connection->ReleaseConnection(EXTCONN_STRONG, 0, TRUE), 0UL);
        setEditor({});
    }
    // A container lets the server go and makes a plot at once: the server
    // must not end under it. Without a new plot it ends. (Last: this
    // process is a server from here on.)
    void unlockedServer() {
        DWORD cookie = 0;
        QCOMPARE(registerPlotFactory(&cookie), S_OK);
        ComPtr<IClassFactory> factory;
        QCOMPARE(CoGetClassObject(plotClassId, CLSCTX_INPROC_SERVER, nullptr,
                                  IID_PPV_ARGS(&factory)),
                 S_OK);
        const auto ended = [](const std::function<void()>& calls) {
            QTimer late;
            late.setSingleShot(true);
            QObject::connect(&late, &QTimer::timeout, qApp, [] { QCoreApplication::exit(7); });
            late.start(1500);
            QTimer::singleShot(0, qApp, calls);
            return QCoreApplication::exec() != 7;
        };
        ComPtr<IOleObject> object;
        QVERIFY(!ended([&] {
            factory->LockServer(TRUE);
            factory->LockServer(FALSE);
            factory->CreateInstance(nullptr, IID_PPV_ARGS(&object));
        }));
        QVERIFY(object);
        QVERIFY(ended([&] { object.Reset(); }));
        QVERIFY(ended([&] {
            factory->LockServer(TRUE);
            factory->LockServer(FALSE);
        }));
        factory.Reset();
        CoRevokeClassObject(cookie);
    }
};
namespace {
// The stand-in editor (see useStandInEditor): --copy <source> <delay ms>
// --ole-edit <name> --ole-key <key>. Writes what the plot is in to
// <source>.host, and <source>.closed if the plot closes the link.
int standIn(const QString& source, int delay, const QString& name, const QString& key) {
    const auto closed = [&] {
        QFile marker(closedMarker(source));
        if (source != QLatin1String("-") && marker.open(QIODevice::WriteOnly))
            marker.write("closed");
        return 3;
    };
    auto* socket = new QLocalSocket;
    socket->connectToServer(name);
    if (!socket->waitForConnected(10000)) {
        delete socket;
        return closed();
    }
    EditChannel link(socket);
    std::optional<EditMessage> plot;
    if (link.send({EditMessage::Hello, key, {}, editLinkVersion, {}}))
        plot = link.waitForMessage(10000);
    if (!plot || plot->type != EditMessage::Plot)
        return closed();
    if (source != QLatin1String("-"))
        if (QFile host(source + QStringLiteral(".host")); host.open(QIODevice::WriteOnly))
            host.write(plot->note.toUtf8());
    link.waitForMessage(delay);
    if (!link.isOpen())
        return closed();
    if (source == QLatin1String("-"))
        return 0; // (closed without saving)
    QFile document(source), emf(source + QStringLiteral(".emf"));
    if (!document.open(QIODevice::ReadOnly))
        return 1;
    const QByteArray presentation = emf.open(QIODevice::ReadOnly) ? emf.readAll() : QByteArray();
    std::optional<EditMessage> saved;
    const EditMessage request{EditMessage::Save, QString::fromUtf8(document.readAll()),
                              presentation, 0, {}};
    if (link.send(request))
        saved = link.waitForMessage(10000);
    if (!saved)
        return closed();
    if (saved->type == EditMessage::Saved && !saved->value && !saved->note.isEmpty()) {
        if (!link.send(request))
            return closed();
        saved = link.waitForMessage(10000);
        if (!saved || saved->type != EditMessage::Saved || !saved->value)
            return 1;
        QFile marker(source + QStringLiteral(".retried"));
        if (!marker.open(QIODevice::WriteOnly))
            return 1;
    }
    if (saved->type != EditMessage::Saved || !saved->value)
        return 1;
    // (open a while after saving, as Feusz would be)
    link.waitForMessage(2000);
    return link.isOpen() ? 0 : closed();
}
} // namespace

int main(int argc, char** argv) {
    // (a stand-in container: a process to end)
    if (argc == 2 && QByteArray(argv[1]) == "--wait") {
        Sleep(60000);
        return 0;
    }
    if (argc == 8 && QByteArray(argv[1]) == "--copy" && QByteArray(argv[4]) == "--ole-edit" &&
        QByteArray(argv[6]) == "--ole-key") {
        QCoreApplication app(argc, argv);
        return standIn(QString::fromLocal8Bit(argv[2]), QByteArray(argv[3]).toInt(),
                       QString::fromLocal8Bit(argv[5]), QString::fromLocal8Bit(argv[7]));
    }
    QApplication app(argc, argv);
    TestNativeOle test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_native_ole.moc"
