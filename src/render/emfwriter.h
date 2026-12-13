// SPDX-License-Identifier: GPL-3.0-or-later
// EMF (Windows enhanced metafile) written directly from a display list,
// on every platform, as the SVG writer is (plan §5.6, §7.2). Follows Veusz
// document/emf_export.py (EMFPaintEngine, with pyemf3): text becomes glyph
// outlines, so the picture needs none of its fonts. Pages with gradients
// or translucent paths/text are composited at 300 dpi. Images keep alpha
// (EMR_ALPHABLEND) and clips nest (EMR_SAVEDC, EMR_SELECTCLIPPATH).
#pragma once

#include "render/displaylist.h"

#include <QByteArray>

namespace feusz::render {

struct EmfOptions {
    QString title; // in the description, after "Feusz"
};

// The EMF file. Coordinates are 1/100 pt.
QByteArray writeEmf(const DisplayList& list, const EmfOptions& options = {});

} // namespace feusz::render
