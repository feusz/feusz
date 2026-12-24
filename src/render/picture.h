// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QRectF>

#include <memory>

class QSvgRenderer;

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

// The picture of a Veusz ImageFile or SVGFile widget (an "imagefile" or
// "svgfile"): a raster image, or an SVG drawing
struct Picture {
    QImage image;
    std::shared_ptr<QSvgRenderer> svg;
    QRectF viewBox; // the SVG's own (the renderer's is changed as it draws)
    bool isNull() const;
    // the image's pixels, or the SVG's view box
    QRectF bounds() const;
};

// Veusz ImageFile/SVGFile.updateCachedImage() and updateCachedEmbedded():
// the picture of widget `w` from its file (a relative name from the
// document's folder) or, if the file name is "{embedded}", from its
// embedded data (base64); kept for later while the file is unchanged.
// Null if there is none.
Picture loadPicture(const Document& doc, const Widget& w);

} // namespace feusz::render
