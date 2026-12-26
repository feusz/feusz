// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "render/displaylist.h"
#include "render/renderer.h"

#include <QSet>
#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

class QAbstractScrollArea;
class QLineEdit;
class QThread;
class QTimer;

namespace feusz {
class Document;
}

namespace feusz::app {

// Central page view: the current page's display list, replayed with
// QPainter (plan §5.6), in a scroll area. Clicking selects the widget
// drawn there (Veusz PlotWindow.mousePressEvent()); the selected widget is
// outlined. The page is fitted to the view, or zoomed by a factor of its
// natural size (Veusz PlotWindow zoom actions; Ctrl and the mouse wheel).
class PageView : public QWidget {
    Q_OBJECT

public:
    // Veusz scrolltimer.start(400): how long (ms) a click is held before
    // it scrolls the page instead of selecting
    static constexpr int kScrollHoldMs = 400;
    // how near (pixels) a dragged widget snaps to others (plan §8.2)
    static constexpr double kSnapPixels = 6;
    ~PageView() override;

    explicit PageView(Document* doc, QWidget* parent = nullptr);

    void setPagePath(const QString& path);
    // drawn again from the document (Veusz actionForceUpdate())
    void refresh() {
        m_stale = false;
        rebuild();
        updateSize();
        update();
    }
    // Veusz PlotWindow.updateintervals: how often the page is drawn again
    // after the document changes, in ms: 0 never (until Force update), -1
    // at once, else at most so often. With their menu texts.
    struct UpdateInterval {
        int ms;
        const char* text;
    };
    static const std::vector<UpdateInterval>& updateIntervals();
    // Veusz setTimeout(); starts as the preference plot_updatepolicy
    void setUpdateInterval(int ms);
    int updateInterval() const { return m_updateInterval; }
    QString pagePath() const { return m_pagePath; }
    // (Feusz) while a script changes the document again and again, drawn a
    // few times a second at most; and once at its end
    void setBusy(bool busy);
    // (Feusz, knowledge.md §3.1) only to look at, beside an editor: the widgets
    // `marked` framed, and `target` (where something would be added) by a
    // dashed line; a click tells the widget there (widgetClicked()), and
    // nothing is dragged
    void setPreview(const QStringList& marked, const QString& target);
    QSize sizeHint() const override { return {640, 480}; }

    // The display list of the current page (empty if there is none).
    const render::DisplayList& displayList() const { return m_list; }

    // (Feusz, review 9eb892f #12) The page is drawn on a worker thread,
    // from a snapshot of the document: a page drawn within this many ms
    // replaces the old one at once, as if drawn here; a slower one is
    // shown when it is ready (the old page stays, marked as being drawn
    // again), and a newer change cancels it. -1 waits until it is drawn
    // (tests); 0 never waits. Default 150.
    static void setRenderWait(int ms);
    // Whether a page is being drawn (and the one shown is older)
    bool isDrawing() const { return m_job != nullptr; }
    // Waits for the page being drawn, if any, and shows it (for what
    // needs the page as the document is: copying, exporting it)
    void finishDrawing();

    // The widget outlined (by path; empty for none)
    void setSelectedPath(const QString& path);
    QString selectedPath() const { return m_selected; }
    // All the widgets selected (with the one above). As Veusz
    // PlotWindow.updateControlGraphs(), the labels, shapes and lines among
    // them show their controls and can be dragged; others are outlined.
    void setSelectedPaths(const QStringList& paths);
    bool isSelected(const QString& path) const;

    // The path of the widget drawn at `pos` (view coordinates), or of
    // the page where nothing is; empty outside the page
    // Where the page is drawn (view coordinates)
    QRectF pageRect() const;
    QString widgetAtPos(QPointF pos) const;
    // Edit > Arrange (plan §8.2): lining up the widgets `paths` (those of
    // them that can be moved on the page) by their edges or centres, or
    // spacing them evenly across or down (the first and last staying), as
    // one step
    enum class Arrange {
        Left,
        Center,
        Right,
        Top,
        Middle,
        Bottom,
        DistributeAcross,
        DistributeDown
    };
    void arrange(const QStringList& paths, Arrange how);
    // (plan §8.2, as PowerPoint) a selected label's text edited where it
    // is drawn, as by double-clicking it: false if there is none at `pos`
    // (view coordinates). Enter or clicking elsewhere sets it, as one
    // step; Esc leaves it
    bool editLabelAt(QPointF pos);
    QLineEdit* labelEditor() const { return m_labelEdit; }
    // how many of `paths` can be moved on the page shown
    int movableCount(const QStringList& paths) const;
    // (plan §8.2: PowerPoint's Ctrl+D and Ctrl+drag) copies of the widgets
    // `paths` (but the root, and those inside another copied) added to
    // their parents and moved by `by` (points; those that can be moved),
    // as one step; their paths, also told by widgetsCreated()
    QStringList duplicate(const QStringList& paths, QPointF by);
    // (plan §8.2) the widgets Ctrl+A and Tab choose from: those a
    // rectangle around the whole page selects, in drawing order
    QStringList pageWidgets() const;
    // (points) the guides shown where a widget being dragged snapped
    const std::vector<QLineF>& snapGuides() const { return m_guides; }
    // Every widget drawn at `pos`, the one on top first (inside shapes
    // too: plan §8.2)
    QStringList widgetsAtPos(QPointF pos) const;
    // Alt+click (plan §8.2): the widget at `pos` below the one selected,
    // round to the top again
    QString widgetBelowSelected(QPointF pos) const;
    // Where a point of the page (in points) is in the view, and back
    QPointF viewPos(QPointF point) const { return pageRect().topLeft() + point * scale(); }
    QPointF pagePos(QPointF pos) const { return (pos - pageRect().topLeft()) / scale(); }

    // Veusz ControlMarginBox: the box (points) of the selected widget if
    // it is placed by margins (a graph, grid or scene), as dragged so far;
    // its corners resize it and its edges move it
    std::optional<QRectF> marginBox() const;
    // Veusz ControlMovableBox: the text boxes (points) of the selected
    // labels' positions that may be dragged, as dragged so far
    std::vector<QRectF> labelBoxes() const;
    const std::vector<render::AxisBox>& axisBoxes() const { return m_axes; }
    // Veusz ControlResizableBox: the boxes of the selected rects and
    // ellipses' positions, as dragged so far; corners resize them, edges
    // move them, the handle above the top edge rotates them. As in
    // PowerPoint (plan §8.2): dragged inside they move too, the handles
    // at the edges' middles resize them one way; corners keep their
    // proportions with Shift and resize about the centre with Ctrl, and
    // the rotation goes in 15 degree steps with Shift
    std::vector<render::ShapeBox> shapeBoxes() const;
    // (view coordinates) where the rotation handle of `s` is drawn:
    // kRotatorPixels above its top edge's middle
    QPointF rotatorPos(const render::ShapeBox& s) const;
    static constexpr double kRotatorPixels = 20;
    // (view pixels) half the size of a handle (Veusz: 3); the mouse takes
    // it 2 pixels further
    static constexpr double kHandleHalf = 4;
    // Veusz ControlKey: the selected key's box (points), as dragged so
    // far; dragged near a place keys are aligned to, it takes that place
    std::optional<QRectF> keyBox() const;
    const render::KeyBox* selectedKey() const;
    // Veusz ControlLine: the selected lines' positions (their ends), as
    // dragged so far; the ends are dragged alone, the line by both
    std::vector<render::LineBox> lineBoxes() const;
    // Veusz ControlAxisLine: the selected axis, as dragged so far; its
    // ends move it along, its line across, and the handles beside the
    // line (if it is linear or log) zoom its range (a double click resets
    // that end to Auto)
    std::optional<render::AxisBox> axisBox() const;
    // where handle `i` of `box` is (points): 0 and 1 its ends, 2 and 3
    // its range's, 15 view pixels off the line (above or right of it)
    QPointF axisHandle(const render::AxisBox& box, int i) const;
    // Veusz ControlSceneRotation: the selected 3D scene's box, as rotated
    // so far, and its controls (view coordinates; 16 pixels square, mode
    // 0 to 3 as SceneBox::rotate()) along its top left
    std::optional<render::SceneBox> sceneBox() const;
    QRectF sceneControl(int mode) const;
    // plan §8.2: the selected scene's rotation set to `angles` (degrees
    // about x, y and z) as one step, and the views offered for it
    void setSceneRotation(const std::array<double, 3>& angles, const QString& description);
    struct SceneView {
        const char* name;
        std::array<double, 3> angles;
    };
    static const std::vector<SceneView>& sceneViews();
    // plan §8.2: the selected scene zoomed by `factor` (its size set)
    void zoomScene(double factor);

    // How the page's size follows the view's
    enum class Fit { None, Page, Width, Height };
    Fit fit() const { return m_fit; }
    void setFit(Fit fit);
    // Veusz PlotWindow.setZoomFactor(): the page's size on screen,
    // relative to its printed size (1: as large); fixed from then on,
    // within 0.05 and 20
    double zoomFactor() const;
    void setZoomFactor(double factor);
    // Veusz slotViewZoomIn(), slotViewZoomOut(): by a factor of √2
    void zoomIn();
    void zoomOut();

    // Veusz PlotWindow clickmode: what clicking the page does; selecting
    // widgets, reading data points (the picker), or changing the ranges
    // of the axes of the graph clicked: zooming in (or into a rectangle
    // drawn), zooming out, recentring there or setting them back to Auto
    enum class ClickMode { Select, Pick, GraphZoom, GraphZoomOut, GraphRecenter, GraphReset };
    ClickMode clickMode() const { return m_clickMode; }
    void setClickMode(ClickMode mode);

    // Veusz pickeritem and pickerinfo: the point picked, shown by a cross
    // while the view has the focus (none: no set)
    const render::PickInfo& pickedPoint() const { return m_pick; }
    const std::vector<render::PickSet>& pickSets() const { return m_picks; }
    // Veusz doPick(): the point nearest `pos` (view coordinates)
    void pick(QPointF pos);

    // Veusz axesForPoint(): the values of the axes whose graph holds the
    // view point `pos`, by axis name (sorted), and as Veusz shows them
    // ("x=1.000, y=12.35"; empty if none)
    std::vector<std::pair<QString, double>> axisValuesAt(QPointF pos) const;
    static QString axisValuesText(const std::vector<std::pair<QString, double>>& values,
                                  const QSet<QString>& dates = {});
    // the names of the date axes at `pos`
    QSet<QString> dateAxesAt(QPointF pos) const;

signals:
    // Veusz sigAxisValuesFromMouse: the mouse moved (axisValuesText(), or
    // empty when outside every graph or the view)
    void axisValuesChanged(const QString& text);
    void renderProblem(const QString& text);
    // (Feusz) a page drawn (from the document as it was when asked) is
    // now shown
    void drawn();
    // (Veusz sigWidgetClicked: with Ctrl the selection toggles it, with
    // Shift adds it)
    void widgetClicked(const QString& path, Qt::KeyboardModifiers modifiers = {});
    // a rectangle dragged on the page (plan §8.2): the widgets within it
    void widgetsBanded(const QStringList& paths, Qt::KeyboardModifiers modifiers = {});
    // Esc pressed while a click does not select: it is to do so again
    void clickModeLeft();
    // widgets added by duplicate(): to be selected
    void widgetsCreated(const QStringList& paths);
    void zoomChanged(double factor);
    // Veusz sigPointPicked: as text (Veusz slotUpdatePickerLabel())
    void pointPicked(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void leaveEvent(QEvent* event) override;
    // (plan §8.2) Tab and Shift+Tab choose the next and previous widget
    // of the page, not the next control
    bool focusNextPrevChild(bool next) override;

private:
    void rebuild();
    // (Feusz) a page drawn on a worker (see setRenderWait())
    struct RenderJob;
    void showDrawn(RenderJob& job);
    // a drag ended without its effect
    void cancelDrag();
    bool isCovered() const; // (another mode's editor is shown in its place)
    bool m_busy = false;
    QTimer* m_busyTimer = nullptr;
    bool m_preview = false; // (setPreview())
    QStringList m_marked;
    QString m_target;
    std::shared_ptr<RenderJob> m_job; // the page being drawn, or null
    QThread* m_jobWorker = nullptr;   // (drawing m_job)
    std::vector<QThread*> m_workers;  // (running, or finished but not yet told)
    // a click (from where the button was pressed, to where it was
    // released; view coordinates) in one of the graph modes
    void graphClick(QPointF from, QPointF to);
    // Veusz emitPicked(): shows and reports `info`
    void setPicked(const render::PickInfo& info);
    const render::MarginBox* selectedBox() const;
    // what dragging from `pos` does: a corner (0 to 3, as Veusz
    // _GraphMarginBox.mapcornertoposn), 4 to move a margin box, 5 to move
    // the label box `*item` (an index into m_labels), 6 to 9 for a
    // corner, 10 to move and 11 to rotate the shape box `*item` (into
    // m_shapes), 12 to move the key box `*item` (into m_keys), 13 to
    // move the line `*item` (into m_lines), 14 and 15 for its ends, 16
    // to 19 for the selected axis' handles 0 to 3, 20 for its line, 21 to
    // 24 for the selected scene's rotation controls, 25 to 28 for the
    // middles of the shape box `*item`'s edges (top, right, bottom,
    // left), or -1. (plan §8.2) Inside a selected shape (where it is the
    // widget on top) is 10 too, with m_hitEdge -1
    int handleAt(QPointF pos, int* item = nullptr) const;
    // (plan §8.2, as PowerPoint) while a shape is resized or turned, the
    // other selected shapes (their indexes into m_shapes) as far: each
    // resized by as much (the same corner or edge staying, or its centre
    // with Ctrl), or turned by as many degrees about its own centre
    std::vector<std::pair<size_t, render::ShapeBox>> companionShapes() const;
    // (view coordinates) where handle `h` (of item `item`) is drawn, if
    // it is one
    std::optional<QPointF> handleViewPos(int h, int item) const;
    // Veusz BoxShape.updateControlItem(): the shape as `moved`
    void applyShape(const render::ShapeBox& moved);
    // plan §8.2: the arrow keys move what is selected by `d` (points) as
    // its handles would, in one step; false if nothing can be moved
    bool nudgeSelected(QPointF d);
    // a picture's edge dragged with Ctrl to `p` (points): its box so far
    // (m_dragShape) and crop (m_cropValue)
    void cropDrag(QPointF p);
    // the space widget `path` takes on the page (its handles' boxes), if
    // it can be moved; and moving it by `d` (points), or (plan §8.2) a
    // copy of it, `as`
    std::optional<QRectF> movableBounds(const QString& path) const;
    // (Feusz, plan §7.6) what shows results out of date, marked
    std::map<QString, QStringList> m_outOfDate;
    void moveWidget(const QString& path, QPointF d, const QString& as = {});
    // (plan §8.2) with Shift a move is kept across or down, whichever is
    // the larger, and its snapping too
    static QPointF constrained(QPointF d, Qt::KeyboardModifiers modifiers);
    QPointF snapMove(const QRectF& moving, QPointF d, Qt::KeyboardModifiers modifiers);
    // only the guides down the page (`vertical`), or across it, kept
    void keepGuides(bool vertical);
    // plan §8.2: the other selected widgets moved with `path` (those that
    // can be moved, but not inside another one moved, nor around `path`)
    QStringList movedWith(const QString& path) const;
    // the widget being dragged (by its edge, its line or its box, not
    // resized) and how far so far (moveDrag()), and if other selected
    // ones move with it (groupMove())
    struct GroupMove {
        QString path;
        QPointF by;
    };
    std::optional<GroupMove> moveDrag() const;
    std::optional<GroupMove> groupMove() const;
    // the widget being dragged (by any handle), else the current one
    QString draggedPath() const;
    // Snapping (plan §8.2) what is being dragged to the page and the other
    // widgets (their edges and centres), within kSnapPixels; not with Alt.
    // The move to make, and the guides shown meanwhile (m_guides)
    QPointF snapOffset(const QRectF& moving, Qt::KeyboardModifiers modifiers);
    QPointF snapPoint(QPointF point, Qt::KeyboardModifiers modifiers);
    std::vector<QRectF> snapTargets(const QRectF& moving) const;
    // the snapping grid's spacing (pt), 0 when off
    double gridStep() const;
    // Veusz _GraphControlKey.mouseReleaseEvent()
    void applyKey(const render::KeyBox& key, const QRectF& moved);
    // Veusz Line.updateControlItem()
    void applyLine(const render::LineBox& moved);
    // Veusz Axis.updateControlItem()
    void applyAxis(const render::AxisBox& moved);
    void resetAxis(const render::AxisBox& box, int handle);
    const render::SceneBox* selectedScene() const;
    const render::AxisBox* selectedAxis() const;
    // how near (points) a key's corner snaps to a place: 10 view pixels
    double keySnap() const { return 10 / scale(); }
    // Veusz TextLabel.updateControlItem(): the label at `cross`
    void applyLabel(const render::LabelBox& box, QPointF cross);
    // Veusz ControlMarginBox.setWidgetMargins()
    void applyMargins(const render::MarginBox& box, const QRectF& moved);
    // the size the view gets for the page's size: minimum sizes make the
    // scroll area show scroll bars where the page is larger than it
    void updateSize();
    // the scroll area the view is in, if any
    QAbstractScrollArea* scrollArea() const;
    // view pixels per point
    double scale() const;

    Document* m_doc;
    QString m_pagePath;
    render::DisplayList m_list;
    bool m_hasPage = false;
    QString m_selected;
    QStringList m_selection; // all selected (setSelectedPaths)
    std::vector<render::MarginBox> m_boxes;
    std::vector<render::LabelBox> m_labels;
    std::vector<render::ShapeBox> m_shapes;
    std::vector<render::KeyBox> m_keys;
    std::vector<render::LineBox> m_lines;
    render::LineBox m_dragLine; // the line so far
    std::vector<render::AxisBox> m_axes;
    render::AxisBox m_dragAxis; // the axis so far
    std::vector<render::SceneBox> m_scenes;
    render::SceneBox m_dragScene; // the scene so far
    // dragging inside the scene (plan §8.2), not by a control: a click if
    // not rotated
    bool m_sceneInterior = false;
    // (plan §8.2) the scene dragged with Shift: panned, by so far (page)
    bool m_scenePan = false;
    QPointF m_panBy;
    // plan §8.2: the edge of a shape's box last found by handleAt() (0
    // top, 1 right, 2 bottom, 3 left), and the one a picture is cropped
    // at while dragged with Ctrl (-1: not cropping), the crop so far
    mutable int m_hitEdge = -1;
    int m_cropEdge = -1;
    double m_cropValue = 0;
    // (plan §8.2) the button pressed inside a shape: let go there, a click
    bool m_bodyPress = false;
    // the label being edited (editLabelAt()), and done with it: set to
    // the text typed if `accept`
    QLineEdit* m_labelEdit = nullptr;
    QString m_labelEditPath;
    void finishLabelEdit(bool accept);
    Qt::KeyboardModifiers m_dragModifiers; // (as last moved)
    // (plan §8.2) the mouse over a handle (view), and which (handleAt())
    std::optional<QPointF> m_hover;
    int m_hoverHandle = -1;
    int m_hoverItem = -1;
    QPointF m_lastPos;            // (view) the mouse when last moved
    int m_dragItem = -1;          // the label or shape box dragged (m_drag 5 to 11)
    render::ShapeBox m_dragShape; // the shape so far
    int m_drag = -1;              // handle dragged (handleAt()), or -1
    QPointF m_dragStart;          // where (points)
    QRectF m_dragBox;             // the box so far
    Fit m_fit = Fit::Page;
    double m_zoom = 1;
    double m_lastZoom = 0; // as last told by zoomChanged
    int m_wheelDelta = 0;
    // Veusz scrolltimer: a click selects when the button is let go, unless
    // it was held down (kScrollHoldMs), when dragging scrolls the page
    QTimer* m_scrollTimer = nullptr;
    QTimer* m_updateTimer = nullptr; // (Veusz self.timer)
    int m_updateInterval = -1;
    bool m_stale = false; // the document changed since it was drawn
    bool m_clickPending = false;
    bool m_scrolling = false;
    Qt::KeyboardModifiers m_clickModifiers;
    QPoint m_scrollLast; // (global) the mouse when last moved
    QPointF m_pressPos;  // (view) where the button went down
    // (view) a rectangle being dragged to select the widgets in it
    std::optional<QRectF> m_band;
    std::vector<QLineF> m_guides; // (points) where a dragged widget snapped
    void endScrolling();
    ClickMode m_clickMode = ClickMode::Select;
    std::optional<QPointF> m_zoomStart; // (view) the zoom rectangle drawn
    QPointF m_zoomEnd;
    std::vector<render::PickSet> m_picks;
    render::PickInfo m_pick;
    QString m_pickPath;     // (its set's widget)
    double m_pickX = 0;     // (points) where up and down look from
    bool m_picking = false; // the button pressed in Pick mode
};

} // namespace feusz::app
