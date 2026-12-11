// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/twod.h (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#pragma once

#include "render/threed/mmaths.h"

namespace feusz::threed {

enum ISect { LINE_NOOVERLAP, LINE_CROSS, LINE_OVERLAP };

// Do the two line segments p1->p2, q1->q2 cross or overlap?
// return LINE_NOOVERLAP if no overlap
//        LINE_CROSS if they cross somewhere
//        LINE_OVERLAP if they lie on top of each other partially
// if posn != 0, return crossing position if LINE_CROSS
// if LINE_OVERLAP the two end points of overlap are returned in posn and posn2
// Assumes that the line segments are finite.

ISect twodLineIntersect(Vec2 p1, Vec2 p2, Vec2 q1, Vec2 q2, Vec2* posn = 0, Vec2* posn2 = 0);

// clip 2D polygon by a 2nd polygon (must be clockwise polygons)
Vec2Vector twodPolyEdgeClip(Vec2Vector inPoly, const Vec2Vector& clipPoly);

// area of polygon (+ve -> clockwise)
double twodPolyArea(const Vec2Vector& poly);

// ensure polygon is clockwise
void twodPolyMakeClockwise(Vec2Vector* poly);

// does line cross polygon? (make sure poly is defined clockwise)
bool twodLineIntersectPolygon(Vec2 p1, Vec2 p2, const Vec2Vector& poly);

} // namespace feusz::threed
