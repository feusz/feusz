// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/clipcontainer.h (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#pragma once

#include "render/threed/fragment.h"
#include "render/threed/objects.h"

namespace feusz::threed {

// container which clips children in a 3D box
class ClipContainer : public ObjectContainer {
public:
    ClipContainer(Vec3 _minpt, Vec3 _maxpt) : ObjectContainer(), minpt(_minpt), maxpt(_maxpt) {}

    void getFragments(const Mat4& perspM, const Mat4& outerM, FragmentVector& v);

    bool pointInBounds(Vec3 pt) const {
        return (pt(0) >= minpt(0) && pt(1) >= minpt(1) && pt(2) >= minpt(2) && pt(0) <= maxpt(0) &&
                pt(1) <= maxpt(1) && pt(2) <= maxpt(2));
    }

public:
    Vec3 minpt, maxpt;
};

} // namespace feusz::threed
