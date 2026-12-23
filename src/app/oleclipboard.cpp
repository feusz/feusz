// SPDX-License-Identifier: GPL-3.0-or-later
#include "oleclipboard.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIODevice>
#include <QMimeData>

#ifdef Q_OS_WIN
#include "olestorage/plotstorage.h"

#include <QWindowsMimeConverter>

#include <string>
#endif

namespace feusz::app {

bool addOlePlot(QMimeData* mime, const QString& document, const QByteArray& presentation) {
#ifdef Q_OS_WIN
    // (as ole::writePlot() takes them)
    if (document.toUtf8().size() + 64 > ole::maxStreamBytes ||
        !ole::isPresentableMetafile(presentation))
        return false;
    QByteArray bytes;
    QDataStream output(&bytes, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_8);
    output << document << presentation;
    mime->setData(QLatin1String(kOlePlotMimeType), bytes);
    return true;
#else
    Q_UNUSED(mime);
    Q_UNUSED(document);
    Q_UNUSED(presentation);
    return false;
#endif
}

qsizetype olePlotMaxBytes() {
#ifdef Q_OS_WIN
    return ole::maxStreamBytes;
#else
    return 0;
#endif
}

QString olePlotServerProblem(QString* other) {
#ifdef Q_OS_WIN
    // (HKEY_CLASSES_ROOT: the user's registration, else the machine's, as
    // OLE finds the server)
    wchar_t clsid[40] = {};
    StringFromGUID2(ole::plotClassId, clsid, 40);
    const std::wstring key = L"CLSID\\" + std::wstring(clsid) + L"\\LocalServer32";
    wchar_t value[1024] = {};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CLASSES_ROOT, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value,
                     &size) != ERROR_SUCCESS)
        return olePlotServerProblem(QString(), other);
    return olePlotServerProblem(QString::fromWCharArray(value), other);
#else
    Q_UNUSED(other);
    return {};
#endif
}

// The program of a registered command: "path" -Embedding, or without
// quotes, where Windows takes the first file there is up to a space
static QString programOf(const QString& command) {
    QString rest = command;
    if (command.startsWith(QLatin1Char('"'))) {
        const qsizetype end = command.indexOf(QLatin1Char('"'), 1);
        if (end > 0)
            return command.mid(1, end - 1);
        rest = command.mid(1);
    }
    for (qsizetype at = rest.indexOf(QLatin1Char(' ')); at > 0;
         at = rest.indexOf(QLatin1Char(' '), at + 1))
        if (QFileInfo(rest.left(at)).isFile())
            return rest.left(at);
    // (none: all but the options, to name it)
    return QFileInfo(rest).isFile() ? rest : rest.section(QLatin1String(" -"), 0, 0);
}

QString olePlotServerProblem(const QString& registered, QString* other) {
    if (registered.trimmed().isEmpty())
        return QCoreApplication::translate(
            "OleClipboard", "Feusz plots are not registered (feusz_ole -regserverperuser), so "
                            "the plot pasted will not open for editing");
    const QString program = programOf(registered.trimmed());
    const QFileInfo server(program);
    if (!server.isFile())
        return QCoreApplication::translate("OleClipboard",
                                           "The registered Feusz plot server %1 is gone, so the "
                                           "plot pasted will not open for editing")
            .arg(QDir::toNativeSeparators(program));
    if (other && QDir(server.absolutePath()) != QDir(QCoreApplication::applicationDirPath()))
        *other = QDir::toNativeSeparators(server.absolutePath());
    return {};
}

#ifdef Q_OS_WIN
namespace {

CLIPFORMAT embedSourceFormat() {
    static const auto format = CLIPFORMAT(RegisterClipboardFormatW(L"Embed Source"));
    return format;
}

CLIPFORMAT objectDescriptorFormat() {
    static const auto format = CLIPFORMAT(RegisterClipboardFormatW(L"Object Descriptor"));
    return format;
}

bool offered(const FORMATETC& f) {
    return f.dwAspect == DVASPECT_CONTENT &&
           ((f.cfFormat == embedSourceFormat() && (f.tymed & TYMED_ISTORAGE)) ||
            (f.cfFormat == objectDescriptorFormat() && (f.tymed & TYMED_HGLOBAL)));
}

class OlePlotConverter final : public QWindowsMimeConverter {
public:
    bool canConvertFromMime(const FORMATETC& f, const QMimeData* mime) const override {
        return offered(f) && mime->hasFormat(QLatin1String(kOlePlotMimeType));
    }
    bool convertFromMime(const FORMATETC& f, const QMimeData* mime,
                         STGMEDIUM* medium) const override {
        return renderOlePlot(mime, f, medium);
    }
    QList<FORMATETC> formatsForMime(const QString& mimeType, const QMimeData*) const override {
        return mimeType == QLatin1String(kOlePlotMimeType) ? olePlotFormats() : QList<FORMATETC>();
    }
    bool canConvertToMime(const QString&, IDataObject*) const override { return false; }
    QVariant convertToMime(const QString&, IDataObject*, QMetaType) const override { return {}; }
    QString mimeForFormat(const FORMATETC&) const override { return {}; }
};

} // namespace

QList<FORMATETC> olePlotFormats() {
    // (the order OLE containers look for: the object, then what it is)
    FORMATETC embed{embedSourceFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_ISTORAGE};
    FORMATETC descriptor{objectDescriptorFormat(), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return {embed, descriptor};
}

bool renderOlePlot(const QMimeData* mime, const FORMATETC& format, STGMEDIUM* medium) {
    if (!medium || !offered(format) || !mime->hasFormat(QLatin1String(kOlePlotMimeType)))
        return false;
    QDataStream input(mime->data(QLatin1String(kOlePlotMimeType)));
    input.setVersion(QDataStream::Qt_6_8);
    ole::StoredPlot plot;
    input >> plot.document >> plot.presentation;
    if (input.status() != QDataStream::Ok || !ole::isPresentableMetafile(plot.presentation))
        return false;
    plot.extent = ole::metafileExtent(plot.presentation);
    *medium = {};
    if (format.cfFormat == embedSourceFormat()) {
        IStorage* storage = nullptr;
        if (FAILED(ole::newPlotStorage(plot, &storage)))
            return false;
        medium->tymed = TYMED_ISTORAGE;
        medium->pstg = storage;
    } else {
        const HGLOBAL descriptor = ole::newPlotObjectDescriptor(plot.extent);
        if (!descriptor)
            return false;
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = descriptor;
    }
    medium->pUnkForRelease = nullptr;
    return true;
}
#endif

void registerOlePlotClipboardFormats() {
#ifdef Q_OS_WIN
    // (only with the Windows platform, whose clipboard uses converters)
    if (QGuiApplication::platformName() == QLatin1String("windows")) {
        // Never destroyed: a converter unregisters itself from the platform integration,
        // which is gone by the time statics are destroyed (Qt asserts then), and the
        // clipboard is flushed while the integration is torn down, which needs it
        static const auto* const converter = new OlePlotConverter;
        Q_UNUSED(converter);
        keepClipboardOnExit();
    }
#endif
}

#ifdef Q_OS_WIN
namespace {

// Qt flushes the clipboard once as the platform is torn down. That fails
// while another program has it open (clipboard viewers open it at each
// change), and the formats not made yet are lost. So flush before, and try
// again for a while.
void flushClipboard() {
    if (!QGuiApplication::clipboard()->ownsClipboard())
        return;
    HANDLE never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    QElapsedTimer timer;
    timer.start();
    while (FAILED(OleFlushClipboard()) && timer.elapsed() < 2000) {
        // (answering the others meanwhile: one may keep the clipboard open
        // until it gets a format from here)
        DWORD index = 0;
        if (!never || CoWaitForMultipleHandles(0, 20, 1, &never, &index) != RPC_S_CALLPENDING)
            Sleep(20);
    }
    if (never)
        CloseHandle(never);
}

} // namespace
#endif

void keepClipboardOnExit() {
#ifdef Q_OS_WIN
    static bool added = false;
    if (!added && QGuiApplication::platformName() == QLatin1String("windows")) {
        added = true;
        // (called before the platform integration is torn down)
        qAddPostRoutine(flushClipboard);
    }
#endif
}

} // namespace feusz::app
