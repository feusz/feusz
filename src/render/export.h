// SPDX-License-Identifier: GPL-3.0-or-later
// Writing pages to files: bitmaps and PDF by replaying the display list
// with QPainter, SVG with Feusz's own writer (plan §5.6).
#pragma once

#include "render/displaylist.h"

#include <QImage>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>
#include <vector>

class QPagedPaintDevice;

namespace feusz {
class Widget;
}

namespace feusz::render {

enum class ExportNaming { Literal, PerPage, Combined };
struct ExportTarget {
    QStringList files;
    std::vector<int> pages;
};
struct ExportPlan {
    std::vector<ExportTarget> targets;
    QString error;
};

// Resolve all destinations before rendering. Only numeric page indices
// cross the handoff to a worker drawing a document snapshot.
ExportPlan planExport(const QString& filename, const std::vector<int>& chosen,
                      const std::vector<const Widget*>& pages, ExportNaming naming,
                      const QStringList& also = {}, const QString& none = QStringLiteral("none"));

// A display list as a bitmap at `dpi` (Veusz' default export resolution
// is 100). The page background is part of the list; elsewhere the image
// is `background`. Invalid dimensions, buffers above 512 MiB and allocation
// failures return a null image.
QImage renderImage(const DisplayList& list, double dpi, const QColor& background = Qt::transparent,
                   bool antialias = true);

// The file formats exportList() writes, by extension (bitmap formats
// those this Qt can write).
QStringList exportFormats(); // e.g. "png", "pdf", "svg"

struct ExportOptions {
    double dpi = 100; // bitmaps
    int quality = 85; // JPEG, WebP (100: lossless) and AVIF
    QString title;    // PDF and SVG
    // Veusz export_antialias and export_background (bitmaps): where
    // nothing is drawn, PNG, TIFF, WebP and AVIF files are transparent if
    // the colour is, and others take it opaque
    bool antialias = true;
    QColor background = QColor(255, 255, 255, 0);
    // (plan §7.4) PNG: the document (as saved) embedded in the file;
    // empty: none
    QString document;
};

// Writes `list` to `filename`; the format follows its extension. Returns
// an empty string on success, otherwise the problem.
QString exportList(const DisplayList& list, const QString& filename,
                   const ExportOptions& options = {});
// ... and several pages to one PDF file (Veusz multipageformats), each
// at its own size; other formats take one page only
QString exportLists(const std::vector<const DisplayList*>& lists, const QString& filename,
                    const ExportOptions& options = {});

// Veusz ExportDialog.accept(): the file name for page `page` (counted
// from 1) named `pageName`, from `templ` with %PAGE%, %PAGE00%, %PAGE000%
// and %PAGENAME%; for several pages in one file (`page` 0) they become
// `none`. The page's name only names: what would make a path of it, or
// what Windows does not allow in file names, becomes "_" on all systems.
QString exportFileName(const QString& templ, int page, const QString& pageName,
                       const QString& none = QStringLiteral("none"));
// ... whether `templ` has one of those, as one file a page needs
bool hasPagePlaceholder(const QString& templ);

// Check primary and secondary formats together, before writing any page.
QString checkExportPaths(const std::vector<std::pair<QString, int>>& files);
bool writePng(const QImage& image, QIODevice& output);

// Veusz getPagePages(): "1-2, 4" as page numbers counted from 0, those of
// `visible` only (in the order given), or nullopt with the problem in
// `error` (invalid or out of `pageCount`)
std::optional<std::vector<int>> parsePageList(const QString& text, int pageCount,
                                              const std::vector<int>& visible, QString& error);

// Veusz printPages(): the pages drawn onto `device` (a printer or PDF
// writer), one a sheet, at their actual size from the top left of each
// sheet's printable area. Returns an empty string on success, otherwise
// the problem.
QString paintPages(const std::vector<const DisplayList*>& lists, QPagedPaintDevice& device);

// Veusz printDialog(): the page numbers (counted from 0) to print for
// pages `from` to `to` (counted from 1), the last first if `lastFirst`,
// all repeated `copies` times
std::vector<int> printOrder(int from, int to, bool lastFirst, int copies);

} // namespace feusz::render
