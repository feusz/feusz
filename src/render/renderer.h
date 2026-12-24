// SPDX-License-Identifier: GPL-3.0-or-later
// Drawing a document's pages into display lists (Veusz widget draw()
// methods). Widget types not drawn yet are passed over; their children
// are still drawn.
#pragma once

#include "render/controls.h"
#include "render/displaylist.h"
#include "render/picker.h"

#include <QStringList>

#include <array>
#include <atomic>
#include <map>
#include <vector>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

// The page widgets of a document, in order.
std::vector<const Widget*> pages(const Document& doc);

// The size of a page in points (its width and height settings; Veusz
// falls back to the document's size).
QSizeF pageSize(const Document& doc, const Widget& page);

// Veusz controlgraph.ControlMarginBox: a widget placed by its margins in
// its parent's space, which the user may move or resize (points)
struct MarginBox {
    QString path;   // the widget
    QRectF bounds;  // where it is (Veusz posn)
    QRectF maximum; // its parent's space (Veusz maxposn)
    // a page or the document: resized by its corners (not moved), its
    // size set (Veusz Page and Root ControlMarginBox, ismovable False)
    bool page = false;
};

struct RenderResult {
    DisplayList list;
    QStringList skippedTypes; // widget types not drawn yet, sorted
    // (Feusz) problems with the data drawn, such as values a log colour
    // scale cannot show (drawn, unlike skippedTypes; see Context::warn()),
    // or derived datasets that could not be computed (EvaluationProblems)
    QStringList warnings;
    // (Feusz, plan §7.6) the widgets that show results of operations out of
    // date, with these; each is in `warnings` too
    std::map<QString, QStringList> outOfDate;
    std::vector<MarginBox> marginBoxes;
    std::vector<LabelBox> labelBoxes;
    std::vector<ShapeBox> shapeBoxes;
    std::vector<KeyBox> keyBoxes;
    std::vector<LineBox> lineBoxes;
    std::vector<AxisBox> axisBoxes;
    // the range of the data on each axis, by its path (hidden ones too)
    std::map<QString, std::array<double, 2>> axisDataRanges;
    std::vector<SceneBox> sceneBoxes;
    // the points of xy plotters and functions, in the order of the
    // widget tree (Veusz widgetBoundsIterator())
    std::vector<PickSet> pickSets;
    QString error; // fatal failures must prevent publishing a partial page
    // (Feusz) the rendering was cancelled (RenderOptions::cancel): `error`
    // says so, and the page is not complete
    bool cancelled = false;
};

class TextMetrics;

struct RenderOptions {
    // font metrics for text layout; null for the real fonts
    const TextMetrics* metrics = nullptr;
    // (Feusz) only the layout: pages, graphs, grids and their axes, with
    // the axes' ranges and boxes, without drawing plotters, labels, shapes,
    // keys, colour bars or 3D scenes (e.g. a fit's plotted range)
    bool layoutOnly = false;
    // (Feusz, review 9eb892f #12) when set to true (from another thread),
    // the rendering stops at the next widget, and expressions being
    // evaluated for it stop soon (see CancelScope)
    const std::atomic<bool>* cancel = nullptr;
};

RenderResult renderPage(const Document& doc, const Widget& page, const RenderOptions& options = {});

} // namespace feusz::render
