// SPDX-License-Identifier: GPL-3.0-or-later
// 3D axes (Veusz widgets/axis3d.py Axis3D), and what the 3D widgets
// share: line and surface properties of the 3D engine from settings, and
// the display list a scene draws into.
#pragma once

#include "render/displaylist.h"
#include "render/text.h"
#include "render/threed/objects.h"

#include <QString>

#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace feusz {
class SettingsGroup;
class Widget;
} // namespace feusz

namespace feusz::render {
class Context;
} // namespace feusz::render

namespace feusz::render::d3 {

using namespace feusz::threed;
using Vec = std::vector<double>;

// Veusz' self test (and its exports) draw on a 90 dpi device: one device
// pixel is 0.8 pt
constexpr double kDevicePixel = 72.0 / 90.0;

// A settings group of a group or widget
const SettingsGroup& group(const SettingsGroup& s, const QString& name);
const SettingsGroup& group(const Widget& w, const QString& name);

// Veusz Line3D.makeLineProp(): nullptr if hidden
LineProp* makeLineProp(const Context& ctx, const SettingsGroup& line);
// Veusz Surface3D.makeSurfaceProp(): nullptr if hidden
SurfaceProp* makeSurfaceProp(const Context& ctx, const SettingsGroup& surface);

// What the scene draws on, shared by objects that draw themselves (text)
struct DrawTarget {
    Context& ctx; // (its automatic colour is the plotter's)
    DisplayList& out;
    OverlapTester textrects; // Veusz painter.textrects
};

// Veusz Axis3D: plotted range, ticks and the objects drawing the axis
class Axis3D {
public:
    Axis3D(const Context& ctx, const Widget& w);

    const Widget& widget() const { return m_w; }
    QString direction() const;
    double lowerPosition() const;
    double upperPosition() const;
    bool usesAutoRange() const { return m_minAuto || m_maxAuto; }
    bool log() const { return m_log; }
    // Veusz Axis3D.transformToAxis(), transformFromAxis(): values in
    // (and from) a space where the axis is linear
    Vec transformToAxis(const Vec& v) const;
    Vec transformFromAxis(const Vec& v) const;
    // Veusz Axis3D.getPlottedRange()
    std::array<double, 2> plottedRange() {
        computePlottedRange();
        return m_range;
    }

    // Values on the axis (as plottedRange()) as those of the data plotted:
    // without the axis' scale, as Veusz Axis.plotterToDataCoords()
    Vec graphToData(Vec v) const;

    // Veusz Axis3D.setAutoRange()
    void setAutoRange(std::optional<std::array<double, 2>> autorange);

    // Veusz Axis3D.computePlottedRange()
    void computePlottedRange();

    // What Feusz cannot draw (empty if it can)
    QString unsupported();

    // Veusz Axis3D.dataToLogicalCoords()
    Vec dataToLogicalCoords(const Vec& vals, bool scaling = true);

    // Veusz Axis3D.drawToObject()
    Object* drawToObject(DrawTarget& target);

private:
    using Point = std::array<double, 3>;

    // Veusz Axis3D.computeTicks()
    void computeTicks();

    // Veusz Axis3D.getAutoMirrorCombs()
    std::vector<std::pair<double, double>> autoMirrorCombs() const;

    // a point on the axis line: `along` the axis, at others in the other
    // directions
    static Point place(const QString& dirn, double along, double o1, double o2);

    static void append(ValVector& v, const Point& p) { v.insert(v.end(), p.begin(), p.end()); }

    // Veusz Axis3D.addAxisLine()
    std::vector<std::pair<Point, Point>> addAxisLine(ObjectContainer* cont, const QString& dirn);

    // Veusz Axis3D.addLabels()
    void addLabels(DrawTarget& target, ObjectContainer* cont,
                   const std::vector<std::pair<Point, Point>>& linecoords,
                   const SettingsGroup& ticklabelsprop, const Vec& tickfracs, const Vec& tickvals);

    // Veusz Axis3D.addAxisTicks()
    void addAxisTicks(DrawTarget& target, ObjectContainer* cont, const QString& dirn,
                      const std::vector<std::pair<Point, Point>>& linecoords,
                      const SettingsGroup& tickprops, const SettingsGroup* ticklabelsprop,
                      const Vec& tickvals);

    // Veusz Axis3D.addGridLines()
    void addGridLines(ObjectContainer* cont, const QString& dirn, const SettingsGroup& gridprops,
                      const Vec& tickvals);

    const Context& m_ctx;
    const Widget& m_w;
    bool m_log = false;
    bool m_minAuto = true, m_maxAuto = true;
    std::array<double, 2> m_autorange{0, 1};
    std::array<double, 2> m_range{0, 1};
    bool m_computed = false;
    bool m_ticksOk = true;
    Vec m_major, m_minor;
    QString m_autoformat = QStringLiteral("%Vg");
};

} // namespace feusz::render::d3
