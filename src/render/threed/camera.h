// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/camera.h (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#pragma once

#include "render/threed/mmaths.h"

namespace feusz::threed {

class Camera {
public:
    Camera();

    // Look at target position from eye, given up vector.
    // See glm code lookAt
    void setPointing(const Vec3& eye, const Vec3& target, const Vec3& up);

    // fovy_degrees: total field of view in degrees
    // znear: clip things nearer than this (should be as big as
    //        possible for precision)
    // zfar: far clipping plane.
    void setPerspective(double fov_degrees = 90, double znear = 0.1, double zfar = 100);

public:
    Mat4 viewM;  // view matrix
    Mat4 perspM; // perspective matrix
    Mat4 combM;  // combined matrix
    Vec3 eye;    // location of eye
};

} // namespace feusz::threed
