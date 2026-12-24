// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Veusz veusz/widgets/scene3d.py, graph3d.py (Copyright (C) 2013-2018
// Jeremy S. Sanders; GPL-2.0-or-later).
#include "render/scene3d.h"
#include "render/palette.h"

#include "core/setting.h"
#include "core/widget.h"
#include "render/axis3d.h"
#include "render/plotters.h"
#include "render/plotters3d.h"
#include "render/recorder.h"
#include "render/style.h"
#include "render/text.h"
#include "render/threed/camera.h"
#include "render/threed/objects.h"
#include "render/threed/scene.h"

#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>

namespace feusz::render {

namespace {

using namespace feusz::render::d3;
using std::numbers::pi;

bool isAxis3D(const Widget& w) {
    return w.typeName() == QLatin1String("axis3d");
}

// Veusz Graph3D
class Graph3D {
public:
    Graph3D(DrawTarget& target, const Widget& w, QStringList& skipped)
        : m_target(target), m_ctx(target.ctx), m_w(w), m_skipped(skipped) {}

    // Veusz Graph3D.drawToObject()
    Object* drawToObject() {
        const SettingsGroup& s = m_w.settings();

        findAxisRanges();

        auto* cont = new ObjectContainer();
        cont->objM =
            // graph position
            translationM4(Vec3(settingNumber(s, QStringLiteral("xPos"), 0.5) -
                                   0.5 * settingNumber(s, QStringLiteral("xSize"), 1),
                               settingNumber(s, QStringLiteral("yPos"), 0.5) -
                                   0.5 * settingNumber(s, QStringLiteral("ySize"), 1),
                               settingNumber(s, QStringLiteral("zPos"), 0.5) -
                                   0.5 * settingNumber(s, QStringLiteral("zSize"), 1))) *
            // graph size
            scaleM4(Vec3(settingNumber(s, QStringLiteral("xSize"), 1),
                         settingNumber(s, QStringLiteral("ySize"), 1),
                         settingNumber(s, QStringLiteral("zSize"), 1)));

        // add graph box
        addBorder(cont);
        // add graph behind fill
        addBackSurface(cont);

        // Veusz setupAutoColor(): plotters take the automatic colours in
        // order, starting again in each graph
        std::vector<std::pair<const Widget*, int>> plotters;
        for (const auto& c : m_w.children())
            if (isPlotter3D(*c))
                plotters.emplace_back(c.get(), 1);
        const AutoColors autoColors(m_ctx, plotters);

        // build 3d scene from children
        for (const auto& c : m_w.children()) {
            if (isAxis3D(*c)) {
                // (D23: Veusz draws hidden axes. They still place plotters.)
                if (settingBool(c->settings(), QStringLiteral("hide")))
                    continue;
                Axis3D& axis = *m_axes.at(c.get());
                if (m_unknownRange.count(&axis)) {
                    m_skipped
                        << QStringLiteral("axis3d (range from %1)").arg(m_unknownRange.at(&axis));
                    continue;
                }
                if (const QString why = axis.unsupported(); !why.isEmpty()) {
                    m_skipped << why;
                    continue;
                }
                cont->addObject(axis.drawToObject(m_target));
            } else if (isPlotter3D(*c)) {
                // (not on an axis Feusz cannot draw)
                bool drawable = true;
                for (const auto& [axname, dep] : affectedAxes3D(*c))
                    if (Axis3D* a = axisNamed(axname); a && m_unknownRange.count(a))
                        drawable = false;
                if (!drawable) {
                    if (!settingBool(c->settings(), QStringLiteral("hide")))
                        m_skipped << c->typeName() + QStringLiteral(" (on an axis not drawn)");
                    continue;
                }
                m_ctx.setAutoColor(autoColors.name(*c), autoColors.place(*c));
                QString why;
                Object* obj = plotterObject3D(m_target, *c, lookup(), why);
                m_ctx.setAutoColor(QStringLiteral("foreground"));
                if (!why.isEmpty())
                    m_skipped << why;
                if (obj)
                    cont->addObject(obj);
            } else {
                m_skipped << c->typeName();
            }
        }
        return cont;
    }

private:
    Axis3D* axisNamed(const QString& name) const {
        // (the first child of that name, as Veusz Graph3D.getAxesDict())
        for (const auto& c : m_w.children())
            if (isAxis3D(*c) && c->name() == name)
                return m_axes.at(c.get()).get();
        return nullptr;
    }

    AxisLookup lookup() const {
        return [this](const QString& name) { return axisNamed(name); };
    }

    // Veusz PaintHelper's axis ranges (page.py AxisDependHelper) for the
    // axes of this graph: each axis using an automatic range takes the
    // range of what its plotters give, once the axes they need first
    // (Veusz requiresAxisRange) have theirs
    void findAxisRanges() {
        for (const auto& c : m_w.children())
            if (isAxis3D(*c))
                m_axes[c.get()] = std::make_unique<Axis3D>(m_ctx, *c);

        struct Dep {
            const Widget* plotter;
            QString dep;
            Axis3D* axis;
            std::vector<Axis3D*> needs;
            bool done = false;
        };
        std::vector<Dep> deps;
        std::map<Axis3D*, std::array<double, 2>> ranges;
        for (const auto& c : m_w.children()) {
            if (!isPlotter3D(*c))
                continue;
            for (const auto& [axname, dep] : affectedAxes3D(*c)) {
                Axis3D* axis = axisNamed(axname);
                if (!axis || !axis->usesAutoRange())
                    continue;
                Dep d{c.get(), dep, axis, {}};
                for (const auto& [rdep, raxname] : requiredAxes3D(*c))
                    if (Axis3D* r = axisNamed(raxname); rdep == dep && r && r->usesAutoRange())
                        d.needs.push_back(r);
                deps.push_back(std::move(d));
            }
        }
        std::set<Axis3D*> finished;
        for (const auto& [w, axis] : m_axes) {
            ranges[axis.get()] = kDefaultRange;
            if (!axis->usesAutoRange())
                finished.insert(axis.get());
        }
        auto axisReady = [&](Axis3D* a) {
            for (const Dep& d : deps)
                if (d.axis == a && !d.done)
                    return false;
            return true;
        };
        for (bool progress = true; progress;) {
            progress = false;
            for (const auto& [w, axis] : m_axes) {
                Axis3D* a = axis.get();
                if (finished.count(a) || !axisReady(a))
                    continue;
                const auto r = ranges.at(a);
                a->setAutoRange(r == kDefaultRange ? std::nullopt
                                                   : std::optional<std::array<double, 2>>(r));
                finished.insert(a);
                progress = true;
            }
            for (Dep& d : deps) {
                if (d.done)
                    continue;
                bool ready = true;
                for (Axis3D* r : d.needs)
                    if (!finished.count(r) || m_unknownRange.count(r))
                        ready = false;
                if (!ready)
                    continue;
                if (!plotterRange3D(m_ctx, *d.plotter, *d.axis, d.dep, ranges.at(d.axis), lookup()))
                    m_unknownRange.emplace(d.axis, d.plotter->typeName());
                d.done = true;
                progress = true;
            }
        }
        // (a loop of dependencies: not known)
        for (const Dep& d : deps)
            if (!d.done)
                m_unknownRange.emplace(d.axis, d.plotter->typeName());
    }

    // Veusz Graph3D.addBorder()
    void addBorder(ObjectContainer* root) {
        const SettingsGroup& border = group(m_w, QStringLiteral("Border"));
        if (settingBool(border, QStringLiteral("hide")))
            return;
        // start and end points of edges of cube
        static const int edges[12][2][3] = {
            {{0, 0, 0}, {0, 0, 1}}, {{0, 0, 0}, {0, 1, 0}}, {{0, 0, 0}, {1, 0, 0}},
            {{0, 0, 1}, {0, 1, 1}}, {{0, 0, 1}, {1, 0, 1}}, {{0, 1, 0}, {0, 1, 1}},
            {{0, 1, 0}, {1, 1, 0}}, {{0, 1, 1}, {1, 1, 1}}, {{1, 0, 0}, {1, 0, 1}},
            {{1, 0, 0}, {1, 1, 0}}, {{1, 0, 1}, {1, 1, 1}}, {{1, 1, 0}, {1, 1, 1}},
        };
        ValVector starts, ends;
        for (const auto& e : edges)
            for (int k = 0; k < 3; ++k) {
                starts.push_back(e[0][k]);
                ends.push_back(e[1][k]);
            }
        root->addObject(new LineSegments(starts, ends, makeLineProp(m_ctx, border)));
    }

    // Veusz Graph3D.addBackSurface()
    void addBackSurface(ObjectContainer* root) {
        const SettingsGroup& back = group(m_w, QStringLiteral("Back"));
        if (settingBool(back, QStringLiteral("hide"), true))
            return;
        SurfaceProp* prop = makeSurfaceProp(m_ctx, back);
        // triangles with the correct orientation of the norm vector
        // not to draw the surface if it is pointing towards the viewer
        static const int tris[12][3][3] = {
            {{0, 0, 0}, {0, 0, 1}, {1, 0, 0}}, {{0, 0, 1}, {0, 0, 0}, {0, 1, 0}},
            {{0, 1, 0}, {0, 1, 1}, {0, 0, 1}}, {{0, 1, 0}, {1, 1, 0}, {0, 1, 1}},
            {{0, 1, 0}, {0, 0, 0}, {1, 0, 0}}, {{0, 1, 1}, {1, 0, 1}, {0, 0, 1}},
            {{0, 1, 1}, {1, 1, 1}, {1, 0, 1}}, {{1, 0, 0}, {1, 1, 0}, {0, 1, 0}},
            {{1, 0, 1}, {1, 0, 0}, {0, 0, 1}}, {{1, 0, 1}, {1, 1, 0}, {1, 0, 0}},
            {{1, 0, 1}, {1, 1, 1}, {1, 1, 0}}, {{1, 1, 0}, {1, 1, 1}, {0, 1, 1}},
        };
        for (const auto& t : tris)
            root->addObject(new TriangleFacing(Vec3(t[0][0], t[0][1], t[0][2]),
                                               Vec3(t[1][0], t[1][1], t[1][2]),
                                               Vec3(t[2][0], t[2][1], t[2][2]), prop));
    }

    DrawTarget& m_target;
    Context& m_ctx;
    const Widget& m_w;
    QStringList& m_skipped;
    std::map<const Widget*, std::unique_ptr<Axis3D>> m_axes;
    std::map<const Axis3D*, QString> m_unknownRange; // -> the plotter's type
};

} // namespace

QStringList drawScene3D(Context& ctx, DisplayList& out, const Widget& scene, const QRectF& bounds,
                        SceneBox* control) {
    QStringList skipped;
    const SettingsGroup& s = scene.settings();
    DrawTarget target{ctx, out, {}};

    // Veusz Scene3D.makeObjects()
    ObjectContainer root;
    root.objM = rotate3M4(settingNumber(s, QStringLiteral("xRotation")) / 180. * pi,
                          settingNumber(s, QStringLiteral("yRotation")) / 180. * pi,
                          settingNumber(s, QStringLiteral("zRotation")) / 180. * pi);
    // build 3d scene from children
    for (const auto& c : scene.children()) {
        if (c->typeName() == QLatin1String("graph3d")) {
            if (settingBool(c->settings(), QStringLiteral("hide")))
                continue;
            Graph3D graph(target, *c, skipped);
            root.addObject(graph.drawToObject());
        } else {
            skipped << c->typeName();
        }
    }

    // Veusz Scene3D.makeScene(): the camera makes x,y,z coordinates point
    // in the right direction, with the origin in the lower left towards
    // the viewer
    Camera camera;
    camera.setPointing(Vec3(0, 0, -settingNumber(s, QStringLiteral("distance"), 5)), Vec3(0, 0, 0),
                       Vec3(0, -1, 0));
    camera.setPerspective(90, 1, 100);

    Scene scene3(settingString(s, QStringLiteral("rendermode")) == QLatin1String("bsp")
                     ? Scene::RENDER_BSP
                     : Scene::RENDER_PAINTERS);
    scene3.devicepixel = kDevicePixel;

    // add lighting if enabled
    for (const QString& name :
         {QStringLiteral("Lighting1"), QStringLiteral("Lighting2"), QStringLiteral("Lighting3")}) {
        const SettingsGroup& light = group(s, name);
        if (!settingBool(light, QStringLiteral("enable")))
            continue;
        // (Veusz: z and y negative to make direction correct relative to
        // camera origin)
        scene3.addLight(Vec3(settingNumber(light, QStringLiteral("x")),
                             -settingNumber(light, QStringLiteral("y")),
                             -settingNumber(light, QStringLiteral("z"))),
                        ctx.color(settingString(light, QStringLiteral("color"))),
                        settingNumber(light, QStringLiteral("intensity"), 100) * 0.01);
    }

    // finally render the scene
    const double scale = floatOrAuto(s, QStringLiteral("size")).value_or(-1);
    DisplayListDevice device(out, ctx.pageSize(), kDevicePixel);
    QPainter painter(&device);
    // (Feusz xOffset and yOffset: the scene panned within its box, centred
    // on a box moved so far)
    const QRectF centred =
        bounds.translated(settingNumber(s, QStringLiteral("xOffset")) * bounds.width(),
                          settingNumber(s, QStringLiteral("yOffset")) * bounds.height());
    scene3.render(&root, &painter, camera, centred.left(), centred.top(), centred.right(),
                  centred.bottom(), scale);
    painter.end();
    if (control) {
        control->path = scene.path();
        control->bounds = bounds;
        const Mat4 camM = camera.perspM * camera.viewM;
        for (unsigned i = 0; i < 16; ++i) {
            control->camM[i] = camM(i / 4, i % 4);
            control->rotM[i] = root.objM(i / 4, i % 4);
        }
        for (unsigned i = 0; i < 9; ++i)
            control->screenM[i] = scene3.screenM(i / 3, i % 3);
    }
    skipped.removeDuplicates();
    return skipped;
}

} // namespace feusz::render
