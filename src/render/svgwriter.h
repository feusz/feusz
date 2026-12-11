// SPDX-License-Identifier: GPL-3.0-or-later
// SVG written directly from a display list (plan §5.6): every item becomes
// one element with its state given explicitly, clips become clipPath and
// nested groups. Neither Qt SVG nor a QPaintEngine is involved.
#pragma once

#include "render/displaylist.h"

#include <QByteArray>

namespace feusz::render {

struct SvgOptions {
    QString title; // <title>, if any
};

QByteArray writeSvg(const DisplayList& list, const SvgOptions& options = {});

// SVG path data ("M 1 2 L 3 4 C ... Z") of a path.
QString svgPathData(const QPainterPath& path);

// Numbers as written in SVG: shortest exact-enough decimal.
QString svgNumber(double v);

} // namespace feusz::render
