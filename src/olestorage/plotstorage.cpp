// SPDX-License-Identifier: GPL-3.0-or-later
#include "olestorage/plotstorage.h"

#include <QDataStream>
#include <QIODevice>

#include <algorithm>
#include <cstring>
#include <limits>
#include <string_view>

namespace feusz::ole {
namespace {
constexpr wchar_t documentStream[] = L"FeuszDocument";
constexpr wchar_t presentationStream[] = L"FeuszPresentation";
// "FSZ1": before there were versions (the size, then the document);
// "FSZV": the version, then as before
constexpr quint32 unversionedMagic = 0x46535a31;
constexpr quint32 versionedMagic = 0x46535a56;

HRESULT readStream(IStorage* storage, const wchar_t* name, QByteArray& bytes) {
    IStream* stream = nullptr;
    HRESULT hr = storage->OpenStream(name, nullptr, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
    if (FAILED(hr))
        return hr;
    STATSTG stat{};
    hr = stream->Stat(&stat, STATFLAG_NONAME);
    if (SUCCEEDED(hr) && stat.cbSize.QuadPart <= quint64(maxStreamBytes)) {
        bytes.resize(static_cast<qsizetype>(stat.cbSize.QuadPart));
        ULONG count = 0;
        hr = stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &count);
        if (SUCCEEDED(hr) && count != ULONG(bytes.size()))
            hr = STG_E_READFAULT;
    } else if (SUCCEEDED(hr))
        hr = STG_E_INVALIDHEADER;
    stream->Release();
    return hr;
}

HRESULT writeStream(IStorage* storage, const wchar_t* name, const QByteArray& bytes) {
    if (bytes.size() > maxStreamBytes)
        return STG_E_MEDIUMFULL;
    IStream* stream = nullptr;
    HRESULT hr =
        storage->CreateStream(name, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
    if (FAILED(hr))
        return hr;
    ULONG count = 0;
    hr = stream->Write(bytes.constData(), static_cast<ULONG>(bytes.size()), &count);
    stream->Release();
    return SUCCEEDED(hr) && count != ULONG(bytes.size()) ? STG_E_WRITEFAULT : hr;
}
} // namespace

HRESULT readPlot(IStorage* storage, StoredPlot& plot) {
    if (!storage)
        return E_POINTER;
    QByteArray bytes;
    if (const HRESULT hr = readStream(storage, documentStream, bytes); FAILED(hr))
        return hr;
    QDataStream input(bytes);
    input.setVersion(QDataStream::Qt_6_8);
    quint32 magic = 0, version = 0;
    input >> magic;
    if (magic == versionedMagic) {
        input >> version;
        if (input.status() == QDataStream::Ok && version > plotFormatVersion)
            return STG_E_OLDDLL;
        if (version < 2)
            return STG_E_INVALIDHEADER;
    } else if (magic != unversionedMagic)
        return STG_E_INVALIDHEADER;
    qint32 cx = 0, cy = 0;
    QByteArray text;
    input >> cx >> cy >> text;
    // (no document: damaged, as Feusz always writes one; read as an empty
    // text it would become a new plot, and the next save would keep that)
    if (input.status() != QDataStream::Ok || !input.atEnd() || cx <= 0 || cy <= 0 || text.isEmpty())
        return STG_E_INVALIDHEADER;
    // (one that cannot be presented is as none)
    QByteArray presentation;
    if (FAILED(readStream(storage, presentationStream, presentation)) ||
        !isPresentableMetafile(presentation))
        presentation.clear();
    plot.document = QString::fromUtf8(text);
    plot.presentation = presentation;
    plot.extent = {cx, cy};
    return S_OK;
}

HRESULT writePlot(IStorage* storage, const StoredPlot& plot) {
    if (!storage)
        return E_POINTER;
    QByteArray bytes;
    QDataStream output(&bytes, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_8);
    output << versionedMagic << plotFormatVersion << qint32(std::max(1L, plot.extent.cx))
           << qint32(std::max(1L, plot.extent.cy)) << plot.document.toUtf8();
    HRESULT hr = writeStream(storage, documentStream, bytes);
    if (SUCCEEDED(hr)) {
        if (!plot.presentation.isEmpty())
            hr = writeStream(storage, presentationStream, plot.presentation);
        else if (const HRESULT gone = storage->DestroyElement(presentationStream);
                 FAILED(gone) && gone != STG_E_FILENOTFOUND)
            hr = gone;
    }
    if (SUCCEEDED(hr))
        hr = WriteClassStg(storage, plotClassId);
    return hr;
}

HRESULT newPlotStorage(const StoredPlot& plot, IStorage** storage) {
    if (!storage)
        return E_POINTER;
    *storage = nullptr;
    ILockBytes* memory = nullptr;
    HRESULT hr = CreateILockBytesOnHGlobal(nullptr, TRUE, &memory);
    if (FAILED(hr))
        return hr;
    IStorage* made = nullptr;
    hr = StgCreateDocfileOnILockBytes(memory, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
                                      0, &made);
    memory->Release();
    if (FAILED(hr))
        return hr;
    hr = writePlot(made, plot);
    if (SUCCEEDED(hr))
        hr = made->Commit(STGC_DEFAULT);
    if (FAILED(hr)) {
        made->Release();
        return hr;
    }
    *storage = made;
    return S_OK;
}

HGLOBAL newPlotObjectDescriptor(const SIZEL& extent) {
    // (OBJECTDESCRIPTOR, then its strings: the type's full name and where
    // it was copied from)
    constexpr std::wstring_view type = L"Feusz Plot";
    constexpr std::wstring_view source = L"Feusz";
    const SIZE_T typeAt = sizeof(OBJECTDESCRIPTOR);
    const SIZE_T sourceAt = typeAt + (type.size() + 1) * sizeof(wchar_t);
    const SIZE_T size = sourceAt + (source.size() + 1) * sizeof(wchar_t);
    const HGLOBAL global = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    if (!global)
        return nullptr;
    auto* bytes = static_cast<char*>(GlobalLock(global));
    if (!bytes) {
        GlobalFree(global);
        return nullptr;
    }
    auto* descriptor = reinterpret_cast<OBJECTDESCRIPTOR*>(bytes);
    descriptor->cbSize = ULONG(size);
    descriptor->clsid = plotClassId;
    descriptor->dwDrawAspect = DVASPECT_CONTENT;
    descriptor->sizel = extent;
    descriptor->pointl = {0, 0};
    descriptor->dwStatus = plotMiscStatus;
    descriptor->dwFullUserTypeName = DWORD(typeAt);
    descriptor->dwSrcOfCopy = DWORD(sourceAt);
    std::memcpy(bytes + typeAt, type.data(), type.size() * sizeof(wchar_t));
    std::memcpy(bytes + sourceAt, source.data(), source.size() * sizeof(wchar_t));
    GlobalUnlock(global);
    return global;
}

bool isPresentableMetafile(const QByteArray& bytes) {
    // (EMR_HEADER: type 1, its size, the frames, " EMF" at 40, the file's
    // size at 48)
    if (bytes.size() < 88 || bytes.size() > maxStreamBytes)
        return false;
    const auto u32 = [&](int at) {
        quint32 v = 0;
        std::memcpy(&v, bytes.constData() + at, sizeof v);
        return v;
    };
    return u32(0) == 1 && u32(40) == 0x464D4520 && u32(48) == quint32(bytes.size());
}

SIZEL metafileExtent(const QByteArray& emf) {
    if (!isPresentableMetafile(emf))
        return {1, 1};
    // (rclFrame, inclusive, at 24)
    qint32 frame[4];
    std::memcpy(frame, emf.constData() + 24, sizeof frame);
    const auto length = [](qint32 from, qint32 to) {
        return LONG(std::clamp<qint64>(qint64(to) - from + 1, 1, std::numeric_limits<qint32>::max()));
    };
    return {length(frame[0], frame[2]), length(frame[1], frame[3])};
}

} // namespace feusz::ole
