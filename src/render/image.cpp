// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/image.h"

#include "render/axis.h"
#include "render/colormap.h"
#include "render/data2d.h"
#include "render/style.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/error.h"
#include "core/setting.h"
#include "core/widget.h"

#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <limits>

namespace feusz::render {

namespace {

using Vec = std::vector<double>;
using Rows = std::vector<std::vector<double>>;

void checkRaster(double width, double height) {
    constexpr double maxPixels = 512. * 1024 * 1024 / 4;
    if (!(width > 0 && height > 0 && width <= maxPixels && height <= maxPixels &&
          width * height <= maxPixels))
        throw Error(QStringLiteral("Invalid intermediate image size or 512 MiB limit exceeded"));
}

void checkImage(const QImage& image) {
    if (image.isNull())
        throw Error(QStringLiteral("Could not allocate intermediate plot image"));
}

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

// Veusz Image.getDataValueRange(). (Feusz) Automatic limits leave out
// infinities, and on a log scale values that are not positive, which it
// cannot show: Veusz takes their minimum, so a single zero makes every
// colour undefined and the whole image transparent.
std::pair<double, double> dataValueRange(const SettingsGroup& s, const Dataset2D* data) {
    const bool log =
        settingString(s, QStringLiteral("colorScaling"), QStringLiteral("linear")) ==
        QLatin1String("log");
    auto extreme = [&](bool wantMin) {
        double out = std::nan("");
        for (const auto& row : data->rows())
            for (double v : row)
                if (std::isfinite(v) && !(log && v <= 0) &&
                    (std::isnan(out) || (wantMin ? v < out : v > out)))
                    out = v;
        return out;
    };
    const bool haveData = data && data->rowCount() != 0;
    const std::optional<double> mn = floatOrAuto(s, QStringLiteral("min"));
    double minval = mn ? *mn : haveData ? extreme(true) : 0.;
    const std::optional<double> mx = floatOrAuto(s, QStringLiteral("max"));
    double maxval = mx ? *mx : haveData ? extreme(false) : minval + 1;
    // (no data to take them from: Veusz' defaults)
    if (std::isnan(minval))
        minval = log ? 1. : 0.;
    if (std::isnan(maxval))
        maxval = log ? 10. : minval + 1;
    return {minval, maxval};
}

// (Feusz) a warning if a log colour scale cannot show some of `data`
void warnLogScale(const Context& ctx, const Widget& w, const Dataset2D* data, double minval,
                  double maxval) {
    if (settingString(w.settings(), QStringLiteral("colorScaling"), QStringLiteral("linear")) !=
        QLatin1String("log"))
        return;
    if (!(minval > 0 && maxval > 0)) {
        warnLogLimits(ctx, w.path(), QStringLiteral("log"), minval, maxval);
        return;
    }
    if (!data)
        return;
    for (const auto& row : data->rows())
        for (double v : row)
            if (v <= 0) {
                ctx.warn(QStringLiteral("%1: values that are not positive are transparent on a "
                                        "log colour scale")
                             .arg(w.path()));
                return;
            }
}

// Veusz qtloops.plotImageAsRects() and plotNonlinearImageAsBoxes(): a
// box per pixel, in that pixel's colour
void drawBox(DisplayList& out, QRectF r, const QRectF& clip, const QColor& col) {
    r = r.normalized() & clip;
    if (!r.isValid())
        return;
    const int alpha = col.alpha();
    if (alpha == 0)
        return;
    QPainterPath path;
    path.addRect(r);
    if (alpha == 255) {
        // opaque, so outlined to avoid antialiasing gaps between boxes
        // (QPen width 0: 1 pixel)
        Stroke pen;
        pen.color = col;
        pen.width = 0.8;
        out.drawPath(path, Fill{col}, pen);
    } else {
        out.drawPath(path, Fill{col}, std::nullopt);
    }
}

// Veusz cropGridImageToBox(): the image and its pixel edges (in plotter
// coordinates) cropped to the pixels within `posn`
void cropGridImageToBox(QImage& image, Vec& gridx, Vec& gridy, const QRectF& posn) {
    // trimGrid(): the index range of the grid within p1..p2
    auto trimGrid = [](const Vec& grid, double p1, double p2) {
        const qsizetype n = qsizetype(grid.size());
        auto right = [](const Vec& g, double v) {
            return qsizetype(std::upper_bound(g.begin(), g.end(), v) - g.begin());
        };
        auto left = [](const Vec& g, double v) {
            return qsizetype(std::lower_bound(g.begin(), g.end(), v) - g.begin());
        };
        if (grid.front() < grid.back())
            return std::pair{std::max<qsizetype>(right(grid, p1) - 1, 0),
                             std::min(left(grid, p2), n) + 1};
        const Vec gridr(grid.rbegin(), grid.rend());
        return std::pair{std::max<qsizetype>(n - left(gridr, p2) - 1, 0),
                         std::min(n - right(gridr, p1), n) + 1};
    };
    // trimEdge(): the outer edges trimmed to minval..maxval
    auto trimEdge = [](Vec& grid, double minval, double maxval) {
        if (grid.front() < grid.back()) {
            grid.front() = std::max(grid.front(), minval);
            grid.back() = std::min(grid.back(), maxval);
        } else {
            grid.front() = std::min(grid.front(), maxval);
            grid.back() = std::max(grid.back(), minval);
        }
    };
    const auto [x1, x2] = trimGrid(gridx, posn.left(), posn.right());
    const auto [y1, y2] = trimGrid(gridy, posn.top(), posn.bottom());
    const qsizetype nx = qsizetype(gridx.size()), ny = qsizetype(gridy.size());
    if (x1 > 0 || y1 > 0 || x2 < nx - 1 || y2 < ny - 1) {
        // Veusz copies image rows from len(gridy) - y2, a row above the
        // image when y2 is len(gridy) + 1 (an image within the graph's
        // height, cropped in x), so shifting the image a row; here the
        // ends are those of the grid slices, as numpy's slices stop there
        const qsizetype xe = std::min(x2, nx), ye = std::min(y2, ny);
        image = image.copy(int(x1), int(ny - ye), int(xe - x1 - 1), int(ye - y1 - 1));
        gridx = Vec(gridx.begin() + x1, gridx.begin() + xe);
        gridy = Vec(gridy.begin() + y1, gridy.begin() + ye);
        trimEdge(gridx, posn.left(), posn.right());
        trimEdge(gridy, posn.top(), posn.bottom());
    }
}

// Veusz qtloops resampleNonlinearImage(): the image as a bitmap of
// x0..x1 by y0..y1, each output pixel the input pixel over its centre
// (the indices kept within the image, which Veusz does not check)
QImage resampleNonlinearImage(const QImage& img, int x0, int y0, int x1, int y1, const Vec& xedge,
                              const Vec& yedge) {
    if (x0 > x1)
        std::swap(x0, x1);
    if (y0 > y1)
        std::swap(y0, y1);
    checkRaster(double(x1) - x0, double(y1) - y0);
    const int xw = x1 - x0, yw = y1 - y0;
    QImage outimg(xw, yw, img.format());
    checkImage(outimg);
    const int xdim = int(xedge.size()), ydim = int(yedge.size());
    const int maxix = std::min(xdim - 2, img.width() - 1);
    const int maxiy = std::min(ydim - 2, img.height() - 1);
    if (maxix < 0 || maxiy < 0)
        return outimg;
    int iy = 0;
    for (int oy = 0; oy < yw; ++oy) {
        while (iy < maxiy && yedge[size_t(ydim - 2 - iy)] <= oy + y0 + 0.5)
            ++iy;
        auto* oscan = reinterpret_cast<QRgb*>(outimg.scanLine(oy));
        const auto* iscan = reinterpret_cast<const QRgb*>(img.constScanLine(iy));
        int ix = 0;
        for (int ox = 0; ox < xw; ++ox) {
            while (ix < maxix && xedge[size_t(ix + 1)] <= ox + x0 + 0.5)
                ++ix;
            oscan[ox] = iscan[ix];
        }
    }
    return outimg;
}

} // namespace

void warnLogLimits(const Context& ctx, const QString& who, const QString& scaling, double minval,
                   double maxval) {
    if (scaling == QLatin1String("log") && !(minval > 0 && maxval > 0))
        ctx.warn(QStringLiteral("%1: the limits of a log colour scale must be positive").arg(who));
}

QImage applyColorMap(const Context& ctx, const QString& cmapName, bool invert,
                     const QString& scaling, const Rows& rows, double minval, double maxval,
                     double transparency, const Rows* alpha) {
    ColorMap cmap = colorMap(ctx.document(), cmapName, invert);
    cmap = orderedColorMap(std::move(cmap), minval, maxval);
    cmap = transparentColorMap(std::move(cmap), transparency);
    if (rows.empty() || rows.front().empty())
        return {};
    checkRaster(double(rows.front().size()), double(rows.size()));
    const int yw = int(rows.size());
    const int xw = rows.empty() ? 0 : int(rows[0].size());
    QImage img(xw, yw, QImage::Format_ARGB32);
    checkImage(img);
    // numpyToQImage(): numpy row 0 is the bottom line of the image
    for (int y = 0; y < yw; ++y) {
        auto* line = reinterpret_cast<QRgb*>(img.scanLine(yw - y - 1));
        for (int x = 0; x < xw; ++x)
            line[x] = colorOfFraction(applyScaling(rows[size_t(y)][size_t(x)], scaling, minval,
                                                   maxval),
                                      cmap)
                          .rgba();
    }
    if (alpha) {
        // applyImageTransparancy()
        const int axw = std::min(alpha->empty() ? 0 : int((*alpha)[0].size()), xw);
        const int ayw = std::min(int(alpha->size()), yw);
        for (int y = 0; y < ayw; ++y) {
            auto* line = reinterpret_cast<QRgb*>(img.scanLine(ayw - y - 1));
            for (int x = 0; x < axw; ++x) {
                const double v = std::clamp((*alpha)[size_t(y)][size_t(x)], 0., 1.);
                const QRgb c = line[x];
                line[x] = qRgba(qRed(c), qGreen(c), qBlue(c), int(qAlpha(c) * v));
            }
        }
    }
    return img;
}

bool imageRange(const Document& doc, const Widget& image, const QString& dep, bool logAxis,
                std::array<double, 2>& range) {
    bool unknown = false;
    const auto d = data2D(doc, image.settings().setting(QStringLiteral("data")), unknown);
    if (!d)
        return !unknown;
    const auto rangeOf = logAxis ? positiveRange : edgeRange;
    const auto [lo, hi] = dep == QLatin1String("sx") ? rangeOf(d->xAxis(), d->columnCount())
                                                     : rangeOf(d->yAxis(), d->rowCount());
    if (dep == QLatin1String("sx") || dep == QLatin1String("sy")) {
        range[0] = std::min(range[0], lo);
        range[1] = std::max(range[1], hi);
    }
    return true;
}

std::optional<ColorbarParameters> colorbarParameters(const Context& ctx, const Widget& plotter,
                                                     QString& why) {
    const SettingsGroup& s = plotter.settings();
    ColorbarParameters p;
    if (plotter.typeName() == QLatin1String("image")) {
        bool unknown = false;
        const auto d = data2D(ctx.document(), s.setting(QStringLiteral("data")), unknown);
        if (unknown) {
            why = QStringLiteral("colorbar (image data need Python)");
            return std::nullopt;
        }
        std::tie(p.min, p.max) = dataValueRange(s, d.get());
        p.scaling = settingString(s, QStringLiteral("colorScaling"), QStringLiteral("linear"));
        p.colorMap = settingString(s, QStringLiteral("colorMap"), QStringLiteral("grey"));
        p.transparency = settingNumber(s, QStringLiteral("transparency"), 0);
        p.invert = settingBool(s, QStringLiteral("colorInvert"));
        return p;
    }
    if (plotter.typeName() == QLatin1String("xy") ||
        plotter.typeName() == QLatin1String("nonorthpoint")) {
        const SettingsGroup& c = group(plotter, QStringLiteral("Color"));
        // the map that is drawn: of the markers' fill, or else of their
        // border, the line or the error bars (Veusz has that of the fill only)
        const SettingsGroup* shown = &group(plotter, QStringLiteral("MarkerFill"));
        const bool markers = settingString(s, QStringLiteral("marker")) != QLatin1String("none");
        const auto drawn = [](const SettingsGroup* g) {
            return g && !settingBool(*g, QStringLiteral("hide")) &&
                   settingString(*g, QStringLiteral("colorMap"), QStringLiteral("none")) !=
                       QLatin1String("none");
        };
        if (!markers || !drawn(shown))
            for (const char* name : {"MarkerLine", "PlotLine", "ErrorBarLine"})
                if (const SettingsGroup* g = s.group(QLatin1String(name));
                    drawn(g) && (markers || qstrcmp(name, "MarkerLine") != 0)) {
                    shown = g;
                    break;
                }
        p.min = settingNumber(c, QStringLiteral("min"), 0);
        p.max = settingNumber(c, QStringLiteral("max"), 1);
        p.scaling = settingString(c, QStringLiteral("scaling"), QStringLiteral("linear"));
        p.colorMap = settingString(*shown, QStringLiteral("colorMap"), QStringLiteral("grey"));
        p.invert = settingBool(*shown, QStringLiteral("colorMapInvert"));
        return p;
    }
    why = QStringLiteral("colorbar (of %1)").arg(plotter.typeName());
    return std::nullopt;
}

QString drawImage(const Context& ctx, DisplayList& out, const Widget& image, Axis& xa, Axis& ya,
                  const QRectF& posn) {
    const SettingsGroup& s = image.settings();
    const Document& doc = ctx.document();
    bool unknown = false;
    const auto data = data2D(doc, s.setting(QStringLiteral("data")), unknown);
    const auto trans = data2D(doc, s.setting(QStringLiteral("transparencyData")), unknown);
    if (unknown)
        return QStringLiteral("image (data need Python)");
    if (!data)
        return {};

    // Veusz clipAxesBounds()
    xa.updateLocation(posn);
    ya.updateLocation(posn);
    const QRectF clip(QPointF(std::min(xa.parr1(), xa.parr2()), std::min(ya.parr1(), ya.parr2())),
                      QPointF(std::max(xa.parr1(), xa.parr2()), std::max(ya.parr1(), ya.parr2())));

    const auto [rx0, rx1] = edgeRange(data->xAxis(), data->columnCount());
    const auto [ry0, ry1] = edgeRange(data->yAxis(), data->rowCount());
    Vec pltx = xa.dataToPlotter({rx0, rx1});
    Vec plty = ya.dataToPlotter({ry0, ry1});
    if (std::abs(pltx[0] - pltx[1]) < 1e-2 || std::abs(plty[0] - plty[1]) < 1e-2)
        return {};

    const auto [minval, maxval] = dataValueRange(s, data.get());
    warnLogScale(ctx, image, data.get(), minval, maxval);
    QImage img = applyColorMap(
        ctx, settingString(s, QStringLiteral("colorMap"), QStringLiteral("grey")),
        settingBool(s, QStringLiteral("colorInvert")),
        settingString(s, QStringLiteral("colorScaling"), QStringLiteral("linear")), data->rows(),
        minval, maxval, settingNumber(s, QStringLiteral("transparency"), 0),
        trans ? &trans->rows() : nullptr);
    const QString drawmode = settingString(s, QStringLiteral("drawMode"), QStringLiteral("default"));

    QPainterPath clipPath;
    clipPath.addRect(clip);

    const bool linearAxes = xa.isLinear() && ya.isLinear();
    if (!isLinearImage(*data) ||
        (!linearAxes && settingString(s, QStringLiteral("mapping"), QStringLiteral("pixels")) ==
                            QLatin1String("pixels"))) {
        // Veusz drawNonlinearImage()
        Vec xe = pixelEdges(data->xAxis(), data->columnCount(),
                            [&](const Vec& v) { return xa.dataToPlotter(v); });
        Vec ye = pixelEdges(data->yAxis(), data->rowCount(),
                            [&](const Vec& v) { return ya.dataToPlotter(v); });
        const int w = img.width(), h = img.height();
        if (int(xe.size()) != w + 1 || int(ye.size()) != h + 1)
            return {}; // (Veusz raises an error)
        out.beginClip(clipPath);
        if (drawmode == QLatin1String("resample-pixels") ||
            drawmode == QLatin1String("resample-smooth")) {
            // map the image to a linear bitmap, cropped to the graph
            cropGridImageToBox(img, xe, ye, posn);
            if (xe.size() < 2 || ye.size() < 2) {
                out.endClip();
                return {};
            }
            checkImage(img);
            // The sampler walks left to right, top to bottom. Normalize the
            // grid and its corresponding source pixels together after cropping.
            const bool flipX = xe.front() > xe.back();
            const bool flipY = ye.front() < ye.back();
            if (flipX)
                std::reverse(xe.begin(), xe.end());
            if (flipY)
                std::reverse(ye.begin(), ye.end());
            if (flipX || flipY) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
                img = img.flipped((flipX ? Qt::Horizontal : Qt::Orientations()) |
                                  (flipY ? Qt::Vertical : Qt::Orientations()));
#else
                img = img.mirrored(flipX, flipY);
#endif
                checkImage(img);
            }
            for (double v : {xe.front(), xe.back(), ye.front(), ye.back()})
                if (!(std::abs(v) < std::numeric_limits<int>::max()))
                    throw Error(QStringLiteral("Invalid resampling coordinate"));
            const int x0 = int(std::min(xe.front(), xe.back()));
            const int x1 = int(std::max(xe.front(), xe.back()));
            const int y0 = int(std::min(ye.front(), ye.back()));
            const int y1 = int(std::max(ye.front(), ye.back()));
            if (x0 == x1 || y0 == y1) {
                out.endClip();
                return {};
            }
            checkRaster(double(x1) - x0, double(y1) - y0);
            QImage flat;
            if (drawmode == QLatin1String("resample-pixels") || x1 - x0 < 4 || y1 - y0 < 4) {
                flat = resampleNonlinearImage(img, x0, y0, x1, y1, xe, ye);
            } else {
                // rendered smaller and scaled up to smooth
                constexpr int sc = 4;
                auto floorDiv = [](int a) { return a / sc - (a % sc != 0 && a < 0); };
                Vec xs = xe, ys = ye;
                for (double& v : xs)
                    v /= sc;
                for (double& v : ys)
                    v /= sc;
                flat =
                    resampleNonlinearImage(img, floorDiv(x0), floorDiv(y0), floorDiv(x1),
                                           floorDiv(y1), xs, ys)
                        .scaled(x1 - x0, y1 - y0, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            checkImage(flat);
            out.drawImage(flat, QRectF(x0, y0, x1 - x0, y1 - y0), false);
            out.endClip();
            return {};
        }
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(x), j = size_t(y);
                drawBox(out, QRectF(QPointF(xe[i], ye[j]), QPointF(xe[i + 1], ye[j + 1])), clip,
                        img.pixelColor(x, h - 1 - y));
            }
        out.endClip();
        return {};
    }

    // Veusz cropLinearImageToBox(): pixels outside the bounds left out
    // (Veusz' test, comparing the bottom with the top and the reverse)
    if (pltx[0] < posn.left() || pltx[1] > posn.right() || plty[0] < posn.top() ||
        plty[1] > posn.bottom()) {
        const double x1 = posn.left(), y1 = posn.top(), x2 = posn.right(), y2 = posn.bottom();
        const double pltx1 = pltx[0], pltx2 = pltx[1];
        const double plty2 = plty[0], plty1 = plty[1];
        const int imw = img.width(), imh = img.height();
        const double pixw = (pltx2 - pltx1) / imw;
        const double pixh = (plty2 - plty1) / imh;
        int cut[4] = {0, 0, imw - 1, imh - 1};
        if (pltx1 < x1) {
            const int d = int((x1 - pltx1) / pixw);
            cut[0] += d;
            pltx[0] += d * pixw;
        }
        if (pltx2 > x2) {
            const int d = std::max(0, int((pltx2 - x2) / pixw) - 1);
            cut[2] -= d;
            pltx[1] -= d * pixw;
        }
        if (plty1 < y1) {
            const int d = int((y1 - plty1) / pixh);
            cut[1] += d;
            plty[1] += d * pixh;
        }
        if (plty2 > y2) {
            const int d = std::max(0, int((plty2 - y2) / pixh) - 1);
            cut[3] -= d;
            plty[0] -= d * pixh;
        }
        img = img.copy(cut[0], cut[1], cut[2] - cut[0] + 1, cut[3] - cut[1] + 1);
    }

    // the image from (pltx[0], plty[1]) to (pltx[1], plty[0]), mirrored
    // if an axis is reversed
    const double xw = pltx[1] - pltx[0];
    const double yw = plty[0] - plty[1];
    const QRectF target(std::min(pltx[0], pltx[1]), std::min(plty[0], plty[1]), std::abs(xw),
                        std::abs(yw));
    out.beginClip(clipPath);
    if (drawmode == QLatin1String("rectangles") ||
        (drawmode == QLatin1String("default") && (img.width() < 30 || img.height() < 30))) {
        // low resolution images as boxes
        const int w = img.width(), h = img.height();
        const double dx = xw / w, dy = yw / h;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                drawBox(out, QRectF(pltx[0] + x * dx, plty[1] + y * dy, dx, dy), clip,
                        img.pixelColor(x, y));
    } else {
        if (xw < 0 || yw < 0) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            img = img.flipped((xw < 0 ? Qt::Horizontal : Qt::Orientations()) |
                              (yw < 0 ? Qt::Vertical : Qt::Orientations()));
#else
            img = img.mirrored(xw < 0, yw < 0);
#endif
        }
        if (drawmode == QLatin1String("resample-pixels") ||
            drawmode == QLatin1String("resample-smooth")) {
            const double width = std::max(std::abs(xw), 1.);
            const double height = std::max(std::abs(yw), 1.);
            checkRaster(width, height);
            img = img.scaled(int(width), int(height), Qt::IgnoreAspectRatio,
                             drawmode == QLatin1String("resample-smooth")
                                 ? Qt::SmoothTransformation
                                 : Qt::FastTransformation);
        }
        checkImage(img);
        out.drawImage(img, target, false);
    }
    out.endClip();
    return {};
}

} // namespace feusz::render
