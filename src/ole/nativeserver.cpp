// SPDX-License-Identifier: GPL-3.0-or-later
#include "ole/nativeserver.h"

#include "ole/oleplot.h"

#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QTimer>
#include <QWinEventNotifier>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <shlobj.h>
#include <utility>
#include <vector>
#include <wrl/client.h>

namespace feusz::ole {
namespace {
constexpr auto classKey = "/CLSID/{070e864c-12a9-4515-838f-455fc402f887}";
constexpr auto progId = "/Feusz.Plot.1";
bool runningServer = false;
QString editorProgram;
QStringList editorArguments;
DWORD containerOverride = 0;

// The process of the container calling, or 0 if not known (a call from
// this process): CoGetCallerTID gives the calling thread (S_FALSE: of
// another process), whose process is then asked
DWORD callerProcess() {
    if (containerOverride)
        return containerOverride;
    DWORD threadId = 0;
    if (CoGetCallerTID(&threadId) != S_FALSE || !threadId)
        return 0;
    const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, threadId);
    if (!thread)
        return 0;
    const DWORD processId = GetProcessIdOfThread(thread);
    CloseHandle(thread);
    return processId == GetCurrentProcessId() ? 0 : processId;
}

// Counts an object or a lock less. The server ends when none is left, a
// moment later: a request may be on its way.
void releaseServer() {
    if (CoReleaseServerProcess() == 0 && runningServer)
        QTimer::singleShot(250, QCoreApplication::instance(), [] {
            // New activation may have arrived while the shutdown was queued.
            if (CoAddRefServerProcess() == 1)
                QCoreApplication::quit();
            CoReleaseServerProcess();
        });
}

// What the ActiveQt prototype registered (its ProgIDs, type library,
// application and interfaces), under the same CLSID
constexpr const char* legacyKeys[] = {
    "/feusz_ole.feuszoleFeuszPlot",
    "/feusz_ole.feuszoleFeuszPlot.1",
    "/TypeLib/{0329cf94-1b59-4882-8a44-c52a312215fe}",
    "/AppID/{6988fe6c-8db1-4b8b-a840-7476b742a3fc}",
    "/AppID/feusz_ole.EXE",
    "/Interface/{f199a596-9471-45c9-9794-3dc286de6dcf}",
    "/Interface/{31d4c07f-4fd0-4cba-90b4-521ad8477b6a}",
};

template <typename T> void replace(T*& target, T* value) {
    if (value)
        value->AddRef();
    if (target)
        target->Release();
    target = value;
}

using Microsoft::WRL::ComPtr;

// (While a call to the container lasts, the container may call back: set
// another site, close the object or let go of it. So the object and what
// is called are held meanwhile, and the members looked at again after.)
class PlotObject final : public IOleObject,
                         public IDataObject,
                         public IPersistStorage,
                         public IViewObject2,
                         public IExternalConnection {
public:
    PlotObject() {
        CoAddRefServerProcess();
        QObject::connect(&plot, &OlePlot::documentEdited, &plot, [this] {
            const ComPtr<IOleObject> keep(this);
            trace(QStringLiteral("edited%1").arg(closed ? QStringLiteral(" (closed)") : QString()));
            ++revision;
            dirty = true;
            if (!closed)
                notify();
        });
        plot.setHostSave([this] {
            if (closed || !site)
                return false;
            const ComPtr<IOleObject> keep(this);
            const ComPtr<IOleClientSite> host(site);
            const auto requested = revision;
            const HRESULT result = host->SaveObject();
            return SUCCEEDED(result) && !closed && revision == requested;
        });
    }
    ~PlotObject() {
        unwatchContainer();
        replace(site, static_cast<IOleClientSite*>(nullptr));
        replace(storage, static_cast<IStorage*>(nullptr));
        replace(oleAdvice, static_cast<IOleAdviseHolder*>(nullptr));
        replace(dataAdvice, static_cast<IDataAdviseHolder*>(nullptr));
        replace(viewAdvice, static_cast<IAdviseSink*>(nullptr));
        releaseServer();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == IID_IOleObject)
            *out = static_cast<IOleObject*>(this);
        else if (iid == IID_IDataObject)
            *out = static_cast<IDataObject*>(this);
        else if (iid == IID_IPersist || iid == IID_IPersistStorage)
            *out = static_cast<IPersistStorage*>(this);
        else if (iid == IID_IViewObject || iid == IID_IViewObject2)
            *out = static_cast<IViewObject2*>(this);
        else if (iid == IID_IExternalConnection)
            *out = static_cast<IExternalConnection*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE SetClientSite(IOleClientSite* value) override {
        trace(QStringLiteral("SetClientSite %1").arg(value ? "site" : "null"));
        replace(site, value);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClientSite(IOleClientSite** out) override {
        if (!out)
            return E_POINTER;
        *out = site;
        if (site)
            site->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetHostNames(LPCOLESTR application, LPCOLESTR document) override {
        // (told to Feusz when it edits the plot: "Document1 - Microsoft Word")
        const QString app = application ? QString::fromWCharArray(application) : QString();
        const QString doc = document ? QString::fromWCharArray(document) : QString();
        plot.setHostName(doc.isEmpty() || app.isEmpty() ? doc + app
                                                        : doc + QStringLiteral(" - ") + app);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(DWORD option) override {
        trace(QStringLiteral("Close %1%2").arg(option).arg(editor ? " (editing)" : ""));
        const ComPtr<IOleObject> keep(this);
        // (an edit saved just now, not yet handled)
        if (editor && option != OLECLOSE_NOSAVE)
            plot.readPendingEdits();
        if (option != OLECLOSE_NOSAVE && dirty && site) {
            const HRESULT hr = ComPtr<IOleClientSite>(site)->SaveObject();
            if (FAILED(hr))
                return hr;
        }
        if (oleAdvice)
            ComPtr<IOleAdviseHolder>(oleAdvice)->SendOnClose();
        if (editor && !closed)
            detach();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMoniker(DWORD, IMoniker*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetMoniker(DWORD, DWORD, IMoniker** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return OLE_E_CANT_BINDTOSOURCE;
    }
    HRESULT STDMETHODCALLTYPE InitFromData(IDataObject*, BOOL, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetClipboardData(DWORD, IDataObject** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DoVerb(LONG verb, LPMSG, IOleClientSite* active, LONG, HWND,
                                     LPCRECT) override {
        trace(QStringLiteral("DoVerb %1").arg(verb));
        if (verb == OLEIVERB_HIDE)
            return S_OK;
        if (verb != OLEIVERB_PRIMARY && verb != OLEIVERB_SHOW && verb != OLEIVERB_OPEN)
            return OLEOBJ_E_INVALIDVERB;
        if (closed)
            return OLE_E_NOTRUNNING;
        if (active)
            SetClientSite(active);
        if (editor)
            return S_OK;
        if (!plot.edit())
            return E_FAIL;
        watchContainer(callerProcess());
        editor = new QProcess(&plot);
        // (kept until its editor exits)
        AddRef();
        QObject::connect(editor, &QProcess::finished, &plot, [this](int, QProcess::ExitStatus) {
            trace(QStringLiteral("editor finished"));
            // (the reference taken when it was started; the process, which
            // is telling this, must not go with the object)
            ComPtr<IOleObject> started;
            started.Attach(this);
            plot.readPendingEdits();
            QProcess* ended = std::exchange(editor, nullptr);
            ended->setParent(nullptr);
            ended->deleteLater();
            plot.endEdit();
            unwatchContainer();
            if (const ComPtr<IOleClientSite> host(site); host) {
                host->SaveObject();
                host->OnShowWindow(FALSE);
            }
        });
        if (editorProgram.isEmpty())
            editor->start(QDir(QCoreApplication::applicationDirPath()).filePath("feusz.exe"),
                          plot.editorArguments());
        else
            editor->start(editorProgram, editorArguments + plot.editorArguments());
        if (!editor->waitForStarted(5000)) {
            plot.endEdit();
            unwatchContainer();
            delete editor;
            editor = nullptr;
            Release();
            return E_FAIL;
        }
        const ComPtr<IOleObject> keep(this);
        if (const ComPtr<IOleClientSite> host(site); host) {
            host->ShowObject();
            host->OnShowWindow(TRUE);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumVerbs(IEnumOLEVERB** out) override {
        return OleRegEnumVerbs(plotClassId, out);
    }
    HRESULT STDMETHODCALLTYPE Update() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE IsUpToDate() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetUserClassID(CLSID* out) override { return GetClassID(out); }
    HRESULT STDMETHODCALLTYPE GetUserType(DWORD, LPOLESTR* out) override {
        if (!out)
            return E_POINTER;
        constexpr wchar_t name[] = L"Feusz Plot";
        *out = static_cast<wchar_t*>(CoTaskMemAlloc(sizeof(name)));
        if (!*out)
            return E_OUTOFMEMORY;
        std::memcpy(*out, name, sizeof(name));
        return S_OK;
    }
    // The object's size is its page's (owner's decision, 2026-12-07): a
    // container resizing it scales the presentation, as it does a
    // picture, and the page's layout (in lengths, as in Veusz) is kept.
    // OLE lets an object of fixed size refuse other sizes (E_FAIL).
    HRESULT STDMETHODCALLTYPE SetExtent(DWORD aspect, SIZEL* value) override {
        if (!value)
            return E_POINTER;
        if (aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        const SIZEL own = extent();
        return std::abs(value->cx - own.cx) <= 1 && std::abs(value->cy - own.cy) <= 1 ? S_OK
                                                                                      : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE GetExtent(DWORD aspect, SIZEL* out) override {
        if (!out)
            return E_POINTER;
        if (aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        *out = extent();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Advise(IAdviseSink* sink, DWORD* connection) override {
        if (!oleAdvice) {
            const HRESULT hr = CreateOleAdviseHolder(&oleAdvice);
            if (FAILED(hr))
                return hr;
        }
        return oleAdvice->Advise(sink, connection);
    }
    HRESULT STDMETHODCALLTYPE Unadvise(DWORD connection) override {
        return oleAdvice ? oleAdvice->Unadvise(connection) : OLE_E_NOCONNECTION;
    }
    HRESULT STDMETHODCALLTYPE EnumAdvise(IEnumSTATDATA** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return oleAdvice ? oleAdvice->EnumAdvise(out) : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMiscStatus(DWORD aspect, DWORD* out) override {
        if (!out)
            return E_POINTER;
        *out = 0;
        if (aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        *out = plotMiscStatus;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetColorScheme(LOGPALETTE*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override {
        if (!f)
            return E_POINTER;
        if (f->dwAspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (f->lindex != -1)
            return DV_E_LINDEX;
        if (f->cfFormat != CF_ENHMETAFILE && f->cfFormat != CF_METAFILEPICT)
            return DV_E_FORMATETC;
        const DWORD medium = f->cfFormat == CF_ENHMETAFILE ? TYMED_ENHMF : TYMED_MFPICT;
        return (f->tymed & medium) ? S_OK : DV_E_TYMED;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* out) override {
        if (!out)
            return E_POINTER;
        *out = {};
        const HRESULT hr = QueryGetData(f);
        if (FAILED(hr))
            return hr;
        HENHMETAFILE emf = presentation();
        if (!emf)
            return E_FAIL;
        if (f->cfFormat == CF_ENHMETAFILE) {
            out->tymed = TYMED_ENHMF;
            out->hEnhMetaFile = emf;
            return S_OK;
        }
        const HDC screen = GetDC(nullptr);
        const UINT count = GetWinMetaFileBits(emf, 0, nullptr, MM_ANISOTROPIC, screen);
        std::vector<BYTE> bits(count);
        const UINT copied =
            count ? GetWinMetaFileBits(emf, count, bits.data(), MM_ANISOTROPIC, screen) : 0;
        ReleaseDC(nullptr, screen);
        DeleteEnhMetaFile(emf);
        if (!copied)
            return E_FAIL;
        HMETAFILE wmf = SetMetaFileBitsEx(copied, bits.data());
        if (!wmf)
            return E_FAIL;
        HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(METAFILEPICT));
        auto* picture = handle ? static_cast<METAFILEPICT*>(GlobalLock(handle)) : nullptr;
        if (!picture) {
            if (handle)
                GlobalFree(handle);
            DeleteMetaFile(wmf);
            return E_OUTOFMEMORY;
        }
        const SIZEL size = extent();
        *picture = {MM_ANISOTROPIC, size.cx, size.cy, wmf};
        GlobalUnlock(handle);
        out->tymed = TYMED_MFPICT;
        out->hMetaFilePict = handle;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (!out)
            return E_POINTER;
        out->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (direction != DATADIR_GET)
            return E_NOTIMPL;
        FORMATETC formats[] = {{CF_ENHMETAFILE, nullptr, DVASPECT_CONTENT, -1, TYMED_ENHMF},
                               {CF_METAFILEPICT, nullptr, DVASPECT_CONTENT, -1, TYMED_MFPICT}};
        return SHCreateStdEnumFmtEtc(2, formats, out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC* f, DWORD flags, IAdviseSink* sink,
                                      DWORD* connection) override {
        if (!dataAdvice) {
            const HRESULT hr = CreateDataAdviseHolder(&dataAdvice);
            if (FAILED(hr))
                return hr;
        }
        return dataAdvice->Advise(this, f, flags, sink, connection);
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD connection) override {
        return dataAdvice ? dataAdvice->Unadvise(connection) : OLE_E_NOCONNECTION;
    }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return dataAdvice ? dataAdvice->EnumAdvise(out) : S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetClassID(CLSID* out) override {
        if (!out)
            return E_POINTER;
        *out = plotClassId;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE IsDirty() override { return dirty ? S_OK : S_FALSE; }
    HRESULT STDMETHODCALLTYPE InitNew(IStorage* value) override {
        if (!value)
            return E_POINTER;
        replace(storage, value);
        plot.setDocument({});
        ++revision;
        dirty = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Load(IStorage* value) override {
        trace(QStringLiteral("Load"));
        if (!value)
            return E_POINTER;
        StoredPlot stored;
        if (const HRESULT hr = readPlot(value, stored); FAILED(hr))
            return hr;
        OlePlot candidate;
        candidate.setDocument(stored.document);
        if (!candidate.error().isEmpty())
            return STG_E_INVALIDHEADER;
        // (the presentation Feusz drew, if any: plots saved before there
        // were presentations are drawn here; the size saved is the page's,
        // and the document's own is used)
        plot.setDocument(stored.document, stored.presentation);
        replace(storage, value);
        ++revision;
        dirty = false;
        notify();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Save(IStorage* value, BOOL) override {
        trace(QStringLiteral("Save"));
        if (!value)
            return E_POINTER;
        const HRESULT hr = writePlot(value, {plot.document(), plot.presentation(), extent()});
        if (SUCCEEDED(hr))
            savedRevision = revision;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SaveCompleted(IStorage* value) override {
        trace(QStringLiteral("SaveCompleted"));
        if (value)
            replace(storage, value);
        dirty = revision != savedRevision;
        if (oleAdvice)
            ComPtr<IOleAdviseHolder>(oleAdvice)->SendOnSave();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE HandsOffStorage() override {
        trace(QStringLiteral("HandsOffStorage"));
        replace(storage, static_cast<IStorage*>(nullptr));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Draw(DWORD aspect, LONG index, void*, DVTARGETDEVICE*, HDC, HDC dc,
                                   LPCRECTL bounds, LPCRECTL, BOOL(CALLBACK* proceed)(ULONG_PTR),
                                   ULONG_PTR arg) override {
        if (aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (index != -1)
            return DV_E_LINDEX;
        if (!dc || !bounds)
            return E_POINTER;
        if (proceed && !proceed(arg))
            return E_ABORT;
        return draw(dc, *bounds);
    }
    HRESULT STDMETHODCALLTYPE GetColorSet(DWORD, LONG, void*, DVTARGETDEVICE*, HDC,
                                          LOGPALETTE** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        return S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Freeze(DWORD, LONG, void*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Unfreeze(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetAdvise(DWORD aspects, DWORD flags, IAdviseSink* sink) override {
        if (!(aspects & DVASPECT_CONTENT))
            return DV_E_DVASPECT;
        replace(viewAdvice, sink);
        viewFlags = flags;
        if (sink && (flags & ADVF_PRIMEFIRST))
            notifyView();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAdvise(DWORD* aspects, DWORD* flags, IAdviseSink** sink) override {
        if (aspects)
            *aspects = DVASPECT_CONTENT;
        if (flags)
            *flags = viewFlags;
        if (sink) {
            *sink = viewAdvice;
            if (*sink)
                (*sink)->AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetExtent(DWORD aspect, LONG index, DVTARGETDEVICE*,
                                        LPSIZEL out) override {
        if (index != -1)
            return DV_E_LINDEX;
        return GetExtent(aspect, out);
    }

    // OLE's count of the container's strong connections (as a running
    // object's handler keeps one): its last one going means the container
    // is done with the object, even when it does not call Close
    DWORD STDMETHODCALLTYPE AddConnection(DWORD type, DWORD) override {
        if (type & EXTCONN_STRONG)
            ++connections;
        trace(QStringLiteral("AddConnection %1 -> %2").arg(type).arg(connections));
        return connections;
    }
    DWORD STDMETHODCALLTYPE ReleaseConnection(DWORD type, DWORD, BOOL lastCloses) override {
        if ((type & EXTCONN_STRONG) && connections > 0)
            --connections;
        trace(QStringLiteral("ReleaseConnection %1 %2 -> %3")
                  .arg(type)
                  .arg(lastCloses)
                  .arg(connections));
        if (!connections && lastCloses && editor && !closed)
            detach();
        return connections;
    }

private:
    // The container is done with the object while its editor is open: it
    // is let go of (its site, and the object disconnected from it), and
    // the link to Feusz is closed (Feusz tells the user that saves reach
    // the plot no more)
    void detach() {
        trace(QStringLiteral("detach"));
        unwatchContainer();
        closed = true;
        replace(site, static_cast<IOleClientSite*>(nullptr));
        plot.endEdit();
        AddRef();
        QTimer::singleShot(0, &plot, [this] {
            CoDisconnectObject(static_cast<IOleObject*>(this), 0);
            Release();
        });
    }
    // A container ending without closing the object (it crashed, or was
    // ended) while the plot is edited: let go of at once, so Feusz says
    // saves reach it no more, rather than when COM finds the container
    // gone, minutes later. (ToriGraph asks the container every 15 s; a
    // container that hangs would hang that call too: the process's end is
    // waited for here instead.)
    void watchContainer(DWORD processId) {
        unwatchContainer();
        if (!processId)
            return;
        containerProcess = OpenProcess(SYNCHRONIZE, FALSE, processId);
        if (!containerProcess)
            return;
        trace(QStringLiteral("watching container %1").arg(processId));
        containerWatch = new QWinEventNotifier(containerProcess, &plot);
        QObject::connect(containerWatch, &QWinEventNotifier::activated, &plot, [this] {
            trace(QStringLiteral("container ended"));
            if (editor && !closed)
                detach();
            else
                unwatchContainer();
        });
    }
    void unwatchContainer() {
        if (containerWatch) {
            containerWatch->setEnabled(false);
            containerWatch->deleteLater();
            containerWatch = nullptr;
        }
        if (containerProcess) {
            CloseHandle(containerProcess);
            containerProcess = nullptr;
        }
    }
    SIZEL extent() const {
        const QSize size = plot.pageExtent();
        return {size.width(), size.height()};
    }
    void notifyView() {
        if (!viewAdvice)
            return;
        IAdviseSink* sink = viewAdvice;
        sink->AddRef();
        if (viewFlags & ADVF_ONLYONCE)
            replace(viewAdvice, static_cast<IAdviseSink*>(nullptr));
        sink->OnViewChange(DVASPECT_CONTENT, -1);
        sink->Release();
    }
    void notify() {
        notifyView();
        if (dataAdvice)
            ComPtr<IDataAdviseHolder>(dataAdvice)->SendOnDataChange(this, 0, 0);
    }
    HRESULT draw(HDC dc, const RECTL& bounds) {
        HENHMETAFILE emf = presentation();
        if (!emf)
            return E_FAIL;
        const RECT area{bounds.left, bounds.top, bounds.right, bounds.bottom};
        const BOOL result = PlayEnhMetaFile(dc, emf, &area);
        DeleteEnhMetaFile(emf);
        return result ? S_OK : E_FAIL;
    }
    // The first page as the export writer's EMF, whose frame is the page
    // and so the object's size
    HENHMETAFILE presentation() const {
        const QByteArray bytes = plot.enhancedMetafile();
        if (bytes.size() < qsizetype(sizeof(ENHMETAHEADER)) ||
            bytes.size() > std::numeric_limits<UINT>::max())
            return nullptr;
        return SetEnhMetaFileBits(static_cast<UINT>(bytes.size()),
                                  reinterpret_cast<const BYTE*>(bytes.constData()));
    }
    ULONG refs = 1;
    OlePlot plot;
    QProcess* editor = nullptr;
    HANDLE containerProcess = nullptr;
    QWinEventNotifier* containerWatch = nullptr;
    IOleClientSite* site = nullptr;
    IStorage* storage = nullptr;
    IOleAdviseHolder* oleAdvice = nullptr;
    IDataAdviseHolder* dataAdvice = nullptr;
    IAdviseSink* viewAdvice = nullptr;
    DWORD viewFlags = 0;
    bool dirty = true;
    bool closed = false;   // closed by the container while being edited
    DWORD connections = 0; // the container's strong connections
    quint64 revision = 0;
    quint64 savedRevision = 0;
};

class Factory final : public IClassFactory {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IClassFactory)
            return E_NOINTERFACE;
        *out = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) override {
        if (outer)
            return CLASS_E_NOAGGREGATION;
        return createPlotObject(iid, out);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock)
            CoAddRefServerProcess();
        else
            releaseServer();
        return S_OK;
    }

private:
    ULONG refs = 1;
};
} // namespace

HRESULT createPlotObject(REFIID iid, void** out) {
    if (!out)
        return E_POINTER;
    auto* object = new PlotObject;
    const HRESULT hr = object->QueryInterface(iid, out);
    object->Release();
    return hr;
}
HRESULT registerPlotFactory(DWORD* cookie) {
    runningServer = true;
    auto* factory = new Factory;
    const HRESULT hr = CoRegisterClassObject(plotClassId, factory, CLSCTX_LOCAL_SERVER,
                                             REGCLS_MULTIPLEUSE, cookie);
    factory->Release();
    return hr;
}
void setEditor(const QString& program, const QStringList& arguments) {
    editorProgram = program;
    editorArguments = arguments;
}
void setContainerProcess(DWORD processId) {
    containerOverride = processId;
}
void registerNativeServer(QSettings& settings, const QString& executable) {
    const QString key = QString::fromLatin1(classKey);
    settings.remove(key);
    for (const char* legacy : legacyKeys)
        settings.remove(QString::fromLatin1(legacy));
    settings.setValue(key + "/.", "Feusz Plot");
    settings.setValue(key + "/LocalServer32/.",
                      '"' + QDir::toNativeSeparators(executable) + "\" -Embedding");
    settings.setValue(key + "/Insertable/.", "");
    settings.setValue(key + "/InprocHandler32/.", "ole32.dll");
    settings.setValue(key + "/ProgID/.", "Feusz.Plot.1");
    settings.setValue(key + "/AuxUserType/2/.", "Feusz Plot");
    settings.setValue(key + "/AuxUserType/3/.", "Feusz");
    settings.setValue(key + "/Verb/0/.", "Edit,0,2");
    // What OLE answers for the object while feusz_ole is not running
    // (OleRegGetMiscStatus, OleRegEnumFormatEtc): as the object does
    settings.setValue(key + "/MiscStatus/.", QString::number(plotMiscStatus));
    // (format, aspect, medium, direction: the pictures GetData gives)
    settings.setValue(key + "/DataFormats/GetSet/0/.", QStringLiteral("%1,%2,%3,%4")
                                                           .arg(CF_ENHMETAFILE)
                                                           .arg(DVASPECT_CONTENT)
                                                           .arg(TYMED_ENHMF)
                                                           .arg(DATADIR_GET));
    settings.setValue(key + "/DataFormats/GetSet/1/.", QStringLiteral("%1,%2,%3,%4")
                                                           .arg(CF_METAFILEPICT)
                                                           .arg(DVASPECT_CONTENT)
                                                           .arg(TYMED_MFPICT)
                                                           .arg(DATADIR_GET));
    settings.setValue(QString::fromLatin1(progId) + "/.", "Feusz Plot");
    settings.setValue(QString::fromLatin1(progId) + "/CLSID/.",
                      "{070e864c-12a9-4515-838f-455fc402f887}");
    settings.setValue(QString::fromLatin1(progId) + "/Insertable/.", "");
    settings.sync();
}
void unregisterNativeServer(QSettings& settings) {
    settings.remove(QString::fromLatin1(classKey));
    for (const char* legacy : legacyKeys)
        settings.remove(QString::fromLatin1(legacy));
    settings.remove(QString::fromLatin1(progId));
    settings.sync();
}
} // namespace feusz::ole
