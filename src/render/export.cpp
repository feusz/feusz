// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/export.h"

#include "core/pngembed.h"
#include "core/widget.h"
#include "render/emfwriter.h"
#include "render/painter.h"
#include "render/svgwriter.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QDir>
#include <QHash>

#include <algorithm>
#include <cmath>
#include <limits>

namespace feusz::render {

QImage renderImage(const DisplayList& list, double dpi, const QColor& background, bool antialias) {
    // Bound the raw ARGB buffer before converting dimensions to integers.
    constexpr qint64 maxPixels = (qint64(512) << 20) / 4;
    const double scale = dpi / 72.0;
    const double width = std::round(list.pageSize().width() * scale);
    const double height = std::round(list.pageSize().height() * scale);
    if (!(dpi > 0 && dpi / 0.0254 <= std::numeric_limits<int>::max() &&
          width >= 0 && width <= maxPixels && height >= 0 && height <= maxPixels))
        return {};
    const QSize size(std::max(1, int(width)), std::max(1, int(height)));
    if (qint64(size.width()) * size.height() > maxPixels)
        return {};
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return {};
    const int dpm = int(std::lround(dpi / 0.0254));
    image.setDotsPerMeterX(dpm);
    image.setDotsPerMeterY(dpm);
    image.fill(background);
    QPainter p(&image);
    p.scale(scale, scale);
    replay(list, p, antialias);
    p.end();
    return image;
}

QStringList exportFormats() {
    // (bitmap formats only if this Qt can write them: TIFF and WebP need the
    // Qt Image Formats module, AVIF a plugin Qt does not have)
    QStringList out;
    const QList<QByteArray> writable = QImageWriter::supportedImageFormats();
    for (const char* f : {"png", "jpg", "jpeg", "bmp", "tif", "tiff", "webp", "avif"})
        if (writable.contains(QByteArray(f)))
            out << QLatin1String(f);
    out << QStringLiteral("pdf") << QStringLiteral("svg") << QStringLiteral("emf");
    return out;
}

namespace {

QString writeFile(const QString& filename, const QByteArray& data) {
    QSaveFile f(filename);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
        return QStringLiteral("Cannot write '%1': %2").arg(filename, f.errorString());
    return {};
}

QString writePdf(const std::vector<const DisplayList*>& lists, const QString& filename,
                 const ExportOptions& o) {
    // write to memory first, so a failed export leaves no partial file
    QByteArray data;
    {
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        QPdfWriter pdf(&buffer);
        pdf.setCreator(QStringLiteral("Feusz"));
        if (!o.title.isEmpty())
            pdf.setTitle(o.title);
        pdf.setPageSize(QPageSize(lists.front()->pageSize(), QPageSize::Point));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        const int resolution = 1200; // device units of the painter
        pdf.setResolution(resolution);
        QPainter p;
        if (!p.begin(&pdf))
            return QStringLiteral("Cannot write PDF '%1'").arg(filename);
        for (size_t i = 0; i < lists.size(); ++i) {
            // (each page at its own size)
            if (i > 0) {
                pdf.setPageSize(QPageSize(lists[i]->pageSize(), QPageSize::Point));
                if (!pdf.newPage())
                    return QStringLiteral("Cannot write PDF '%1'").arg(filename);
            }
            p.save();
            p.scale(resolution / 72.0, resolution / 72.0);
            replay(*lists[i], p);
            p.restore();
        }
        p.end();
    }
    return writeFile(filename, data);
}

} // namespace

QString exportList(const DisplayList& list, const QString& filename, const ExportOptions& o) {
    return exportLists({&list}, filename, o);
}

QString exportLists(const std::vector<const DisplayList*>& lists, const QString& filename,
                    const ExportOptions& o) {
    const QString ext = QFileInfo(filename).suffix().toLower();
    if (lists.empty())
        return QStringLiteral("No pages to export");
    if (ext == QLatin1String("pdf"))
        return writePdf(lists, filename, o);
    if (lists.size() > 1)
        return QStringLiteral("Cannot write several pages to one %1 file").arg(ext);
    const DisplayList& list = *lists.front();
    if (ext == QLatin1String("svg"))
        return writeFile(filename, writeSvg(list, SvgOptions{o.title}));
    if (ext == QLatin1String("emf")) {
        const auto emf = writeEmf(list, EmfOptions{o.title});
        if (emf.isEmpty())
            return QStringLiteral("Cannot composite EMF image at 300 DPI");
        return writeFile(filename, emf);
    }
    if (ext == QLatin1String("eps") || ext == QLatin1String("ps"))
        return QStringLiteral("Feusz does not write EPS or PostScript files. Export to PDF or "
                              "SVG instead");
    if (!exportFormats().contains(ext))
        return QStringLiteral("Unknown export format '%1'").arg(ext);
    // Veusz ExportRunnable.doExport(): PNG files may be transparent, others
    // are opaque. Here every format that can be transparent may be.
    const bool png = ext == QLatin1String("png");
    const bool tiff = ext.startsWith(QLatin1String("tif"));
    const bool webp = ext == QLatin1String("webp");
    const bool transparent =
        (png || tiff || webp || ext == QLatin1String("avif")) && o.background.alpha() == 0;
    QColor background = o.background;
    background.setAlpha(255);
    QImage image = renderImage(
        list, o.dpi, transparent ? QColor(Qt::transparent) : background, o.antialias);
    if (image.isNull())
        return QStringLiteral("Cannot allocate bitmap (512 MiB limit). Check the page size "
                              "and DPI, or export as PDF or SVG.");
    const int maxWebpSide = 16383; // (the format's limit)
    if (webp && std::max(image.width(), image.height()) > maxWebpSide)
        return QStringLiteral("WebP images are limited to %1 pixels on a side, and this one is "
                              "%2 x %3. Use a lower DPI or another format.")
            .arg(maxWebpSide)
            .arg(image.width())
            .arg(image.height());
    if (!png && !transparent)
        image = std::move(image).convertToFormat(QImage::Format_RGB32);
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, ext.toLatin1());
    if (png) {
        // (as compressed as it gets)
        writer.setCompression(100);
        writer.setQuality(0);
    } else {
        if (tiff)
            writer.setCompression(1); // LZW
        else if (ext.startsWith(QLatin1String("jp"))) {
            writer.setOptimizedWrite(true);
            writer.setProgressiveScanWrite(true);
        }
        writer.setQuality(o.quality); // (WebP: 100 is lossless)
    }
    if (!writer.write(image))
        return QStringLiteral("Cannot write '%1' as %2").arg(filename, ext);
    buffer.close();
    if (png && !o.document.isEmpty())
        data = embedDocumentInPng(data, o.document);
    return writeFile(filename, data);
}

namespace {

// A page's name as part of a file name
QString pageFileName(QString name) {
    for (QChar& c : name)
        if (c.unicode() < 32 || c.unicode() == 127 || QStringLiteral("/\\:*?\"<>|").contains(c))
            c = QLatin1Char('_');
    return name;
}

// A file or folder name made with a page's name: not "." or "..", nor
// ending with what Windows drops ("name." is "name"), nor a device
QString safePathPart(QString part) {
    if (part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' ')))
        part.back() = QLatin1Char('_');
    // (a device with any extension is still the device: NUL.png)
    static const QRegularExpression device(
        QStringLiteral("^(CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|(COM|LPT)[0-9\u00b9\u00b2\u00b3]) *(\\.|$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (device.match(part).hasMatch())
        part.prepend(QLatin1Char('_'));
    return part;
}

} // namespace

QString exportFileName(const QString& templ, int page, const QString& pageName,
                       const QString& none) {
    QString out = templ;
    if (page <= 0)
        for (const char* p : {"%PAGE%", "%PAGE00%", "%PAGE000%", "%PAGENAME%"})
            out.replace(QLatin1String(p), none);
    out.replace(QLatin1String("%PAGE%"), QString::number(page));
    out.replace(QLatin1String("%PAGE00%"), QStringLiteral("%1").arg(page, 2, 10, QLatin1Char('0')));
    out.replace(QLatin1String("%PAGE000%"),
                QStringLiteral("%1").arg(page, 3, 10, QLatin1Char('0')));
    const QLatin1String placeholder("%PAGENAME%");
    if (!out.contains(placeholder))
        return out;
    // (the folders of the template are the user's own)
    static const QRegularExpression partOfPath(QDir::separator() == QLatin1Char('\\')
                                                   ? QStringLiteral(R"([^/\\]+)")
                                                   : QStringLiteral("[^/]+"));
    const QString name = pageFileName(pageName);
    QString path;
    qsizetype done = 0;
    for (auto it = partOfPath.globalMatch(out); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        QString part = m.captured();
        if (part.contains(placeholder))
            part = safePathPart(part.replace(placeholder, name));
        path += QStringView(out).mid(done, m.capturedStart() - done);
        path += part;
        done = m.capturedEnd();
    }
    return path + out.mid(done);
}

bool writePng(const QImage& image, QIODevice& output) {
    return output.open(QIODevice::WriteOnly) && image.save(&output, "PNG");
}

QString checkExportPaths(const std::vector<std::pair<QString, int>>& files) {
    QHash<QString, int> seen;
    for (const auto& [path, page] : files) {
        const QFileInfo info(path);
        const QString parent = info.dir().canonicalPath();
        QString key = parent.isEmpty() ? info.absoluteFilePath()
                                       : QDir(parent).filePath(info.fileName());
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        // Protect new files on typically case-insensitive volumes.
        key = key.toCaseFolded();
#endif
        const auto it = seen.constFind(key);
        if (it != seen.cend())
            return QStringLiteral("Pages %1 and %2 would write the same file '%3'. "
                                  "Use %PAGE% and select each page once.")
                .arg(it.value()).arg(page).arg(path);
        seen.insert(key, page);
    }
    return {};
}

ExportPlan planExport(const QString& filename, const std::vector<int>& chosen,
                      const std::vector<const Widget*>& pages, ExportNaming naming,
                      const QStringList& also, const QString& none) {
    if (chosen.empty())
        return {{}, QStringLiteral("No pages to export")};
    for (int pg : chosen)
        if (pg < 0 || size_t(pg) >= pages.size())
            return {{}, QStringLiteral("there is no page %1").arg(pg)};

    ExportPlan plan;
    if (naming == ExportNaming::PerPage) {
        for (int pg : chosen) {
            const QString path = exportFileName(filename, pg + 1, pages[size_t(pg)]->name());
            plan.targets.push_back({{path}, {pg}});
        }
    } else {
        const QString path = naming == ExportNaming::Literal
                                 ? filename : exportFileName(filename, 0, QString(), none);
        plan.targets.push_back({{path}, chosen});
    }
    std::vector<std::pair<QString, int>> destinations;
    for (auto& target : plan.targets) {
        QString base = target.files.front();
        const QString suffix = QFileInfo(base).suffix();
        if (!suffix.isEmpty())
            base.chop(suffix.size() + 1);
        for (const QString& ext : also)
            target.files << base + QLatin1Char('.') + ext;
        for (const QString& path : target.files) {
            const QString ext = QFileInfo(path).suffix().toLower();
            if (target.pages.size() > 1 && ext != QLatin1String("pdf"))
                return {{}, QStringLiteral("Cannot write several pages to one %1 file").arg(ext)};
            destinations.emplace_back(path, target.pages.front() + 1);
        }
    }
    if (const auto error = checkExportPaths(destinations); !error.isEmpty())
        return {{}, error};
    return plan;
}

bool hasPagePlaceholder(const QString& templ) {
    for (const char* p : {"%PAGENAME%", "%PAGE%", "%PAGE00%", "%PAGE000%"})
        if (templ.contains(QLatin1String(p)))
            return true;
    return false;
}

std::optional<std::vector<int>> parsePageList(const QString& text, int pageCount,
                                              const std::vector<int>& visible, QString& error) {
    auto shown = [&](int pg) {
        return pg >= 0 && pg < pageCount &&
               std::find(visible.begin(), visible.end(), pg) != visible.end();
    };
    std::vector<int> pages;
    for (QString part : text.split(QLatin1Char(','))) {
        part.remove(QLatin1Char(' '));
        bool ok1 = false, ok2 = true;
        if (const qsizetype dash = part.indexOf(QLatin1Char('-')); dash >= 0) {
            const int from = part.left(dash).toInt(&ok1);
            const int to = part.mid(dash + 1).toInt(&ok2);
            if (ok1 && ok2)
                for (int pg = from - 1; pg < std::min(to, pageCount); ++pg)
                    if (shown(pg))
                        pages.push_back(pg);
        } else {
            const int pg = part.toInt(&ok1) - 1;
            if (ok1 && shown(pg))
                pages.push_back(pg);
        }
        if (!ok1 || !ok2) {
            error = QStringLiteral("Error: invalid list of pages");
            return std::nullopt;
        }
    }
    return pages;
}

QString paintPages(const std::vector<const DisplayList*>& lists, QPagedPaintDevice& device) {
    if (lists.empty())
        return {};
    QPainter p;
    if (!p.begin(&device))
        return QStringLiteral("Cannot print");
    for (size_t i = 0; i < lists.size(); ++i) {
        // start new pages between each page
        if (i > 0 && !device.newPage()) {
            p.end();
            return QStringLiteral("Cannot start a new page");
        }
        p.save();
        p.scale(device.logicalDpiX() / 72.0, device.logicalDpiY() / 72.0);
        replay(*lists[i], p);
        p.restore();
    }
    p.end();
    return {};
}

std::vector<int> printOrder(int from, int to, bool lastFirst, int copies) {
    std::vector<int> pages;
    for (int c = 0; c < copies; ++c) {
        if (lastFirst)
            for (int i = to; i >= from; --i)
                pages.push_back(i - 1);
        else
            for (int i = from; i <= to; ++i)
                pages.push_back(i - 1);
    }
    return pages;
}

} // namespace feusz::render
