// SPDX-License-Identifier: GPL-3.0-or-later
// What views need to let users move widgets on the page (Veusz
// widgets/controlgraph.py): boxes recorded while rendering, with what
// turns a new place back into settings.
#pragma once

#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include <array>
#include <optional>
#include <utility>
#include <vector>

namespace feusz::render {

// Veusz utils.round2delt(): `a` to the decimal place where it differs
// from `b` (a value a pixel away), keeping at least one significant
// figure
double round2delt(double a, double b);
// round2delt(), but within |a - b| of `a`: round2delt() cuts digits, so
// 0.2981 next to 0.3005 gives 0.2, and a dragged widget jumps back (as in
// Veusz); then the step is made ten times finer, until it is near enough
double roundNear(double a, double b);

// An axis' page coordinates back to its values, as it was when drawn
// (Veusz Axis.plotterToDataCoords() for linear and log axes)
struct AxisInverse {
    bool log = false;
    double p0 = 0, p1 = 1; // two page coordinates
    double v0 = 0, v1 = 1; // their values
    double operator()(double p) const;
    // ... and back: a value's page coordinate
    double forward(double v) const;
};

class Axis;
// `axis`'s inverse between page coordinates `p0` and `p1`; false if it
// has none (a function or broken axis, or one not drawn)
bool axisInverse(const Axis& axis, double p0, double p1, AxisInverse& inverse);

// Where a widget placed by Veusz FreePlotter is: relative to `posn`, the
// bounds of its parent, or by axes
struct Placement {
    QString path;  // the widget
    int index = 0; // which of its positions
    QRectF posn;
    bool axes = false;
    AxisInverse x, y;
    // Veusz FreePlotter._getGraphCoords(): its xPos and yPos for a point
    // of the page
    QPointF position(QPointF point) const;
    // with axes: false if they cannot be inverted (Feusz only inverts
    // linear and log axes; updateLocation() has been called)
    bool setAxes(const Axis& xaxis, const Axis& yaxis);
};

// Veusz ControlMovableBox for a text label: one of its positions, which
// may be dragged
struct LabelBox : Placement {
    QRectF bounds; // its text (points)
    QPointF cross; // the position (points)
};

// Veusz ControlResizableBox for a rect or ellipse at one of its positions:
// a box about `center` (points), rotated clockwise by `angle` degrees
struct ShapeBox : Placement {
    QPointF center;
    QSizeF size;
    double angle = 0;
    // Feusz sizeMode "axes" (plan §8.2, Veusz #824): its width and height
    // are spans of the axes (sx, sy), its edges at its position's value
    // plus and minus half of them
    bool sizeAxes = false;
    AxisInverse sx, sy;
    // the position and size settings for the box (xPos, yPos, width,
    // height), as Veusz updateControlItem() makes them
    std::array<double, 4> values() const;
    // corners 0 to 3: top left, top right, bottom left, bottom right
    // before rotation (Veusz _GraphResizableBox.corners)
    QPointF corner(int i) const;
    // the rotation handle, the middle of the top edge
    QPointF rotator() const;
    // Veusz _GraphResizableBox.updateFromCorner(): a corner dragged to
    // `point`; the opposite corner stays, or with `fromCenter` the centre;
    // (plan §8.2) with `keepAspect` its width and height keep their ratio
    // (grown to the larger of the two)
    void dragCorner(QPointF point, bool fromCenter, bool keepAspect = false);
    // (plan §8.2) the middle of edge `e` (0 top, 1 right, 2 bottom, 3
    // left), and that edge dragged to `point`: the box resized across it
    // only, the opposite edge staying, or with `fromCenter` the centre
    QPointF edgeMiddle(int e) const;
    void dragEdge(int e, QPointF point, bool fromCenter);
    // ... and the rotator: the angle to `point`, to 0.01 degrees, or (plan
    // §8.2) to a multiple of `step` degrees if given
    void dragRotator(QPointF point, double step = 0);
    // (plan §8.2) the width and height times `fw` and `fh`, the point
    // `anchor` staying (in the box's own frame, -1 to 1 across and down:
    // (0, 0) its centre, (1, 1) its bottom right corner)
    void scaleAbout(QPointF anchor, double fw, double fh);
};

// Veusz ControlLine for a line or arrow at one of its positions: its ends
// (points), each dragged, or both
struct LineBox : Placement {
    QPointF p1, p2;
    bool lengthAngle = false; // (Veusz mode "length-angle", else
                              // "point-to-point")
    // a setting's new value for the ends at `a` and `b`, and as rounded
    // to the digits `pixel` (points) further changes
    struct Value {
        QString name;
        double exact = 0, rounded = 0;
        bool position = false; // (Veusz compares them with allclose())
    };
    // Veusz Line.updateControlItem(): xPos, yPos and length and angle, or
    // xPos2 and yPos2
    std::vector<Value> values(QPointF a, QPointF b, double pixel) const;
    // whether `current` is to be replaced by `v` (Veusz changes only
    // values that moved)
    static bool changes(double current, const Value& v);
};

// Veusz ControlAxisLine: an axis' ends (moved within its graph), its
// position across (moved by the line) and the ends of its range (zoomed
// by handles beside the line)
struct AxisBox {
    QString path;
    bool horizontal = true;
    QRectF maxposn; // its graph's bounds (Veusz maxposn)
    // along the axis (minpos < maxpos), across it
    double minpos = 0, maxpos = 0, axispos = 0;
    double minorig = 0, maxorig = 0, axisorig = 0;
    // the range's ends (zoom handles), along the axis
    double minzoom = 0, maxzoom = 0;
    // whether the range may be zoomed: page coordinates back to values
    // (Veusz plotterToGraphCoords(); only for linear and log axes)
    bool zoomable = false;
    AxisInverse inverse;
    // the major ticks' page coordinates along the axis (plan §8.2: what
    // widgets moved over its graph snap to)
    std::vector<double> ticks;

    // Veusz updateFromCorner(): handle 0 and 1 (the ends), 2 and 3 (the
    // range's ends) dragged to `pt` along the axis; ends that cross swap
    // (returns the handle dragged from now on)
    int dragHandle(int handle, double pt);
    // Veusz doLineUpdate(): the line dragged across to `pt`
    void dragLine(double pt);
    // Veusz _GraphAxisLine.updatePos() _clip(): the ends within the graph
    void clip();
    bool zoomed() const { return minzoom != minorig || maxzoom != maxorig; }
    bool moved() const { return minpos != minorig || maxpos != maxorig || axispos != axisorig; }
    // Veusz Axis.updateControlItem(): lowerPosition, upperPosition and
    // otherPosition for the ends and line
    struct Fractions {
        double lower = 0, upper = 1, other = 0;
    };
    Fractions fractions() const;
    // ... and min and max for the range's ends, exact and rounded to the
    // digits `pixel` (points) further changes (lowest first)
    struct Range {
        double min = 0, max = 0, minRounded = 0, maxRounded = 0;
    };
    Range range(double pixel) const;
    // the setting double clicking range end handle 2 or 3 resets to
    // "Auto": 0 min, 1 max (Veusz: swapped if the axis runs backwards)
    int resetSetting(int handle) const;

    // Veusz PlotWindow's graph tools (zoomable axes only)
    // ... axesForPoint(): whether `pt` (points) is in the axis' graph
    bool contains(QPointF pt) const { return zoomable && maxposn.contains(pt); }
    // ... doGraphZoomOnPoint(): min and max for a range `1/factor` times
    // the graph's size about `pt` (factor 1 recentres there)
    std::pair<double, double> zoomOnPoint(QPointF pt, double factor) const;
    // ... doGraphZoomRect(): min and max for the rectangle from `p1` to
    // `p2`, rounded to the digits `pixel` (points) further changes
    std::pair<double, double> zoomRect(QPointF p1, QPointF p2, double pixel) const;
};

// Veusz ControlSceneRotation: a 3D scene's unit box as the camera sees
// it, rotated by dragging controls at its top left
struct SceneBox {
    QString path;
    QRectF bounds;                   // the scene (Veusz posn)
    std::array<double, 16> camM{};   // perspective * view matrix (rows)
    std::array<double, 9> screenM{}; // projected to page (rows)
    std::array<double, 16> rotM{};   // the rotation so far (rows)
    // Veusz _SceneRotationItem.updatePositions(): the box's 8 corners on
    // the page ((-0.5, -0.5, -0.5), (+0.5, -0.5, -0.5), ... z last)
    std::array<QPointF, 8> corners() const;
    // Veusz updateMovedCntrl(): rotated by a mouse move of `delta` (view
    // pixels, a degree each) with control `mode`: 0 x and y (with `ctrl`
    // x and z), 1 about x (up and down), 2 about y (left and right), 3
    // about z
    void rotate(QPointF delta, int mode, bool ctrl);
    // Veusz rotM_to_angles() (degrees) for xRotation, yRotation and
    // zRotation, to 0.1 (Veusz updateWidget())
    std::array<double, 3> angles() const;
};

// Veusz ControlKey: a key's box (points), dragged within its graph
// `parent`; near the places Veusz aligns keys to it takes their names
struct KeyBox {
    QString path;
    QRectF bounds;
    QRectF parent;
    double textheight = 0; // (the keys' margin from the graph's edges)
    // Veusz _GraphControlKey.highlightpoints: the top left corners of the
    // box at horzPosn `h` and vertPosn `v` (left/centre/right,
    // top/centre/bottom)
    QPointF place(const QString& h, const QString& v) const;
    // Veusz checkHighlight(): the place (horzPosn, vertPosn) whose corner
    // is within `tolerance` (points) of the box `moved`'s, if any
    std::optional<std::pair<QString, QString>> snap(const QRectF& moved, double tolerance) const;
    // Veusz mouseReleaseEvent(): horzPosn, vertPosn, horzManual and
    // vertManual for the box `moved`
    struct Settings {
        QString horzPosn, vertPosn;
        double horzManual = 0, vertManual = 0;
    };
    Settings settings(const QRectF& moved, double tolerance) const;
};

// Snapping a widget being dragged (plan §8.2): how far to move `moving` so
// that its left, centre or right (and top, middle or bottom) meet those of
// the nearest of `targets` within `tolerance`, each direction on its own;
// and the guides to show where they meet (all in points). A point snaps as
// an empty rectangle.
struct Snap {
    QPointF offset;
    std::vector<QLineF> guides;
};
// (and, if `grid` > 0, to the lines of a grid of that spacing from the
// page's corner)
Snap snapRect(const QRectF& moving, const std::vector<QRectF>& targets, double tolerance,
              double grid = 0);

} // namespace feusz::render
