// SPDX-License-Identifier: GPL-3.0-or-later
// The page put on the clipboard as pictures (Veusz slotWidgetCopyAsImage,
// with Veusz PR #842 taken in as the plan §7.5 stage 1 says): SVG, PNG, a
// bitmap (on Windows CF_DIB) and EMF (on Windows CF_ENHMETAFILE, for
// Office), each made only when an application asks for it, from the page
// as it was copied. Bitmaps are limited to kMaxPixels. With the page's
// widgets (plan §7.5 stage 2), pasting into Feusz adds them, as after
// Edit > Copy. Data set on it (setData()) is offered too, before its own.
#pragma once

#include "render/displaylist.h"
#include "render/export.h"

#include <QMimeData>

#include <map>

namespace feusz::app {

class PageImageMime : public QMimeData {
    Q_OBJECT

public:
    // a bitmap larger than this (at the options' dpi) is made at a lower
    // resolution: 64 million pixels, 256 MB
    static constexpr double kMaxPixels = 64e6;

    // `widgets`: Veusz' widget mime text of the page, or empty
    PageImageMime(render::DisplayList list, render::ExportOptions options, QString widgets = {});

    QStringList formats() const override;
    bool hasFormat(const QString& mimeType) const override;
    // the dpi bitmaps are made at
    double bitmapDpi() const;
    // Offers neither SVG nor PNG under Office's name: Word pastes either
    // rather than an OLE plot (Edit > Copy; PNG stays as "image/png" and the
    // bitmap)
    void withholdOfficePictures();

protected:
    QVariant retrieveData(const QString& mimeType, QMetaType type) const override;

private:
    QImage bitmap() const;

    render::DisplayList m_list;
    render::ExportOptions m_options;
    QString m_widgets;
    bool m_withholdOffice = false;
    mutable std::map<QString, QByteArray> m_made;
    mutable QImage m_bitmap;
};

// On Windows, lets Qt's clipboard offer "image/x-emf" as CF_ENHMETAFILE;
// elsewhere nothing. Once, before the first copy.
void registerEmfClipboardFormat();

} // namespace feusz::app
