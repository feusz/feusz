// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz src/threed/scene.h (Copyright (C) 2015 Jeremy S. Sanders;
// GPL-2.0-or-later), changed only as Feusz needs.
#pragma once

#include "render/threed/camera.h"
#include "render/threed/mmaths.h"
#include "render/threed/objects.h"

#include <QtGui/QPainter>

#include <vector>

namespace feusz::threed {

class Scene {
public:
    enum RenderMode { RENDER_PAINTERS, RENDER_BSP };

private:
    // internal light color and position
    struct Light {
        Vec3 posn;
        double r, g, b;
    };

    // if passed to drawing routine, this is called after drawing each
    // fragment
    class DrawCallback {
    public:
        DrawCallback() {};
        virtual void drawnFragment(const Fragment& frag) = 0;
        virtual ~DrawCallback();
    };

public:
    Scene(RenderMode _mode) : mode(_mode) {}

    // add a light to a list
    void addLight(Vec3 posn, QColor col, double intensity);

    // render scene to painter in coordinate range given
    // (if scale<=0 then automatic scaling)
    void render(Object* root, QPainter* painter, const Camera& cam, double x1, double y1, double x2,
                double y2, double scale);

    // find widget id of pixel painted by drawing scene at (x, y)
    unsigned long long idPixel(Object* root, QPainter* painter, const Camera& cam, double x1,
                               double y1, double x2, double y2, double scale, double scaling, int x,
                               int y);

public:
    // last screen matrix
    Mat3 screenM;
    // Feusz: the width of a one-pixel pen of the output device (Veusz
    // draws surfaces with QPen(colour), one device pixel wide)
    double devicepixel = 1;

private:
    // calculate lighting norms for triangles
    void calcLighting();
    void calcLightingTriangle(Fragment& frag);
    void calcLightingLine(Fragment& frag);

    // compute projected coordinates
    void projectFragments(const Camera& cam);

    void doDrawing(QPainter* painter, const Mat3& screenM, double linescale, const Camera& cam,
                   DrawCallback* callback = 0);

    void drawPath(QPainter* painter, const Fragment& frag, QPointF pt1, QPointF pt2, QPointF pt3,
                  double linescale, double distscale);

    // different rendering modes
    void renderPainters(const Camera& cam);
    void renderBSP(const Camera& cam);

    // render scene to painter in coordinate range given
    // (if scale<=0 then automatic scaling)
    void render_internal(Object* root, QPainter* painter, const Camera& cam, double x1, double y1,
                         double x2, double y2, double scale, DrawCallback* callback = 0);

    // create pens/brushes
    QPen lineProp2QPen(const Fragment& frag, double linescale) const;
    QColor surfaceProp2QColor(const Fragment& frag) const;
    QBrush surfaceProp2QBrush(const Fragment& frag) const;
    QPen surfaceProp2QPen(const Fragment& frag) const;

private:
    RenderMode mode;
    FragmentVector fragments;
    std::vector<unsigned> draworder;
    std::vector<Light> lights;
};

} // namespace feusz::threed
