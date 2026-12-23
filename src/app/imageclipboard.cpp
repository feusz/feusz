// SPDX-License-Identifier: GPL-3.0-or-later
#include "imageclipboard.h"

#include "core/clipboard.h"
#include "oleclipboard.h"
#include "render/emfwriter.h"
#include "render/svgwriter.h"

#include <QBuffer>
#include <QGuiApplication>
#include <QImageWriter>

#include <cmath>

#ifdef Q_OS_WIN
#include <QWindowsMimeConverter>
#include <qt_windows.h>
#endif

namespace feusz::app {

namespace {
const QString kSvg = QStringLiteral("image/svg+xml");
const QString kPng = QStringLiteral("image/png");
const QString kPngName = QStringLiteral("PNG"); // (Veusz: for some Windows programs)
const QString kEmf = QStringLiteral("image/x-emf");
const QString kImage = QStringLiteral("application/x-qt-image");
} // namespace

PageImageMime::PageImageMime(render::DisplayList list, render::ExportOptions options,
                             QString widgets)
    : m_list(std::move(list)), m_options(std::move(options)), m_widgets(std::move(widgets)) {}

QStringList PageImageMime::formats() const {
    QStringList f = m_withholdOffice ? QStringList{kPng, kEmf, kImage}
                                     : QStringList{kSvg, kPng, kPngName, kEmf, kImage};
    if (!m_widgets.isEmpty())
        f.prepend(QLatin1String(kWidgetMimeType));
    // (and what was set, first: an OLE plot, an EMF already made)
    const QStringList set = QMimeData::formats();
    for (const QString& s : set)
        f.removeAll(s);
    return set + f;
}

bool PageImageMime::hasFormat(const QString& mimeType) const {
    return formats().contains(mimeType);
}

void PageImageMime::withholdOfficePictures() {
    m_withholdOffice = true;
}

double PageImageMime::bitmapDpi() const {
    const QSizeF inches = m_list.pageSize() / 72.0;
    const double pixels = inches.width() * inches.height() * m_options.dpi * m_options.dpi;
    return pixels > kMaxPixels ? m_options.dpi * std::sqrt(kMaxPixels / pixels) : m_options.dpi;
}

QImage PageImageMime::bitmap() const {
    if (m_bitmap.isNull()) {
        // (Veusz ExportRunnable: PNG may be transparent)
        m_bitmap =
            render::renderImage(m_list, bitmapDpi(), m_options.background, m_options.antialias);
    }
    return m_bitmap;
}

QVariant PageImageMime::retrieveData(const QString& mimeType, QMetaType type) const {
    if (QMimeData::formats().contains(mimeType))
        return QMimeData::retrieveData(mimeType, type);
    if (!formats().contains(mimeType))
        return QMimeData::retrieveData(mimeType, type);
    if (mimeType == kImage)
        return bitmap();
    if (mimeType == QLatin1String(kWidgetMimeType) && !m_widgets.isEmpty())
        return m_widgets.toUtf8();
    auto made = m_made.find(mimeType == kPngName ? kPng : mimeType);
    if (made == m_made.end()) {
        QByteArray bytes;
        if (mimeType == kSvg) {
            bytes = render::writeSvg(m_list, render::SvgOptions{m_options.title});
        } else if (mimeType == kEmf) {
            bytes = render::writeEmf(m_list, render::EmfOptions{m_options.title});
        } else if (mimeType == kPng || mimeType == kPngName) {
            QBuffer buffer(&bytes);
            buffer.open(QIODevice::WriteOnly);
            QImageWriter writer(&buffer, "png");
            writer.write(bitmap());
        } else {
            return QMimeData::retrieveData(mimeType, type);
        }
        made = m_made.emplace(mimeType == kPngName ? kPng : mimeType, bytes).first;
    }
    return made->second;
}

#ifdef Q_OS_WIN
namespace {

// "image/x-emf" as CF_ENHMETAFILE, for copying only
class EmfConverter final : public QWindowsMimeConverter {
public:
    bool canConvertFromMime(const FORMATETC& f, const QMimeData* mime) const override {
        return f.cfFormat == CF_ENHMETAFILE && (f.tymed & TYMED_ENHMF) && mime->hasFormat(kEmf);
    }
    bool convertFromMime(const FORMATETC& f, const QMimeData* mime,
                         STGMEDIUM* medium) const override {
        if (!canConvertFromMime(f, mime))
            return false;
        const QByteArray bytes = mime->data(kEmf);
        HENHMETAFILE emf = SetEnhMetaFileBits(UINT(bytes.size()),
                                              reinterpret_cast<const BYTE*>(bytes.constData()));
        if (!emf)
            return false;
        medium->tymed = TYMED_ENHMF;
        medium->hEnhMetaFile = emf;
        medium->pUnkForRelease = nullptr;
        return true;
    }
    QList<FORMATETC> formatsForMime(const QString& mimeType, const QMimeData*) const override {
        if (mimeType != kEmf)
            return {};
        FORMATETC f{};
        f.cfFormat = CF_ENHMETAFILE;
        f.dwAspect = DVASPECT_CONTENT;
        f.lindex = -1;
        f.tymed = TYMED_ENHMF;
        return {f};
    }
    bool canConvertToMime(const QString&, IDataObject*) const override { return false; }
    QVariant convertToMime(const QString&, IDataObject*, QMetaType) const override { return {}; }
    QString mimeForFormat(const FORMATETC&) const override { return {}; }
};

} // namespace
#endif

void registerEmfClipboardFormat() {
#ifdef Q_OS_WIN
    // (only with the Windows platform, whose clipboard uses converters)
    if (QGuiApplication::platformName() == QLatin1String("windows")) {
        // Never destroyed: a converter unregisters itself from the platform integration,
        // which is gone by the time statics are destroyed (Qt asserts then), and the
        // clipboard is flushed while the integration is torn down, which needs it
        static const auto* const converter = new EmfConverter;
        Q_UNUSED(converter);
        keepClipboardOnExit();
    }
#endif
}

} // namespace feusz::app
