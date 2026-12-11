// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/fragment.cpp (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#include "render/threed/fragment.h"

namespace feusz::threed {

FragmentParameters::~FragmentParameters() {}

void FragmentPathParameters::callback(QPainter* /*painter*/, QPointF /*pt1*/, QPointF /*pt2*/, QPointF /*pt3*/,
                                      int /*index*/, double /*scale*/, double /*linescale*/) {}

} // namespace feusz::threed
