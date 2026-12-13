// SPDX-License-Identifier: GPL-3.0-or-later
// Comparing Feusz' display lists with Veusz' self-test renderings
// (veusz/document/selftest_export.py: SVG at 90 dpi, coordinates to 0.1,
// text laid out with fixed font metrics).
//
// Both sides are broken into units that do not depend on how drawing is
// grouped: each subpath of a fill or a stroke, each text run, each image.
#pragma once

#include "render/displaylist.h"

#include <QByteArray>
#include <QStringList>

#include <vector>

namespace feusz::render::test {

struct Unit {
    enum Kind { Fill, Stroke, Text, Image } kind = Fill;
    QColor color;
    double width = 0; // strokes
    QString text;     // text, as ASCII with XML character references
    int size = 0;     // text: rounded point size
    double angle = 0; // text, degrees
    std::vector<QPointF> points; // points
    // the points as Veusz writes them if drawn otherwise (a closed line
    // drawn as a polyline, in absolute coordinates, rather than a path)
    std::vector<QPointF> altPoints;
    // lines: ends cut by the clip region, which may be anywhere on the
    // line (clip regions are only known approximately)
    bool openEnd[2] = {false, false};
    // not reported if Veusz' output does not have it
    bool optional = false;
    QString describe() const;
};

// Units of a Veusz self-test file, in points. On a parse error `error`
// is set.
std::vector<Unit> veuszUnits(const QByteArray& svg, QString* error);
// Units of a display list.
std::vector<Unit> listUnits(const DisplayList& list);

struct Comparison {
    int feuszUnits = 0;
    int veuszUnits = 0;
    int matched = 0;
    int missingCollapsedTriangles = 0;
    QStringList unmatched; // Feusz units with no Veusz counterpart
    QStringList missing;   // Veusz units Feusz did not draw (up to a limit)
};

Comparison compareUnits(const std::vector<Unit>& feusz, const std::vector<Unit>& veusz,
                        double tolerance = 0.3);

} // namespace feusz::render::test
