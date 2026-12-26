// SPDX-License-Identifier: GPL-3.0-or-later
// The render module: distances, colours, line styles, the display list,
// QPainter replay, the SVG writer and export.
#include "core/commandinterface.h"
#include "core/parts.h"
#include "core/datasetrename.h"
#include "core/analysis.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pngembed.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "render/axisticks.h"
#include "render/beziers.h"
#include "render/clip.h"
#include "render/colormap.h"
#include "render/contour.h"
#include "render/contourtrace.h"
#include "render/controls.h"
#include "render/displaylist.h"
#include "render/emfwriter.h"
#include "render/export.h"
#include "render/plotters.h"
#include "render/fit.h"
#include "render/histo.h"
#include "render/image.h"
#include "core/readhdf5.h"
#include "render/markers.h"
#include "render/numberformat.h"
#include "render/painter.h"
#include "render/palette.h"
#include "render/picker.h"
#include "render/recorder.h"
#include "render/renderer.h"
#include "render/style.h"
#include "render/svgwriter.h"
#include "render/text.h"
#include "render/threed/bsp.h"
#include "veuszcompare.h"

#ifdef FEUSZ_WITH_PYTHON
#include "python/runtime.h"
#endif

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>
#include <QXmlStreamReader>

#ifdef FEUSZ_HAVE_QTSVG
#include <QSvgRenderer>
#endif

#include <cmath>
#include <limits>
#include <array>
#include <map>
#include <random>
#include <numbers>
#include <set>

#ifdef Q_OS_WIN
#include <qt_windows.h>
// (windows.h macros that are names here)
#undef far
#undef near
#endif

using namespace feusz;
using namespace feusz::render;

namespace {

// A page drawn, its markers as a path each (MarkerItem::path()), as the
// tests inspect them one by one
RenderResult renderTest(const Document& doc, const Widget& page, const RenderOptions& options = {}) {
    RenderResult r = renderPage(doc, page, options);
    r.list = r.list.expanded();
    return r;
}

int countElements(const QByteArray& svg, const QString& name) {
    QXmlStreamReader r(svg);
    int n = 0;
    while (!r.atEnd())
        if (r.readNext() == QXmlStreamReader::StartElement && r.name() == name)
            ++n;
    return n;
}

// mean absolute difference per channel, 0..255
double meanDiff(const QImage& a, const QImage& b) {
    const QImage x = a.convertToFormat(QImage::Format_ARGB32);
    const QImage y = b.convertToFormat(QImage::Format_ARGB32);
    if (x.size() != y.size())
        return 255;
    double sum = 0;
    for (int j = 0; j < x.height(); ++j)
        for (int i = 0; i < x.width(); ++i) {
            const QRgb p = x.pixel(i, j), q = y.pixel(i, j);
            sum += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) +
                   std::abs(qBlue(p) - qBlue(q)) + std::abs(qAlpha(p) - qAlpha(q));
        }
    return sum / (4.0 * x.width() * x.height());
}

LoadResult loadExample(Document& doc, const QString& path) {
#ifdef FEUSZ_WITH_PYTHON
    return loadDocumentFile(doc, path, python::loadOptions());
#else
    return loadDocumentFile(doc, path);
#endif
}

DisplayList sampleList(bool withClip = true) {
    DisplayList list(QSizeF(200, 100));
    QPainterPath page;
    page.addRect(0, 0, 200, 100);
    list.fillPath(page, Qt::white);
    QPainterPath box;
    box.addRect(20, 20, 80, 60);
    Stroke s;
    s.color = QColor(0, 0, 255);
    s.width = 4;
    s.join = Join::Miter;
    list.drawPath(box, Fill{QColor(255, 0, 0, 128)}, s);
    QPainterPath circle;
    circle.addEllipse(QPointF(150, 50), 30, 30);
    if (withClip) {
        list.beginClip(circle);
        QPainterPath big;
        big.addRect(110, 0, 90, 100);
        list.fillPath(big, QColor(0, 160, 0));
        list.endClip();
    } else {
        list.fillPath(circle, QColor(0, 160, 0));
    }
    Stroke dash;
    dash.width = 2;
    dash.cap = Cap::Flat;
    dash.dashes = {8, 4};
    QPainterPath line;
    line.moveTo(10, 95);
    line.lineTo(190, 95);
    list.strokePath(line, dash);
    return list;
}

} // namespace

class TestRender : public QObject {
    Q_OBJECT

private slots:
    void plotErrorRanges() {
        using ColumnType = std::vector<double>;
        PlotData d{{5., std::numeric_limits<double>::infinity(),
                    std::numeric_limits<double>::quiet_NaN(), -4.},
                   ColumnType{2.}, ColumnType{-4.}, ColumnType{3.}};
        std::array<double, 2> r{100., -100.};
        d.extendRange(r, true, PlotData::ErrorRange::Combined);
        QCOMPARE(r[0], 5.);
        QCOMPARE(r[1], 10.);
        r = {100., -100.};
        d.extendRange(r, true, PlotData::ErrorRange::Separate);
        QCOMPARE(r[0], 1.);
        QCOMPARE(r[1], 8.);
        d.extendRange(r, false, PlotData::ErrorRange::Combined);
        QCOMPARE(r[0], -4.);
        QCOMPARE(r[1], 10.);
    }

    void initTestCase() {
        registerWidgetActions();
#ifdef FEUSZ_WITH_PYTHON
        python::installExpressionEvaluator();
#endif
    }

    // what dragging a label needs: Veusz round2delt() (values from Veusz
    // 4.2.1), axes inverted, the label's boxes
    void labelControls() {
        QCOMPARE(round2delt(0.123456, 0.124987), 0.123);
        QCOMPARE(round2delt(12.3456, 12.4), 12.3);
        QCOMPARE(round2delt(1234.5, 1236.1), 1234.0);
        QCOMPARE(round2delt(-0.5123, -0.5168), -0.512);
        QCOMPARE(round2delt(0.000123456, 0.000123999), 0.0001234);
        QCOMPARE(round2delt(5.0, 5.01), 5.0);
        QCOMPARE(round2delt(0.99999, 1.00001), 0.9); // (cut, not rounded)
        QVERIFY(std::isnan(round2delt(NAN, 1)));
        // as round2delt() where that is within a step; finer elsewhere
        QCOMPARE(roundNear(0.123456, 0.124987), 0.123);
        QCOMPARE(round2delt(0.2981, 0.3005), 0.2);
        QCOMPARE(roundNear(0.298137, 0.3005), 0.2981);
        QCOMPARE(roundNear(0.5099, 0.5101), 0.5099);
        QCOMPARE(roundNear(5.0, 5.0), 5.0);

        const AxisInverse lin{false, 10, 110, 0, 50};
        QCOMPARE(lin(60), 25.0);
        const AxisInverse lg{true, 0, 100, 1, 100};
        QVERIFY(std::abs(lg(50) - 10) < 1e-9);

        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('d', [0.1])\n"
                                        "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('label', name='l', autoadd=False)\nTo('l')\n"
                                        "Set('label', 'Text')\n"
                                        "Set('xPos', [0.25, 0.75])\nSet('yPos', [0.5, 0.5])\n"
                                        "To('..')\n"
                                        "Add('label', name='ds', autoadd=False)\nTo('ds')\n"
                                        "Set('label', 'Data')\nSet('xPos', 'd')\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        // two for the first label; none for the one placed by a dataset
        QCOMPARE(r.labelBoxes.size(), size_t(2));
        const double cm = 720.0 / 25.4;
        const LabelBox& b = r.labelBoxes[1];
        QCOMPARE(b.path, QStringLiteral("/p/l"));
        QCOMPARE(b.index, 1);
        QVERIFY(!b.axes);
        QCOMPARE(b.cross, QPointF(7.5 * cm, 2.5 * cm));
        QVERIFY(b.bounds.width() > 0 && b.bounds.height() > 0);
        // (left aligned, its baseline at the position)
        QVERIFY(std::abs(b.bounds.left() - b.cross.x()) < 1e-9);
        const QPointF pos = b.position(QPointF(5 * cm, 1 * cm));
        QVERIFY(std::abs(pos.x() - 0.5) < 1e-12);
        QVERIFY(std::abs(pos.y() - 0.8) < 1e-12);
    }

    // plan §8.2: a dragged box snaps edge or centre to the nearest target
    // within the tolerance, across and down on their own, with guides
    void snapping() {
        const std::vector<QRectF> targets{QRectF(0, 0, 100, 100), QRectF(60, 10, 20, 20)};
        // left edge 3 from the page's middle (50), top 2 from the box's top
        Snap s = snapRect(QRectF(53, 12, 2, 2), targets, 4);
        QCOMPARE(s.offset, QPointF(-3, -2));
        QVERIFY(std::any_of(s.guides.begin(), s.guides.end(), [](const QLineF& g) {
            return g.x1() == 50 && g.x2() == 50 && g.y1() == 0 && g.y2() == 100;
        }));
        QVERIFY(std::any_of(s.guides.begin(), s.guides.end(),
                            [](const QLineF& g) { return g.y1() == 10 && g.y2() == 10; }));
        // the nearest wins: right edge 1 from the box's left (60)
        s = snapRect(QRectF(47, 40, 12, 5), targets, 4);
        QCOMPARE(s.offset.x(), 1.0);
        // nothing near: not moved, no guides
        s = snapRect(QRectF(20, 40, 5, 5), targets, 4);
        QCOMPARE(s.offset, QPointF());
        QVERIFY(s.guides.empty());
        // a point
        s = snapRect(QRectF(QPointF(98, 71), QSizeF()), targets, 4);
        QCOMPARE(s.offset, QPointF(2, 0));
        // (Feusz) a grid of 15: the left edge 2 from 15, nothing near in y
        s = snapRect(QRectF(13, 36, 10, 4), {}, 2.5, 15);
        QCOMPARE(s.offset, QPointF(2, 0));
        QVERIFY(s.guides.empty());
        // (plan §8.2) an axis' box has its major ticks' page coordinates
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.Set(QStringLiteral("graph1/x/min"), 0.0);
        ci.Set(QStringLiteral("graph1/x/max"), 10.0);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        const auto x = std::find_if(r.axisBoxes.begin(), r.axisBoxes.end(), [](const AxisBox& a) {
            return a.path.endsWith(QLatin1String("/x"));
        });
        QVERIFY(x != r.axisBoxes.end());
        QCOMPARE(x->ticks.size(), size_t(6)); // 0, 2, ..., 10
        QVERIFY(qAbs(x->inverse(x->ticks[1]) - 2) < 1e-9);
    }

    // Veusz _GraphResizableBox: a shape's corners, rotator and how
    // dragging them changes it; the boxes of rects and ellipses
    void shapeControls() {
        ShapeBox s;
        s.center = QPointF(100, 100);
        s.size = QSizeF(40, 20);
        QCOMPARE(s.corner(0), QPointF(80, 90));
        QCOMPARE(s.corner(3), QPointF(120, 110));
        QCOMPARE(s.rotator(), QPointF(100, 90));
        // the opposite corner stays
        ShapeBox t = s;
        t.dragCorner(QPointF(130, 120), false);
        QCOMPARE(t.size, QSizeF(50, 30));
        QCOMPARE(t.center, QPointF(105, 105));
        QCOMPARE(t.corner(0), s.corner(0));
        // ... or the centre
        t = s;
        t.dragCorner(QPointF(130, 120), true);
        QCOMPARE(t.size, QSizeF(60, 40));
        QCOMPARE(t.center, s.center);
        // rotation: clockwise on the page, from the top
        t = s;
        t.dragRotator(QPointF(110, 100));
        QCOMPARE(t.angle, 90.0);
        const QPointF c1 = t.corner(1) - QPointF(110, 120);
        QVERIFY(std::abs(c1.x()) < 1e-9 && std::abs(c1.y()) < 1e-9);
        t.dragRotator(QPointF(90, 90));
        QCOMPARE(t.angle, 315.0);
        // a rotated box keeps its far corner too
        t.angle = 30;
        const ShapeBox r = t;
        t.dragCorner(r.corner(3) + QPointF(5, 7), false);
        const QPointF far = t.corner(0) - r.corner(0);
        QVERIFY(std::abs(far.x()) < 1e-9 && std::abs(far.y()) < 1e-9);
        QCOMPARE(t.angle, 30.0);
        // (plan §8.2) keeping its proportions: grown to the larger ratio
        t = s;
        t.dragCorner(QPointF(130, 105), false, true); // 50 wide, 15 high
        QCOMPARE(t.size, QSizeF(50, 25));
        QCOMPARE(t.corner(0), s.corner(0));
        t = s;
        t.dragCorner(QPointF(110, 115), true, true); // 20 wide, 30 high
        QCOMPARE(t.size, QSizeF(60, 30));
        QCOMPARE(t.center, s.center);
        // an edge's middle dragged: that side only
        QCOMPARE(s.edgeMiddle(0), s.rotator());
        QCOMPARE(s.edgeMiddle(1), QPointF(120, 100));
        t = s;
        t.dragEdge(1, QPointF(130, 140), false);
        QCOMPARE(t.size, QSizeF(50, 20));
        QCOMPARE(t.center, QPointF(105, 100));
        t = s;
        t.dragEdge(0, QPointF(0, 80), false); // (the bottom stays)
        QCOMPARE(t.size, QSizeF(40, 30));
        QCOMPARE(t.center, QPointF(100, 95));
        t = s;
        t.dragEdge(3, QPointF(70, 0), true);
        QCOMPARE(t.size, QSizeF(60, 20));
        QCOMPARE(t.center, s.center);
        // rotated, the far edge stays
        t = s;
        t.angle = 30;
        const ShapeBox u = t;
        t.dragEdge(2, u.edgeMiddle(2) + QPointF(-3, 9), false);
        const QPointF top = t.edgeMiddle(0) - u.edgeMiddle(0);
        QVERIFY(std::abs(top.x()) < 1e-9 && std::abs(top.y()) < 1e-9);
        QVERIFY(t.size.height() > u.size.height());
        QCOMPARE(t.size.width(), u.size.width());
        // resized by factors about a point of its own: its left edge's
        // middle stays, turned too
        t = s;
        t.angle = 30;
        const QPointF left = t.edgeMiddle(3);
        t.scaleAbout(QPointF(-1, 0), 1.5, 2);
        QCOMPARE(t.size, QSizeF(60, 40));
        const QPointF kept = t.edgeMiddle(3) - left;
        QVERIFY(std::abs(kept.x()) < 1e-9 && std::abs(kept.y()) < 1e-9);
        // the rotation in steps (PowerPoint's Shift: 15 degrees)
        t = s;
        t.dragRotator(QPointF(110, 96), 15); // (about 68 degrees)
        QCOMPARE(t.angle, 75.0);
        t.dragRotator(QPointF(100, 80), 15); // (0, not 360)
        QCOMPARE(t.angle, 0.0);

        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('d', [0.1])\n"
                                        "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('rect', name='r', autoadd=False)\nTo('r')\n"
                                        "Set('xPos', [0.5])\nSet('yPos', [0.5])\n"
                                        "Set('width', [0.2])\nSet('height', [0.4])\n"
                                        "Set('rotate', [10])\nTo('..')\n"
                                        "Add('ellipse', name='e', autoadd=False)\nTo('e')\n"
                                        "Set('width', 'd')\n"))
                    .ok);
        const RenderResult res = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(res.shapeBoxes.size(), size_t(1)); // (not the ellipse sized by data)
        const ShapeBox& b = res.shapeBoxes[0];
        const double cm = 720.0 / 25.4;
        QCOMPARE(b.path, QStringLiteral("/p/r"));
        QCOMPARE(b.center, QPointF(5 * cm, 2.5 * cm));
        QVERIFY(std::abs(b.size.width() - 2 * cm) < 1e-9);
        QVERIFY(std::abs(b.size.height() - 2 * cm) < 1e-9);
        QCOMPARE(b.angle, 10.0);
        const QPointF pos = b.position(b.center);
        QVERIFY(std::abs(pos.x() - 0.5) < 1e-12 && std::abs(pos.y() - 0.5) < 1e-12);
    }

    // plan §8.2 (Veusz #824): sizeMode "axes" makes widths and heights
    // spans of the axes, the edges at the position's value plus and minus
    // half; dragging gives them back as such
    void sizeModeAxes() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                        "Add('axis', name='x', autoadd=False)\n"
                                        "Add('axis', name='y', autoadd=False)\n"
                                        "Set('y/direction', 'vertical')\n"
                                        "Set('x/min', 0.)\nSet('x/max', 10.)\n"
                                        "Set('y/min', 0.)\nSet('y/max', 10.)\n"
                                        "Add('rect', name='r', autoadd=False)\nTo('r')\n"
                                        "Set('positioning', 'axes')\nSet('sizeMode', 'axes')\n"
                                        "Set('xPos', [5])\nSet('yPos', [5])\n"
                                        "Set('width', [4])\nSet('height', [2])\n"))
                    .ok);
        RenderResult res = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(res.shapeBoxes.size(), size_t(1));
        ShapeBox b = res.shapeBoxes[0];
        QVERIFY(b.sizeAxes);
        QVERIFY(std::abs(b.size.width() - b.posn.width() * 0.4) < 1e-9);
        QVERIFY(std::abs(b.size.height() - b.posn.height() * 0.2) < 1e-9);
        QVERIFY(std::abs(b.center.x() - b.posn.center().x()) < 1e-9);
        std::array<double, 4> v = b.values();
        for (int i = 0; i < 4; ++i)
            QVERIFY(std::abs(v[size_t(i)] - std::array{5.0, 5.0, 4.0, 2.0}[size_t(i)]) < 1e-9);
        // made wider by a fifth of the graph: 2 more
        b.size.rwidth() += b.posn.width() * 0.2;
        v = b.values();
        QVERIFY(std::abs(v[2] - 6) < 1e-9 && std::abs(v[0] - 5) < 1e-9);

        // a log axis: the edges at 1 and 19, the box between them
        CommandInterface ci(doc);
        ci.Set(QStringLiteral("/p/g/x/log"), true);
        ci.Set(QStringLiteral("/p/g/x/min"), 1.0);
        ci.Set(QStringLiteral("/p/g/x/max"), 100.0);
        ci.Set(QStringLiteral("/p/g/r/xPos"), QVariantList{10});
        ci.Set(QStringLiteral("/p/g/r/width"), QVariantList{18});
        res = renderTest(doc, *pages(doc)[0]);
        b = res.shapeBoxes[0];
        const double left = b.posn.left(),
                     right = b.posn.left() + b.posn.width() * std::log10(19) / 2;
        QVERIFY(std::abs(b.center.x() - b.size.width() / 2 - left) < 1e-6);
        QVERIFY(std::abs(b.center.x() + b.size.width() / 2 - right) < 1e-6);
        v = b.values();
        QVERIFY(std::abs(v[0] - 10) < 1e-6 && std::abs(v[2] - 18) < 1e-6);

        // Feusz' own settings are saved only when not at their defaults
        QVERIFY(documentSaveText(doc).contains(QStringLiteral("Set('sizeMode', 'axes')")));
        ci.Set(QStringLiteral("/p/g/r/sizeMode"), QStringLiteral("relative"));
        QVERIFY(!documentSaveText(doc).contains(QStringLiteral("sizeMode")));
        QVERIFY(!styleSheetSaveText(doc).contains(QStringLiteral("sizeMode")));
    }

    // Veusz ImageFile and SVGFile: a picture from embedded data in its box,
    // its aspect kept; Feusz crops it (plan §8.2) without changing it
    void pictures() {
        QImage img(4, 2, QImage::Format_RGB32);
        img.fill(Qt::red);
        QByteArray png;
        {
            QBuffer buf(&png);
            buf.open(QIODevice::WriteOnly);
            QVERIFY(img.save(&buf, "PNG"));
        }
        const QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 10'>"
                               "<rect width='20' height='10' fill='#0000ff'/></svg>";
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('width', '10cm')\nSet('height', '10cm')\n"
                                        "Add('imagefile', name='i', autoadd=False)\nTo('i')\n"
                                        "Set('filename', '{embedded}')\n"
                                        "Set('embeddedImageData', '%1')\n"
                                        "Set('width', [0.4])\nSet('height', [0.4])\n"
                                        "Set('Border/hide', True)\nTo('..')\n"
                                        "Add('svgfile', name='s', autoadd=False)\nTo('s')\n"
                                        "Set('filename', '{embedded}')\n"
                                        "Set('embeddedSVGData', '%2')\n"
                                        "Set('width', [0.4])\nSet('height', [0.4])\n"
                                        "Set('Border/hide', True)\n")
                             .arg(QString::fromLatin1(png.toBase64()),
                                  QString::fromLatin1(svg.toBase64())))
                    .ok);
        const double cm = 720.0 / 25.4;
        const auto image = [&] {
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            for (const Item& item : r.list.items())
                if (const auto* i = std::get_if<ImageItem>(&item))
                    return *i;
            return ImageItem{};
        };
        const auto blue = [&] {
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            QRectF bounds;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item))
                    if (p->fill && p->fill->color == QColor(Qt::blue))
                        bounds |= p->path.boundingRect();
            return bounds;
        };
        ImageItem i = image();
        QCOMPARE(i.image.size(), QSize(4, 2));
        // (4cm across, half as high, in the middle)
        QVERIFY(std::abs(i.target.width() - 4 * cm) < 1e-6);
        QVERIFY(std::abs(i.target.height() - 2 * cm) < 1e-6);
        QVERIFY(std::abs(i.target.center().y() - 5 * cm) < 1e-6);
        QRectF b = blue();
        QVERIFY(std::abs(b.width() - 4 * cm) < 0.01 && std::abs(b.height() - 2 * cm) < 0.01);

        // the left half cropped: a square of 2 by 2 pixels, 4cm square
        CommandInterface ci(doc);
        ci.Set(QStringLiteral("/p/i/cropLeft"), 0.5);
        ci.Set(QStringLiteral("/p/s/cropRight"), 0.5);
        i = image();
        QCOMPARE(i.image.size(), QSize(2, 2));
        QVERIFY(std::abs(i.target.width() - 4 * cm) < 1e-6);
        QVERIFY(std::abs(i.target.height() - 4 * cm) < 1e-6);
        // (the SVG drawn twice as large, clipped to the part kept: 4cm square)
        b = blue();
        QVERIFY(std::abs(b.width() - 8 * cm) < 0.01 && std::abs(b.height() - 4 * cm) < 0.01);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        bool clipped = false;
        for (const Item& item : r.list.items())
            if (const auto* c = std::get_if<ClipBegin>(&item)) {
                const QRectF cb = c->path.boundingRect();
                clipped = clipped || (std::abs(cb.width() - 4 * cm) < 0.01 &&
                                      std::abs(cb.height() - 4 * cm) < 0.01 &&
                                      std::abs(cb.left() - b.left()) < 0.01);
            }
        QVERIFY(clipped);
        QVERIFY(documentSaveText(doc).contains(QStringLiteral("Set('cropLeft', 0.5)")));
    }

    // Veusz ControlKey: the places a key snaps to, its settings when
    // dropped, and its box
    void keyControls() {
        KeyBox k;
        k.parent = QRectF(0, 0, 200, 100);
        k.bounds = QRectF(150, 70, 40, 20);
        k.textheight = 5;
        QCOMPARE(k.place(QStringLiteral("left"), QStringLiteral("top")), QPointF(5, 5));
        QCOMPARE(k.place(QStringLiteral("centre"), QStringLiteral("centre")), QPointF(80, 40));
        QCOMPARE(k.place(QStringLiteral("right"), QStringLiteral("bottom")), QPointF(155, 75));
        // within the tolerance of a place: its names, no manual fractions
        auto s = k.settings(QRectF(157, 73, 40, 20), 5);
        QCOMPARE(s.horzPosn, QStringLiteral("right"));
        QCOMPARE(s.vertPosn, QStringLiteral("bottom"));
        QCOMPARE(s.horzManual, 0.0);
        s = k.settings(QRectF(4, 76, 40, 20), 5);
        QCOMPARE(s.horzPosn, QStringLiteral("left"));
        QCOMPARE(s.vertPosn, QStringLiteral("bottom"));
        // elsewhere: manual, from the left and the bottom
        QVERIFY(!k.snap(QRectF(100, 40, 40, 20), 5));
        s = k.settings(QRectF(100, 40, 40, 20), 5);
        QCOMPARE(s.horzPosn, QStringLiteral("manual"));
        QCOMPARE(s.vertPosn, QStringLiteral("manual"));
        QCOMPARE(s.horzManual, 0.5);
        QCOMPARE(s.vertManual, 0.4);

        Document doc;
        QVERIFY(
            loadCommandScript(doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                                  "Add('graph', name='g', autoadd=True)\nTo('g')\n"
                                                  "Add('xy', name='xy')\nTo('xy')\n"
                                                  "Set('xData', [1, 2, 3])\n"
                                                  "Set('yData', [1, 2, 3])\n"
                                                  "Set('key', 'A line')\nTo('..')\n"
                                                  "Add('key', name='k')\n"))
                .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.keyBoxes.size(), size_t(1));
        const KeyBox& b = r.keyBoxes[0];
        QCOMPARE(b.path, QStringLiteral("/p/g/k"));
        QVERIFY(b.textheight > 0 && b.bounds.width() > 0 && b.bounds.height() > 0);
        // where the default places it, and snapped there again
        const QPointF at = b.place(QStringLiteral("right"), QStringLiteral("bottom"));
        QVERIFY(std::abs(b.bounds.left() - at.x()) < 1e-9);
        QVERIFY(std::abs(b.bounds.top() - at.y()) < 1e-9);
        QVERIFY(b.parent.contains(b.bounds));
        QCOMPARE(b.settings(b.bounds, 1).horzPosn, QStringLiteral("right"));
    }

    // Veusz ControlLine: a line's ends, and the settings for new ones
    void lineControls() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('d', [0.1])\n"
                                        "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('line', name='la', autoadd=False)\nTo('la')\n"
                                        "Set('xPos', [0.2])\nSet('yPos', [0.5])\n"
                                        "Set('length', [0.5])\nSet('angle', [0])\nTo('..')\n"
                                        "Add('line', name='pp', autoadd=False)\nTo('pp')\n"
                                        "Set('mode', 'point-to-point')\n"
                                        "Set('xPos', [0.1, 0.2])\nSet('yPos', [0.1])\n"
                                        "Set('xPos2', [0.9])\nSet('yPos2', [0.9])\nTo('..')\n"
                                        "Add('line', name='ds', autoadd=False)\nTo('ds')\n"
                                        "Set('xPos', 'd')\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        // one, and two cycling the point-to-point line's ends; none for
        // the line placed by a dataset
        QCOMPARE(r.lineBoxes.size(), size_t(3));
        const double cm = 720.0 / 25.4;
        // (children are drawn last first)
        const auto find = [&](const QString& path, int index) {
            for (const LineBox& b : r.lineBoxes)
                if (b.path == path && b.index == index)
                    return b;
            return LineBox();
        };
        const LineBox la = find(QStringLiteral("/p/la"), 0);
        const LineBox pp1 = find(QStringLiteral("/p/pp"), 1);
        QCOMPARE(la.path, QStringLiteral("/p/la"));
        QVERIFY(la.lengthAngle);
        QCOMPARE(la.p1, QPointF(2 * cm, 2.5 * cm));
        QVERIFY(std::abs(la.p2.x() - 7 * cm) < 1e-9 && std::abs(la.p2.y() - 2.5 * cm) < 1e-9);
        QVERIFY(!pp1.lengthAngle);
        QCOMPARE(pp1.p1, QPointF(2 * cm, 4.5 * cm));
        QCOMPARE(pp1.p2, QPointF(9 * cm, 0.5 * cm));

        // the second end 1cm up: the length and angle to it
        const auto v = la.values(la.p1, la.p2 - QPointF(0, cm), 0.1);
        QCOMPARE(v.size(), size_t(4));
        QCOMPARE(v[0].name, QStringLiteral("xPos"));
        QVERIFY(!LineBox::changes(0.2, v[0])); // (the first end stays)
        QCOMPARE(v[2].name, QStringLiteral("length"));
        QVERIFY(std::abs(v[2].exact - std::hypot(5, 1) / 10) < 1e-12);
        QCOMPARE(v[3].name, QStringLiteral("angle"));
        QVERIFY(std::abs(v[3].exact - (360 - std::atan(0.2) * 180 / std::numbers::pi)) < 1e-9);
        QVERIFY(LineBox::changes(0, v[3]));
        // rounded to what 0.1pt changes
        QVERIFY(std::abs(v[3].rounded - v[3].exact) < 0.1);
        QVERIFY(v[3].rounded != v[3].exact);

        const auto pp = pp1.values(QPointF(0, 5 * cm), QPointF(5 * cm, 0), 0.1);
        QCOMPARE(pp[2].name, QStringLiteral("xPos2"));
        QCOMPARE(pp[1].exact, 0.0);
        QCOMPARE(pp[3].exact, 1.0);
    }

    // Veusz ControlAxisLine: an axis' ends, line and range dragged, and
    // the settings they give
    void axisControls() {
        AxisBox h;
        h.horizontal = true;
        h.maxposn = QRectF(0, 0, 200, 100);
        h.minpos = h.minorig = h.minzoom = 0;
        h.maxpos = h.maxorig = h.maxzoom = 200;
        h.axispos = h.axisorig = 100;
        h.zoomable = true;
        h.inverse = {false, 0, 200, 0, 10};
        QVERIFY(!h.moved() && !h.zoomed());
        AxisBox t = h;
        QCOMPARE(t.dragHandle(0, 50), 0);
        QVERIFY(t.moved());
        auto f = t.fractions();
        QCOMPARE(f.lower, 0.25);
        QCOMPARE(f.upper, 1.0);
        QCOMPARE(f.other, 0.0);
        // crossing ends swap (and stay in the graph)
        t = h;
        QCOMPARE(t.dragHandle(0, 250), 1);
        QCOMPARE(t.minpos, 200.0);
        QCOMPARE(t.maxpos, 200.0);
        // the line across, within the graph
        t = h;
        t.dragLine(50);
        QCOMPARE(t.fractions().other, 0.5);
        t.dragLine(-10);
        QCOMPARE(t.axispos, 0.0);
        QCOMPARE(t.fractions().other, 1.0);
        // the range's ends: values there, rounded
        t = h;
        t.dragHandle(2, 20);
        t.dragHandle(3, 180);
        QVERIFY(t.zoomed() && !t.moved());
        const auto r = t.range(0.5);
        QCOMPARE(r.min, 1.0);
        QCOMPARE(r.max, 9.0);
        QCOMPARE(r.minRounded, 1.0);
        QCOMPARE(r.maxRounded, 9.0);
        QCOMPARE(t.resetSetting(2), 0);
        QCOMPARE(t.resetSetting(3), 1);
        // (an axis running backwards resets the other)
        t.inverse = {false, 0, 200, 10, 0};
        QCOMPARE(t.resetSetting(2), 1);
        QCOMPARE(t.range(0.5).min, 1.0); // (lowest first)

        // vertical: fractions from the bottom; its top end down to the
        // middle is upperPosition 0.5
        AxisBox v;
        v.horizontal = false;
        v.maxposn = QRectF(0, 0, 200, 100);
        v.minpos = v.minorig = 0;
        v.maxpos = v.maxorig = 100;
        v.axispos = v.axisorig = 0;
        v.dragHandle(0, 50);
        f = v.fractions();
        QCOMPARE(f.lower, 0.0);
        QCOMPARE(f.upper, 0.5);
        QCOMPARE(f.other, 0.0);

        Document doc;
        QVERIFY(
            loadCommandScript(doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                                  "Add('graph', name='g', autoadd=True)\nTo('g')\n"
                                                  "Set('y/log', True)\n"
                                                  "Set('x/min', 0.)\nSet('x/max', 4.)\n"
                                                  "Set('y/min', 1.)\nSet('y/max', 100.)\n"))
                .ok);
        const RenderResult res = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(res.axisBoxes.size(), size_t(2));
        for (const AxisBox& b : res.axisBoxes) {
            QVERIFY(b.zoomable);
            if (b.path == QLatin1String("/p/g/x")) {
                QVERIFY(b.horizontal);
                QCOMPARE(b.minpos, b.maxposn.left());
                QCOMPARE(b.maxpos, b.maxposn.right());
                QCOMPARE(b.axispos, b.maxposn.bottom());
                QVERIFY(std::abs(b.inverse((b.minpos + b.maxpos) / 2) - 2) < 1e-9);
            } else {
                QCOMPARE(b.path, QStringLiteral("/p/g/y"));
                QVERIFY(!b.horizontal);
                QCOMPARE(b.axispos, b.maxposn.left());
                // log: the middle is 10
                QVERIFY(std::abs(b.inverse((b.minpos + b.maxpos) / 2) - 10) < 1e-9);
            }
        }

        // Veusz's graph tools on that graph
        for (const AxisBox& b : res.axisBoxes) {
            const QPointF mid = b.maxposn.center();
            QVERIFY(b.contains(mid));
            QVERIFY(!b.contains(b.maxposn.topLeft() - QPointF(1, 1)));
            // recentred on the middle: unchanged; zoomed in by 1/0.8
            auto [lo, hi] = b.zoomOnPoint(mid, 1);
            if (b.horizontal) {
                QVERIFY(std::abs(lo - 0) < 1e-9 && std::abs(hi - 4) < 1e-9);
                std::tie(lo, hi) = b.zoomOnPoint(mid, 1 / 0.8);
                QVERIFY(std::abs(lo - 0.4) < 1e-9 && std::abs(hi - 3.6) < 1e-9);
                // a rectangle over the middle half, rounded
                const QPointF q1(b.maxposn.left() + b.maxposn.width() / 4, mid.y());
                const QPointF q2(b.maxposn.right() - b.maxposn.width() / 4, mid.y());
                std::tie(lo, hi) = b.zoomRect(q2, q1, 0.5);
                QCOMPARE(lo, 1.0);
                QCOMPARE(hi, 3.0);
            } else {
                QVERIFY(std::abs(lo - 1) < 1e-9 && std::abs(hi - 100) < 1e-9);
            }
        }
    }

    // Veusz widgets/pickable.py: expected values from Veusz 4.2.1's
    // GenericPickable on the same points
    void picker() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        auto set = [](std::vector<double> x, std::vector<double> y, std::vector<double> px,
                      std::vector<double> py) {
            PickSet s;
            s.path = QStringLiteral("/p/g/s");
            s.xlabel = QStringLiteral("x");
            s.ylabel = QStringLiteral("y");
            s.bounds = QRectF(0, 0, 100, 100);
            s.x = std::move(x);
            s.y = std::move(y);
            s.px = std::move(px);
            s.py = std::move(py);
            return s;
        };
        const std::vector<PickSet> sets = {
            // runs right to left, with a point not finite
            set({1, 2, 3, 4, 5}, {5, 6, 7, 8, 9}, {50, 40, nan, 20, 10}, {50, 50, 50, 50, 50}),
            // a point off the bounds
            set({1, 2, 3, 4}, {1, 2, 3, 4}, {10, 30, 200, 70}, {20, 20, 20, 20}),
            set({1, 2}, {3, 4}, {10, 90}, {80, 80}),
        };
        const QPointF at(31, 49);
        PickInfo i = pickPoint(sets, 0, at);
        QCOMPARE(i.set, 0);
        QCOMPARE(i.pos, QPointF(40, 50));
        QCOMPARE(i.x, 2.0);
        QCOMPARE(i.y, 6.0);
        QVERIFY(std::abs(i.distance - 9.055385138137417) < 1e-12);
        QCOMPARE(i.index, qsizetype(1));
        QCOMPARE(i.sign, -1);
        QCOMPARE(pickPoint(sets, 0, at, true).distance, 9.0);
        QCOMPARE(pickPoint(sets, 1, at, true).distance, 1.0);
        QCOMPARE(pickPoint(sets, 2, at).index, qsizetype(0));
        // the nearest of all
        QCOMPARE(pickNearest(sets, at).set, 0);
        QCOMPARE(pickNearest(sets, QPointF(31, 21)).set, 1);
        QVERIFY(!pickNearest({}, at));

        // along: right is left on the page here; the point not finite is
        // skipped, and there is nothing beyond the ends
        const PickInfo r = pickNext(sets, i, true);
        QCOMPARE(r.index, qsizetype(0));
        QCOMPARE(r.pos, QPointF(50, 50));
        QCOMPARE(r.sign, -1);
        QVERIFY(!pickNext(sets, r, true));
        const PickInfo l = pickNext(sets, i, false);
        QCOMPARE(l.index, qsizetype(3));
        QCOMPARE(pickNext(sets, l, false).index, qsizetype(4));
        // (a point off the bounds still decides the sign, as in Veusz, but
        // is skipped)
        const PickInfo p = pickPoint(sets, 1, QPointF(65, 0));
        QCOMPARE(p.index, qsizetype(3));
        QCOMPARE(p.sign, -1);
        QCOMPARE(pickNext(sets, p, true).index, qsizetype(1));
        QVERIFY(!pickNext(sets, p, false));

        // up and down: the other sets, nearest above or below
        const PickInfo up = pickVertical(sets, i, 31, true);
        QCOMPARE(up.set, 1);
        QCOMPARE(up.pos, QPointF(30, 20));
        const PickInfo down = pickVertical(sets, i, 31, false);
        QCOMPARE(down.set, 2);
        QCOMPARE(down.pos, QPointF(10, 80));
        QVERIFY(!pickVertical(sets, up, 31, true));

        // Veusz slotUpdatePickerLabel(): "%.5g", 1-based indices for xy
        // plotters only
        PickSet t = sets[0];
        PickInfo v = i;
        v.x = 1234567;
        v.y = 0.000012345678;
        QCOMPARE(pickText(t, v, QStringLiteral("s"), 5),
                 QStringLiteral("s: x = 1.2346e+06, y = 1.2346e-05"));
        t.indexed = true;
        v.y = -1 / 3.;
        QCOMPARE(pickText(t, v, QStringLiteral("s"), 3),
                 QStringLiteral("s: x[2] = 1.23e+06, y[2] = -0.333"));

        // recorded while rendering: xy plotters with both datasets (in the
        // order of the tree), not those of one only
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('a', [1., 2., 3.])\nSetData('b', [2., 4., 8.])\n"
                                        "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Add('graph', name='g', autoadd=True)\nTo('g')\n"
                                        "Set('x/min', 0.)\nSet('x/max', 4.)\n"
                                        "Set('y/min', 0.)\nSet('y/max', 10.)\n"
                                        "Add('xy', name='one', xData='a', yData='b')\n"
                                        "Add('xy', name='two', xData='b', yData='a')\n"
                                        "Add('xy', name='three', xData='', yData='a')\n"))
                    .ok);
        const RenderResult res = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(res.pickSets.size(), size_t(2));
        const PickSet& one = res.pickSets[0];
        QCOMPARE(one.path, QStringLiteral("/p/g/one"));
        QCOMPARE(res.pickSets[1].path, QStringLiteral("/p/g/two"));
        QCOMPARE(one.xlabel, QStringLiteral("a"));
        QCOMPARE(one.ylabel, QStringLiteral("b"));
        QVERIFY(one.indexed && !one.xdate);
        QCOMPARE(one.y, (std::vector<double>{2, 4, 8}));
        QCOMPARE(one.px.size(), size_t(3));
        // (x 2 is the middle of the graph, y 8 is 80% up)
        QVERIFY(std::abs(one.px[1] - one.bounds.center().x()) < 1e-9);
        QVERIFY(std::abs(one.py[2] - (one.bounds.bottom() - 0.8 * one.bounds.height())) < 1e-9);
        const PickInfo near = pickNearest(res.pickSets, QPointF(one.px[1] + 1, one.py[1]));
        QCOMPARE(near.set, 0);
        QCOMPARE(pickText(one, near, QStringLiteral("one"), 5),
                 QStringLiteral("one: a[2] = 2, b[2] = 4"));

        // and the points of a polar graph, labelled by data1 and data2
        Document polar;
        QVERIFY(loadCommandScript(
                    polar, QStringLiteral("SetData('r', [0., 1., 2.])\n"
                                          "SetData('t', [0., 90., 180.])\n"
                                          "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                          "Add('polar', name='g')\nTo('g')\n"
                                          "Add('nonorthpoint', name='n', data1='r', data2='t')\n"))
                    .ok);
        const RenderResult pr = renderTest(polar, *pages(polar)[0]);
        QCOMPARE(pr.pickSets.size(), size_t(1));
        const PickSet& n = pr.pickSets[0];
        QCOMPARE(n.path, QStringLiteral("/p/g/n"));
        QCOMPARE(n.xlabel, QStringLiteral("r"));
        QCOMPARE(n.ylabel, QStringLiteral("t"));
        QCOMPARE(n.px.size(), size_t(3));
        // (radius 0 is the middle of the graph)
        QVERIFY(std::abs(n.px[0] - n.bounds.center().x()) < 1e-6);
        QVERIFY(std::abs(n.py[0] - n.bounds.center().y()) < 1e-6);
        const PickInfo atOne = pickNearest(pr.pickSets, QPointF(n.px[1], n.py[1]));
        QCOMPARE(atOne.index, qsizetype(1));
        QCOMPARE(pickText(n, atOne, QStringLiteral("n"), 5),
                 QStringLiteral("n: r[2] = 1, t[2] = 90"));
    }

    // Veusz ControlSceneRotation: a scene's box, rotation by each control
    // and the angles of a rotation
    void sceneControls() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Add('scene3d', name='s', autoadd=False)\nTo('s')\n"
                                        "Set('xRotation', 30.)\nSet('yRotation', 20.)\n"
                                        "Set('zRotation', 10.)\n"
                                        "Add('graph3d', name='g', autoadd=True)\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.sceneBoxes.size(), size_t(1));
        SceneBox s = r.sceneBoxes[0];
        QCOMPARE(s.path, QStringLiteral("/p/s"));
        // its angles back from its rotation (Veusz rotM_to_angles())
        const std::array<double, 3> a = s.angles();
        QCOMPARE(a[0], 30.0);
        QCOMPARE(a[1], 20.0);
        QCOMPARE(a[2], 10.0);
        // the box drawn within the scene
        for (const QPointF& p : s.corners())
            QVERIFY(s.bounds.adjusted(-1, -1, 1, 1).contains(p));

        // from no rotation: a degree per pixel, about one axis each
        s.rotM = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        SceneBox t = s;
        t.rotate(QPointF(0, 10), 1, false); // up and down: about x
        QCOMPARE(t.angles()[0], -10.0);
        QCOMPARE(t.angles()[1], 0.0);
        t = s;
        t.rotate(QPointF(10, 0), 2, false); // left and right: about y
        QCOMPARE(t.angles()[1], -10.0);
        t = s;
        t.rotate(QPointF(10, 0), 3, false); // round: about z
        QCOMPARE(t.angles()[2], -10.0);
        t = s;
        t.rotate(QPointF(5, 10), 0, false); // all ways: x and y
        QVERIFY(t.angles()[0] < 0 && t.angles()[1] < 0);
        t = s;
        t.rotate(QPointF(5, 10), 0, true); // with Ctrl: x and z
        QVERIFY(t.angles()[0] < 0 && t.angles()[2] < 0);
        t = s;
        t.rotate(QPointF(0, 0), 0, false);
        QVERIFY(t.rotM == s.rotM);
    }

    // Veusz Distance.convertInverse(): back to the units of the setting
    void distancesInverse() {
        const double maxdim = 500;
        QCOMPARE(distanceFromPt(720.0 / 25.4 * 1.25, QStringLiteral("1.7cm"), maxdim),
                 QStringLiteral("1.25cm"));
        QCOMPARE(distanceFromPt(72.0 / 25.4 * 3, QStringLiteral("5 mm"), maxdim),
                 QStringLiteral("3mm"));
        QCOMPARE(distanceFromPt(2.5, QStringLiteral("1pt"), maxdim), QStringLiteral("2.5pt"));
        QCOMPARE(distanceFromPt(36, QStringLiteral("1inch"), maxdim), QStringLiteral("0.5in"));
        QCOMPARE(distanceFromPt(36, QStringLiteral("2\""), maxdim), QStringLiteral("0.5in"));
        // fractions and plain numbers become percentages
        QCOMPARE(distanceFromPt(50, QStringLiteral("10%"), maxdim), QStringLiteral("10%"));
        QCOMPARE(distanceFromPt(50, QStringLiteral("1/4"), maxdim), QStringLiteral("10%"));
        QCOMPARE(distanceFromPt(1, QStringLiteral("0.1"), maxdim), QStringLiteral("0.2%"));
        // three decimals, no trailing zeros; cm for what is not a distance
        QCOMPARE(distanceFromPt(10, QStringLiteral("Auto"), maxdim), QStringLiteral("0.353cm"));
        QCOMPARE(distanceFromPt(0, QStringLiteral("1cm"), maxdim), QStringLiteral("0cm"));
        QCOMPARE(distanceFromPt(-72, QStringLiteral("1in"), maxdim), QStringLiteral("-1in"));

        // the renderer gives the boxes of widgets placed by margins
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                        "Set('leftMargin', '1cm')\nSet('rightMargin', '2cm')\n"
                                        "Set('topMargin', '0.5cm')\n"
                                        "Set('bottomMargin', '1cm')\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.marginBoxes.size(), size_t(1));
        const double cm = 720.0 / 25.4;
        QCOMPARE(r.marginBoxes[0].path, QStringLiteral("/p/g"));
        QCOMPARE(r.marginBoxes[0].maximum, QRectF(0, 0, 10 * cm, 5 * cm));
        QCOMPARE(r.marginBoxes[0].bounds, QRectF(QPointF(cm, 0.5 * cm), QPointF(8 * cm, 4 * cm)));
    }

    void distances() {
        const double maxdim = 500;
        QCOMPARE(distanceToPt(QStringLiteral("1cm"), maxdim).value(), 720.0 / 25.4);
        QCOMPARE(distanceToPt(QStringLiteral("10mm"), maxdim).value(), 720.0 / 25.4);
        QCOMPARE(distanceToPt(QStringLiteral("2pt"), maxdim).value(), 2.0);
        QCOMPARE(distanceToPt(QStringLiteral(" 1.5in "), maxdim).value(), 108.0);
        QCOMPARE(distanceToPt(QStringLiteral("1inch"), maxdim).value(), 72.0);
        QCOMPARE(distanceToPt(QStringLiteral("2\""), maxdim).value(), 144.0);
        QCOMPARE(distanceToPt(QStringLiteral("10%"), maxdim).value(), 50.0);
        QCOMPARE(distanceToPt(QStringLiteral("1/4"), maxdim).value(), 125.0);
        QCOMPARE(distanceToPt(QStringLiteral("0.1"), maxdim).value(), 50.0);
        QCOMPARE(distanceToPt(QStringLiteral("5"), maxdim).value(), 5.0); // points
        QCOMPARE(distanceToPt(QStringLiteral("-0.5cm"), maxdim).value(), -360.0 / 25.4);
        QCOMPARE(distanceToPt(QStringLiteral(".5pt"), maxdim).value(), 0.5);
        QVERIFY(!distanceToPt(QStringLiteral("Auto"), maxdim));
        QVERIFY(!distanceToPt(QStringLiteral("1 furlong"), maxdim));
        QVERIFY(!distanceToPt(QString(), maxdim));
    }

    void colors() {
        Document doc;
        // documents that do not choose a theme are old: black (Veusz
        // sets default-latest in new documents)
        QCOMPARE(DocColors(doc).get(QStringLiteral("theme3")), QColor(Qt::black));
        QVERIFY(loadCommandScript(doc, QStringLiteral("Set('colorTheme', 'default-latest')\n")).ok);
        DocColors c(doc);
        QCOMPARE(c.get(QStringLiteral("theme1")), QColor(QStringLiteral("#e41a1c")));
        QCOMPARE(c.get(QStringLiteral("theme17")), QColor(QStringLiteral("#e41a1c"))); // wraps
        QCOMPARE(c.get(QStringLiteral("foreground")), QColor(Qt::black));
        QCOMPARE(c.get(QStringLiteral("background")), QColor(Qt::white));
        QCOMPARE(c.get(QStringLiteral("transparent")).alpha(), 0);
        QCOMPARE(c.get(QStringLiteral("darkred")), QColor(0x8b, 0, 0)); // SVG names
        const QColor half = c.get(QStringLiteral("#ff000080"));
        QCOMPARE(half.red(), 255);
        QCOMPARE(half.alpha(), 128);
        QCOMPARE(c.indexName(2), QStringLiteral("#377eb8"));

        // custom colours override, and extend, the theme
        doc.replaceCustoms(CustomKind::Color,
                           {{QStringLiteral("mine"), QStringLiteral("#123456")},
                            {QStringLiteral("theme2"), QStringLiteral("#00ff00")},
                            {QStringLiteral("theme20"), QStringLiteral("#0000ff")}});
        DocColors d(doc);
        QCOMPARE(d.get(QStringLiteral("mine")), QColor(QStringLiteral("#123456")));
        QCOMPARE(d.get(QStringLiteral("theme2")), QColor(QStringLiteral("#00ff00")));
        QCOMPARE(d.get(QStringLiteral("theme20")), QColor(QStringLiteral("#0000ff")));
        QCOMPARE(d.get(QStringLiteral("theme21")), QColor(QStringLiteral("#e41a1c")));
    }

    // (Feusz, colour design §1) palettes: the colours "auto" takes
    void palettes() {
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral("Set('colorTheme', 'default-latest')\n")).ok);
        const DocColors colors(doc);
        const ColorMap viridis = colorMap(doc, QStringLiteral("viridis"), false);
        auto at = [&](double f) { return colorName(colorOfFraction(f, viridis)); };

        // the document's theme, as Veusz
        const Palette theme(doc, colors, QStringLiteral("theme"), false);
        QVERIFY(theme.discrete());
        QCOMPARE(theme.autoName(1, 5), colors.indexName(2));
        // a continuous map: spread over 0.1..0.9, one series in the middle
        const Palette v(doc, colors, QStringLiteral("viridis"), false);
        QVERIFY(!v.discrete());
        QCOMPARE(v.autoName(0, 3), at(0.1));
        QCOMPARE(v.autoName(1, 3), at(0.5));
        QCOMPARE(v.autoName(2, 3), at(0.9));
        QCOMPARE(v.autoName(0, 1), at(0.5));
        QCOMPARE(v.fractionName(2), at(1));
        QCOMPARE(Palette(doc, colors, QStringLiteral("viridis"), true).autoName(0, 3), at(0.9));
        // a stepped map: its steps in turn
        const Palette steps(doc, colors, QStringLiteral("grey-step5"), false);
        QVERIFY(steps.discrete());
        QCOMPARE(steps.steps(), 5);
        QCOMPARE(steps.autoName(5, 9), steps.autoName(0, 9));
        QVERIFY(steps.autoName(0, 9) != steps.autoName(1, 9));
        // (the colour theme is "auto"'s, not a palette)
        QVERIFY(!paletteNames(doc).contains(QStringLiteral("theme")));
        QVERIFY(!paletteNames(doc).contains(QStringLiteral("theme:default1")));
        QVERIFY(paletteNames(doc).contains(QStringLiteral("viridis")));

        // ("-<palette>": reversed)
        QCOMPARE(Palette(doc, colors, QStringLiteral("-viridis"), false).autoName(0, 2),
                 Palette(doc, colors, QStringLiteral("viridis"), true).autoName(0, 2));

        // in a graph: the theme's plotters are numbered without those on
        // other palettes; a value places a series itself (the palettes set
        // here as older files did, Color/palette: read as the parts'
        // colours "auto:<palette>")
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "Set('colorTheme', 'default-latest')\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                             "Add('axis', name='x', autoadd=False)\n"
                             "Add('axis', name='y', autoadd=False)\n"
                             "Set('y/direction', 'vertical')\n"
                             "Add('xy', name='a', xData=[0.0, 1.0], yData=[0.0, 1.0])\n"
                             "Add('xy', name='b', xData=[0.0, 1.0], yData=[1.0, 0.0])\n"
                             "Set('b/Color/palette', 'viridis')\n"
                             "Add('xy', name='c', xData=[0.0, 1.0], yData=[0.5, 0.5])\n"
                             "Add('xy', name='d', xData=[0.0, 1.0], yData=[0.2, 0.2])\n"
                             "Set('d/Color/palette', 'viridis')\n"
                             "Add('xy', name='e', xData=[0.0, 1.0], yData=[0.8, 0.8])\n"
                             "Set('e/Color/palette', 'viridis')\n"
                             "Set('e/Color/value', 5.0)\nSet('e/Color/max', 10.0)\n"))
                    .ok);
        const Widget* graph = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"));
        QVERIFY(graph);
        std::vector<std::pair<const Widget*, int>> plotters;
        for (const auto& c : graph->children())
            if (c->typeName() == QLatin1String("xy"))
                plotters.emplace_back(c.get(), 1);
        const Context ctx(doc, {});
        const AutoColors autos(ctx, plotters);
        // ("auto", as Veusz: the theme's colours over all the plotters;
        // "auto:viridis": the place among those naming viridis)
        auto named = [&](const char* name) {
            const Widget& w =
                *doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/") + QLatin1String(name));
            const QString c =
                doc.resolveSetting(&w, QStringLiteral("PlotLine/color"))->value().toString();
            Context pc(doc, {});
            pc.setAutoColor(autos.name(w), autos.place(w));
            return c == QLatin1String("auto") ? autos.name(w)
                                              : pc.autoPaletteName(elementPalette(c));
        };
        QCOMPARE(named("a"), colors.indexName(1));
        QCOMPARE(named("c"), colors.indexName(3));
        QCOMPARE(autos.name(*doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/b"))),
                 colors.indexName(2));
        QCOMPARE(named("b"), at(0.1));
        QCOMPARE(named("d"), at(0.9));
        QCOMPARE(named("e"), at(0.5));

        // drawn in those colours
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.skippedTypes, QStringList{});
        std::set<QRgb> strokes;
        for (const Item& item : r.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke)
                strokes.insert(p->stroke->color.rgba());
        for (const char* name : {"a", "b", "c", "d", "e"})
            QVERIFY2(strokes.count(colors.get(named(name)).rgba()), name);

        // saved as Feusz' own settings (comments for Veusz, which then
        // takes the theme's colours); a function has them too
        const Widget& b = *doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/b"));
        // (Veusz' master colour, hidden: the parts follow it)
        QVERIFY(widgetSaveText(b).contains(QStringLiteral("Set('color', 'auto:viridis')")));
        QVERIFY(!widgetSaveText(b).contains(QStringLiteral("Color/palette")));
        QVERIFY(widgetSaveText(b, false, Dialect::Veusz)
                    .contains(QStringLiteral("Set('color', 'auto')\n") +
                              QLatin1String(kFeuszCommentPrefix) +
                              QStringLiteral("Set('color', 'auto:viridis')")));
        QVERIFY(feuszOnlyFeatures(doc).contains(QStringLiteral("/page1/graph1/e/Color/value")));
        Document reread;
        QVERIFY(loadCommandScript(reread, documentSaveText(doc)).ok);
        QCOMPARE(reread.resolveSetting(nullptr, QStringLiteral("/page1/graph1/e/Color/value"))
                     ->value()
                     .toDouble(),
                 5.0);
        // (a reversed palette, from older files' Color/paletteInvert)
        Document idoc;
        QVERIFY(loadCommandScript(idoc, QStringLiteral("Add('page', name='page1', autoadd=False)\n"
                                                       "To('page1')\nAdd('graph', name='graph1')\n"
                                                       "To('graph1')\nAdd('xy', name='i')\n"
                                                       "Set('i/Color/palette', 'viridis')\n"
                                                       "Set('i/Color/paletteInvert', True)\n"))
                    .ok);
        for (const char* part : {"PlotLine", "MarkerFill", "ErrorBarLine"})
            QCOMPARE(idoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/i/%1/color")
                                                      .arg(QLatin1String(part)))
                         ->value()
                         .toString(),
                     QStringLiteral("auto:-viridis"));
        // (Veusz' master colour, hidden: kept, the parts following it
        // until given their own)
        Document mdoc;
        QVERIFY(loadCommandScript(mdoc, QStringLiteral("Add('page', name='page1', autoadd=False)\n"
                                                       "To('page1')\nAdd('graph', name='graph1')\n"
                                                       "To('graph1')\nAdd('xy', name='m')\n"
                                                       "Set('m/color', 'red')\n"
                                                       "Set('m/MarkerFill/color', 'blue')\n"))
                    .ok);
        auto mcolor = [&](const char* rel) {
            return mdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/m/") + QLatin1String(rel))
                ->value()
                .toString();
        };
        QCOMPARE(mcolor("PlotLine/color"), QStringLiteral("red"));
        QCOMPARE(mcolor("ErrorBarLine/color"), QStringLiteral("red"));
        QCOMPARE(mcolor("MarkerFill/color"), QStringLiteral("blue"));
        QCOMPARE(mcolor("MarkerLine/color"), QStringLiteral("foreground")); // (not following it)
        QVERIFY(mdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/m/color"))->spec().hidden);
        Document fdoc;
        const LoadResult fload = loadCommandScript(
            fdoc, QStringLiteral("Add('page', name='page1', autoadd=False)\n"
                                 "To('page1')\nAdd('graph', name='graph1')\n"
                                 "To('graph1')\nAdd('function', name='f')\n"
                                 "Set('f/Color/palette', 'theme:default1')\n"
                                 "Add('bar', name='b')\n"
                                 "Set('b/BarFill/fills', [('solid', 'auto:-theme:black', False), "
                                 "('solid', 'auto:viridis', False)])\n"
                                 "Add('xy', name='xy')\n"
                                 "Set('xy/PlotLine/color', 'auto:theme')\n"
                                 "Add('implicit', name='i')\n"
                                 "Set('i/Color/palette', 'viridis')\n"));
        QVERIFY2(fload.ok, qPrintable(fload.error));
        // (older Feusz files' colour theme palettes: "auto")
        QCOMPARE(fdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/f/color"))
                     ->value()
                     .toString(),
                 QStringLiteral("auto"));
        // (the implicit plotter's too, as the others')
        QCOMPARE(fdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/i/color"))->toUIText(),
                 QStringLiteral("auto:viridis"));
        QVERIFY(fdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/i/Color/palette"))->spec().hidden);
        QCOMPARE(fdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy/PlotLine/color"))
                     ->toUIText(),
                 QStringLiteral("auto"));
        const QString fills =
            pyRepr(fdoc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/b/BarFill/fills"))->value());
        QVERIFY2(!fills.contains(QLatin1String("theme")) && fills.contains(QLatin1String("auto:viridis")),
                 qPrintable(fills));
    }

    // (Feusz, colour design §1.3.4) palette definitions: blending, the
    // Veusz colormap made, kept in the document, files of other programs
    void paletteDefs() {
        using Space = PaletteDef::Space;
        PaletteDef def;
        def.stops = {{0, QColor(Qt::black)}, {1, QColor(Qt::white)}};
        QCOMPARE(def.colorAt(0.5).red(), 128); // (sRGB, as Veusz)
        QCOMPARE(def.colorAt(-1), QColor(Qt::black));
        // evenly spaced sRGB stops exactly; others sampled
        QCOMPARE(def.colorMap().size(), size_t(2));
        def.space = Space::OKLab;
        // (OKLab: perceptual middle grey is lighter than sRGB's 50%)
        QVERIFY(def.colorAt(0.5).red() < 128 && def.colorAt(0.5).red() > 80);
        QCOMPARE(def.colorMap().size(), size_t(64));
        // OKLCH round the hues: red to blue goes through magenta the short
        // way, through yellow and green the long way
        PaletteDef hues;
        hues.stops = {{0, QColor(Qt::red)}, {1, QColor(Qt::blue)}};
        hues.space = Space::OKLCH;
        const QColor shortWay = hues.colorAt(0.5);
        hues.space = Space::OKLCHLong;
        const QColor longWay = hues.colorAt(0.5);
        QVERIFY(shortWay.green() < shortWay.red() && shortWay.green() < shortWay.blue());
        QVERIFY(longWay.green() > longWay.blue());
        hues.space = Space::HSV;
        QCOMPARE(hues.colorAt(0.5).hsvHue(), 300);
        // inverted
        QCOMPARE(def.inverted().colorAt(0), QColor(Qt::white));
        // steps
        PaletteDef steps;
        steps.discrete = true;
        steps.stops = {{0, QColor(Qt::red)}, {1, QColor(Qt::green)}};
        QCOMPARE(steps.colorMap().front(), (std::array<int, 4>{-1, 0, 0, 0}));
        QCOMPARE(PaletteDef::fromColorMap(steps.colorMap()), steps);

        // as a dict and as JSON
        def.start = 0.2;
        def.end = 0.7;
        def.stops[1].color = QColor(255, 0, 0, 128);
        QCOMPARE(PaletteDef::fromVariant(def.toVariant()), def);
        QVERIFY(!PaletteDef::fromVariant(QVariantMap{{QStringLiteral("stops"), 1}}));
        const auto json = PaletteDef::fromJson(def.toJson(QStringLiteral("mine")));
        QVERIFY(json);
        QCOMPARE(json->first, QStringLiteral("mine"));
        QCOMPARE(json->second, def);

        // in a document: the colormap for Veusz, the palette for Feusz
        Document doc;
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("colormap"), QStringLiteral("mine"), def.colorMapValue());
        ci.AddCustom(QStringLiteral("palette"), QStringLiteral("mine"), def.toVariant());
        QCOMPARE(documentPaletteDef(doc, QStringLiteral("mine")), def);
        QVERIFY(!documentPaletteDef(doc, QStringLiteral("viridis")));
        QCOMPARE(colorMap(doc, QStringLiteral("mine"), false), def.colorMap());
        // its range spreads automatic colours
        const DocColors colors(doc);
        const Palette mine(doc, colors, QStringLiteral("mine"), false);
        QCOMPARE(mine.autoName(0, 2), colorName(colorOfFraction(0.2, def.colorMap())));
        QCOMPARE(mine.autoName(1, 2), colorName(colorOfFraction(0.7, def.colorMap())));
        // saved: commented out for Veusz, read back by Feusz
        const QString veusz = customsSaveText(doc, Dialect::Veusz);
        QVERIFY(veusz.contains(QStringLiteral("AddCustom('colormap', 'mine', ((0, 0, 0, 255), ")));
        QVERIFY(veusz.contains(QLatin1String(kFeuszCommentPrefix) +
                               QStringLiteral("AddCustom('palette', 'mine', {")));
        QVERIFY(customsSaveText(doc).contains(QStringLiteral("\nAddCustom('palette', 'mine', {")));
        Document back;
        QVERIFY(loadCommandScript(back, veusz).ok);
        QCOMPARE(documentPaletteDef(back, QStringLiteral("mine")), def);
        // a colormap changed elsewhere: the palette no longer counts
        ci.AddCustom(QStringLiteral("colormap"), QStringLiteral("mine"),
                     steps.colorMapValue(), QStringLiteral("replace"));
        QCOMPARE(documentPaletteDef(doc, QStringLiteral("mine")), steps);
        QVERIFY_THROWS_EXCEPTION(Error, ci.AddCustom(QStringLiteral("palette"),
                                                     QStringLiteral("x"), QStringLiteral("no")));
        ci.RemoveCustom(QStringLiteral("mine")); // (the colormap first)
        ci.RemoveCustom(QStringLiteral("mine"));
        QVERIFY(doc.customs(CustomKind::Palette).empty());

        // GIMP and ParaView files
        QTemporaryDir tmp;
        const QString gpl = tmp.filePath(QStringLiteral("p.gpl"));
        {
            QFile f(gpl);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("GIMP Palette\nName: Warm\nColumns: 0\n#\n255   0   0\tRed\n"
                    "255 128   0 Orange\n");
        }
        ImportedPalettes got = importPalettes(gpl);
        QCOMPARE(got.error, QString());
        QCOMPARE(got.palettes.size(), size_t(1));
        QCOMPARE(got.palettes[0].first, QStringLiteral("Warm"));
        QVERIFY(got.palettes[0].second.discrete);
        QCOMPARE(got.palettes[0].second.stops[1].color, QColor(255, 128, 0));
        const QString pv = tmp.filePath(QStringLiteral("pv.json"));
        {
            QFile f(pv);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"([{"Name": "Cool", "ColorSpace": "Lab",
                        "RGBPoints": [-1, 0, 0, 1, 0, 1, 1, 1, 1, 1, 0, 0]}])");
        }
        got = importPalettes(pv);
        QCOMPARE(got.error, QString());
        QCOMPARE(got.palettes[0].first, QStringLiteral("Cool"));
        QCOMPARE(got.palettes[0].second.space, Space::OKLab);
        QCOMPARE(got.palettes[0].second.stops[1].place, 0.5);
        QCOMPARE(got.palettes[0].second.stops[2].color, QColor(Qt::red));
        {
            // from high to low, and points not in order
            QFile f(pv);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"([{"Name": "Down", "RGBPoints": [3, 1, 0, 0, 2, 0, 1, 0, 1, 0, 0, 1]},
                        {"Name": "Same", "RGBPoints": [1, 1, 0, 0, 1, 0, 0, 1]}])");
        }
        got = importPalettes(pv);
        QCOMPARE(got.error, QString());
        const PaletteDef& down = got.palettes.at(0).second;
        QCOMPARE(down.colorAt(0), QColor(Qt::blue));
        QCOMPARE(down.colorAt(0.5), QColor(Qt::green));
        QCOMPARE(down.colorAt(1), QColor(Qt::red));
        QCOMPARE(got.palettes.at(1).second.colorAt(0), QColor(Qt::red));
        QCOMPARE(got.palettes.at(1).second.colorAt(1), QColor(Qt::blue));

        // turned round with its range
        PaletteDef part = down;
        part.start = 0.1;
        part.end = 0.6;
        const PaletteDef turned = part.inverted();
        QVERIFY(std::abs(turned.start - 0.4) < 1e-12 && std::abs(turned.end - 0.9) < 1e-12);
        const PaletteDef twice = turned.inverted();
        QVERIFY(std::abs(twice.start - 0.1) < 1e-12 && std::abs(twice.end - 0.6) < 1e-12);

        const QString bad = tmp.filePath(QStringLiteral("bad.json"));
        const QString samples = tmp.filePath(QStringLiteral("sampled.json"));
        auto readSamples = [&](const QByteArray& table) {
            QFile f(samples);
            if (f.open(QIODevice::WriteOnly))
                f.write(table);
            f.close();
            return importPalettes(samples);
        };
        got = readSamples("[[0,0,1,0.5],[1,0,0,1],[1,1,1,0]]");
        QVERIFY2(got.error.isEmpty(), qPrintable(got.error));
        QCOMPARE(got.palettes.at(0).first, QStringLiteral("sampled"));
        const auto& stops = got.palettes.at(0).second.stops;
        QCOMPARE(stops.size(), size_t(3));
        QCOMPARE(stops[0].color.alpha(), 128);
        QCOMPARE(stops[1].place, 0.5);
        QCOMPARE(stops[2].color.alpha(), 0);
        QCOMPARE(readSamples("[[0,0,1],[1,0,0]]").palettes.at(0).second.stops[0].color,
                 QColor(Qt::blue));
        for (const auto& invalid : {"[]", "[[0,0,1],[1,0]]", "[[2,0,0]]", "[[null,1,1]]"})
            QVERIFY(!readSamples(invalid).error.isEmpty());
        {
            QFile f(bad);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("[1, 2]");
        }
        QVERIFY(!importPalettes(bad).error.isEmpty());

        // previews as others see them
        QCOMPARE(simulateVision(Qt::red, QString()), QColor(Qt::red));
        const QColor grey = simulateVision(Qt::red, QStringLiteral("greyscale"));
        QVERIFY(grey.red() == grey.green() && grey.green() == grey.blue());
        const QColor protan = simulateVision(Qt::red, QStringLiteral("protanopia"));
        QVERIFY(protan.red() < 200);
    }

    void dashes() {
        QVERIFY(dashPattern(QStringLiteral("solid")).empty());
        QCOMPARE(dashPattern(QStringLiteral("dash3")), (std::vector<double>{8, 8}));
        QCOMPARE(dashPattern(QStringLiteral("dashdot1")), (std::vector<double>{0.1, 4, 4, 4}));
        QVERIFY(dashPattern(QStringLiteral("nonsense")).empty());
    }

    void displayList() {
        DisplayList list(QSizeF(10, 10));
        QPainterPath p;
        p.addRect(0, 0, 5, 5);
        list.fillPath(p, Qt::transparent);                // invisible: left out
        list.strokePath(p, Stroke{QColor(Qt::black), 0}); // no width: left out
        list.fillPath(QPainterPath(), Qt::red);
        QVERIFY(list.isEmpty());
        list.endClip(); // nothing open: ignored
        QVERIFY(list.isEmpty());
        list.beginClip(p);
        QCOMPARE(list.openClips(), 1);
        list.fillPath(p, Qt::red);
        list.endClip();
        QCOMPARE(list.openClips(), 0);
        QCOMPARE(list.items().size(), size_t(3));
    }

    // plan §7.2 (Veusz emf_export.py): EMF records each sized, counted in
    // the header, ending with EMR_EOF; on Windows, GDI's playback of the
    // file draws what the display list does
    void emfWriter() {
        DisplayList list(QSizeF(200, 100));
        QPainterPath page;
        page.addRect(0, 0, 200, 100);
        list.fillPath(page, Qt::white);
        QPainterPath box;
        box.addRect(10, 10, 60, 40);
        list.fillPath(box, Qt::red);
        Stroke thick;
        thick.color = Qt::blue;
        thick.width = 6;
        thick.dashes = {12, 6};
        thick.cap = Cap::Flat;
        QPainterPath line;
        line.moveTo(10, 80);
        line.lineTo(190, 80);
        list.strokePath(line, thick);
        // a clip: only its left part of the green box shows
        QPainterPath clip;
        clip.addRect(100, 0, 40, 100);
        list.beginClip(clip);
        QPainterPath green;
        green.addEllipse(QRectF(100, 10, 80, 40));
        list.fillPath(green, Qt::green);
        list.endClip();
        TextItem text;
        text.text = QStringLiteral("Feusz");
        text.family = QStringLiteral("Arial");
        text.size = 20;
        text.origin = QPointF(150, 70);
        list.drawText(text);
        QImage pixels(2, 1, QImage::Format_ARGB32);
        pixels.setPixel(0, 0, qRgba(255, 255, 0, 255));
        pixels.setPixel(1, 0, qRgba(0, 0, 0, 0));
        list.drawImage(pixels, QRectF(10, 55, 40, 10), false);

        const QByteArray emf = writeEmf(list, EmfOptions{QStringLiteral("test")});
        const auto u32 = [&](qsizetype at) {
            return quint32(quint8(emf[at])) | quint32(quint8(emf[at + 1])) << 8 |
                   quint32(quint8(emf[at + 2])) << 16 | quint32(quint8(emf[at + 3])) << 24;
        };
        QCOMPARE(u32(0), 1u); // EMR_HEADER
        QCOMPARE(emf.mid(40, 4), QByteArray(" EMF"));
        QCOMPARE(u32(48), quint32(emf.size()));
        quint32 records = 0;
        qsizetype at = 0;
        std::set<quint32> types;
        for (; at < emf.size(); ++records) {
            const quint32 size = u32(at + 4);
            QVERIFY(size >= 8 && size % 4 == 0);
            types.insert(u32(at));
            at += size;
        }
        QCOMPARE(at, emf.size());
        QCOMPARE(records, u32(52));
        QCOMPARE(u32(emf.size() - 20), 14u); // EMR_EOF
        // a dashed pen, a clip path, a bitmap with transparency
        for (quint32 t : {95u, 67u, 114u})
            QVERIFY2(types.count(t), qPrintable(QString::number(t)));
        QTemporaryDir tmp;
        QVERIFY(exportList(list, tmp.filePath(QStringLiteral("x.emf"))).isEmpty());
        QVERIFY(exportFormats().contains(QStringLiteral("emf")));

#ifdef Q_OS_WIN
        // played by GDI at 2 px per pt
        HENHMETAFILE h =
            SetEnhMetaFileBits(UINT(emf.size()), reinterpret_cast<const BYTE*>(emf.constData()));
        QVERIFY(h);
        ENHMETAHEADER header{};
        GetEnhMetaFileHeader(h, sizeof(header), &header);
        QCOMPARE(int(header.rclFrame.right), 7055); // (200 pt in 1/100 mm, less 1)
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 400;
        bmi.bmiHeader.biHeight = -200;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP dib = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(dc, dib);
        RECT r{0, 0, 400, 200};
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        QVERIFY(PlayEnhMetaFile(dc, h, &r));
        GdiFlush();
        const QImage played =
            QImage(static_cast<const uchar*>(bits), 400, 200, QImage::Format_RGB32).copy();
        SelectObject(dc, old);
        DeleteObject(dib);
        DeleteDC(dc);
        DeleteEnhMetaFile(h);
        const auto at2 = [&](double x, double y) {
            return QColor(played.pixel(int(x * 2), int(y * 2))).name();
        };
        QCOMPARE(at2(5, 5), QStringLiteral("#ffffff"));
        QCOMPARE(at2(40, 30), QStringLiteral("#ff0000"));
        QCOMPARE(at2(13, 80), QStringLiteral("#0000ff"));  // a dash
        QCOMPARE(at2(25, 80), QStringLiteral("#ffffff"));  // a gap
        QCOMPARE(at2(130, 30), QStringLiteral("#00ff00")); // in the clip
        QCOMPARE(at2(160, 30), QStringLiteral("#ffffff")); // clipped
        QCOMPARE(at2(20, 60), QStringLiteral("#ffff00"));  // the image
        QCOMPARE(at2(40, 60), QStringLiteral("#ffffff"));  // its transparent pixel
        int dark = 0;                                      // the text
        for (int y = 100; y < 140; ++y)
            for (int x = 300; x < 400; ++x)
                dark += qGray(played.pixel(x, y)) < 100;
        QVERIFY(dark > 200);
#endif
    }

    // plan §7.4: a PNG export may hold the document, read back on opening;
    // damage and changes are found, and compressed or newer forms refused
    void pngEmbedding() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.Set(QStringLiteral("graph1/x/label"), QStringLiteral("Zeit τ"));
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("plot.png"));
        ExportOptions options;
        options.dpi = 30;
        options.document = documentSaveText(doc, tmp.path());
        QVERIFY(exportList(renderTest(doc, *pages(doc)[0]).list, file, options).isEmpty());
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray png = f.readAll();
        f.close();
        // still an image
        QImage image;
        QVERIFY(image.loadFromData(png, "PNG"));
        QVERIFY(image.width() > 10);
        PngDocument d = documentFromPng(png);
        QVERIFY(d.found && d.error.isEmpty());
        QCOMPARE(d.text, options.document);
        // opened as the document
        Document back;
        const LoadResult r = loadDocumentFile(back, file);
        QVERIFY2(r.ok, qPrintable(r.error));
        CommandInterface bi(back);
        QCOMPARE(bi.Get(QStringLiteral("/page1/graph1/x/label")).toString(),
                 QStringLiteral("Zeit τ"));
        // embedded again: replaced, not added
        const QByteArray again = embedDocumentInPng(png, QStringLiteral("To('/')\n"));
        QCOMPARE(again.count("feusz.document"), qsizetype(1));
        QCOMPARE(documentFromPng(again).text, QStringLiteral("To('/')\n"));
        // a byte changed: its chunk's checksum
        const qsizetype at = png.indexOf("feusz.document");
        QByteArray damaged = png;
        damaged[png.indexOf("graph1", at)] = 'G';
        d = documentFromPng(damaged);
        QVERIFY(d.found && d.text.isEmpty() && d.error.contains(QLatin1String("checksum")));
        QVERIFY(embedDocumentInPng("not a PNG", QString()).isEmpty());
        // ... with the checksum made again: the hash
        const auto rechunk = [](QByteArray bytes, const QByteArray& from, const QByteArray& to) {
            // the chunk's text changed and its CRC made again, as a tool would
            const qsizetype key = bytes.indexOf("feusz.document");
            const qsizetype start = key - 8;
            const quint32 length =
                quint32(quint8(bytes[start])) << 24 | quint32(quint8(bytes[start + 1])) << 16 |
                quint32(quint8(bytes[start + 2])) << 8 | quint32(quint8(bytes[start + 3]));
            QByteArray body = bytes.mid(start + 8, length);
            body.replace(from, to);
            const QByteArray typed = QByteArray("iTXt") + body;
            quint32 c = 0xffffffffu;
            for (char b : typed) {
                c ^= quint8(b);
                for (int k = 0; k < 8; ++k)
                    c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            }
            c ^= 0xffffffffu;
            QByteArray chunk;
            for (quint32 v : {quint32(body.size())})
                chunk.append(char(v >> 24))
                    .append(char(v >> 16))
                    .append(char(v >> 8))
                    .append(char(v));
            chunk += typed;
            chunk.append(char(c >> 24)).append(char(c >> 16)).append(char(c >> 8)).append(char(c));
            return bytes.left(start) + chunk + bytes.mid(start + 12 + length);
        };
        d = documentFromPng(rechunk(png, "graph1", "graph2"));
        QVERIFY2(d.error.contains(QLatin1String("hash")), qPrintable(d.error));
        d = documentFromPng(rechunk(png, "\"version\": 1", "\"version\": 2"));
        QVERIFY2(d.error.contains(QLatin1String("newer")), qPrintable(d.error));
        // compressed (flag 1): refused, not inflated
        d = documentFromPng(rechunk(png, QByteArray("feusz.document\0\0", 16),
                                    QByteArray("feusz.document\0\1", 16)));
        QVERIFY2(d.error.contains(QLatin1String("compressed")), qPrintable(d.error));
        // a plain PNG: none
        const QString plain = tmp.filePath(QStringLiteral("plain.png"));
        QVERIFY(exportList(renderTest(doc, *pages(doc)[0]).list, plain, ExportOptions{}).isEmpty());
        Document none;
        const LoadResult r2 = loadDocumentFile(none, plain);
        QVERIFY(!r2.ok && r2.error.contains(QLatin1String("no Feusz document")));
    }

    void svgNumbers() {
        QCOMPARE(svgNumber(1.0), QStringLiteral("1"));
        QCOMPARE(svgNumber(-0.00001), QStringLiteral("0"));
        QCOMPARE(svgNumber(2.5), QStringLiteral("2.5"));
        QCOMPARE(svgNumber(1.0 / 3), QStringLiteral("0.3333"));
        QCOMPARE(svgNumber(100), QStringLiteral("100"));
        QPainterPath p;
        p.addRect(1, 2, 3, 4);
        QCOMPARE(svgPathData(p), QStringLiteral("M 1 2 L 4 2 L 4 6 L 1 6 L 1 2 Z"));
        // (review 9eb892f #6: formatted without regular expressions)
        QCOMPARE(svgNumber(-2.5), QStringLiteral("-2.5"));
        QCOMPARE(svgNumber(1e6), QStringLiteral("1000000"));
        QCOMPARE(svgNumber(0.10004), QStringLiteral("0.1"));
        QCOMPARE(svgNumber(-0.25), QStringLiteral("-0.25"));
        QPainterPath two;
        two.moveTo(0, 0);
        two.cubicTo(1, 0, 1, 1, 0.5, 1.25);
        two.closeSubpath();
        two.moveTo(10, 10);
        two.lineTo(11, 10);
        QCOMPARE(svgPathData(two),
                 QStringLiteral("M 0 0 C 1 0 1 1 0.5 1.25 L 0 0 Z M 10 10 L 11 10"));
    }

    void svgStructure() {
        const QByteArray svg = writeSvg(sampleList(), SvgOptions{QStringLiteral("Sample")});
        QXmlStreamReader r(svg);
        QVERIFY(r.readNextStartElement());
        QCOMPARE(r.name(), QStringLiteral("svg"));
        QCOMPARE(r.attributes().value(QStringLiteral("width")), QStringLiteral("200pt"));
        QCOMPARE(r.attributes().value(QStringLiteral("viewBox")), QStringLiteral("0 0 200 100"));
        QCOMPARE(countElements(svg, QStringLiteral("path")), 5); // 4 items + clip
        QCOMPARE(countElements(svg, QStringLiteral("clipPath")), 1);
        QCOMPARE(countElements(svg, QStringLiteral("title")), 1);
        QVERIFY(svg.contains("fill-opacity=\"0.502\""));
        QVERIFY(svg.contains("stroke-dasharray=\"8 4\""));
        QVERIFY(svg.contains("stroke-linejoin=\"miter\""));
        QVERIFY(svg.contains("clip-path=\"url(#clip1)\""));
    }

    // Veusz printPages() and printDialog()'s page order
    void printing() {
        QCOMPARE(printOrder(1, 3, false, 1), (std::vector<int>{0, 1, 2}));
        QCOMPARE(printOrder(2, 3, true, 2), (std::vector<int>{2, 1, 2, 1}));
        QVERIFY(printOrder(3, 2, false, 1).empty());

        const DisplayList list = sampleList();
        QByteArray data;
        {
            QBuffer buffer(&data);
            buffer.open(QIODevice::WriteOnly);
            QPdfWriter pdf(&buffer);
            QCOMPARE(paintPages({&list, &list, &list}, pdf), QString());
        }
        // three sheets in the PDF
        static const QRegularExpression sheet(QStringLiteral("/Type\\s*/Page[^s]"));
        QCOMPARE(QString::fromLatin1(data).count(sheet), 3);
    }

    void emfCompositesTranslucentPaths() {
        DisplayList page(QSizeF(72, 72));
        QPainterPath box;
        box.addRect(0, 0, 72, 72);
        page.fillPath(box, Qt::white);
        page.fillPath(box, QColor(255, 0, 0, 128));
        const auto bytes = writeEmf(page);
        // A white background under 50% red becomes opaque pink in the
        // 300 dpi DIB (BGRA), never a solid red GDI brush.
        QVERIFY(bytes.contains(QByteArray::fromHex("7f7fffff").repeated(300)));
    }

    void bitmapLimits() {
        const auto list = sampleList();
        QVERIFY(renderImage(list, std::numeric_limits<double>::infinity()).isNull());
        QVERIFY(renderImage(list, -1).isNull());
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("large.png"));
        ExportOptions options;
        options.dpi = 10000;
        QVERIFY(exportList(list, path, options).contains(QStringLiteral("512 MiB")));
        QVERIFY(!QFileInfo::exists(path));
    }

    void replayPixels() {
        const QImage img = renderImage(sampleList(), 72);
        QCOMPARE(img.size(), QSize(200, 100));
        QCOMPARE(img.pixelColor(5, 5), QColor(Qt::white));
        // half-transparent red over white
        const QColor inside = img.pixelColor(60, 50);
        QCOMPARE(inside.red(), 255);
        QVERIFY(std::abs(inside.green() - 127) <= 2);
        QCOMPARE(img.pixelColor(20, 50), QColor(0, 0, 255));  // the border
        QCOMPARE(img.pixelColor(150, 50), QColor(0, 160, 0)); // inside the clip
        QCOMPARE(img.pixelColor(115, 10), QColor(Qt::white)); // outside it
        // twice the resolution, twice the pixels
        QCOMPARE(renderImage(sampleList(), 144).size(), QSize(400, 200));
    }

#ifdef FEUSZ_HAVE_QTSVG
    // plan §10.3: the SVG drawn by an independent renderer looks like the
    // QPainter replay (Qt SVG stands in until resvg runs in CI; it
    // ignores clipPath, so no clips here)
    void svgMatchesReplay() {
        const DisplayList list = sampleList(false);
        const QImage replayed = renderImage(list, 144);
        QSvgRenderer svg(writeSvg(list));
        QVERIFY(svg.isValid());
        QImage drawn(replayed.size(), QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::transparent);
        QPainter p(&drawn);
        p.setRenderHint(QPainter::Antialiasing);
        svg.render(&p);
        p.end();
        const double diff = meanDiff(replayed, drawn);
        if (qEnvironmentVariableIsSet("FEUSZ_DUMP")) {
            replayed.save(QStringLiteral("replayed.png"));
            drawn.save(QStringLiteral("svg.png"));
        }
        QVERIFY2(diff < 1.0, qPrintable(QString::number(diff)));
    }
#endif

    void exportFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const DisplayList list = sampleList();
        for (const char* ext : {"png", "jpg", "pdf", "svg"}) {
            const QString f = dir.filePath(QStringLiteral("out.") + QLatin1String(ext));
            QCOMPARE(exportList(list, f), QString());
            QFile file(f);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray head = file.read(8);
            if (qstrcmp(ext, "pdf") == 0)
                QVERIFY(head.startsWith("%PDF"));
            else if (qstrcmp(ext, "png") == 0)
                QVERIFY(head.startsWith("\x89PNG"));
            else if (qstrcmp(ext, "svg") == 0)
                QVERIFY(head.startsWith("<?xml"));
        }
        QVERIFY(!exportList(list, dir.filePath(QStringLiteral("out.xyz"))).isEmpty());
        const QImage png(dir.filePath(QStringLiteral("out.png")));
        QCOMPARE(png.size(), QSize(278, 139)); // 100 dpi

        // Veusz export_background: PNG files transparent where nothing is
        // drawn (by default) or opaque; other formats always opaque
        const DisplayList empty(QSizeF(72, 72));
        ExportOptions o;
        o.dpi = 72;
        auto pixel = [&](const char* ext, const ExportOptions& opts) {
            const QString f = dir.filePath(QStringLiteral("bg.") + QLatin1String(ext));
            if (const QString e = exportList(empty, f, opts); !e.isEmpty())
                qWarning() << e;
            return QImage(f).pixelColor(10, 10);
        };
        QCOMPARE(pixel("png", o).alpha(), 0);
        QCOMPARE(pixel("bmp", o), QColor(Qt::white));
        for (const char* ext : {"tif", "tiff", "webp", "avif"})
            QCOMPARE(exportFormats().contains(QLatin1String(ext)),
                     QImageWriter::supportedImageFormats().contains(ext));
        o.background = QColor(255, 0, 0, 128);
        QCOMPARE(pixel("png", o), QColor(Qt::red));
        QCOMPARE(pixel("bmp", o), QColor(Qt::red));
        // without antialiasing only the colours drawn
        o = ExportOptions();
        o.antialias = false;
        const QString aliased = dir.filePath(QStringLiteral("aliased.png"));
        QCOMPARE(exportList(list, aliased, o), QString());
        QVERIFY(QImage(aliased) != png);

        // several pages in one PDF file, each its own size; not in others
        const DisplayList wide(QSizeF(300, 150));
        const QString pdf = dir.filePath(QStringLiteral("pages.pdf"));
        QCOMPARE(exportLists({&list, &wide, &empty}, pdf), QString());
        QFile pdfFile(pdf);
        QVERIFY(pdfFile.open(QIODevice::ReadOnly));
        const QByteArray pdfData = pdfFile.readAll();
        QVERIFY(pdfData.contains("/Count 3"));
        QStringList boxes;
        auto it = QRegularExpression(QStringLiteral("/MediaBox \\[([^\\]]*)\\]"))
                      .globalMatch(QString::fromLatin1(pdfData));
        while (it.hasNext())
            boxes << it.next().captured(1).simplified();
        QCOMPARE(boxes.size(), 3);
        QVERIFY2(boxes.contains(QStringLiteral("0 0 300.000000 150.000000")),
                 qPrintable(boxes.join(u'|')));
        QVERIFY2(boxes.contains(QStringLiteral("0 0 72.000000 72.000000")),
                 qPrintable(boxes.join(u'|')));
        QVERIFY(!exportLists({&list, &wide}, dir.filePath(QStringLiteral("two.svg"))).isEmpty());
        QVERIFY(!exportLists({}, pdf).isEmpty());
    }

    // TIFF and WebP (the Qt Image Formats module)
    void tiffAndWebpFiles() {
        const bool available = exportFormats().contains(QStringLiteral("tiff")) &&
                               exportFormats().contains(QStringLiteral("webp"));
        if (!available && qEnvironmentVariableIsSet("FEUSZ_REQUIRE_IMAGE_FORMATS"))
            QFAIL("Qt Image Formats (TIFF, WebP) is not installed");
        if (!available)
            QSKIP("Qt Image Formats is not installed");
        QTemporaryDir dir;
        const DisplayList list = sampleList();
        const auto written = [&](const char* name, const DisplayList& l, const ExportOptions& o) {
            const QString f = dir.filePath(QLatin1String(name));
            const QString error = exportList(l, f, o);
            if (!error.isEmpty())
                qWarning() << error;
            return QImage(f).convertToFormat(QImage::Format_ARGB32);
        };
        // the pixels of the PNG file, transparent or not
        for (const QColor& background : {QColor(255, 255, 255, 0), QColor(Qt::yellow)}) {
            ExportOptions o;
            o.background = background;
            o.quality = 100; // (WebP: lossless)
            const QImage png = written("a.png", list, o);
            QCOMPARE(png.size(), QSize(278, 139));
            for (const char* name : {"a.tif", "a.tiff", "a.webp"})
                QVERIFY2(written(name, list, o) == png, name);
        }
        ExportOptions o;
        const DisplayList empty(QSizeF(72, 72));
        for (const char* name : {"b.tiff", "b.webp"}) {
            o.background = QColor(255, 255, 255, 0);
            QCOMPARE(written(name, empty, o).pixelColor(10, 10).alpha(), 0);
            o.background = QColor(0, 0, 255, 128);
            QCOMPARE(written(name, empty, o).pixelColor(10, 10).alpha(), 255);
        }
        // the resolution is kept in TIFF files (WebP has none)
        o.dpi = 300;
        QCOMPARE(written("c.tiff", empty, o).dotsPerMeterX(), 11811);
        // lower quality, smaller files
        const auto size = [&](int quality) {
            o.quality = quality;
            written("d.webp", list, o);
            return QFileInfo(dir.filePath(QStringLiteral("d.webp"))).size();
        };
        const qint64 poor = size(10);
        QVERIFY(poor > 0 && poor < size(95));
        // the largest WebP image, and one too large
        o = ExportOptions();
        o.dpi = 72;
        QCOMPARE(written("e.webp", DisplayList(QSizeF(16383, 2)), o).width(), 16383);
        const QString large = dir.filePath(QStringLiteral("f.webp"));
        const QString error = exportList(DisplayList(QSizeF(2, 16384)), large, o);
        QVERIFY2(error.contains(QStringLiteral("2 x 16384")), qPrintable(error));
        QVERIFY(!QFile::exists(large));
    }

    void pngEncoding() {
        class FailedBuffer final : public QBuffer {
            qint64 writeData(const char*, qint64) override { return -1; }
        } failed;
        QImage image(2, 2, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(!writePng(image, failed));
        QBuffer buffer;
        QVERIFY(writePng(image, buffer));
        QCOMPARE(QImage::fromData(buffer.data(), "PNG").pixelColor(0, 0), QColor(Qt::red));
    }

    // Veusz ExportDialog: file names for each page, and lists of pages
    void exportNamesAndPages() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.Add(QStringLiteral("page"));
        const auto all = feusz::render::pages(doc);
        const QString name = QStringLiteral("p%PAGE00%.png");
        const auto plan = planExport(name, {1, 0}, all, ExportNaming::PerPage,
                                     {QStringLiteral("svg")});
        QVERIFY(plan.error.isEmpty());
        QCOMPARE(plan.targets.size(), size_t(2));
        QCOMPARE(plan.targets.front().files,
                 QStringList({QStringLiteral("p02.png"), QStringLiteral("p02.svg")}));
        QCOMPARE(plan.targets.back().pages.front(), 0);
        const auto clash = planExport(name, {0}, all, ExportNaming::PerPage,
                                      {QStringLiteral("png")});
        QVERIFY(!clash.error.isEmpty());
        QVERIFY(clash.targets.empty());
        const auto combined = planExport(QStringLiteral("p%PAGE%.pdf"), {0, 1}, all,
                                         ExportNaming::Combined, {}, QStringLiteral("all"));
        QVERIFY(combined.error.isEmpty());
        QCOMPARE(combined.targets.front().files.front(), QStringLiteral("pall.pdf"));
        QCOMPARE(combined.targets.front().pages.size(), size_t(2));
        QVERIFY(!planExport(name, {0, -1}, all, ExportNaming::PerPage).error.isEmpty());

        const QString t = QStringLiteral("a_%PAGE00%_%PAGE%_%PAGE000%_%PAGENAME%.png");
        QCOMPARE(exportFileName(t, 3, QStringLiteral("pg")), QStringLiteral("a_03_3_003_pg.png"));
        QCOMPARE(exportFileName(t, 12, QStringLiteral("x")), QStringLiteral("a_12_12_012_x.png"));
        QCOMPARE(exportFileName(t, 0, QString()), QStringLiteral("a_none_none_none_none.png"));
        // a page's name cannot lead elsewhere
        const auto named = [](const char* templ, const char* page) {
            return exportFileName(QString::fromLatin1(templ), 1, QString::fromLatin1(page));
        };
        QCOMPARE(named("sub/%PAGENAME%.png", "..\\escaped"), QStringLiteral("sub/.._escaped.png"));
        QCOMPARE(named("sub/%PAGENAME%.png", "../a/b"), QStringLiteral("sub/.._a_b.png"));
        QCOMPARE(named("sub/%PAGENAME%.png", "C:\\a?*\"<>|\n"), QStringLiteral("sub/C__a_______.png"));
        QCOMPARE(named("/x/%PAGENAME%/p.png", ".."), QStringLiteral("/x/._/p.png"));
        QCOMPARE(named("/x/%PAGENAME%/p.png", "."), QStringLiteral("/x/_/p.png"));
        QCOMPARE(named("/x/%PAGENAME%/p.png", ".. "), QStringLiteral("/x/.._/p.png"));
        QCOMPARE(named("%PAGENAME%.png", "nul"), QStringLiteral("_nul.png"));
        QCOMPARE(named("a/%PAGENAME%.png", "COM1.x"), QStringLiteral("a/_COM1.x.png"));
        QCOMPARE(named("a/f_%PAGENAME%.png", "con"), QStringLiteral("a/f_con.png"));
        QCOMPARE(named("a/%PAGENAME%.png", "console v1.2 (x)"),
                 QStringLiteral("a/console v1.2 (x).png"));
        QCOMPARE(named("a/%PAGENAME%.png", "%PAGE%"), QStringLiteral("a/%PAGE%.png"));
        // (the rest of the template is the user's own)
        QCOMPARE(named("../b/%PAGENAME%/%PAGENAME%_%PAGE%.png", "p"),
                 QStringLiteral("../b/p/p_1.png"));
        QVERIFY(hasPagePlaceholder(t));
        QVERIFY(!hasPagePlaceholder(QStringLiteral("a.png")));

        QString error;
        const std::vector<int> visible{0, 1, 2, 3};
        QCOMPARE(*parsePageList(QStringLiteral("1-2147483647"), 5, visible, error), visible);
        QCOMPARE(*parsePageList(QStringLiteral("1-2, 4"), 5, visible, error),
                 (std::vector<int>{0, 1, 3}));
        // (pages hidden or not there are left out, as in Veusz)
        QCOMPARE(*parsePageList(QStringLiteral("4,5, 9"), 5, visible, error),
                 (std::vector<int>{3}));
        QVERIFY(parsePageList(QStringLiteral("2-1"), 5, visible, error)->empty());
        QVERIFY(!parsePageList(QStringLiteral("1,x"), 5, visible, error));
        QCOMPARE(error, QStringLiteral("Error: invalid list of pages"));
    }

    // pages and graph frames as Veusz draws them
    void pageAndGraph() {
        Document doc;
        const LoadResult r =
            loadCommandScript(doc, QStringLiteral("Set('colorTheme', 'default-latest')\n"
                                                  "Set('width', '10cm')\n"
                                                  "Set('height', '5cm')\n"
                                                  "Add('page', name='page1', autoadd=False)\n"
                                                  "To('page1')\n"
                                                  "Set('Background/hide', False)\n"
                                                  "Set('Background/color', 'theme2')\n"
                                                  "Add('graph', name='graph1', autoadd=False)\n"
                                                  "To('graph1')\n"
                                                  "Set('leftMargin', '1cm')\n"
                                                  "Set('rightMargin', '1cm')\n"
                                                  "Set('topMargin', '0.5cm')\n"
                                                  "Set('bottomMargin', '0.5cm')\n"
                                                  "Set('Background/color', '#ffff00')\n"
                                                  "Set('Border/width', '2pt')\n"
                                                  "Add('axis', name='x', autoadd=False)\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        const auto ps = pages(doc);
        QCOMPARE(ps.size(), size_t(1));
        const double cm = 720.0 / 25.4;
        QCOMPARE(pageSize(doc, *ps[0]), QSizeF(10 * cm, 5 * cm));
        const RenderResult page = renderTest(doc, *ps[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const auto& items = page.list.items();
        QVERIFY(items.size() > 2); // then the axis
        const auto& bg = std::get<PathItem>(items[0]);
        QCOMPARE(bg.fill->color, QColor(QStringLiteral("#377eb8")));
        QCOMPARE(bg.path.boundingRect(), QRectF(0, 0, 10 * cm, 5 * cm));
        const auto& frame = std::get<PathItem>(items[1]);
        QCOMPARE(frame.fill->color, QColor(QStringLiteral("#ffff00")));
        QCOMPARE(frame.stroke->width, 2.0);
        QCOMPARE(frame.stroke->color, QColor(Qt::black));
        QCOMPARE(frame.path.boundingRect(), QRectF(cm, 0.5 * cm, 8 * cm, 4 * cm));

        // a fixed aspect ratio centres a narrower graph
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                        "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                        "Set('aspect', 1.0)\n"))
                    .ok);
        const RenderResult sq = renderTest(doc, *pages(doc)[0]);
        const auto& f2 = std::get<PathItem>(sq.list.items().back());
        QCOMPARE(f2.path.boundingRect(), QRectF(2.5 * cm, 0, 5 * cm, 5 * cm));
    }

    // Veusz AxisTicks
    void axisTicks() {
        AxisTicks t;
        t.minval = 0;
        t.maxval = 1;
        t.compute();
        QCOMPARE(t.tickvals.size(), size_t(6)); // 0, 0.2, ... 1
        QCOMPARE(t.tickvals[1], 0.2);
        QCOMPARE(t.minorticks.size(), size_t(21)); // every 0.05

        // extended to the next tick
        AxisTicks e;
        e.minval = 0.03;
        e.maxval = 0.97;
        e.extendmin = e.extendmax = true;
        e.compute();
        QCOMPARE(e.minval, 0.0);
        QCOMPARE(e.maxval, 1.0);

        AxisTicks l;
        l.minval = 1;
        l.maxval = 1000;
        l.logaxis = true;
        l.compute();
        QCOMPARE(l.tickvals.size(), size_t(4));
        QVERIFY(qFuzzyCompare(l.tickvals[3], 1000.0));
        QCOMPARE(l.minorticks.size(), size_t(3 * 8)); // 2..9 in each decade
    }

    // a function of x sets the range of the y axis from the plotted range
    // of x (Veusz AxisDependHelper), then is drawn in 50 steps across it
    void functions() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                        "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                        "Set('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nTo('..')\n"
                                        "Add('function', name='f', autoadd=False)\nTo('f')\n"
                                        "Set('function', 'x**2')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
#ifdef FEUSZ_WITH_PYTHON
        QCOMPARE(page.skippedTypes, QStringList{});
        const PathItem* curve = nullptr;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->path.elementCount() == 50)
                curve = p;
        QVERIFY(curve);
        const double cm = 720.0 / 25.4;
        // y from 0 at the bottom to 4 at the top
        QCOMPARE(curve->path.elementAt(0).x, 0.0);
        QCOMPARE(curve->path.elementAt(0).y, 5 * cm);
        QCOMPARE(curve->path.elementAt(49).x, 10 * cm);
        QVERIFY(std::abs(curve->path.elementAt(49).y) < 1e-9);
#else
        // (nor its range, so the y axis is not drawn either)
        QVERIFY(page.skippedTypes.contains(QStringLiteral("function (on an axis not drawn)")));
        QVERIFY(page.skippedTypes.contains(QStringLiteral("axis (range from function)")));
#endif
    }

    // grouped bars: each position shares 90% of the space between
    // positions among the datasets, each bar filling 75% of its share
    void bars() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "Set('colorTheme', 'default-latest')\n"
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "SetData('a', [1, 2, 3])\nSetData('b', [3, 2, 1])\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                        "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                        "Set('min', 0.5)\nSet('max', 3.5)\nTo('..')\n"
                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                        "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                        "Add('bar', name='bar1', autoadd=False)\nTo('bar1')\n"
                        "Set('lengths', ('a', 'b'))\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<const PathItem*> bars;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->stroke && p->path.toSubpathPolygons().size() == 3)
                bars.push_back(p);
        QCOMPARE(bars.size(), size_t(2)); // one path of 3 bars for each dataset
        const double cm = 720.0 / 25.4, w = 10 * cm, h = 5 * cm;
        // dataset a: from the left of its share of position 1 to the right
        // of its share of position 3, up to 3 of 4
        const QRectF a = bars[0]->path.boundingRect();
        QVERIFY(std::abs(a.left() - w * (1.0 / 6 - 0.15 + 0.01875)) < 1e-9);
        QVERIFY(std::abs(a.right() - w * (5.0 / 6 - 0.15 + 0.01875 + 0.1125)) < 1e-9);
        QVERIFY(std::abs(a.top() - h / 4) < 1e-9);
        QVERIFY(std::abs(a.bottom() - h) < 1e-9);
        // automatic colours, one for each dataset
        QCOMPARE(bars[0]->fill->color, QColor(QStringLiteral("#e41a1c")));
        QVERIFY(bars[1]->fill->color != bars[0]->fill->color);
    }

    // text labels: placed relative to the page, with a border around
    // the text grown by the margin, and one label per position
    void labels() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral(
                         "Set('width', '10cm')\nSet('height', '5cm')\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('label', name='l', autoadd=False)\nTo('l')\n"
                         "Set('label', 'Hello')\nSet('xPos', [0.25, 0.75])\nSet('yPos', [0.5])\n"
                         "Set('Border/hide', False)\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<const TextItem*> texts;
        std::vector<const PathItem*> borders;
        for (const Item& item : page.list.items()) {
            if (const auto* t = std::get_if<TextItem>(&item))
                texts.push_back(t);
            else if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke)
                borders.push_back(p);
        }
        // the shorter of xPos and yPos sets the number of labels
        QCOMPARE(texts.size(), size_t(1));
        QCOMPARE(texts[0]->text, QStringLiteral("Hello"));
        QCOMPARE(borders.size(), size_t(1));
        // left and bottom aligned at the position, moved in by the margin
        const double cm = 720.0 / 25.4, margin = 4;
        const QRectF box = borders[0]->path.boundingRect();
        QVERIFY(std::abs(box.left() - 2.5 * cm) < 1e-9);
        QVERIFY(std::abs(box.bottom() - 2.5 * cm) < 1e-9);
        QVERIFY(texts[0]->origin.x() > 2.5 * cm + margin - 1e-9);
    }

    // a "labels" axis shows the bars' labels at their positions in place
    // of numbers; an xy plotter's labels are drawn beside its points
    void labelAxes() {
        const QString graph = QStringLiteral(
            "Set('width', '10cm')\nSet('height', '5cm')\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\nTo('x')\n"
            "Set('mode', 'labels')\nTo('..')\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 10.0)\nTo('..')\n");
        auto textsOf = [](const RenderResult& page, const QStringList& wanted) {
            std::vector<const TextItem*> out;
            for (const Item& item : page.list.items())
                if (const auto* t = std::get_if<TextItem>(&item); t && wanted.contains(t->text))
                    out.push_back(t);
            return out;
        };
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('l', [1, 2, 3])\n"
                                        "SetDataText('names', ['one', 'two', 'three'])\n") +
                             graph +
                             QStringLiteral("Add('bar', name='b', autoadd=False)\nTo('b')\n"
                                            "Set('lengths', ('l',))\nSet('labels', 'names')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const auto ticks = textsOf(page, {"one", "two", "three"});
        QCOMPARE(ticks.size(), size_t(3));
        QVERIFY(ticks[0]->origin.x() < ticks[1]->origin.x());
        QVERIFY(ticks[1]->origin.x() < ticks[2]->origin.x());
        QCOMPARE(ticks[0]->origin.y(), ticks[2]->origin.y());
        QVERIFY(textsOf(page, {"0.5", "1", "1.5"}).empty()); // no numbers

        Document xy;
        QVERIFY(
            loadCommandScript(
                xy,
                graph +
                    QStringLiteral(
                        "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                        "Set('xData', [1.0, 2.0])\nSet('yData', [5.0, 5.0])\nSet('labels', 'pt')\n"
                        "Set('Label/posnVert', 'top')\n"))
                .ok);
        const RenderResult page2 = renderTest(xy, *pages(xy)[0]);
        QCOMPARE(page2.skippedTypes, QStringList{});
        // "pt" above each point; the axis labels only the first (the text
        // is not repeated for them, as in Veusz)
        const auto pts = textsOf(page2, {"pt"});
        QCOMPARE(pts.size(), size_t(3));

        // labels from a date dataset: ISO text (Veusz
        // formatValsWithDatatypeToText()), as are a text label's. (A page
        // wide enough that both axis labels fit whatever the serif font:
        // at 10cm whether the second one overlaps the first, and is left
        // out, depends on the font's widths.)
        Document dates;
        QVERIFY(
            loadCommandScript(
                dates, graph + QStringLiteral("To('/')\nSet('width', '30cm')\n"
                                              "ImportString('when(date)', '''\n"
                                              "2010-03-04T05:06:07\n2011-01-01\n''')\n"
                                              "To('/page1/graph1')\n"
                                              "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                                              "Set('xData', [1.0, 2.0])\nSet('yData', [5.0, 5.0])\n"
                                              "Set('labels', 'when')\nTo('..')\n"
                                              "Add('label', name='l', autoadd=False)\nTo('l')\n"
                                              "Set('label', 'when')\n"))
                .ok);
        const RenderResult page3 = renderTest(dates, *pages(dates)[0]);
        QCOMPARE(page3.skippedTypes, QStringList{});
        // (both also on the axis, labelled by the points; the first in
        // the text label too)
        QCOMPARE(textsOf(page3, {"2010-03-04T05:06:07"}).size(), size_t(3));
        QCOMPARE(textsOf(page3, {"2011-01-01T00:00:00"}).size(), size_t(2));
    }

    // shapes: rectangles and ellipses of fractions of the graph's size,
    // rotated about their centre; lines with arrows; polygons
    void shapes() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                        "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                        "Set('Border/hide', True)\n"
                        "Add('rect', name='r', autoadd=False)\nTo('r')\n"
                        "Set('xPos', [0.5])\nSet('yPos', [0.5])\nSet('width', "
                        "[0.2])\nSet('height', [0.2])\n"
                        "Set('rotate', [90.0])\nSet('Fill/hide', False)\nSet('Fill/color', 'red')\n"
                        "Set('Border/hide', True)\nTo('..')\n"
                        "Add('ellipse', name='e', autoadd=False)\nTo('e')\n"
                        "Set('xPos', [0.25])\nSet('yPos', [0.25])\nSet('width', "
                        "[0.1])\nSet('height', [0.1])\n"
                        "Set('Border/color', 'green')\nTo('..')\n"
                        "Add('line', name='l', autoadd=False)\nTo('l')\n"
                        "Set('xPos', [0.0])\nSet('yPos', [0.5])\nSet('length', [0.5])\n"
                        "Set('arrowright', 'arrow')\nSet('Line/color', 'blue')\nTo('..')\n"
                        "Add('polygon', name='p', autoadd=False)\nTo('p')\n"
                        "Set('xPos', [0.8, 0.9, 0.9])\nSet('yPos', [0.1, 0.1, 0.2])\n"
                        "Set('Line/hide', True)\nSet('Fill/color', 'cyan')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const double cm = 720.0 / 25.4;
        auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        std::optional<QRectF> rect, ellipse, polygon, line, arrow;
        for (const Item& item : page.list.items()) {
            const auto* p = std::get_if<PathItem>(&item);
            if (!p)
                continue;
            const QRectF box = p->path.boundingRect();
            if (p->fill && p->fill->color == QColor(Qt::red))
                rect = box;
            else if (p->stroke && p->stroke->color == QColor(0, 128, 0))
                ellipse = box;
            else if (p->fill && p->fill->color == QColor(Qt::cyan))
                polygon = box;
            else if (p->fill && p->fill->color == QColor(Qt::blue))
                arrow = box;
            else if (p->stroke && p->stroke->color == QColor(Qt::blue))
                line = box;
        }
        QVERIFY(rect && ellipse && polygon && line && arrow);
        // rotated by 90 degrees: the height is a fifth of the width
        QVERIFY(near(rect->width(), 0.2 * 5 * cm) && near(rect->height(), 0.2 * 10 * cm));
        QVERIFY(near(rect->center().x(), 5 * cm) && near(rect->center().y(), 2.5 * cm));
        QVERIFY(near(ellipse->width(), cm) && near(ellipse->height(), 0.5 * cm));
        QVERIFY(near(ellipse->center().x(), 2.5 * cm) && near(ellipse->center().y(), 3.75 * cm));
        QVERIFY(near(polygon->left(), 8 * cm) && near(polygon->right(), 9 * cm));
        QVERIFY(near(polygon->top(), 4 * cm) && near(polygon->bottom(), 4.5 * cm));
        // half the width long, the arrow (in the line's colour) at its end
        QVERIFY(near(line->left(), 0) && near(line->right(), 5 * cm));
        QVERIFY(near(line->center().y(), 2.5 * cm));
        QVERIFY(arrow->contains(QPointF(5 * cm - 0.1, 2.5 * cm)));
    }

    // a fit is drawn as its function with the fitted parameters (Veusz
    // fits again only when asked)
    void fits() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc,
                QStringLiteral(
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                    "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                    "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                    "Set('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 10.0)\nTo('..')\n"
                    "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                    "Set('xData', [1.0, 2.0, 3.0])\nSet('yData', [3.0, 5.0, 7.0])\n"
                    "Set('values', {'a': 1.0, 'b': 2.0})\nSet('Line/color', 'red')\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
#ifdef FEUSZ_WITH_PYTHON
        QCOMPARE(page.skippedTypes, QStringList{});
        const double w = 100 * 72 / 25.4, h = 50 * 72 / 25.4;
        int points = 0;
        for (const Item& item : page.list.items()) {
            const auto* p = std::get_if<PathItem>(&item);
            if (!p || !p->stroke || p->stroke->color != QColor(Qt::red))
                continue;
            for (int i = 0; i < p->path.elementCount(); ++i) {
                const double x = p->path.elementAt(i).x / w * 4;
                const double y = (h - p->path.elementAt(i).y) / h * 10;
                QVERIFY(std::abs(y - (1 + 2 * x)) < 1e-6);
                ++points;
            }
        }
        QVERIFY(points >= 2);
#else
        QVERIFY(page.skippedTypes.contains(QStringLiteral("fit (needs Python)")));
#endif
    }

    // a box plot: the quartiles as a box, whiskers 1.5 times the
    // interquartile range out (at most), the values beyond as outliers
    void boxPlots() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc,
                QStringLiteral(
                    "SetData('d', [1.0, 2.0, 3.0, 4.0, 5.0, 100.0])\n"
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                    "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                    "Add('axis', name='x', autoadd=False)\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 120.0)\nTo('..')\n"
                    "Add('boxplot', name='b', autoadd=False)\nTo('b')\n"
                    "Set('values', ('d',))\nSet('Fill/color', 'red')\n"
                    "Set('outliersmarker', 'square')\nSet('MarkersFill/color', 'blue')\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const double w = 100 * 72 / 25.4, h = 50 * 72 / 25.4;
        auto ypos = [h](double v) { return h - v / 120 * h; };
        std::vector<QRectF> boxes, outliers;
        for (const Item& item : page.list.items()) {
            const auto* p = std::get_if<PathItem>(&item);
            if (p && p->fill && p->fill->color == QColor(Qt::red))
                boxes.push_back(p->path.boundingRect());
            if (p && p->fill && p->fill->color == QColor(Qt::blue))
                outliers.push_back(p->path.boundingRect());
        }
        QCOMPARE(boxes.size(), size_t(1));
        // quartiles 2.25 and 4.75; one box at 1 of the axis from 0.5 to 1.5
        QVERIFY(std::abs(boxes[0].top() - ypos(4.75)) < 1e-6);
        QVERIFY(std::abs(boxes[0].bottom() - ypos(2.25)) < 1e-6);
        QVERIFY(std::abs(boxes[0].center().x() - w / 2) < 1e-6);
        QVERIFY(std::abs(boxes[0].width() - w * 0.5 * 0.75) < 1e-6);
        QCOMPARE(outliers.size(), size_t(1));
        QVERIFY(std::abs(outliers[0].center().y() - ypos(100)) < 1e-6);

        // review 9eb892f #2: a value at Q3 + 1.5 IQR (here 8.5) is inside
        // the whisker (Tukey), not an outlier
        Document fence;
        QString script = QStringLiteral(
            "SetData('d', [1.0, 2.0, 3.0, 4.0, 5.0, 8.5])\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 120.0)\nTo('..')\n"
            "Add('boxplot', name='b', autoadd=False)\nTo('b')\n"
            "Set('values', ('d',))\nSet('outliersmarker', 'square')\n"
            "Set('MarkersFill/color', 'blue')\n");
        QVERIFY(loadCommandScript(fence, script).ok);
        const RenderResult fenced = renderTest(fence, *pages(fence)[0]);
        for (const Item& item : fenced.list.items()) {
            const auto* p = std::get_if<PathItem>(&item);
            QVERIFY(!(p && p->fill && p->fill->color == QColor(Qt::blue)));
        }

        // tied quartiles (IQR 0): the whiskers are at the quartiles, and 0
        // and 2 are outliers (they were inverted, review 9eb892f #2)
        Document tied;
        script.replace(QLatin1String("[1.0, 2.0, 3.0, 4.0, 5.0, 8.5]"),
                       QLatin1String("[0.0, 1.0, 1.0, 1.0, 1.0, 2.0]"));
        QVERIFY(loadCommandScript(tied, script).ok);
        const RenderResult tiedPage = renderTest(tied, *pages(tied)[0]);
        int tiedOutliers = 0;
        for (const Item& item : tiedPage.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->fill->color == QColor(Qt::blue))
                ++tiedOutliers;
        QCOMPARE(tiedOutliers, 2);
    }

    // numpy.histogram(): counts and edges as numpy gives them (values from
    // numpy 2.5)
    void histogramBins() {
        const std::vector<double> a{0.1, 0.5, 0.5,  1.0, 1.7, 2.2, 2.5,
                                    3.0, 3.0, 4.75, 5.5, 7.9, 8.0, 8.0};
        auto counts = [&](int n, const QString& estimator) {
            const auto h = numpyHistogram(a, std::nullopt, n, estimator, std::nullopt, 0.0, 8.0);
            return h ? h->counts : std::vector<double>{};
        };
        using V = std::vector<double>;
        QCOMPARE(counts(4, {}), (V{5, 4, 2, 3}));
        QCOMPARE(counts(0, QStringLiteral("rice")), (V{4, 5, 1, 1, 3}));
        QCOMPARE(counts(0, QStringLiteral("sturges")), (V{4, 5, 1, 1, 3}));
        QCOMPARE(counts(0, QStringLiteral("sqrt")), (V{5, 4, 2, 3}));
        QCOMPARE(counts(0, QStringLiteral("fd")), (V{7, 3, 4}));
        QCOMPARE(counts(0, QStringLiteral("scott")), (V{9, 5}));
        QCOMPARE(counts(0, QStringLiteral("doane")), (V{4, 3, 2, 1, 1, 3}));
        QCOMPARE(counts(0, QStringLiteral("auto")), (V{4, 5, 1, 1, 3}));
        QCOMPARE(counts(0, QStringLiteral("stone")), (V{9, 5}));
        // stone: the number of bins of least estimated risk (numpy 2.5)
        std::vector<double> b;
        for (int i = 0; i < 150; ++i)
            b.push_back(std::pow(std::fmod(i * 0.618034, 1.0), 2) * 10);
        const double bmax = *std::max_element(b.begin(), b.end());
        const auto stone =
            numpyHistogram(b, std::nullopt, 0, QStringLiteral("stone"), std::nullopt, 0.0, bmax);
        QVERIFY(stone);
        QCOMPARE(stone->counts, (V{38, 14, 11, 10, 8, 8, 8, 6, 6, 6, 5, 5, 6, 5, 5, 4, 5}));
        const auto ranged =
            numpyHistogram(b, std::nullopt, 0, QStringLiteral("stone"), std::nullopt, 1.0, 8.0);
        QVERIFY(ranged);
        QCOMPARE(ranged->counts, (V{39, 26, 22}));

        // given edges, weighted
        V weights;
        for (size_t i = 0; i < a.size(); ++i)
            weights.push_back(double(i) * 0.5);
        const auto e = numpyHistogram(a, weights, 0, {}, V{0, 1, 2.5, 8}, 0, 8);
        QVERIFY(e);
        QCOMPARE(e->counts, (V{1.5, 6.0, 38.0}));
        // weighted, within a range
        const auto w = numpyHistogram(a, V(a.size(), 2.0), 3, {}, std::nullopt, 0.5, 3.0);
        QVERIFY(w);
        QCOMPARE(w->counts, (V{6.0, 2.0, 8.0}));
        QCOMPARE(w->edges, (V{0.5, 1.3333333333333335, 2.166666666666667, 3.0}));
    }

    void weightedFractions() {
        for (int factor : {1, 10}) {
            Document doc;
            const auto script = QStringLiteral(
                "SetData('d', [0.5, 1.5, 5.0])\nSetData('w', [%1,%1,%1])\n"
                "Add('page')\nTo('page1')\nAdd('graph')\nTo('graph1')\n"
                "Add('histo', name='h')\nTo('h')\nSet('data','d')\nSet('weights','w')\n"
                "Set('numbins',2)\nSet('minval',0.)\nSet('maxval',2.)\n"
                "Set('calcmode','fraction-cumulative')\n").arg(factor);
            const auto loaded = loadCommandScript(doc, script);
            QVERIFY2(loaded.ok, qPrintable(loaded.error));
            const auto* widget = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/h"));
            std::array<double, 2> range{1e99, -1e99};
            QVERIFY(histoRange(doc, *widget, QStringLiteral("cts"), false, range));
            QCOMPARE(range[0], 0.5);
            QCOMPARE(range[1], 1.);
        }
    }

    // a histogram widget: the bins of its data as steps from zero
    void histograms() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "SetData('d', [0.5, 1.5, 1.5, 2.5, 2.5, 2.5])\n"
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                        "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                        "Add('axis', name='x', autoadd=False)\n"
                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                        "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                        "Add('histo', name='h', autoadd=False)\nTo('h')\n"
                        "Set('data', 'd')\nSet('numbins', 3)\nSet('color', 'red')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const double h = 50 * 72 / 25.4;
        std::vector<QPointF> line;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && !p->fill && p->stroke && p->stroke->color == QColor(Qt::red))
                for (int i = 0; i < p->path.elementCount(); ++i)
                    line.push_back(p->path.elementAt(i));
        // steps at 1, 2 and 3 counts across the bins
        QCOMPARE(line.size(), size_t(6));
        for (size_t i = 0; i < 6; ++i)
            QVERIFY(std::abs(line[i].y() - (h - double(i / 2 + 1) / 4 * h)) < 1e-6);
    }

    // Veusz bezier_fit_cubic_tight(): one cubic per segment, the inner
    // control points along the chords of the neighbouring points
    void bezierTight() {
        const QPolygonF pts{{0, 0}, {1, 1}, {2, 0}};
        const QPolygonF c = bezierFitCubicTight(pts, 0.5);
        // f1 = 0.5 / 1.5 and f2 = 0.5 / 3 for the first segment; the
        // reverse for the last
        const QPolygonF want{{0, 0}, {1.0 / 3, 1.0 / 3}, {2.0 / 3, 1},       {1, 1},
                             {1, 1}, {4.0 / 3, 1},       {5.0 / 3, 1.0 / 3}, {2, 0}};
        QCOMPARE(c.size(), want.size());
        for (qsizetype i = 0; i < c.size(); ++i)
            QVERIFY2(QLineF(c[i], want[i]).length() < 1e-12, qPrintable(QString::number(i)));
        // two points: a straight cubic
        QCOMPARE(bezierFitCubicTight(QPolygonF{{0, 0}, {3, 4}}, 0.5),
                 (QPolygonF{{0, 0}, {0, 0}, {3, 4}, {3, 4}}));
        QVERIFY(bezierFitCubicTight(QPolygonF{{0, 0}}, 0.5).isEmpty());
        // a cubic continuing the last starts no new subpath
        QPainterPath path;
        addCubicsToPainterPath(path, c);
        QCOMPARE(path.elementCount(), 7);
        QCOMPARE(path.elementAt(1).type, QPainterPath::CurveToElement);
        QCOMPARE(path.elementAt(4).type, QPainterPath::CurveToElement);
    }

    // Veusz bezier_fit_cubic_multi(): cubics that pass through the ends
    // and within the error of every point
    void bezierMulti() {
        // points along a straight line: one cubic
        const QPolygonF straight{{0, 0}, {10, 10}, {20, 20}, {30, 30}};
        const QPolygonF one = bezierFitCubicMulti(straight, 0.1, int(straight.size()) + 1);
        QCOMPARE(one.size(), 4);
        QCOMPARE(one.first(), QPointF(0, 0));
        QCOMPARE(one.last(), QPointF(30, 30));
        // a sine wave: the curve passes near every point
        QPolygonF wave;
        for (int i = 0; i <= 40; ++i)
            wave << QPointF(i * 10, 100 * std::sin(i * 0.3));
        wave << QPointF(qQNaN(), 0) << wave.last(); // (NaNs and repeats skipped)
        const QPolygonF c = bezierFitCubicMulti(wave, 0.1, int(wave.size()) + 1);
        QVERIFY(c.size() >= 8);
        QCOMPARE(c.size() % 4, 0);
        QCOMPARE(c.first(), wave.first());
        QCOMPARE(c.last(), wave[40]);
        QPainterPath path;
        addCubicsToPainterPath(path, c);
        QCOMPARE(path.elementAt(0).type, QPainterPath::MoveToElement);
        for (int k = 1; k < path.elementCount(); ++k)
            QVERIFY(path.elementAt(k).type != QPainterPath::MoveToElement);
        const QPolygonF flat = path.toFillPolygon();
        for (int i = 0; i <= 40; ++i) {
            double best = 1e9;
            for (qsizetype k = 0; k + 1 < flat.size(); ++k) {
                const QPointF a = flat[k], b = flat[k + 1], d = b - a;
                const double len2 = QPointF::dotProduct(d, d);
                const double t =
                    len2 > 0 ? std::clamp(QPointF::dotProduct(wave[i] - a, d) / len2, 0.0, 1.0)
                             : 0.0;
                best = std::min(best, QLineF(a + t * d, wave[i]).length());
            }
            QVERIFY2(best < 1.0, qPrintable(QStringLiteral("%1: %2").arg(i).arg(best)));
        }
        QVERIFY(bezierFitCubicMulti(QPolygonF{{1, 1}, {1, 1}}, 0.1, 3).isEmpty());
    }

    // PlotLine/interpType: the xy widget is drawn (it was skipped), its
    // line as Bezier curves through the points and filled below them
    void xyBezierLines() {
        for (const QString& interp :
             {QStringLiteral("tight-Bezier"), QStringLiteral("loose-Bezier")}) {
            Document doc;
            QVERIFY(loadCommandScript(
                        doc, QStringLiteral(
                                 "SetData('x', [0, 1, 2, 3, 4])\nSetData('y', [0, 3, 1, 4, 2])\n"
                                 "Set('width', '10cm')\nSet('height', '5cm')\n"
                                 "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                 "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                 "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                 "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                 "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                 "Set('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                                 "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                 "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 4.0)\n"
                                 "To('..')\n"
                                 "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                                 "Set('marker', 'none')\nSet('PlotLine/color', 'red')\n"
                                 "Set('PlotLine/interpType', '%1')\n"
                                 "Set('FillBelow/hide', False)\nSet('FillBelow/color', 'blue')\n")
                                 .arg(interp))
                        .ok);
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            QCOMPARE(page.skippedTypes, QStringList{});
            const QPainterPath* line = nullptr;
            const QPainterPath* fill = nullptr;
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item)) {
                    if (!p->fill && p->stroke && p->stroke->color == QColor(Qt::red))
                        line = &p->path;
                    else if (p->fill && !p->stroke)
                        fill = &p->path;
                }
            QVERIFY2(line, qPrintable(interp));
            QVERIFY(fill);
            int curves = 0;
            for (int i = 0; i < line->elementCount(); ++i)
                curves += line->elementAt(i).type == QPainterPath::CurveToElement;
            QVERIFY(curves >= 1);
            // through the first and last points (plotter coordinates: 5cm
            // high, y from 0 at the bottom to 4 at the top)
            const double w = 100 * 72 / 25.4, h = 50 * 72 / 25.4;
            QVERIFY(QLineF(line->elementAt(0), QPointF(0, h)).length() < 1e-6);
            QVERIFY(QLineF(line->currentPosition(), QPointF(w, h / 2)).length() < 1e-6);
            // the fill closes down to the bottom edge
            QVERIFY(QLineF(fill->currentPosition(), QPointF(0, h)).length() < 1e-6);
        }
    }

    // Veusz Contour keyLevels: a key entry for each level, as its labels
    // format it, with the level's line; other plotters' entries (here an
    // image's) have no symbol (the keys were skipped)
    void contourKeys() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData2D('z', [[0.0, 1.0, 2.0], [0.0, 1.0, 2.0]], xrange=(0, 3), "
                             "yrange=(0, 2))\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                             "Add('axis', name='x', autoadd=False)\n"
                             "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                             "Set('direction', 'vertical')\nTo('..')\n"
                             "Add('contour', name='c', autoadd=False)\nTo('c')\n"
                             "Set('data', 'z')\nSet('numLevels', 3)\nSet('min', 0.5)\n"
                             "Set('max', 1.5)\nSet('keyLevels', True)\n"
                             "Set('ContourLabels/format', '%.2f')\n"
                             "Set('Lines/lines', [('solid', '1pt', 'red', False), "
                             "('solid', '1pt', 'blue', False)])\nTo('..')\n"
                             "Add('image', name='i', autoadd=False)\nTo('i')\n"
                             "Set('data', 'z')\nSet('key', 'boxes')\nTo('..')\n"
                             "Add('key', name='k', autoadd=False)\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        QStringList texts;
        for (const Item& item : page.list.items())
            if (const auto* t = std::get_if<TextItem>(&item))
                texts << t->text;
        for (const char* t : {"0.50", "1.00", "1.50", "boxes"})
            QVERIFY2(texts.contains(QLatin1String(t)), t);
        // the key's lines: short and horizontal, red, blue, red
        QStringList keyLines;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                const QRectF b = p->path.boundingRect();
                if (b.height() < 1e-9 && b.width() > 0 && b.width() < 40)
                    keyLines << p->stroke->color.name();
            }
        QCOMPARE(keyLines, (QStringList{QStringLiteral("#ff0000"), QStringLiteral("#0000ff"),
                                        QStringLiteral("#ff0000")}));
    }

    // Veusz MarkerFill with a Qt fill style: drawn (they were skipped),
    // the patterns as hatching within each marker, the dense ones solid
    void patternedMarkers() {
        auto render = [](const QString& extra) {
            Document doc;
            const bool ok =
                loadCommandScript(
                    doc, QStringLiteral("SetData('d', [1.0, 2.0, 2.0, 3.0, 9.0])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nTo('..')\n") +
                             extra)
                    .ok;
            return ok ? renderTest(doc, *pages(doc)[0]) : RenderResult();
        };
        auto hatchLines = [](const RenderResult& r) {
            // the hatching: lines 1 device pixel wide in red
            int n = 0;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && !p->fill && p->stroke && p->stroke->color == QColor(Qt::red) &&
                    std::abs(p->stroke->width - 0.8) < 1e-9)
                    ++n;
            return n;
        };
        auto redFills = [](const RenderResult& r) {
            int n = 0;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->fill && p->fill->color == QColor(Qt::red))
                    ++n;
            return n;
        };
        const QString xy = QStringLiteral(
            "Add('xy', name='p', autoadd=False)\nTo('p')\n"
            "Set('xData', [0.2, 0.5, 0.8])\nSet('yData', [0.2, 0.5, 0.8])\n"
            "Set('marker', 'square')\nSet('markerSize', '20pt')\nSet('PlotLine/hide', True)\n"
            "Set('MarkerFill/color', 'red')\nSet('MarkerFill/style', '%1')\n");
        const RenderResult hatched = render(xy.arg(QStringLiteral("cross")));
        QCOMPARE(hatched.skippedTypes, QStringList{});
        QVERIFY(hatchLines(hatched) >= 3); // (one set per marker)
        QCOMPARE(redFills(hatched), 0);
        // a dense pattern: solid
        const RenderResult dense = render(xy.arg(QStringLiteral("50% dense")));
        QCOMPARE(dense.skippedTypes, QStringList{});
        QCOMPARE(hatchLines(dense), 0);
        QCOMPARE(redFills(dense), 3);

        const RenderResult histo = render(QStringLiteral(
            "Add('histo', name='h', autoadd=False)\nTo('h')\nSet('data', 'd')\n"
            "Set('marker', 'square')\nSet('markerSize', '10pt')\n"
            "Set('MarkerFill/color', 'red')\nSet('MarkerFill/style', 'vertical')\n"));
        QCOMPARE(histo.skippedTypes, QStringList{});
        QVERIFY(hatchLines(histo) >= 1);
        const RenderResult box = render(QStringLiteral(
            "Add('boxplot', name='b', autoadd=False)\nTo('b')\nSet('values', ('d',))\n"
            "Set('MarkersFill/color', 'red')\nSet('MarkersFill/style', 'forward diagonals')\n"));
        QCOMPARE(box.skippedTypes, QStringList{});
        QVERIFY(hatchLines(box) >= 1);
    }

    // Veusz Axis "match": an axis takes the plotted range of another, in
    // its graph or elsewhere (the path from the axis' parent)
    void matchedAxes() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                        "Set('min', 100.0)\nSet('max', 600.0)\nTo('..')\n"
                                        "Add('axis', name='x2', autoadd=False)\nTo('x2')\n"
                                        "Set('otherPosition', 0.5)\nSet('match', 'x')\nTo('..')\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nTo('..')\nTo('..')\n"
                                        "Add('graph', name='graph2', autoadd=False)\nTo('graph2')\n"
                                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                        "Set('match', '../graph1/x')\nTo('..')\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nSet('match', 'nowhere')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        QMap<QString, int> labels;
        for (const Item& item : page.list.items())
            if (const auto* t = std::get_if<TextItem>(&item))
                ++labels[t->text];
        // the major ticks of 100 to 600 on each of the three x axes
        for (const char* l : {"100", "200", "300", "400", "500", "600"})
            QVERIFY2(labels.value(QLatin1String(l)) == 3,
                     qPrintable(QStringLiteral("%1: %2")
                                    .arg(QLatin1String(l))
                                    .arg(labels.value(QLatin1String(l)))));
        // an axis matching none that exists keeps its own range (0 to 1)
        QCOMPARE(labels.value(QStringLiteral("0.2")), 2);
    }

    // a broken axis: each part of its range in its own place along the
    // axis, with a gap of 0.05 of its length; plotters are drawn in each
    void brokenAxes() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc,
                QStringLiteral(
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                    "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                    "Add('axis-broken', name='x', autoadd=False)\nTo('x')\n"
                    "Set('min', 0.0)\nSet('max', 10.0)\nSet('breakPoints', [2.0, 8.0])\nTo('..')\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
                    "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                    "Set('xData', [1.0, 5.0, 9.0])\nSet('yData', [1.0, 1.0, 1.0])\n"
                    "Set('marker', 'square')\nSet('MarkerFill/color', 'red')\n"
                    "Set('PlotLine/hide', True)\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const double w = 100 * 72 / 25.4;
        std::vector<double> xs;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->fill->color == QColor(Qt::red))
                xs.push_back(p->path.boundingRect().center().x());
        // 0-2 over 0-0.475 of the width, 8-10 over 0.525-1; 5 is in the gap
        QCOMPARE(xs.size(), size_t(2));
        std::sort(xs.begin(), xs.end());
        QVERIFY(std::abs(xs[0] - 0.2375 * w) < 1e-6);
        QVERIFY(std::abs(xs[1] - 0.7625 * w) < 1e-6);

        // dates (Veusz AxisBroken: date ticks for each part, not
        // extended): 2010 to 2011 broken from April to October
        Document dates;
        QVERIFY(
            loadCommandScript(
                dates, QStringLiteral(
                           "Set('width', '10cm')\nSet('height', '5cm')\n"
                           "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                           "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                           "Add('axis-broken', name='x', autoadd=False)\nTo('x')\n"
                           "Set('mode', 'datetime')\nSet('min', 31536000.0)\n"
                           "Set('max', 63072000.0)\nSet('breakPoints', [39312000.0, 55123200.0])\n"
                           "To('..')\n"
                           "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                           "Set('direction', 'vertical')\nTo('..')\n"))
                .ok);
        const RenderResult page2 = renderTest(dates, *pages(dates)[0]);
        QCOMPARE(page2.skippedTypes, QStringList{});
        QStringList labels;
        for (const Item& item : page2.list.items())
            if (const auto* t = std::get_if<TextItem>(&item))
                labels << t->text;
        // dates in both parts, none in the gap (labels that would
        // overlap are left out, so not every tick is labelled)
        int first = 0, second = 0;
        for (const QString& l : labels) {
            const QDate d = QDate::fromString(l, Qt::ISODate);
            if (!d.isValid())
                continue;
            QVERIFY2(d < QDate(2010, 4, 1) || d > QDate(2010, 10, 1), qPrintable(l));
            (d < QDate(2010, 4, 1) ? first : second)++;
        }
        QVERIFY2(first > 0 && second > 0, qPrintable(labels.join(QLatin1Char(' '))));
    }

    // Veusz plottedLog(): a date axis set to log is plotted linearly
    // (with its range kept positive, as Veusz' log setting does)
    void logDateAxes() {
        auto render = [](bool log) {
            Document doc;
            std::vector<std::pair<QString, QPointF>> out;
            const bool ok =
                loadCommandScript(
                    doc, QStringLiteral("Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                        "Set('mode', 'datetime')\nSet('log', %1)\nTo('..')\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nTo('..')\n"
                                        "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                                        "Set('xData', [31536000.0, 63072000.0])\n"
                                        "Set('yData', [0.0, 1.0])\nSet('marker', 'square')\n"
                                        "Set('MarkerFill/color', 'red')\n")
                             .arg(log ? QStringLiteral("True") : QStringLiteral("False")))
                    .ok;
            if (!ok)
                return out;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            if (!page.skippedTypes.isEmpty())
                return out;
            for (const Item& item : page.list.items()) {
                if (const auto* t = std::get_if<TextItem>(&item))
                    out.emplace_back(t->text, t->origin);
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->fill && p->fill->color == QColor(Qt::red))
                    out.emplace_back(QStringLiteral("marker"), p->path.boundingRect().center());
            }
            return out;
        };
        const auto linear = render(false);
        QVERIFY(linear.size() > 4);
        QCOMPARE(render(true), linear);
    }

    // polar and ternary graphs: points at their radius and angle, or
    // their three fractions
    // every item records the widget that drew it; views find the widget
    // drawn at a point as Veusz PaintHelper.identifyWidgetAtPoint() does
    void owners() {
        DisplayList inner(QSizeF(100, 100));
        {
            const OwnerScope o(inner, QStringLiteral("/p/g/inner"));
            QPainterPath dot;
            dot.addRect(70, 70, 10, 10);
            inner.fillPath(dot, Qt::red);
        }
        DisplayList list(QSizeF(100, 100));
        QPainterPath all;
        all.addRect(0, 0, 100, 100);
        list.fillPath(all, Qt::white); // no owner
        {
            const OwnerScope page(list, QStringLiteral("/p"));
            QPainterPath box;
            box.addRect(10, 10, 50, 50);
            list.fillPath(box, Qt::blue);
            {
                const OwnerScope graph(list, QStringLiteral("/p/g"));
                QPainterPath line;
                line.moveTo(20, 20);
                line.lineTo(40, 20);
                Stroke s;
                s.width = 2;
                list.strokePath(line, s);
                list.append(inner);                  // keeps its owner
                list.fillPath(box, Qt::transparent); // not added
            }
            QPainterPath clipped;
            clipped.addRect(80, 10, 10, 10);
            list.beginClip(all);
            list.fillPath(clipped, Qt::green);
            list.endClip();
        }
        QCOMPARE(list.items().size(), size_t(7));
        QCOMPARE(list.ownerOf(0), QString());
        QCOMPARE(list.ownerOf(1), QStringLiteral("/p"));
        QCOMPARE(list.ownerOf(2), QStringLiteral("/p/g"));
        QCOMPARE(list.ownerOf(3), QStringLiteral("/p/g/inner"));
        QCOMPARE(list.ownerOf(5), QStringLiteral("/p"));
        QCOMPARE(list.ownerOf(99), QString());
        // (and those it was drawn in)
        QCOMPARE(list.ownersOf(3), (QStringList{QStringLiteral("/p"), QStringLiteral("/p/g"),
                                                QStringLiteral("/p/g/inner")}));
        QCOMPARE(list.ownersOf(0), QStringList());

        // the last widget drawing there
        QCOMPARE(render::widgetAt(list, QPointF(30, 20), 1), QStringLiteral("/p/g"));
        QCOMPARE(render::widgetAt(list, QPointF(30, 40), 1), QStringLiteral("/p"));
        QCOMPARE(render::widgetAt(list, QPointF(75, 75), 1), QStringLiteral("/p/g/inner"));
        QCOMPARE(render::widgetAt(list, QPointF(85, 15), 1), QStringLiteral("/p"));
        QCOMPARE(render::widgetAt(list, QPointF(95, 95), 1), QString());
        // seen larger, the box tested is smaller in points: near the line
        // (2 points) it is found at 1 pixel per point, not at 10
        QCOMPARE(render::widgetAt(list, QPointF(30, 24), 1), QStringLiteral("/p/g"));
        QCOMPARE(render::widgetAt(list, QPointF(30, 24), 10), QStringLiteral("/p"));

        // what a widget and its children drew
        QCOMPARE(render::drawnBounds(list, QStringLiteral("/p/g/inner")), QRectF(70, 70, 10, 10));
        const QRectF g = render::drawnBounds(list, QStringLiteral("/p/g"));
        QVERIFY(g.contains(QRectF(20, 20, 60, 60)));
        QVERIFY(!g.contains(QPointF(85, 15)));
        QCOMPARE(render::drawnBounds(list, QStringLiteral("/q")), QRectF());
        // as far as it shows: in its clip and on the page
        {
            DisplayList far(QSizeF(100, 100));
            const OwnerScope o(far, QStringLiteral("/p/g"));
            QPainterPath clip, huge;
            clip.addRect(10, 20, 30, 40);
            huge.addRect(-1e5, 30, 2e5, 1e5);
            far.beginClip(clip);
            far.fillPath(huge, Qt::red);
            far.endClip();
            huge.translate(1e5 + 90, 0);
            far.fillPath(huge, Qt::red);
            QCOMPARE(render::drawnBounds(far, QStringLiteral("/p/g")), QRectF(10, 30, 90, 70));
            // with what it drew of another (a graph drawing its grid's axis)
            {
                const OwnerScope axis(far, QStringLiteral("/p/x"));
                QPainterPath tick;
                tick.addRect(5, 5, 2, 2);
                far.fillPath(tick, Qt::red);
            }
            QCOMPARE(render::drawnBounds(far, QStringLiteral("/p/g")), QRectF(5, 5, 95, 95));
            QCOMPARE(render::drawnBounds(far, QStringLiteral("/p/x")), QRectF(5, 5, 2, 2));
        }

        // the renderer sets them: plotters, and axes drawn by their graph
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('x', [0.0, 1.0, 2.0, 3.0, 4.0])\n"
                                        "SetData('y', [0.0, 1.0, 4.0, 9.0, 16.0])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\n"
                                        "To('..')\nAdd('xy', name='xy1', autoadd=False)\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QSet<QString> owners;
        for (size_t i = 0; i < r.list.items().size(); ++i)
            owners.insert(r.list.ownerOf(i));
        // (the page draws nothing itself, by default)
        QCOMPARE(owners,
                 (QSet<QString>{QStringLiteral("/page1/graph1"), QStringLiteral("/page1/graph1/x"),
                                QStringLiteral("/page1/graph1/y"),
                                QStringLiteral("/page1/graph1/xy1")}));
    }

    // QPainter drawing recorded into a display list (as Veusz' SVG export
    // keeps it): transform, pen and brush; width 0 is a device pixel
    void recorder() {
        DisplayList list(QSizeF(100, 100));
        {
            DisplayListDevice device(list, QSizeF(100, 100), 0.8);
            QPainter p(&device);
            p.translate(10, 20);
            p.scale(2, 2);
            p.setPen(QPen(QColor(Qt::red), 1.5, Qt::DashLine));
            p.setBrush(QColor(Qt::blue));
            const QPointF tri[3] = {{0, 0}, {10, 0}, {0, 10}};
            p.drawPolygon(tri, 3);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(Qt::green), 0));
            p.drawLine(QPointF(0, 0), QPointF(5, 5));
            p.setPen(Qt::NoPen);
            p.drawLine(QPointF(0, 0), QPointF(5, 5)); // nothing to draw
        }
        QCOMPARE(list.items().size(), size_t(2));
        const auto& poly = std::get<PathItem>(list.items()[0]);
        QVERIFY(poly.fill && poly.fill->color == QColor(Qt::blue));
        QVERIFY(poly.stroke && poly.stroke->color == QColor(Qt::red));
        QVERIFY(qFuzzyCompare(poly.stroke->width, 3.0));
        QCOMPARE(poly.stroke->dashes, (std::vector<double>{12, 6})); // Qt's 4, 2 widths
        QCOMPARE(poly.path.boundingRect(), QRectF(10, 20, 20, 20));
        QCOMPARE(poly.path.elementCount(), 3);
        const auto& line = std::get<PathItem>(list.items()[1]);
        QVERIFY(!line.fill && line.stroke);
        QVERIFY(qFuzzyCompare(line.stroke->width, 0.8)); // (cosmetic: not scaled)
        QCOMPARE(line.path.pointAtPercent(1), QPointF(20, 30));

        // items moved into place (text keeps its size, turns with the
        // transform)
        DisplayList local, out;
        TextItem t;
        t.text = QStringLiteral("a");
        t.origin = QPointF(1, 0);
        local.drawText(t);
        QTransform tr;
        tr.translate(10, 10);
        tr.rotate(90);
        appendTransformed(out, local, tr);
        const auto& moved = std::get<TextItem>(out.items()[0]);
        QVERIFY(std::abs(moved.origin.x() - 10) < 1e-9 && std::abs(moved.origin.y() - 11) < 1e-9);
        QVERIFY(std::abs(moved.angle - 90) < 1e-9);
    }

    // (D23) 3D functions and volumes on logarithmic and scaled axes: drawn as
    // their equivalents on plain axes. Veusz misplaces them.
    void scaled3DAxes() {
        // the picture; `x` and `y` are settings of these axes
        const auto drawn = [](const QString& x, const QString& y, const QString& plotter) {
            QString script = QStringLiteral("Add('page')\nTo('page1')\n"
                                            "Add('scene3d', name='s', autoadd=False)\nTo('s')\n"
                                            "Add('graph3d', name='g', autoadd=False)\nTo('g')\n");
            for (const auto& [name, settings] :
                 {std::pair{u'x', x}, std::pair{u'y', y},
                  std::pair{u'z', QStringLiteral("Set('min', 0.0)\nSet('max', 2.0)\n")}})
                script += QStringLiteral("Add('axis3d', name='%1', autoadd=False)\nTo('%1')\n"
                                         "Set('direction', '%1')\n"
                                         // (ticks are not at the same places)
                                         "Set('MajorTicks/hide', True)\nSet('MinorTicks/hide', True)\n"
                                         "Set('TickLabels/hide', True)\n%2To('..')\n")
                              .arg(QChar(name))
                              .arg(settings);
            Document doc;
            const LoadResult loaded = loadCommandScript(doc, script + plotter);
            if (!loaded.ok)
                qWarning() << loaded.error;
            return renderImage(renderTest(doc, *pages(doc)[0]).list, 100, Qt::white);
        };
        // (rounding may change the order of faces that touch)
        const auto same = [](const QImage& a, const QImage& b) {
            const double diff = meanDiff(a, b);
            if (diff >= 0.01)
                qWarning() << "difference" << diff;
            return diff < 0.01;
        };
        const auto range = [](double min, double max, const char* more = "") {
            return QStringLiteral("Set('min', %1)\nSet('max', %2)\n%3")
                .arg(min, 0, 'f', 6)
                .arg(max, 0, 'f', 6)
                .arg(QLatin1String(more));
        };
        const QString plain = range(0, 2), log = range(1, 100, "Set('log', True)\n");
#ifdef FEUSZ_WITH_PYTHON
        const auto function = [](const char* mode, const char* var, const char* fn,
                                 const char* fn2 = "") {
            return QStringLiteral("Add('function3d', name='f', autoadd=False)\nTo('f')\n"
                                  "Set('mode', '%1')\nSet('fn%2', '%3')\nSet('fnz', '%4')\n"
                                  "Set('Line/color', 'red')\nSet('GridLine/color', 'red')\n")
                .arg(QLatin1String(mode), QLatin1String(var), QLatin1String(fn),
                     QLatin1String(fn2));
        };
        const auto surface = [&](const char* fn) { return function("z=fn(x,y)", "z", fn, fn); };
        const auto expected = drawn(plain, plain, surface("x*0.7+y*0.3"));
        QVERIFY(meanDiff(expected, drawn(plain, plain, QString())) > 1);
        QVERIFY(same(drawn(log, plain, surface("log10(x)*0.7+y*0.3")), expected));
        QVERIFY(same(drawn(plain, log, surface("x*0.7+log10(y)*0.3")), expected));
        QVERIFY(same(drawn(log, log, surface("log10(x)*0.7+log10(y)*0.3")), expected));
        // the values are 4 times smaller, or 10 times larger, than on the axis
        const QString scaled = range(0, 2, "Set('datascale', 4.0)\n");
        const QString scaledLog = range(1, 100, "Set('log', True)\nSet('datascale', 0.1)\n");
        QVERIFY(same(drawn(scaled, scaledLog, surface("x*4*0.7+log10(y/10)*0.3")), expected));
        // lines
        const auto line = drawn(plain, plain, function("y,z=fns(x)", "y", "x", "x*0.5"));
        QVERIFY(same(drawn(log, plain, function("y,z=fns(x)", "y", "log10(x)", "log10(x)*0.5")),
                     line));
        QVERIFY(same(drawn(scaled, plain, function("y,z=fns(x)", "y", "x*4", "x*2")), line));
        QVERIFY(same(drawn(scaledLog, plain,
                           function("y,z=fns(x)", "y", "log10(x/10)", "log10(x/10)*0.5")),
                     line));
        // (plan §7.6) functions of the document, over their own domain or not
        const auto own = [&](const char* definition, const QString& f) {
            return QString::fromUtf8(definition) + QLatin1Char('\n') + f;
        };
        const char* plane = "SetFunction('fn', 'x*c + y*0.3', over=['x', 'y'], params={'c': 0.7})";
        QVERIFY(same(drawn(plain, plain, own(plane, surface("fn"))), expected));
        QVERIFY(same(drawn(plain, plain, own("SetFunction('fn', ['x', 'x*0.5'])",
                                             function("y,z=fns(x)", "y", "fn"))),
                     line));
        const auto part = drawn(plain, plain, own("SetFunction('fn', 'x*0.7 + y*0.3', "
                                                  "over=['x', 'y'], domain={'x': [0, 1]})",
                                                  surface("fn")));
        QVERIFY(meanDiff(part, expected) > 1);
        // a surface through points (u, v)
        const auto points = [&](const char* x, const char* y, const char* z) {
            return QStringLiteral("Add('function3d', name='f', autoadd=False)\nTo('f')\n"
                                  "Set('mode', 'x,y,z=fns(u,v)')\nSet('fnx', '%1')\n"
                                  "Set('fny', '%2')\nSet('fnz', '%3')\n"
                                  "Set('Line/color', 'red')\nSet('GridLine/color', 'red')\n")
                .arg(QLatin1String(x), QLatin1String(y), QLatin1String(z));
        };
        QVERIFY(same(drawn(plain, plain, points("u*2", "v*2", "u*1.4 + v*0.6")), expected));
        QVERIFY(same(drawn(plain, plain, points("u", "v*2", "u*0.7 + v*0.6")), part));
        QVERIFY(same(drawn(plain, plain,
                           own("SetFunction('fn', ['p', 'q', 'p*0.7 + q*0.3'], over=['p', 'q'], "
                               "domain={'p': [0, 2], 'q': [0, 2]})",
                               points("fn", "", ""))),
                     expected));
#endif
        // volumes: 8 boxes
        const auto volume = [](const char* x1, const char* x2) {
            return QStringLiteral("Add('volume3d', name='v', autoadd=False)\nTo('v')\n"
                                  "Set('xData', [%1, %2, %1, %2, %1, %2, %1, %2])\n"
                                  "Set('yData', [0.5, 0.5, 1.5, 1.5, 0.5, 0.5, 1.5, 1.5])\n"
                                  "Set('zData', [0.5, 0.5, 0.5, 0.5, 1.5, 1.5, 1.5, 1.5])\n"
                                  "Set('DataColor/points', [0, 1, 2, 3, 4, 5, 6, 7])\n")
                .arg(QLatin1String(x1), QLatin1String(x2));
        };
        const char *low = "3.1622776601683795", *high = "31.622776601683793";
        const auto boxes = drawn(plain, plain, volume("0.5", "1.5"));
        QVERIFY(same(drawn(log, plain, volume(low, high)), boxes));
        QVERIFY(same(drawn(range(0, 2, "Set('datascale', 4.0)\n"), plain, volume("0.125", "0.375")),
                     boxes));
        QVERIFY(same(drawn(range(1, 100, "Set('log', True)\nSet('datascale', 0.1)\n"), plain,
                           volume("31.622776601683795", "316.22776601683793")),
                     boxes));
    }

    // Veusz Scene3D, Graph3D, Axis3D: the graph's box and axes with their
    // labels; axes whose range a plotter sets are not drawn while the
    // plotter is not
    void scene3D() {
        const QString script = QStringLiteral(
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('scene3d', name='s', autoadd=False)\nTo('s')\n"
            "Add('graph3d', name='g', autoadd=False)\nTo('g')\n"
            "Add('axis3d', name='x', autoadd=False)\nTo('x')\nSet('label', 'Xlabel')\nTo('..')\n"
            "Add('axis3d', name='y', autoadd=False)\nTo('y')\nSet('direction', 'y')\nTo('..')\n"
            "Add('axis3d', name='z', autoadd=False)\nTo('z')\nSet('direction', 'z')\n"
            "Set('min', 0.0)\nSet('max', 1.0)\nTo('..')\n");
        auto texts = [](const RenderResult& r) {
            QStringList out;
            for (const Item& item : r.list.items())
                if (const auto* t = std::get_if<TextItem>(&item))
                    out << t->text;
            return out;
        };
        Document doc;
        QVERIFY(loadCommandScript(doc, script).ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.skippedTypes, QStringList{});
        QVERIFY(texts(r).contains(QStringLiteral("Xlabel")));
        QVERIFY(texts(r).contains(QStringLiteral("0.4")));
        int strokes = 0;
        for (const Item& item : r.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke)
                ++strokes;
        QVERIFY(strokes >= 12); // (at least the border's edges)

        // Veusz Point3D: markers at the points, whose data set the ranges
        // of the automatic axes (x and y here; z is 0 to 1)
        Document points;
        QVERIFY(
            loadCommandScript(
                points, script + QStringLiteral("Add('point3d', name='p', autoadd=False)\nTo('p')\n"
                                                "Set('xData', [0.0, 5.0, 10.0])\n"
                                                "Set('yData', [1.0, 2.0, 3.0])\n"
                                                "Set('zData', [0.1, 0.5, 2.0])\n"
                                                "Set('marker', 'square')\n"
                                                "Set('MarkerFill/color', 'red')\n"))
                .ok);
        const RenderResult rp = renderTest(points, *pages(points)[0]);
        QCOMPARE(rp.skippedTypes, QStringList{});
        int markers = 0;
        for (const Item& item : rp.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->fill->color == QColor(Qt::red))
                ++markers;
        QCOMPARE(markers, 2); // (the point outside the z range is clipped)
        QVERIFY(texts(rp).contains(QStringLiteral("8")));
        QVERIFY(texts(rp).contains(QStringLiteral("2.5")));

        // (D23) hidden axes are not drawn, but still place the points; Veusz
        // draws them
        const QImage shown = renderImage(rp.list, 100, Qt::white);
        const QStringList axes{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")};
        CommandInterface pi(points);
        for (const QString& a : axes)
            pi.Set(QStringLiteral("/page1/s/g/%1/hide").arg(a), true);
        const RenderResult hidden = renderTest(points, *pages(points)[0]);
        QCOMPARE(hidden.skippedTypes, QStringList{});
        QCOMPARE(texts(hidden), QStringList{});
        const QImage without = renderImage(hidden.list, 100, Qt::white);
        QVERIFY(meanDiff(without, shown) > 0.1);
        // as with each part of the axes hidden
        for (const QString& a : axes) {
            pi.Set(QStringLiteral("/page1/s/g/%1/hide").arg(a), false);
            for (const char* part : {"Line", "MajorTicks", "MinorTicks", "TickLabels", "Label"})
                pi.Set(QStringLiteral("/page1/s/g/%1/%2/hide").arg(a, QLatin1String(part)), true);
        }
        QCOMPARE(meanDiff(without,
                          renderImage(renderTest(points, *pages(points)[0]).list, 100, Qt::white)),
                 0.0);

        // Veusz Function3D: a surface z=fn(x,y) over the x and y axes sets
        // the range of z (which needs x's and y's first); a line
        // x,y,z=fns(t) in the plotter's automatic colour
        Document function;
        QVERIFY(loadCommandScript(
                    function,
                    QString(script).replace(QStringLiteral("Set('min', 0.0)\nSet('max', 1.0)\n"),
                                            QString()) +
                        QStringLiteral("Add('function3d', name='f', autoadd=False)\nTo('f')\n"
                                       "Set('mode', 'z=fn(x,y)')\nSet('fnz', 'x*y*10')\n"
                                       "Set('Surface/hide', True)\nSet('GridLine/color', 'red')\n"
                                       "To('..')\n"
                                       "Add('function3d', name='l', autoadd=False)\nTo('l')\n"
                                       "Set('fnx', 't')\nSet('fny', 't')\nSet('fnz', 't')\n"))
                    .ok);
        const RenderResult rf = renderTest(function, *pages(function)[0]);
#ifdef FEUSZ_WITH_PYTHON
        QCOMPARE(rf.skippedTypes, QStringList{});
        QVERIFY(texts(rf).contains(QStringLiteral("10"))); // (z: 0 to 10)
        int grid = 0, line = 0;
        const QColor autoColor = Context(function, {}).color(QStringLiteral("theme2"));
        for (const Item& item : rf.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                grid += p->stroke->color == QColor(Qt::red);
                line += p->stroke->color == autoColor;
            }
        QVERIFY(grid > 20 && line > 0);
#else
        QCOMPARE(rf.skippedTypes,
                 (QStringList{QStringLiteral("axis3d (range from function3d)"),
                              QStringLiteral("function3d (on an axis not drawn)")}));
#endif

        // Veusz Volume3D: a box around each point, coloured by its value
        // (grey map, opaque); its points set the ranges of x and y
        Document volume;
        QVERIFY(loadCommandScript(
                    volume,
                    script + QStringLiteral("Add('volume3d', name='v', autoadd=False)\nTo('v')\n"
                                            "Set('xData', [0.0, 4.0, 0.0, 4.0])\n"
                                            "Set('yData', [0.0, 0.0, 3.0, 3.0])\n"
                                            "Set('zData', [0.25, 0.25, 0.75, 0.75])\n"
                                            "Set('DataColor/points', [0.0, 1.0, 2.0, 3.0])\n"
                                            "Set('DataColor/max', 3.0)\n"
                                            "Set('transparency', 0)\n"))
                    .ok);
        const RenderResult rv = renderTest(volume, *pages(volume)[0]);
        QCOMPARE(rv.skippedTypes, QStringList{});
        QVERIFY(texts(rv).contains(QStringLiteral("2.5")));
        QVERIFY(texts(rv).contains(QStringLiteral("3")));
        int grey = 0;
        for (const Item& item : rv.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->fill) {
                const QColor c = p->fill->color;
                grey += c.red() == c.green() && c.green() == c.blue() && c.alpha() == 255;
            }
        QVERIFY(grey >= 4 * 2); // (at least two faces of each box)

        // Veusz Surface3D: a mesh of the 2D dataset's values over its
        // pixel edges (x 0 to 4, y 0 to 2); its values set z's range
        Document surface;
        QVERIFY(loadCommandScript(
                    surface,
                    QString(script).replace(QStringLiteral("Set('min', 0.0)\nSet('max', 1.0)\n"),
                                            QString()) +
                        QStringLiteral("To('/')\n"
                                       "SetData2D('d', [[1.0, 2.0], [3.0, 5.0]], "
                                       "xrange=(0, 4), yrange=(0, 2))\n"
                                       "To('/page1/s/g')\n"
                                       "Add('surface3d', name='s', autoadd=False)\nTo('s')\n"
                                       "Set('data', 'd')\nSet('Surface/color', 'red')\n"))
                    .ok);
        const RenderResult rs = renderTest(surface, *pages(surface)[0]);
        QCOMPARE(rs.skippedTypes, QStringList{});
        QVERIFY(texts(rs).contains(QStringLiteral("4")));
        QVERIFY(texts(rs).contains(QStringLiteral("5")));
        bool red = false;
        for (const Item& item : rs.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->fill)
                red = red || (p->fill->color.red() > p->fill->color.green() &&
                              p->fill->color.red() > p->fill->color.blue());
        QVERIFY(red); // (lit, so not exactly red)
    }

    void nonOrthGraphs() {
        const double w = 100 * 72 / 25.4, c = w / 2;
        auto markers = [](const RenderResult& page) {
            std::vector<QPointF> out;
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->fill && p->fill->color == QColor(Qt::red))
                    out.push_back(p->path.boundingRect().center());
            return out;
        };
        const QString start =
            QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                           "Add('page', name='page1', autoadd=False)\nTo('page1')\n");
        const QString margins =
            QStringLiteral("Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                           "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n");
        const QString point =
            QStringLiteral("Add('nonorthpoint', name='p', autoadd=False)\nTo('p')\n"
                           "Set('data1', [%1])\nSet('data2', [%2])\nSet('marker', 'square')\n"
                           "Set('MarkerFill/color', 'red')\nSet('PlotLine/hide', True)\n");

        // radius 1 of 2 at 90 degrees (anticlockwise from the right): up
        Document polar;
        QVERIFY(loadCommandScript(
                    polar, start +
                               QStringLiteral("Add('polar', name='g', autoadd=False)\n"
                                              "To('g')\nSet('maxradius', 2.0)\n") +
                               margins + point.arg(QStringLiteral("1.0"), QStringLiteral("90.0")))
                    .ok);
        const RenderResult p = renderTest(polar, *pages(polar)[0]);
        QCOMPARE(p.skippedTypes, QStringList{});
        auto pm = markers(p);
        QCOMPARE(pm.size(), size_t(1));
        QVERIFY(std::abs(pm[0].x() - c) < 1e-6);
        QVERIFY(std::abs(pm[0].y() - (c - c / 2)) < 1e-6);
        // the spoke labels go anticlockwise too: 90° at the top
        bool label = false;
        for (const Item& item : p.list.items())
            if (const auto* t = std::get_if<TextItem>(&item); t && t->text == QStringLiteral("90°"))
                label = t->origin.y() < c / 4;
        QVERIFY(label);

        // equal fractions: the centre of the triangle (as tall as it can
        // be in the square)
        Document ternary;
        QVERIFY(loadCommandScript(ternary,
                                  start +
                                      QStringLiteral("Add('ternary', name='g', autoadd=False)\n"
                                                     "To('g')\n") +
                                      margins +
                                      point.arg(100. / 3, 0, 'g', 17).arg(100. / 3, 0, 'g', 17))
                    .ok);
        const RenderResult t = renderTest(ternary, *pages(ternary)[0]);
        QCOMPARE(t.skippedTypes, QStringList{});
        auto tm = markers(t);
        QCOMPARE(tm.size(), size_t(1));
        const double height = std::sqrt(3.) * c;
        QVERIFY(std::abs(tm[0].x() - c) < 1e-6);
        QVERIFY(std::abs(tm[0].y() - (c + height / 2 - height / 3)) < 1e-6);
    }

    // Feusz' contour tracer: lines through the crossings of the grid's
    // edges, higher values on their left; bands as outlines
    void contourTracer() {
        auto area = [](const ContourLine& l) {
            double a = 0;
            for (size_t i = 0; i + 1 < l.size(); ++i)
                a += l[i].x() * l[i + 1].y() - l[i + 1].x() * l[i].y();
            return a / 2;
        };
        // a peak in the middle: a closed diamond, anticlockwise
        const ContourTracer peak({0, 1, 2}, {0, 1, 2}, {{0, 0, 0}, {0, 2, 0}, {0, 0, 0}});
        const auto loops = peak.lines(1);
        QCOMPARE(loops.size(), size_t(1));
        QCOMPARE(loops[0].size(), size_t(5));
        QCOMPARE(loops[0].front(), loops[0].back());
        QVERIFY(std::abs(area(loops[0]) - 0.5) < 1e-12);
        for (const QPointF& p : loops[0])
            QVERIFY(std::abs(std::abs(p.x() - 1) + std::abs(p.y() - 1) - 0.5) < 1e-12);

        // a slope: an open line where z is 0.5, going down with z > 0.5
        // on its left
        const ContourTracer slope({0, 1, 2}, {0, 1}, {{0, 1, 2}, {0, 1, 2}});
        const auto open = slope.lines(0.5);
        QCOMPARE(open.size(), size_t(1));
        QCOMPARE(open[0], (ContourLine{{0.5, 1}, {0.5, 0}}));
        QVERIFY(slope.lines(3).empty());

        // the band 0.5 <= z < 1.5 of the slope: the strip 0.5 <= x <= 1.5
        const auto band = slope.band(0.5, 1.5);
        QCOMPARE(band.size(), size_t(1));
        QVERIFY(std::abs(std::abs(area(band[0])) - 1) < 1e-12);
        for (const QPointF& p : band[0])
            QVERIFY(p.x() >= 0.5 && p.x() <= 1.5 && p.y() >= 0 && p.y() <= 1);

        // cells with missing values are left out
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const ContourTracer holed({0, 1, 2}, {0, 1}, {{0, 1, 2}, {0, nan, 2}});
        QVERIFY(holed.lines(0.5).empty());
        QVERIFY(holed.band(0.5, 1.5).empty());

        // a level the values only reach: the line runs along them
        const ContourTracer floor({0, 1, 2}, {0, 1}, {{0, 1, 2}, {0, 1, 2}});
        const auto edge = floor.lines(0);
        QCOMPARE(edge.size(), size_t(1));
        QCOMPARE(edge[0], (ContourLine{{0, 1}, {0, 0}}));
    }

    // fills end where the lines are, also in saddles and where values are
    // equal to a level, and cover everything once
    void contourFillsMeetLines() {
        using Segment = std::array<double, 4>;
        const auto segments = [](const std::vector<ContourLine>& lines) {
            std::map<Segment, int> out;
            for (const ContourLine& l : lines)
                for (size_t i = 0; i + 1 < l.size(); ++i)
                    if (l[i] != l[i + 1])
                        ++out[{l[i].x(), l[i].y(), l[i + 1].x(), l[i + 1].y()}];
            return out;
        };
        const auto reversed = [](const Segment& s) { return Segment{s[2], s[3], s[0], s[1]}; };
        const auto border = [](const Segment& s) {
            return (s[0] == s[2] && (s[0] == 0 || s[0] == 5)) ||
                   (s[1] == s[3] && (s[1] == 0 || s[1] == 5));
        };
        const auto area = [](const std::vector<ContourLine>& lines) {
            double a = 0;
            for (const ContourLine& l : lines)
                for (size_t i = 0; i + 1 < l.size(); ++i)
                    a += l[i].x() * l[i + 1].y() - l[i + 1].x() * l[i].y();
            return a / 2;
        };
        std::mt19937 random(1);
        int missing = 0, gaps = 0;
        for (int run = 0; run < 300; ++run) {
            // (whole numbers, for many ties and saddles; or any)
            std::vector<double> x, y;
            for (int i = 0; i < 6; ++i) {
                x.push_back(i);
                y.push_back(i);
            }
            std::vector<std::vector<double>> z(6, std::vector<double>(6));
            for (auto& row : z)
                for (double& v : row)
                    v = run % 2 ? double(random() % 5) : double(random() % 100000) / 25000;
            const ContourTracer tracer(x, y, z);
            const std::vector<double> levels{0, 1, 2, 3, 4};
            double total = 0;
            for (size_t k = 0; k + 1 < levels.size(); ++k) {
                const auto band = tracer.band(levels[k], levels[k + 1], k == 0);
                total += area(band);
                const auto edges = segments(band);
                for (size_t side = k == 0 ? 1 : 0; side < 2; ++side) {
                    const auto line = segments(tracer.lines(levels[k + side]));
                    for (const auto& [s, count] : line)
                        // (a line there and back has the same fill on both
                        // sides; one along the border has none outside)
                        if (!line.count(reversed(s)) && !edges.count(s) &&
                            !edges.count(reversed(s)) && !border(s))
                            ++missing;
                }
            }
            gaps += std::abs(total - 25) > 1e-9;
        }
        QCOMPARE(missing, 0);
        QCOMPARE(gaps, 0);
    }

    // levels that cannot be are left out
    void contourLevelsInvalid() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("contour"));
        ci.To(QStringLiteral("contour1"));
        ci.Set(QStringLiteral("SubLines/hide"), false);
        const Widget& c = *doc.resolveWidget(doc.root(), QStringLiteral("/page1/graph1/contour1"));
        const auto levels = [&](const char* scaling, double min, double max) {
            ci.Set(QStringLiteral("scaling"), QString::fromLatin1(scaling));
            const ContourLevels l = contourLevels(c, min, max);
            std::vector<double> all = l.levels;
            all.insert(all.end(), l.sublevels.begin(), l.sublevels.end());
            return all;
        };
        for (const char* scaling : {"linear", "log", "sqrt", "squared"}) {
            QCOMPARE(levels(scaling, 1, 10).size(), size_t(21));
            for (const auto& [min, max] : {std::pair{-1., 10.}, std::pair{10., 1.}, std::pair{0., 0.},
                                           std::pair{-1e308, 1e308}, std::pair{10., -1.}})
                for (double v : levels(scaling, min, max))
                    QVERIFY(std::isfinite(v));
        }
    }

    // a contour plot: its levels (Veusz calculateLevels()) traced on the
    // dataset's pixel centres, one line per level here
    void contours() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral(
                         "SetData2D('z', [[0.0, 1.0, 2.0], [0.0, 1.0, 2.0]], xrange=(0, 3), "
                         "yrange=(0, 2))\n"
                         "Set('width', '10cm')\nSet('height', '5cm')\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                         "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                         "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                         "Add('axis', name='x', autoadd=False)\nTo('x')\nSet('autoRange', "
                         "'exact')\nTo('..')\n"
                         "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                         "Set('direction', 'vertical')\nSet('autoRange', 'exact')\nTo('..')\n"
                         "Add('contour', name='c', autoadd=False)\nTo('c')\n"
                         "Set('data', 'z')\nSet('numLevels', 3)\nSet('min', 0.5)\nSet('max', 1.5)\n"
                         "Set('Lines/lines', [('solid', '1pt', 'red', False)])\n"))
                .ok);
        const Widget& c = *pages(doc)[0]->children()[0]->children()[2];
        const ContourLevels lev = contourLevels(c, 0, 2);
        QCOMPARE(lev.levels, (std::vector<double>{0.5, 1.0, 1.5}));
        QVERIFY(lev.sublevels.empty());

        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        // pixel centres 0.5, 1.5, 2.5 across 3 x units: vertical lines at
        // x = 1, 1.5 and 2 units
        const double w = 100 * 72 / 25.4;
        std::vector<double> xs;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->stroke && p->stroke->color == QColor(Qt::red)) {
                const QRectF b = p->path.boundingRect();
                QVERIFY(b.width() < 1e-9);
                xs.push_back(b.left());
            }
        QCOMPARE(xs.size(), size_t(3));
        QVERIFY(std::abs(xs[0] - w / 3) < 1e-6);
        QVERIFY(std::abs(xs[1] - w / 2) < 1e-6);
        QVERIFY(std::abs(xs[2] - w * 2 / 3) < 1e-6);
    }

    // (Feusz, dataset hierarchy H3) graphs of the same plots with other
    // data scopes draw other data; strictly (not the top level's); the
    // axes' ranges from the data in each scope
    void dataScopes() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData('run1/x', [1, 2])\nSetData('run1/y', [3, 4])\n"
                             "SetData('run2/x', [5, 6, 7])\nSetData('run2/y', [8, 9, 10])\n"
                             "SetData('x', [100])\nSetData('y', [200])\n"
                             "Add('page', name='p', autoadd=False)\nTo('p')\n"
                             "Add('graph', name='g1', autoadd=False)\nTo('g1')\n"
                             "Set('dataScope', 'run1')\n"
                             "Add('axis', name='x', autoadd=False)\n"
                             "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                             "Set('direction', 'vertical')\nTo('..')\n"
                             "Add('xy', name='xy', autoadd=False)\nTo('xy')\n"
                             "Set('xData', 'x')\nSet('yData', 'y')\nTo('..')\n"
                             "Add('xy', name='top', autoadd=False)\nTo('top')\n"
                             "Set('xData', '/x')\nSet('yData', '../y')\nTo('..')\nTo('..')\n"
                             "CloneWidget('/p/g1', '/p', 'g2')\nTo('g2')\n"
                             "Set('dataScope', 'run2')\nTo('..')\n"
                             "CloneWidget('/p/g1', '/p', 'g3')\nTo('g3')\n"
                             "Set('dataScope', 'run3')\n"))
                    .ok);
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        std::map<QString, std::pair<std::vector<double>, std::vector<double>>> plotted;
        for (const PickSet& s : r.pickSets)
            plotted[s.path] = {s.x, s.y};
        using V = std::vector<double>;
        QCOMPARE(plotted[QStringLiteral("/p/g1/xy")].first, (V{1, 2}));
        QCOMPARE(plotted[QStringLiteral("/p/g1/xy")].second, (V{3, 4}));
        QCOMPARE(plotted[QStringLiteral("/p/g2/xy")].first, (V{5, 6, 7}));
        QCOMPARE(plotted[QStringLiteral("/p/g2/xy")].second, (V{8, 9, 10}));
        // absolute and relative names out of the scope
        QCOMPARE(plotted[QStringLiteral("/p/g1/top")].first, (V{100}));
        QCOMPARE(plotted[QStringLiteral("/p/g2/top")].second, (V{200}));
        // (a folder that is not there: nothing, not the top level's)
        QVERIFY(plotted[QStringLiteral("/p/g3/xy")].first.empty());
    }

    // Veusz mml_re: MathML text (not drawn yet, rather than as markup)
    void mathML() {
        QVERIFY(isMathML(QStringLiteral(" <math display='block'>\n<mi>x</mi></math >\n")));
        QVERIFY(!isMathML(QStringLiteral("x <math><mi>x</mi></math>")));
        QVERIFY(!isMathML(QStringLiteral("<math><mi>x</mi>")));
    }

    // Veusz _StdRenderer: "%{{ expr }}%" in text is replaced by the value
    // of expr, with Veusz' text functions; untrusted documents' expressions
    // must pass the allow-list
    void textExpressions() {
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral("SetData('a', [1.0, 5.0, 2.0])\n"
                                                      "Set('width', '15cm')\n"))
                    .ok);
        doc.setFileName(QDir(QDir::tempPath()).filePath(QStringLiteral("a_b.vsz")));
        QCOMPARE(expandTextExpressions(doc, QStringLiteral("plain")), QStringLiteral("plain"));
#ifdef FEUSZ_WITH_PYTHON
        QVERIFY(canExpandTextExpressions());
        auto expand = [&](const char* t) {
            return expandTextExpressions(doc, QString::fromUtf8(t));
        };
        QCOMPARE(expand("x %{{ 1 + 2 }}% y %{{max(DATA('a'))}}%"), QStringLiteral("x 3 y 5.0"));
        QCOMPARE(expand("%{{ SETTING('/width') }}%"), QStringLiteral("15cm"));
        // BASENAME() and ESCAPE() give text for the markup: _ ^ {} [] and
        // \ escaped (Veusz latexEscape())
        QCOMPARE(expand("%{{ BASENAME() }}%"), QStringLiteral("a\\_b.vsz"));
        QCOMPARE(expand("%{{ ESCAPE('\\\\x^') }}%"), QStringLiteral("{\\backslash}x\\^"));
        QVERIFY(
            expand("%{{ DATA('nothing') }}%").startsWith(QStringLiteral("* Evaluation error: ")));
        // not allowed in an untrusted document: attribute access
        QVERIFY(!doc.isTrusted());
        QCOMPARE(expand("%{{ ''.join }}%"), QStringLiteral("* Evaluation error *"));
        QCOMPARE(expand("%{{ ( }}%"), QStringLiteral("* Evaluation error *"));
#else
        QVERIFY(!canExpandTextExpressions());
#endif
    }

    // function axes: values are a function of t, the value of a linked
    // axis or a free variable spread evenly over the axis (t**2 is
    // monotonic, as Veusz requires, only from t = 0)
    void functionAxes() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral(
                         "Set('width', '10cm')\nSet('height', '5cm')\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                         "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                         "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                         "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                         "Set('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
                         "Add('axis-function', name='f', autoadd=False)\nTo('f')\n"
                         "Set('linked', True)\nSet('linkedaxis', 'x')\nSet('function', 't**2')\n"
                         "Set('mint', 0.0)\nSet('otherPosition', 1.0)\nTo('..')\n"
                         "Add('axis-function', name='g', autoadd=False)\nTo('g')\n"
                         "Set('direction', 'vertical')\nSet('function', 't**2')\nSet('mint', 0.0)\n"
                         "Set('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                         "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                         "Set('xAxis', 'f')\nSet('yAxis', 'g')\n"
                         "Set('xData', [0.25, 1.0])\nSet('yData', [0.25, 1.0])\n"
                         "Set('marker', 'square')\nSet('PlotLine/hide', True)\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
#ifdef FEUSZ_WITH_PYTHON
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<QPointF> centres;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->path.boundingRect().width() < 20)
                centres.push_back(p->path.boundingRect().center());
        QCOMPARE(centres.size(), size_t(2));
        // f = t**2 of x: 0.25 at x = 0.5, 1 at x = 1; g: t from 0 to 2
        // over the height
        const double cm = 720.0 / 25.4;
        auto near = [](double a, double b) { return std::abs(a - b) < 0.05; };
        QVERIFY(near(centres[0].x(), 2.5 * cm));
        QVERIFY(near(centres[0].y(), 3.75 * cm));
        QVERIFY(near(centres[1].x(), 5 * cm));
        QVERIFY(near(centres[1].y(), 2.5 * cm));
#else
        QVERIFY(page.skippedTypes.contains(QStringLiteral("axis-function (needs Python)")));
#endif
    }

    // an image of a 2D dataset: small ones as a box per pixel (row 0 at
    // the bottom), larger ones as a bitmap over the data's range
    void images() {
        const QString graph = QStringLiteral(
            "Set('width', '10cm')\nSet('height', '5cm')\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\nTo('x')\n"
            "Set('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
            "Add('image', name='image1', autoadd=False)\nTo('image1')\n"
            "Set('data', 'img')\nSet('colorMap', 'grey')\n");
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral("SetData2D('img', [[0.0, 1.0], [2.0, 3.0]], "
                                                      "xrange=(0, 2), yrange=(0, 2))\n") +
                                           graph)
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::map<int, QRectF> boxes; // grey level -> box
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->stroke && p->stroke->color == p->fill->color)
                boxes[p->fill->color.red()] = p->path.boundingRect();
        QCOMPARE(boxes.size(), size_t(4));
        QVERIFY(boxes.count(0) && boxes.count(85) && boxes.count(170) && boxes.count(255));
        // 0 at the bottom left, 1 to its right, 2 above it
        QVERIFY(std::abs(boxes[85].left() - boxes[0].right()) < 1e-9);
        QVERIFY(std::abs(boxes[170].bottom() - boxes[0].top()) < 1e-9);
        QVERIFY(std::abs(boxes[255].left() - boxes[170].right()) < 1e-9);

        // 40 x 40 values: a bitmap
        QStringList rows;
        for (int y = 0; y < 40; ++y) {
            QStringList row;
            for (int x = 0; x < 40; ++x)
                row << QString::number(x + y) + QStringLiteral(".0");
            rows << QLatin1Char('[') + row.join(QStringLiteral(", ")) + QLatin1Char(']');
        }
        Document big;
        QVERIFY(loadCommandScript(
                    big, QStringLiteral("SetData2D('img', [") + rows.join(QStringLiteral(", ")) +
                             QStringLiteral("], xrange=(0, 2), yrange=(0, 2))\n") + graph)
                    .ok);
        const RenderResult page2 = renderTest(big, *pages(big)[0]);
        QCOMPARE(page2.skippedTypes, QStringList{});
        std::vector<const ImageItem*> images;
        for (const Item& item : page2.list.items())
            if (const auto* im = std::get_if<ImageItem>(&item))
                images.push_back(im);
        QCOMPARE(images.size(), size_t(1));
        QCOMPARE(images[0]->image.size(), QSize(40, 40));
        QCOMPARE(images[0]->image.pixelColor(0, 39), QColor(0, 0, 0));       // bottom left
        QCOMPARE(images[0]->image.pixelColor(39, 0), QColor(255, 255, 255)); // top right
        // over the whole graph (the axes are the data's range)
        QVERIFY(images[0]->target.width() > 200 && images[0]->target.height() > 50);
    }

    // review 9eb892f #3: on a log colour scale, values that are not
    // positive are transparent (as in Veusz) and the rest keep their
    // colours; the export says why
    void logScaledImages() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData2D('img', [[0.0, 1.0], [10.0, 100.0]], xrange=(0, 2), "
                             "yrange=(0, 2))\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                             "Add('axis', name='x', autoadd=False)\n"
                             "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                             "Set('direction', 'vertical')\nTo('..')\n"
                             "Add('image', name='image1', autoadd=False)\nTo('image1')\n"
                             "Set('data', 'img')\nSet('colorMap', 'grey')\n"
                             "Set('colorScaling', 'log')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        std::set<int> levels;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->stroke && p->stroke->color == p->fill->color)
                levels.insert(p->fill->color.red());
        // 1, 10 and 100 over the decades 1 to 100: black, mid grey, white
        QCOMPARE(levels, (std::set<int>{0, 127, 255}));
        QVERIFY2(page.warnings.join(QLatin1Char('\n')).contains(QLatin1String("not positive")),
                 qPrintable(page.warnings.join(QLatin1Char('\n'))));
    }

    // review 9eb892f #12: a cancelled rendering stops and says so
    void cancelledRender() {
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral("Add('page', name='page1', autoadd=False)\n"
                                                      "To('page1')\nAdd('graph')\n"))
                    .ok);
        std::atomic<bool> cancel{true};
        RenderOptions options;
        options.cancel = &cancel;
        const RenderResult r = renderPage(doc, *pages(doc)[0], options);
        QVERIFY(r.cancelled);
        QVERIFY(r.list.isEmpty());
        cancel = false;
        const RenderResult full = renderPage(doc, *pages(doc)[0], options);
        QVERIFY(!full.cancelled && full.error.isEmpty() && !full.list.isEmpty());
    }

    // review 9eb892f #13: infinite values do not stretch an automatic
    // range (to 1e100); the finite ones set it
    void infiniteAutoRange() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData('x', [1.0, 2.0, 3.0])\nSetData('y', [1.0, inf, 2.0])\n"
                             "Set('width', '10cm')\nSet('height', '5cm')\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                             "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                             "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                             "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                             "Set('autoRange', 'exact')\nTo('..')\n"
                             "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                             "Set('direction', 'vertical')\nSet('autoRange', 'exact')\nTo('..')\n"
                             "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                             "Set('xData', 'x')\nSet('yData', 'y')\nSet('PlotLine/hide', True)\n"
                             "Set('MarkerFill/color', 'blue')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        const double h = 50 * 72 / 25.4;
        std::vector<double> ys;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->fill->color == QColor(Qt::blue))
                ys.push_back(p->path.boundingRect().center().y());
        // 1 at the bottom, 2 at the top
        QCOMPARE(ys.size(), size_t(2));
        QVERIFY(std::abs(ys[0] - h) < 1e-6);
        QVERIFY(std::abs(ys[1]) < 1e-6);
    }

    // Veusz drawNonlinearImage(): on a log axis, resample-pixels maps the
    // pixels to a linear bitmap (each output pixel the input pixel at its
    // centre), cropped to the graph; resample-smooth scales one rendered
    // at a quarter of the size
    void nonlinearResampledImages() {
        const QString script = QStringLiteral(
            "SetData2D('img', [[0.0, 1.0, 2.0, 3.0]], xedge=[1.0, 10.0, 100.0, 1000.0, "
            "10000.0], yedge=[0.0, 1.0])\n"
            "Set('width', '10cm')\nSet('height', '5cm')\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\nTo('x')\n"
            "Set('log', True)\nSet('min', 1.0)\nSet('max', %2)\nTo('..')\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
            "Add('image', name='image1', autoadd=False)\nTo('image1')\n"
            "Set('data', 'img')\nSet('colorMap', 'grey')\nSet('drawMode', '%1')\n");
        auto images = [&](const QString& mode, const QString& xmax) {
            Document doc;
            std::vector<ImageItem> out;
            if (!loadCommandScript(doc, script.arg(mode, xmax)).ok)
                return out;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            if (!page.skippedTypes.isEmpty())
                return out;
            for (const Item& item : page.list.items())
                if (const auto* im = std::get_if<ImageItem>(&item))
                    out.push_back(*im);
            return out;
        };
        // the axis to 1000: not cropped (Veusz trimGrid() keeps the last
        // pixel when the axis ends on its edge), four equal quarters
        const auto pixels = images(QStringLiteral("resample-pixels"), QStringLiteral("1000.0"));
        QCOMPARE(pixels.size(), size_t(1));
        const QImage& im = pixels[0].image;
        QCOMPARE(QSizeF(im.size()), pixels[0].target.size());
        const int w = im.width(), y = im.height() / 2;
        QVERIFY(w > 200);
        QCOMPARE(im.pixelColor(w / 8, y), QColor(0, 0, 0));
        QCOMPARE(im.pixelColor(3 * w / 8, y), QColor(85, 85, 85));
        QCOMPARE(im.pixelColor(5 * w / 8, y), QColor(170, 170, 170));
        QCOMPARE(im.pixelColor(7 * w / 8, y), QColor(255, 255, 255));
        QCOMPARE(im.pixelColor(w / 4 - 2, y), QColor(0, 0, 0));
        QCOMPARE(im.pixelColor(w / 4 + 2, y), QColor(85, 85, 85));

        for (const QString& mode : {QStringLiteral("resample-pixels"),
                                    QStringLiteral("resample-smooth")}) {
            Document reversed;
            QString input = script.arg(mode, QStringLiteral("1.0"));
            input.replace(QStringLiteral("Set('min', 1.0)"), QStringLiteral("Set('min', 10000.0)"));
            QVERIFY(loadCommandScript(reversed, input).ok);
            const auto page = renderTest(reversed, *pages(reversed).front());
            QImage reversedImage;
            for (const auto& item : page.list.items())
                if (const auto* image = std::get_if<ImageItem>(&item))
                    reversedImage = image->image;
            QVERIFY(!reversedImage.isNull());
            for (int i = 0; i < 4; ++i)
                QCOMPARE(reversedImage.pixelColor((2 * i + 1) * reversedImage.width() / 8,
                                                  reversedImage.height() / 2).red(), 255 - i * 85);
        }

        // to 100: cropped to the two pixels within the graph
        const auto cropped = images(QStringLiteral("resample-pixels"), QStringLiteral("100.0"));
        QCOMPARE(cropped.size(), size_t(1));
        const QImage& ic = cropped[0].image;
        // (the graph is 3/4 of the uncropped image, which runs a pixel past it)
        QVERIFY(std::abs(cropped[0].target.width() - pixels[0].target.width() * 3 / 4) < 2);
        QCOMPARE(ic.pixelColor(ic.width() / 4, y), QColor(0, 0, 0));
        QCOMPARE(ic.pixelColor(3 * ic.width() / 4, y), QColor(85, 85, 85));

        const auto smooth = images(QStringLiteral("resample-smooth"), QStringLiteral("1000.0"));
        QCOMPARE(smooth.size(), size_t(1));
        QCOMPARE(smooth[0].target, pixels[0].target);
        QCOMPARE(smooth[0].image.size(), im.size());
        QCOMPARE(smooth[0].image.pixelColor(3 * w / 8, y), QColor(85, 85, 85));
    }

    // a colour bar: the colour map of the widget it names as a strip of
    // 128 steps, with an axis of its values
    void colorBars() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData2D('img', [[0.0, 1.0], [2.0, 3.0]])\n"
                                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\n"
                                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                        "Set('direction', 'vertical')\nTo('..')\n"
                                        "Add('image', name='image1', autoadd=False)\nTo('image1')\n"
                                        "Set('data', 'img')\nSet('colorMap', 'grey')\nTo('..')\n"
                                        "Add('colorbar', name='cb', autoadd=False)\nTo('cb')\n"
                                        "Set('widgetName', 'image1')\nSet('label', 'level')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<const ImageItem*> images;
        QStringList texts;
        for (const Item& item : page.list.items()) {
            if (const auto* im = std::get_if<ImageItem>(&item))
                images.push_back(im);
            if (const auto* t = std::get_if<TextItem>(&item))
                texts << t->text;
        }
        QCOMPARE(images.size(), size_t(1));
        QCOMPARE(images[0]->image.size(), QSize(128, 1));
        QCOMPARE(images[0]->image.pixelColor(0, 0), QColor(0, 0, 0));
        QCOMPARE(images[0]->image.pixelColor(127, 0), QColor(255, 255, 255));
        QVERIFY(texts.contains(QStringLiteral("level")));
        QVERIFY(texts.contains(QStringLiteral("3")));
    }

    // Veusz colour maps: interpolated, stepped, inverted, custom and
    // generated maps; scalings to 0..1
    void colorMaps() {
        Document doc;
        const ColorMap grey = colorMap(doc, QStringLiteral("grey"), false);
        QCOMPARE(colorOfFraction(0, grey), QColor(0, 0, 0));
        QCOMPARE(colorOfFraction(0.5, grey), QColor(128, 128, 128)); // rounded
        QCOMPARE(colorOfFraction(2, grey), QColor(255, 255, 255));   // clipped
        QCOMPARE(colorOfFraction(NAN, grey).alpha(), 0);
        QCOMPARE(colorOfFraction(0, colorMap(doc, QStringLiteral("grey"), true)),
                 QColor(255, 255, 255));
        // unknown names are grey
        QCOMPARE(colorMap(doc, QStringLiteral("no such map"), false), grey);
        // two steps of grey: black below a half, white above
        const ColorMap steps = colorMap(doc, QStringLiteral("grey-step2"), false);
        QCOMPARE(steps.size(), size_t(3));
        QCOMPARE(colorOfFraction(0.4, steps), QColor(0, 0, 0));
        QCOMPARE(colorOfFraction(0.6, steps), QColor(255, 255, 255));
        QCOMPARE(colorMap(doc, QStringLiteral("cubehelix(0.5,-1.5,1,1)"), false).size(),
                 size_t(64));
        // a custom map, given as (R, G, B)
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral("AddCustom('colormap', 'mine', ((255, 0, 0), (0, 0, 255)))\n"))
                .ok);
        const ColorMap mine = colorMap(doc, QStringLiteral("mine"), false);
        QCOMPARE(colorOfFraction(0, mine), QColor(255, 0, 0));
        QCOMPARE(colorOfFraction(1, mine), QColor(0, 0, 255));

        QCOMPARE(applyScaling(5, QStringLiteral("linear"), 0, 10), 0.5);
        QCOMPARE(applyScaling(100, QStringLiteral("log"), 1, 10000), 0.5);
        QCOMPARE(applyScaling(-1, QStringLiteral("sqrt"), 0, 4), 0.0);
        QCOMPARE(applyScaling(1, QStringLiteral("sqrt"), 0, 4), 0.5);
        QCOMPARE(applyScaling(2, QStringLiteral("squared"), 0, 4), 0.25);
    }

    // xy points coloured through the fill's colour map and sized by
    // scalePoints
    void coloredPoints() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                        "Set('min', 0.0)\nSet('max', 3.0)\nTo('..')\n"
                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                        "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
                        "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                        "Set('xData', [1.0, 2.0])\nSet('yData', [0.5, 0.5])\n"
                        "Set('marker', 'square')\nSet('PlotLine/hide', True)\n"
                        "Set('Color/points', [0.0, 10.0])\nSet('Color/max', 10.0)\n"
                        "Set('scalePoints', [1.0, 2.0])\nSet('MarkerFill/colorMap', 'grey')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<const PathItem*> markers;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->fill && p->path.boundingRect().width() < 20)
                markers.push_back(p);
        QCOMPARE(markers.size(), size_t(2));
        QCOMPARE(markers[0]->fill->color, QColor(0, 0, 0));
        QCOMPARE(markers[1]->fill->color, QColor(255, 255, 255));
        QCOMPARE(markers[1]->path.boundingRect().width(),
                 2 * markers[0]->path.boundingRect().width());
        QCOMPARE(markers[1]->stroke->width, 2 * markers[0]->stroke->width); // scaleLine
    }

    // (Feusz, colour design §1) an element's own palette, "auto:<name>":
    // the series' place on that palette (here as if it were the series'
    // palette); saved for Veusz as "auto"
    void elementPalettes() {
        const auto fills = [](const QString& extra, Document& doc) {
            std::vector<QColor> out;
            QString script = QStringLiteral(
                "Set('width', '10cm')\nSet('height', '5cm')\n"
                "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                "Set('min', 0.0)\nSet('max', 3.0)\nTo('..')\n"
                "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n");
            for (int i = 1; i <= 3; ++i)
                script += QStringLiteral("Add('xy', name='p%1', autoadd=False)\nTo('p%1')\n"
                                         "Set('xData', [%1.0])\nSet('yData', [0.5])\n"
                                         "Set('marker', 'square')\nSet('PlotLine/hide', True)\n")
                              .arg(i) +
                          extra + QStringLiteral("To('..')\n");
            if (!loadCommandScript(doc, script).ok)
                return out;
            const DisplayList list = renderTest(doc, *pages(doc)[0]).list.expanded();
            for (const Item& item : list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->fill && p->path.boundingRect().width() < 20)
                    out.push_back(p->fill->color);
            return out;
        };
        Document own, series;
        const auto a = fills(QStringLiteral("Set('MarkerFill/color', 'auto:viridis')\n"), own);
        const auto b = fills(QStringLiteral("Set('Color/palette', 'viridis')\n"), series);
        QCOMPARE(a.size(), size_t(3));
        QCOMPARE(a, b);
        QVERIFY(a[0] != a[1] && a[1] != a[2]);
        // (as the colour it is, made fixed)
        const QString fixed = autoPaletteColorName(
            own, *own.resolveWidget(nullptr, QStringLiteral("/page1/graph1/p2")),
            QStringLiteral("viridis"));
        QCOMPARE(Context(own, QSizeF(1, 1)).color(fixed), a[1]);
        // (the line keeps the series' palette, the theme)
        const QString veusz = documentSaveText(own, {}, LinkedData::Linked, Dialect::Veusz);
        QVERIFY(veusz.contains(QStringLiteral("Set('MarkerFill/color', 'auto')\n#feusz: "
                                              "Set('MarkerFill/color', 'auto:viridis')")));
        // (in a bar chart's fills: each dataset's place)
        {
            Document bars;
            QVERIFY(loadCommandScript(
                        bars, QStringLiteral(
                                  "SetData('l1', [1.0, 2.0])\nSetData('l2', [2.0, 1.0])\n"
                                  "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                  "Add('graph', name='graph1')\nTo('graph1')\n"
                                  "Add('bar', name='b')\nTo('b')\n"
                                  "Set('lengths', ('l1', 'l2'))\n"
                                  "Set('BarFill/fills', [('solid', 'auto:viridis', False)])\n"))
                        .ok);
            const Widget& bar = *bars.resolveWidget(nullptr, QStringLiteral("/page1/graph1/b"));
            const QString first = autoPaletteColorName(bars, bar, QStringLiteral("viridis"), 0);
            const QString second = autoPaletteColorName(bars, bar, QStringLiteral("viridis"), 1);
            QVERIFY(first != second);
            const Context ctx(bars, QSizeF(1, 1));
            std::set<QRgb> drawn;
            const DisplayList list = renderTest(bars, *pages(bars)[0]).list.expanded();
            for (const Item& item : list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->fill)
                    drawn.insert(p->fill->color.rgba());
            QVERIFY(drawn.count(ctx.color(first).rgba()));
            QVERIFY(drawn.count(ctx.color(second).rgba()));
            // (for Veusz: "auto", then the list for Feusz)
            const QString forVeusz =
                documentSaveText(bars, {}, LinkedData::Linked, Dialect::Veusz);
            QVERIFY(forVeusz.contains(
                QStringLiteral("Set('BarFill/fills', [('solid', 'auto', False)])\n#feusz: ")));
            Document again;
            QVERIFY(loadCommandScript(again, forVeusz).ok);
            QVERIFY(pyRepr(again.resolveSetting(nullptr,
                                                QStringLiteral("/page1/graph1/b/BarFill/fills"))
                               ->value())
                        .contains(QStringLiteral("auto:viridis")));
        }
        Document back;
        QVERIFY(loadCommandScript(back, veusz).ok);
        QCOMPARE(back.resolveSetting(nullptr, QStringLiteral("/page1/graph1/p2/MarkerFill/color"))
                     ->value()
                     .toString(),
                 QStringLiteral("auto:viridis"));
    }

    // (Feusz, colour design §1) the marker borders coloured by the Color
    // dataset with their own map, the fills by theirs (Veusz #765)
    void coloredMarkerBorders() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                        "Set('min', 0.0)\nSet('max', 3.0)\nTo('..')\n"
                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                        "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
                        "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                        "Set('xData', [1.0, 2.0])\nSet('yData', [0.5, 0.5])\n"
                        "Set('marker', 'square')\nSet('PlotLine/hide', True)\n"
                        "Set('Color/points', [0.0, 10.0])\nSet('Color/max', 10.0)\n"
                        "Set('MarkerFill/colorMap', 'none')\nSet('MarkerFill/color', 'red')\n"
                        "Set('MarkerLine/colorMap', 'grey')\nSet('MarkerLine/colorMapInvert', True)\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        std::vector<const PathItem*> markers;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item);
                p && p->stroke && p->fill && p->path.boundingRect().width() < 20)
                markers.push_back(p);
        QCOMPARE(markers.size(), size_t(2));
        QCOMPARE(markers[0]->stroke->color, QColor(255, 255, 255)); // (inverted)
        QCOMPARE(markers[1]->stroke->color, QColor(0, 0, 0));
        QCOMPARE(markers[0]->fill->color, QColor(Qt::red));
        QCOMPARE(markers[1]->fill->color, QColor(Qt::red));
    }

    // (Feusz, colour design §1) error bars coloured point by point by the
    // Color dataset with their own map
    void coloredErrorBars() {
        const auto bars = [](const QString& extra) {
            Document doc;
            std::vector<QColor> out;
            if (!loadCommandScript(
                     doc,
                     QStringLiteral(
                         "Set('width', '10cm')\nSet('height', '5cm')\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                         "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                         "Set('min', 0.0)\nSet('max', 3.0)\nSet('hide', True)\nTo('..')\n"
                         "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                         "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\n"
                         "Set('hide', True)\n"
                         "To('..')\nSetData('e', [0.5, 0.5], symerr=[0.2, 0.2])\n"
                         "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                         "Set('xData', [1.0, 2.0])\nSet('yData', 'e')\n"
                         "Set('marker', 'none')\nSet('PlotLine/hide', True)\n"
                         "Set('ErrorBarLine/color', 'red')\n"
                         "Set('Color/points', [0.0, 10.0])\nSet('Color/max', 10.0)\n") +
                         extra)
                     .ok)
                return out;
            const DisplayList list = renderTest(doc, *pages(doc)[0]).list.expanded();
            for (const Item& item : list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke && !p->fill)
                    out.push_back(p->stroke->color);
            return out;
        };
        const auto plain = bars({});
        QVERIFY(!plain.empty());
        for (const QColor& c : plain)
            QCOMPARE(c, QColor(Qt::red));
        const auto mapped = bars(QStringLiteral("Set('ErrorBarLine/colorMap', 'grey')\n"));
        QCOMPARE(mapped.size(), size_t(2)); // (one path for each point)
        QCOMPARE(mapped.front(), QColor(0, 0, 0));
        QCOMPARE(mapped.back(), QColor(255, 255, 255));
        // (a style joining the points: the line's colour)
        for (const QColor& c : bars(QStringLiteral("Set('ErrorBarLine/colorMap', 'grey')\n"
                                                   "Set('errorStyle', 'linevert')\n")))
            QCOMPARE(c, QColor(Qt::red));
    }

    // (Feusz, plan §8.3) a 2D line coloured by the Color dataset, as Veusz
    // colours 3D lines: segment i in the colour of value i
    void coloredLine() {
        const auto lines = [](const QString& extra) {
            Document doc;
            const LoadResult r = loadCommandScript(
                doc,
                QStringLiteral(
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                    "Set('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
                    "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                    "Set('xData', [1.0, 2.0, 3.0])\nSet('yData', [0.2, 0.5, 0.8])\n"
                    "Set('marker', 'none')\nSet('Color/points', [0.0, 5.0, 10.0])\n"
                    "Set('Color/max', 10.0)\n") +
                    extra);
            std::vector<QColor> out;
            if (!r.ok)
                return out;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->stroke && !p->fill && p->path.elementCount() >= 2 &&
                    p->path.boundingRect().width() > 50 && p->path.boundingRect().width() < 200)
                    out.push_back(p->stroke->color);
            return out;
        };
        // (Veusz' documents: no colour map for the line, one line)
        QCOMPARE(lines({}), std::vector<QColor>{QColor(Qt::black)});
        const std::vector<QColor> colored =
            lines(QStringLiteral("Set('PlotLine/colorMap', 'grey')\n"));
        QCOMPARE(colored.size(), size_t(2));
        QCOMPARE(colored[0], QColor(0, 0, 0));
        QVERIFY(qAbs(colored[1].red() - 128) <= 1);
        const std::vector<QColor> inverted = lines(QStringLiteral(
            "Set('PlotLine/colorMap', 'grey')\nSet('PlotLine/colorMapInvert', True)\n"));
        QCOMPARE(inverted.size(), size_t(2));
        QCOMPARE(inverted[0], QColor(255, 255, 255));
    }

    // (Feusz, plan §8.4) fill between the line and other values (matplotlib
    // fill_between with where= and interpolate=True)
    void fillBetween() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral(
                        "Set('width', '10cm')\nSet('height', '5cm')\n"
                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                        "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                        "Set('min', 0.0)\nSet('max', 4.0)\nTo('..')\n"
                        "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                        "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
                        "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                        "Set('xData', [1.0, 2.0, 3.0])\nSet('yData', [0.2, 0.8, 0.2])\n"
                        "Set('marker', 'none')\n"
                        "Set('FillBelow/hide', False)\nSet('FillBelow/color', 'red')\n"
                        "Set('FillBelow/toData', [0.5, 0.5, 0.5])\n"
                        "Set('FillAbove/hide', False)\nSet('FillAbove/color', 'blue')\n"
                        "Set('FillAbove/toData', [0.5, 0.5, 0.5])\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        std::vector<QRectF> red, blue;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->fill) {
                if (p->fill->color == QColor(Qt::red))
                    red.push_back(p->path.boundingRect());
                else if (p->fill->color == QColor(Qt::blue))
                    blue.push_back(p->path.boundingRect());
            }
        QCOMPARE(red.size(), size_t(1));
        QCOMPARE(blue.size(), size_t(2));
        const double unit = red[0].width(); // (x 1.5 to 2.5)
        QVERIFY(unit > 10);
        QVERIFY(qAbs(blue[0].width() - unit / 2) < 0.01);
        QVERIFY(qAbs(blue[1].left() - red[0].right()) < 0.01);
        // the red area reaches from the line's peak to the 0.5 line
        QVERIFY(qAbs(red[0].height() - blue[0].height()) < 0.01);
    }

    // (Feusz, plan §8.4) a marker for each point, from a text dataset or
    // names separated by commas; unknown names use Marker
    void perPointMarkers() {
        const auto markerWidths = [](const QString& markers) {
            Document doc;
            const LoadResult r = loadCommandScript(
                doc,
                QStringLiteral(
                    "SetDataText('m', ['square', 'none', 'nothing'])\n"
                    "Set('width', '10cm')\nSet('height', '5cm')\n"
                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                    "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                    "Set('min', 0.0)\nSet('max', 5.0)\nTo('..')\n"
                    "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                    "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
                    "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                    "Set('xData', [1.0, 2.0, 3.0, 4.0])\nSet('yData', [0.5, 0.5, 0.5, 0.5])\n"
                    "Set('PlotLine/hide', True)\nSet('marker', 'circle')\n") +
                    QStringLiteral("Set('markers', '%1')\n").arg(markers));
            std::vector<int> out; // elements of each marker's path, left to right
            if (!r.ok)
                return out;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            std::vector<std::pair<double, int>> found;
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->fill && p->path.boundingRect().width() < 20)
                    found.push_back({p->path.boundingRect().center().x(), p->path.elementCount()});
            std::sort(found.begin(), found.end());
            for (const auto& f : found)
                out.push_back(f.second);
            return out;
        };
        const std::vector<int> circles = markerWidths(QString());
        QCOMPARE(circles.size(), size_t(4));
        // square, none (no marker), unknown (circle), then repeated: square
        const std::vector<int> fromData = markerWidths(QStringLiteral("m"));
        QCOMPARE(fromData.size(), size_t(3));
        QVERIFY(fromData[0] != circles[0]);
        QCOMPARE(fromData[1], circles[0]);
        QCOMPARE(fromData[2], fromData[0]);
        QCOMPARE(markerWidths(QStringLiteral("square, circle")),
                 std::vector<int>({fromData[0], circles[0], fromData[0], circles[0]}));
    }

    // (Feusz, plan §8.4) gradient fills: in the display list, on screen
    // and in SVG
    void gradientFills() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('rect', name='r', autoadd=False)\nTo('r')\n"
                                        "Set('xPos', 0.5)\nSet('yPos', 0.5)\nSet('width', 1.0)\n"
                                        "Set('height', 1.0)\nSet('positioning', 'relative')\n"
                                        "Set('Border/hide', True)\nSet('Fill/hide', False)\n"
                                        "Set('Fill/color', 'red')\n"
                                        "Set('Fill/gradient', 'horizontal')\n"
                                        "Set('Fill/gradientColor', 'blue')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        const PathItem* rect = nullptr;
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item); p && p->fill && p->fill->gradient)
                rect = p;
        QVERIFY(rect);
        QCOMPARE(rect->fill->color, QColor(Qt::red));
        QCOMPARE(rect->fill->gradient->color2, QColor(Qt::blue));
        QCOMPARE(rect->fill->gradient->kind, Gradient::Kind::Horizontal);
        const QImage image = renderImage(page.list, 20, Qt::white, true);
        const QColor left = image.pixelColor(3, image.height() / 2);
        const QColor right = image.pixelColor(image.width() - 4, image.height() / 2);
        QVERIFY2(left.red() > 200 && left.blue() < 50, qPrintable(left.name()));
        QVERIFY2(right.blue() > 200 && right.red() < 50, qPrintable(right.name()));
        const QByteArray svg = writeSvg(page.list);
        QVERIFY(svg.contains("<linearGradient"));
        QVERIFY(svg.contains("fill=\"url(#grad"));
        QVERIFY(svg.contains("stop-color=\"#0000ff\""));
    }

    // a gradient from corner to corner, and colours transparent by themselves
    void gradientWaysAndTransparentFills() {
        const auto draw = [](const QString& fill) {
            Document doc;
            if (!loadCommandScript(
                     doc, QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                         "Add('rect', name='r', autoadd=False)\nTo('r')\n"
                                         "Set('xPos', 0.5)\nSet('yPos', 0.5)\nSet('width', 1.0)\n"
                                         "Set('height', 1.0)\nSet('positioning', 'relative')\n"
                                         "Set('Border/hide', True)\nSet('Fill/hide', False)\n") +
                              fill)
                     .ok)
                return std::pair<QImage, QByteArray>{};
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            return std::pair{renderImage(page.list, 20, Qt::green, true), writeSvg(page.list)};
        };
        const auto at = [](const QImage& i, double x, double y) {
            return i.pixelColor(int(x * (i.width() - 1)), int(y * (i.height() - 1)));
        };
        const QString redBlue =
            QStringLiteral("Set('Fill/color', 'red')\nSet('Fill/gradientColor', 'blue')\n");
        const auto down = draw(redBlue + QStringLiteral("Set('Fill/gradient', 'diagonal down')\n"));
        QVERIFY(at(down.first, 0.05, 0.05).red() > 200);
        QVERIFY(at(down.first, 0.95, 0.95).blue() > 200);
        QVERIFY(std::abs(at(down.first, 0.95, 0.05).red() - at(down.first, 0.05, 0.95).red()) < 12);
        const auto up = draw(redBlue + QStringLiteral("Set('Fill/gradient', 'diagonal up')\n"));
        QVERIFY(at(up.first, 0.05, 0.95).red() > 200);
        QVERIFY(at(up.first, 0.95, 0.05).blue() > 200);

        // "transparent": what is under it shows (Veusz: white)
        QCOMPARE(at(draw(QStringLiteral("Set('Fill/color', 'transparent')\n")).first, 0.5, 0.5),
                 QColor(Qt::green));
        // a colour's own transparency stays, and the setting adds to it
        const QColor half =
            at(draw(QStringLiteral("Set('Fill/color', '#ff000080')\n")).first, 0.5, 0.5);
        QVERIFY2(std::abs(half.red() - 128) < 4 && std::abs(half.green() - 127) < 4,
                 qPrintable(half.name()));
        const QColor quarter = at(draw(QStringLiteral("Set('Fill/color', '#ff000080')\n"
                                                      "Set('Fill/transparency', 50)\n"))
                                      .first,
                                  0.5, 0.5);
        QVERIFY2(std::abs(quarter.red() - 64) < 4, qPrintable(quarter.name()));
        // a gradient to nothing: the red fades, and does not go to white
        const auto fade = draw(QStringLiteral("Set('Fill/color', 'red')\n"
                                              "Set('Fill/gradientColor', 'transparent')\n"
                                              "Set('Fill/gradient', 'horizontal')\n"));
        QVERIFY(at(fade.first, 0.02, 0.5).red() > 230);
        QVERIFY(at(fade.first, 0.98, 0.5).green() > 230);
        QVERIFY2(at(fade.first, 0.5, 0.5).blue() < 6, qPrintable(at(fade.first, 0.5, 0.5).name()));
        QVERIFY(fade.second.contains("stop-color=\"#ff0000\" stop-opacity=\"0\""));
        QVERIFY(!fade.second.contains("#ffffff"));
    }

    // (Feusz, plan §8.4) exact major tick steps with an offset, and minor
    // divisions (matplotlib MultipleLocator, AutoMinorLocator)
    void tickSteps() {
        struct Ticks {
            QStringList labels;
            int minor = 0;
        };
        const auto ticks = [](const QString& axis) {
            Document doc;
            Ticks out;
            if (!loadCommandScript(
                     doc,
                     QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                    "Add('axis', name='x', autoadd=False)\nTo('x')\n"
                                    "Set('autoMirror', False)\n") +
                         axis)
                     .ok)
                return out;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            for (const Item& item : page.list.items()) {
                if (const auto* t = std::get_if<TextItem>(&item))
                    out.labels << t->text;
                else if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                    // the minor ticks: 3pt long
                    const QPainterPath& path = p->path;
                    if (path.elementCount() < 2 || path.elementCount() % 2)
                        continue;
                    bool minor = true;
                    for (int i = 0; i + 1 < path.elementCount(); i += 2)
                        minor = minor &&
                                qAbs(QLineF(path.elementAt(i), path.elementAt(i + 1)).length() -
                                     3) < 0.01;
                    if (minor)
                        out.minor += path.elementCount() / 2;
                }
            }
            return out;
        };
        const Ticks fixed = ticks(
            QStringLiteral("Set('min', 0.0)\nSet('max', 1.0)\nSet('MajorTicks/step', 0.3)\n"
                           "Set('MajorTicks/offset', 0.1)\nSet('MinorTicks/divisions', 3)\n"));
        QCOMPARE(fixed.labels, QStringList({QStringLiteral("0.1"), QStringLiteral("0.4"),
                                            QStringLiteral("0.7"), QStringLiteral("1")}));
        // (2 in each of the 3 intervals, and 0 = 0.1 - 0.3 + 2 * 0.1)
        QCOMPARE(fixed.minor, 7);
        // inside a given range
        QCOMPARE(
            ticks(QStringLiteral("Set('min', 0.05)\nSet('max', 0.93)\n"
                                 "Set('MajorTicks/step', 0.25)\n"))
                .labels,
            QStringList({QStringLiteral("0.25"), QStringLiteral("0.5"), QStringLiteral("0.75")}));
        // far offsets and values, where adding 1 to a tick's number may not
        // change it (these did not end)
        QCOMPARE(ticks(QStringLiteral("Set('min', 0.0)\nSet('max', 1.0)\n"
                                      "Set('MajorTicks/step', 0.5)\n"
                                      "Set('MajorTicks/offset', 1e16)\n"))
                     .labels,
                 QStringList({QStringLiteral("0"), QStringLiteral("0.5"), QStringLiteral("1")}));
        for (const char* offset : {"0.0", "-1e300"})
            QVERIFY(ticks(QStringLiteral("Set('min', 1e16)\nSet('max', 10000000000000100.0)\n"
                                         "Set('MajorTicks/step', 0.5)\n"
                                         "Set('MajorTicks/offset', %1)\n"
                                         "Set('MinorTicks/divisions', 100)\n")
                              .arg(QLatin1String(offset)))
                        .labels.size() < 1000);
        // an automatic range extends to the step
        QCOMPARE(ticks(QStringLiteral("Set('MajorTicks/step', 0.25)\nTo('..')\n"
                                      "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                                      "Set('direction', 'vertical')\nSet('autoMirror', False)\n"
                                      "Set('TickLabels/hide', True)\nTo('..')\n"
                                      "Add('xy', name='p', autoadd=False)\nTo('p')\n"
                                      "Set('xData', [0.05, 0.93])\nSet('yData', [0.5, 0.5])\n"
                                      "Set('marker', 'none')\n"))
                     .labels,
                 QStringList({QStringLiteral("0"), QStringLiteral("0.25"), QStringLiteral("0.5"),
                              QStringLiteral("0.75"), QStringLiteral("1")}));
    }

    // Veusz utils.fitLM() on a straight line
    void fitLMLine() {
        const std::vector<double> x{0, 1, 2, 3, 4, 5};
        const std::vector<double> y{1.1, 2.9, 5.2, 6.8, 9.1, 11.0};
        const std::vector<double> err{0.5, 0.5, 0.5, 0.5, 0.5, 0.5};
        const FitFunction line = [](const std::vector<double>& p, const std::vector<double>& xs) {
            std::vector<double> out;
            for (double v : xs)
                out.push_back(p[0] + p[1] * v);
            return out;
        };
        QStringList log;
        const FitLMResult r = fitLM(line, {0, 1}, x, y, err, log);
        // the least-squares solution
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < x.size(); ++i) {
            sx += x[i];
            sy += y[i];
            sxx += x[i] * x[i];
            sxy += x[i] * y[i];
        }
        const double n = double(x.size()), det = n * sxx - sx * sx;
        const double b = (n * sxy - sx * sy) / det, a = (sy - b * sx) / n;
        QVERIFY(r.converged);
        QVERIFY2(std::abs(r.params[0] - a) < 1e-3, qPrintable(log.join(u'\n')));
        QVERIFY(std::abs(r.params[1] - b) < 1e-3);
        QCOMPARE(r.dof, 4);
        double chi2 = 0;
        for (size_t i = 0; i < x.size(); ++i)
            chi2 += std::pow((a + b * x[i] - y[i]) / 0.5, 2);
        QVERIFY(std::abs(r.chi2 - chi2) < 1e-4);
        QVERIFY(log.last().startsWith(QStringLiteral("chi^2 = ")));
    }

    // (D23) the same data in other units give the same fit in these units;
    // Veusz' fixed step for the derivatives suits parameters around 1 only
    void fitLMUnits() {
        using Vec = std::vector<double>;
        // a decay, y = a exp(-k x) + c
        const FitFunction decay = [](const Vec& p, const Vec& xs) {
            Vec out;
            for (double v : xs)
                out.push_back(p[0] * std::exp(-p[1] * v) + p[2]);
            return out;
        };
        const Vec x{0, 1, 2, 3, 4, 5, 6, 7}, y{5.1, 3.4, 2.5, 1.7, 1.5, 1.1, 1.15, 0.95};
        const auto fit = [&](double xunit, double yunit, Vec start) {
            Vec xs, ys, err;
            for (size_t i = 0; i < x.size(); ++i) {
                xs.push_back(x[i] * xunit);
                ys.push_back(y[i] * yunit);
                err.push_back(0.1 * yunit);
            }
            start[0] *= yunit;
            start[1] /= xunit;
            start[2] *= yunit;
            QStringList log;
            FitLMResult r = fitLM(decay, start, xs, ys, err, log);
            r.params[0] /= yunit;
            r.params[1] *= xunit;
            r.params[2] /= yunit;
            return r;
        };
        const auto good = [](const FitLMResult& r) {
            // (found with a grid of k, and a and c by linear least squares)
            const double want[] = {4.251081, 0.498384, 0.846233};
            bool ok = r.converged && std::abs(r.chi2 - 4.188803) < 1e-4;
            for (size_t i = 0; i < 3; ++i)
                ok = ok && std::abs(r.params[i] / want[i] - 1) < 1e-3;
            if (!ok)
                qWarning() << r.converged << r.chi2 << r.params;
            return ok;
        };
        int bad = 0;
        for (double xunit : {1., 1e-10, 1e10, 1e-30, 1e30})
            for (double yunit : {1., 1e-10, 1e10, 1e-30, 1e30})
                // (also from 0, which tells nothing of the scale)
                for (const Vec& start : {Vec{4, 0.5, 0.5}, Vec{4, 0.5, 0}, Vec{4, 0, 0}})
                    if (!good(fit(xunit, yunit, start))) {
                        qWarning() << "units" << xunit << yunit << "start" << start;
                        ++bad;
                    }
        QCOMPARE(bad, 0);

        // a small signal on a large background
        {
            Vec high;
            for (double v : y)
                high.push_back(v + 1e9);
            QStringList log;
            FitLMResult r = fitLM(decay, {4, 0.5, 1e9 + 0.5}, x, high, Vec(8, 0.1), log);
            r.params[2] -= 1e9;
            QVERIFY(good(r));
        }

        // a parameter that comes out as nearly 0 by rounding is no scale
        // either: such a fit can be repeated
        const FitFunction line = [](const Vec& p, const Vec& xs) {
            Vec out;
            for (double v : xs)
                out.push_back(p[0] + p[1] * v);
            return out;
        };
        for (double a : {0., 1e-17, -1e-300}) {
            QStringList log;
            const FitLMResult r = fitLM(line, {a, 2.5}, {0, 1, 2, 3}, {1, 3, 5, 7}, Vec(4, 0.1), log);
            QVERIFY(r.converged);
            QVERIFY(std::abs(r.params[0] - 1) < 1e-6 && std::abs(r.params[1] - 2) < 1e-6);
        }
        // functions defined on one side of the starting value only
        const FitFunction root = [](const Vec& p, const Vec& xs) {
            Vec out;
            for (double v : xs)
                out.push_back(std::sqrt(p[0]) + p[1] * v);
            return out;
        };
        QStringList log;
        const FitLMResult r = fitLM(root, {0, 1}, {0, 1, 2, 3}, {2, 4, 6, 8}, Vec(4, 0.1), log);
        QVERIFY(r.converged);
        QVERIFY2(std::abs(r.params[0] - 4) < 1e-3, qPrintable(log.join(u'\n')));
        // a parameter without effect
        const FitFunction constant = [](const Vec& p, const Vec& xs) { return Vec(xs.size(), p[0]); };
        QVERIFY(!fitLM(constant, {1, 1}, {0, 1, 2}, {1, 2, 3}, Vec(3, 0.1), log).converged);
    }

    // the errors of the parameters, too
    void fitErrorsUnits() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        const auto fit = [](double unit, const QString& more = {}) {
            QStringList xs;
            for (int i = 0; i < 8; ++i)
                xs << QString::number(i * unit, 'g', 17);
            Document doc;
            if (!loadCommandScript(
                     doc, QStringLiteral(
                              "SetData('xd', [%1])\n"
                              "SetData('yd', [5.1, 3.4, 2.5, 1.7, 1.5, 1.1, 1.15, 0.95])\n"
                              "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                              "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                              "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                              "Set('xData', 'xd')\nSet('yData', 'yd')\nSet('defErr', 0.1)\n"
                              "Set('function', 'a*exp(-k*x)+c')\nSet('fitter', 'lm')\n"
                              "Set('values', {'a': 4.0, 'c': 0.5, 'k': %2})\n")
                                  .arg(xs.join(u','), QString::number(0.5 / unit, 'g', 17)) +
                              more)
                     .ok)
                return std::vector<double>();
            QStringList log;
            FitReport r = fitWidget(doc, QStringLiteral("/page1/graph1/fit1"), log);
            r.errors[2] *= unit; // (a, c, k)
            r.values[2] *= unit;
            r.errors.insert(r.errors.end(), r.values.begin(), r.values.end());
            return r.errors;
        };
        const std::vector<double> want = fit(1);
        QCOMPARE(want.size(), size_t(6));
        const auto same = [&](const std::vector<double>& got) {
            if (got.size() != want.size())
                return false;
            for (size_t i = 0; i < got.size(); ++i)
                if (!(std::abs(got[i] / want[i] - 1) < 1e-3)) {
                    qWarning() << got << want;
                    return false;
                }
            return true;
        };
        QVERIFY(same(fit(1e10)));
        QVERIFY(same(fit(1e-10)));
        // a bound far below the usual size of the numbers
        QVERIFY(same(fit(1e10, QStringLiteral("Set('lowerBounds', {'k': 0.0})\n"))));
#endif
    }

    // bands of many sigma: beyond 8 the probability rounds to 1
    void fitBandWide() {
        FitStatistics st;
        st.varNames = st.names = QStringList{QStringLiteral("a")};
        st.values = {2};
        st.vary = {true};
        st.covar = {1};
        st.weights = {1};
        st.func = [](const std::vector<double>& p, const std::vector<double>& xs) {
            return std::vector<double>(xs.size(), p[0]);
        };
        for (double sigma : {1., 5., 8., 9., 20., 37.}) {
            const double tail = std::erfc(sigma / std::sqrt(2.)) / 2;
            // Student's t for 1 and 2 degrees of freedom
            st.nfree = 1;
            double want = 1 / std::tan(std::numbers::pi * tail);
            if (want < 1e150)
                QVERIFY2(std::abs(fitBand(st, {0}, sigma, false)[0] / want - 1) < 1e-6,
                         qPrintable(QString::number(sigma)));
            st.nfree = 2;
            want = (1 - 2 * tail) / std::sqrt(2 * tail * (1 - tail));
            QVERIFY2(std::abs(fitBand(st, {0}, sigma, false)[0] / want - 1) < 1e-6,
                     qPrintable(QString::number(sigma)));
        }
    }

    void fitDetails() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        QStringList bad;
        const auto check = [&](bool ok, const QString& what) {
            if (!ok)
                bad << what;
        };
        const auto load = [](Document& doc, const QString& data, const QString& axis,
                             const QString& fit) {
            const LoadResult r = loadCommandScript(
                doc, data + QStringLiteral(
                                "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                "Add('graph', name='g', autoadd=False)\nTo('g')\n") +
                         axis +
                         QStringLiteral("Add('axis', name='y', direction='vertical')\n"
                                        "Add('fit', name='f', autoadd=False)\nTo('f')\n"
                                        "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                        "Set('fitter', 'lm')\n") +
                         fit);
            if (!r.ok)
                qWarning() << r.error;
        };
        const QString plain = QStringLiteral("Add('axis', name='x')\n");
        const QString path = QStringLiteral("/page1/g/f");
        const QString line = QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                                            "SetData('yd', [1, 3, 5, 7, 9, 11],\n"
                                            "        symerr=[0.5, 0.5, 0.5, 0.5, 0.5, 0.5])\n");
        const double correl = -15 / std::sqrt(55. * 6);
        {
            // an exact fit still has a correlation; lmfit's floor of
            // chi2 / n for the information criteria
            Document doc;
            load(doc, line, plain, QStringLiteral("Set('values', {'a': 1.0, 'b': 2.0})\n"));
            const FitStatistics st = fitStatistics(doc, path);
            check(st.chisqr == 0, QStringLiteral("exact"));
            check(st.correl.size() == 4 && std::abs(st.correl[1] - correl) < 1e-6 &&
                      std::abs(st.correl[0] - 1) < 1e-9,
                  QStringLiteral("exact correl"));
            check(std::abs(st.aic - (6 * std::log(1e-250) + 4)) < 1e-6, QStringLiteral("aic"));
            check(std::isfinite(st.bic), QStringLiteral("bic"));
        }
        {
            // a parameter at its bound: nothing is evaluated beyond it
            // (abs() is the same on both sides)
            Document doc;
            load(doc, line, plain,
                 QStringLiteral("Set('function', 'a+abs(b)*x')\nSet('values', {'a': 6.0, 'b': 0.0})\n"
                                "Set('lowerBounds', {'b': 0.0})\n"));
            const FitStatistics st = fitStatistics(doc, path);
            check(st.correl.size() == 4 && std::abs(st.correl[1] - correl) < 1e-6,
                  QStringLiteral("bound"));
            check(std::isfinite(fitBand(st, {2}, 1, false)[0]), QStringLiteral("band at a bound"));
        }
        {
            // points without an error are left out
            Document doc;
            load(doc, line, plain, QString());
            CommandInterface(doc).SetData(QStringLiteral("yd"), QVariantList{1, 3, 5, 7, 9, 11},
                                          QVariantList{0.5, qQNaN(), 0.5, 0.5, 0.5, 0.5});
            try {
                check(fitStatistics(doc, path).ndata == 5, QStringLiteral("nan error"));
            } catch (const Error& e) {
                check(false, QStringLiteral("nan error: ") + e.message());
            }
        }
        // the range of the axis, whatever the axis
        for (const auto& [axis, count] :
             {std::pair{QStringLiteral("Add('axis', name='x', min=1., max=3.)\n"), 3},
              std::pair{QStringLiteral("Add('axis', name='x', min=3., max=1.)\n"), 3},
              std::pair{QStringLiteral("Add('axis', name='x', min=1., max=3., hide=True)\n"), 3},
              std::pair{QStringLiteral("Add('axis', name='x', min=10., max=30., datascale=10.)\n"), 3},
              std::pair{QStringLiteral("Add('axis', name='x', min=-3., max=-1., datascale=-1.)\n"), 3},
              std::pair{QStringLiteral("Add('axis-function', name='x', min=1., max=3.,"
                                       " function='t**2')\n"), 3},
              std::pair{QStringLiteral("Add('axis-broken', name='x', min=1., max=4.,"
                                       " breakPoints=[2.2, 2.8])\n"), 4}}) {
            Document doc;
            load(doc, line, axis, QStringLiteral("Set('fitRange', True)\n"));
            try {
                const int n = fitStatistics(doc, path).ndata;
                check(n == count, QStringLiteral("range %1: ").arg(n) + axis);
            } catch (const Error& e) {
                check(false, e.message() + QStringLiteral(": ") + axis);
            }
        }
        // the function written with its values gives the same numbers
        for (const auto& [function, values, xdata] :
             {std::tuple{QStringLiteral("a_1+b**2*x"), QStringLiteral("{'a_1': 1.1, 'b': -1.4}"),
                         QStringLiteral("xd")},
              std::tuple{QStringLiteral("a*1e0+b*x + a_1-7"),
                         QStringLiteral("{'a': 1.1, 'a_1': 7.0, 'b': 1.9}"), QStringLiteral("xd")},
              std::tuple{QStringLiteral("a+b*x"), QStringLiteral("{'a': 1.1, 'b': 1.9}"),
                         QStringLiteral("xd/2+0.5")}}) {
            Document doc;
            load(doc, line, plain,
                 QStringLiteral("Set('function', '%1')\nSet('values', %2)\nSet('xData', '%3')\n%4")
                     .arg(function, values, xdata,
                          function.contains(QStringLiteral("a_1-7"))
                              ? QStringLiteral("Set('fixed', ['a_1'])\n")
                              : QString()));
            CommandInterface ci(doc);
            try {
                ci.Action(QStringLiteral("fit"), path);
                const QString expr = doc.resolveWidget(doc.root(), path)
                                         ->settings()
                                         .setting(QStringLiteral("outExpr"))
                                         ->value()
                                         .toString();
                ci.SetDataExpression(QStringLiteral("check"), expr);
                const auto* d =
                    dynamic_cast<const Dataset1D*>(doc.evaluated(QStringLiteral("check")).get());
                bool ok = d && d->data().size() == 6;
                for (size_t i = 0; ok && i < 6; ++i)
                    ok = std::abs(d->data()[i] - (1 + 2 * double(i))) < 1e-3;
                check(ok, function + QStringLiteral(" -> ") + expr);
            } catch (const Error& e) {
                check(false, function + QStringLiteral(": ") + e.message());
            }
        }
        QVERIFY2(bad.isEmpty(), qPrintable(bad.join(u'\n')));
#endif
    }

    // the fit action with the L-M fitter reports the covariance of weighted
    // least squares, the inverse of (X^T X) / sigma^2
    void fitLMCovariance() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                                        "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0],\n"
                                        "        symerr=[0.5, 0.5, 0.5, 0.5, 0.5, 0.5])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                                        "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                        "Set('fitter', 'lm')\n"))
                    .ok);
        QStringList log;
        const FitReport r = fitWidget(doc, QStringLiteral("/page1/graph1/fit1"), log);
        const double n = 6, sx = 15, sxx = 55, det = n * sxx - sx * sx;
        QCOMPARE(r.covariance.size(), size_t(4));
        QVERIFY(std::abs(r.covariance[0] - 0.25 * sxx / det) < 1e-5);
        QVERIFY(std::abs(r.covariance[3] - 0.25 * n / det) < 1e-5);
        QVERIFY(std::abs(r.covariance[1] + 0.25 * sx / det) < 1e-5);
        QVERIFY(std::abs(r.errors[0] - std::sqrt(0.25 * sxx / det)) < 1e-5);
#endif
    }

    // Veusz Fit.actionFit() through Action('fit'): values, chi2, dof,
    // redchi2, outExpr and the output label, undoable at once
    void fitAction() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5, 6, 7])\n"
                                        "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0, 30, 40])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('axis', name='x', autoadd=False)\n"
                                        "Add('axis', name='y', autoadd=False)\n"
                                        "Set('y/direction', 'vertical')\n"
                                        "Add('label', name='out', autoadd=False)\n"
                                        "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                                        "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                        "Set('fitMax', 5.5)\nSet('outLabel', 'out')\n"))
                    .ok);
        CommandInterface ci(doc);
        ci.Action(QStringLiteral("fit"), QStringLiteral("/page1/graph1/fit1"));
        const Widget* fit = doc.resolveWidget(doc.root(), QStringLiteral("/page1/graph1/fit1"));
        const QVariantMap values =
            fit->settings().setting(QStringLiteral("values"))->value().toMap();
        QVERIFY2(std::abs(values.value(QStringLiteral("a")).toDouble() - 1.0381) < 1e-3,
                 qPrintable(ci.lastActionLog().join(u'\n')));
        QVERIFY(std::abs(values.value(QStringLiteral("b")).toDouble() - 1.9914) < 1e-3);
        QCOMPARE(fit->settings().setting(QStringLiteral("dof"))->value(), QVariant(qlonglong(4)));
        // (absolute errors of 0.05, by default)
        QVERIFY(ci.lastActionLog().contains(
            QStringLiteral("Warning: No errors on values. Assuming absolute 0.05 errors.")));
        const QString expr = fit->settings().setting(QStringLiteral("outExpr"))->value().toString();
        QVERIFY2(QRegularExpression(QStringLiteral("^1\\.03\\d+ \\+ 1\\.99\\d+\\*xd$"))
                     .match(expr)
                     .hasMatch(),
                 qPrintable(expr));
        const QString label = doc.resolveWidget(doc.root(), QStringLiteral("/page1/graph1/out"))
                                  ->settings()
                                  .setting(QStringLiteral("label"))
                                  ->value()
                                  .toString();
        QVERIFY2(label.startsWith(QStringLiteral("a = 1.038\\\\b = 1.991\\\\\\chi^{2}_{\\nu} = ")),
                 qPrintable(label));
        doc.undo();
        QCOMPARE(fit->settings().setting(QStringLiteral("dof"))->value(), QVariant(qlonglong(-1)));

        // (Feusz) the fitter chosen: Veusz' own
        ci.Set(QStringLiteral("/page1/graph1/fit1/fitter"), QStringLiteral("lm"));
        ci.Action(QStringLiteral("fit"), QStringLiteral("/page1/graph1/fit1"));
        QVERIFY(ci.lastActionLog().contains(QStringLiteral("Simple L-M fitting:")));
        QVERIFY(std::abs(fit->settings()
                             .setting(QStringLiteral("values"))
                             ->value()
                             .toMap()
                             .value(QStringLiteral("b"))
                             .toDouble() -
                         1.9914) < 1e-3);
#endif
    }

    // scipy.stats.t.ppf
    void studentT() {
        QVERIFY(std::abs(studentTQuantile(0.975, 4) - 2.7764451051977934) < 1e-9);
        QVERIFY(std::abs(studentTQuantile(0.8413447460685429, 10) - 1.052562415257336) < 1e-9);
        QVERIFY(std::abs(studentTQuantile(0.025, 1) + 12.706204736174705) < 1e-8);
        QVERIFY(std::abs(studentTQuantile(0.5, 3)) < 1e-12);
    }

    void weightedFitScale() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        const auto result = loadCommandScript(doc, QStringLiteral(
            "SetData('xd', [0, 1, 2])\n"
            "SetData('yd', [-1e160, 0, 1e160], symerr=[1e150, 1e150, 1e150])\n"
            "Add('page')\nTo('page1')\nAdd('graph')\nTo('graph1')\n"
            "Add('fit', xData='xd', yData='yd', function='a+0*x', values={'a':0.0})\n"));
        QVERIFY2(result.ok, qPrintable(result.error));
        const auto st = fitStatistics(doc, QStringLiteral("/page1/graph1/fit1"));
        QVERIFY(std::abs(st.chisqr / 2e20 - 1.) < 1e-12);
        QVERIFY(std::abs(st.rsquared) < 1e-12);
#endif
    }

    // (Feusz, plan §8.4) a fit's statistics, named as lmfit's, and its
    // confidence and prediction bands
    void fitStatisticsLine() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        QVERIFY(loadCommandScript(
                    doc,
                    QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                                   "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0],\n"
                                   "        symerr=[0.5, 0.5, 0.5, 0.5, 0.5, 0.5])\n"
                                   "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                   "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                   "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                                   "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                   "Set('values', {'a': 1.0380952380952, 'b': 1.9914285714286})\n"))
                    .ok);
        const FitStatistics st = fitStatistics(doc, QStringLiteral("/page1/graph1/fit1"));
        QCOMPARE(st.ndata, 6);
        QCOMPARE(st.nvarys, 2);
        QCOMPARE(st.nfree, 4);
        QVERIFY(std::abs(st.chisqr - 0.42819047619) < 1e-8);
        QVERIFY(std::abs(st.redchi - 0.42819047619 / 4) < 1e-8);
        // (numpy: equal weights, so the usual r^2)
        QVERIFY(std::abs(st.rsquared - 0.9984599311) < 1e-8);
        QVERIFY(std::abs(st.aic - (6 * std::log(0.42819047619 / 6) + 4)) < 1e-6);
        // stderr: sqrt(sigma^2 sxx / det * redchi)
        const double redchi = 0.42819047619 / 4;
        QVERIFY(std::abs(st.stderrs[0] - std::sqrt(0.25 * 55 / 105. * redchi)) < 1e-6);
        QVERIFY(std::abs(st.stderrs[1] - std::sqrt(0.25 * 6 / 105. * redchi)) < 1e-6);
        QVERIFY(std::abs(st.correl[1] - (-15 / std::sqrt(55. * 6))) < 1e-6);
        QCOMPARE(st.residual.size(), size_t(6));
        QVERIFY(std::abs(st.residual[0] - (1.0380952380952 - 1.1) / 0.5) < 1e-9);
        // the band at x = 2: t(0.8413, 4) * sqrt(g C g), g = (1, x)
        const std::vector<double> band = fitBand(st, {2.0}, 1, false);
        const double var = st.covar[0] + 4 * st.covar[1] + 4 * st.covar[3];
        QVERIFY(std::abs(band[0] - studentTQuantile((std::erf(1 / std::sqrt(2.)) + 1) / 2, 4) *
                                       std::sqrt(var)) < 1e-6);
        const std::vector<double> pred = fitBand(st, {2.0}, 1, true);
        QVERIFY(pred[0] > band[0]);
#endif
    }

    // (Feusz, plan §8.4) the band drawn around a fit: grey, half
    // transparent, around the curve
    void fitBandDrawn() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                                    "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0])\n"
                                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                    "Add('axis', name='x', autoadd=False)\n"
                                    "Add('axis', name='y', autoadd=False)\n"
                                    "Set('y/direction', 'vertical')\n"
                                    "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                                    "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                    "Set('values', {'a': 1.0380952380952, 'b': 1.9914285714286})\n"
                                    "Set('Band/hide', False)\nSet('Band/sigma', 2.0)\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        const PathItem* band = nullptr;
        const PathItem* curve = nullptr;
        // (the curve: drawn next)
        for (const Item& item : page.list.items())
            if (const auto* p = std::get_if<PathItem>(&item)) {
                if (p->fill && p->fill->color.alpha() < 255)
                    band = p;
                else if (band && !curve && p->stroke)
                    curve = p;
            }
        QVERIFY(band);
        QVERIFY(curve);
        QCOMPARE(band->fill->color.rgb(), QColor(0x80, 0x80, 0x80).rgb());
        // the curve's middle inside the band
        QCOMPARE(curve->path.elementCount(), 50);
        QVERIFY(band->path.contains(QPointF(curve->path.elementAt(25))));
        QVERIFY(band->path.boundingRect().height() > curve->path.boundingRect().height());
        // (none by default)
        Document plain;
        QVERIFY(loadCommandScript(
                    plain, QStringLiteral("SetData('xd', [0, 1, 2])\nSetData('yd', [1, 3, 5])\n"
                                          "Add('page', name='page1', autoadd=False)\n"
                                          "To('page1')\nAdd('graph', name='graph1')\n"
                                          "To('graph1')\nAdd('fit', name='fit1')\n"
                                          "Set('fit1/xData', 'xd')\nSet('fit1/yData', 'yd')\n"))
                    .ok);
        const RenderResult result = renderTest(plain, *pages(plain)[0]);
        for (const Item& item : result.list.items())
            if (const auto* p = std::get_if<PathItem>(&item))
                QVERIFY(!(p->fill && p->fill->color.alpha() < 255));
#endif
    }

    // (plan §7.6) several peaks at once. The numbers are those of SciPy 1.15
    // (curve_fit from the true values)
    void peakFits() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const auto s = [](const char* t) { return QString::fromLatin1(t); };
        const auto shape = [](const char* kind, double x, double at, double h, double w) {
            const double u = (x - at) / w;
            const double gauss = std::exp(-4 * std::log(2.) * u * u), lorentz = 1 / (1 + 4 * u * u);
            return h * (qstrcmp(kind, "g") == 0   ? gauss
                        : qstrcmp(kind, "l") == 0 ? lorentz
                                                  : 0.3 * lorentz + 0.7 * gauss);
        };
        // the second is on the side of the first; the third is alone
        QVariantList xs;
        for (int i = 0; i <= 120; ++i)
            xs << i * 0.5;
        ci.SetData(s("x"), xs);
        for (const char* kind : {"g", "l", "v"}) {
            QVariantList noisy, exact, down;
            for (int i = 0; i <= 120; ++i) {
                const double x = i * 0.5;
                const double y = 2 + 0.05 * x + shape(kind, x, 20, 10, 4) + shape(kind, x, 24, 6, 5) +
                                 shape(kind, x, 45, 4, 3);
                exact << y;
                down << -y;
                noisy << y + 0.1 * std::sin(12.9898 * i * i + 1);
            }
            ci.SetData(s(kind), noisy);
            ci.SetData(s(kind) + s("_exact"), exact);
            ci.SetData(s(kind) + s("_down"), down);
        }
        const auto run = [&](const char* name, QVariantMap settings) {
            if (!settings.contains(s("x")))
                settings[s("x")] = s("x");
            try {
                ci.AddOperation(s(name), s("Fit peaks"), settings);
                ci.RunOperation(s(name));
            } catch (const Error& e) {
                return e.message();
            }
            const auto result = doc.analysisResult(s(name));
            return result->ok ? QString() : result->problem();
        };
        const auto is = [&](const char* name, double value, double error, double within = 2e-5) {
            const auto v = doc.variableValue(s(name));
            const bool ok = v && v->ok && std::abs(v->number - value) < within * std::abs(value) &&
                            (std::isnan(error) ? std::isnan(v->error)
                                               : std::abs(v->error - error) < 2e-4 * error + 1e-12);
            if (!ok && v)
                qWarning("%s: %.10g +- %.10g (%s)", name, v->number, v->error,
                         qPrintable(v->problem()));
            return ok;
        };
        const double none = std::numeric_limits<double>::quiet_NaN();

        // Two tops are seen; three are asked for: the one on the side is found
        QCOMPARE(run("two", {{s("y"), s("g")}, {s("baseline"), s("line")}}), QString());
        QCOMPARE(doc.analysis(s("two"))->settings.value(s("peaks")).toInt(), 2);
        const QVariantMap line{{s("peaks"), 3}, {s("baseline"), s("line")}};
        const auto with = [](QVariantMap a, const QVariantMap& b) {
            a.insert(b);
            return a;
        };
        QCOMPARE(run("g3", with(line, {{s("y"), s("g")}})), QString());
        QVERIFY(is("g3/x1", 20.0155684877, 0.0308573303));
        QVERIFY(is("g3/h1", 10.1231028755, 0.1409993397));
        QVERIFY(is("g3/w1", 4.0034301726, 0.0407523620));
        QVERIFY(is("g3/x2", 24.0567482345, 0.0705458418));
        QVERIFY(is("g3/h2", 5.9644939954, 0.0815040968));
        QVERIFY(is("g3/w2", 4.9058850728, 0.1010751483));
        QVERIFY(is("g3/x3", 44.9988964425, 0.0151551888));
        QVERIFY(is("g3/h3", 4.0155795236, 0.0417793730));
        QVERIFY(is("g3/w3", 3.0129203631, 0.0372260932));
        QVERIFY(is("g3/b0", 1.9968495304, 0.0144776024));
        QVERIFY(is("g3/b1", 0.0501063147, 0.0004015328));
        QVERIFY(is("g3/area1", 43.1397991232, 0.9719310543));
        QVERIFY(is("g3/area2", 31.1474993837, 0.9861357813));
        QVERIFY(is("g3/area3", 12.8785833720, 0.1486483368));
        // (the errors of the areas are not independent)
        QVERIFY(std::abs(errorCorrelation(doc, s("g3/area1"), s("g3/area2")) + 0.97409339) < 1e-4);
        ci.SetVariable(s("ratio"), s("g3.area1/g3.area2"));
        // (0.054 if they were; expressions propagate errors by finite steps)
        QVERIFY(std::abs(doc.variableValue(s("ratio"))->error / 0.0745802348 - 1) < 0.01);

        QCOMPARE(run("l3", with(line, {{s("y"), s("l")}, {s("shape"), s("lorentzian")}})), QString());
        QVERIFY(is("l3/x2", 24.0350050264, 0.0282209945));
        QVERIFY(is("l3/w2", 4.9015689886, 0.0762187639));
        QVERIFY(is("l3/area1", 63.2635943670, 0.8431937052));
        QVERIFY(is("l3/area3", 19.2282981389, 0.3010527290));

        // without noise the true values are found, and downwards too
        const QVariantMap voigt = with(line, {{s("shape"), s("pseudo-voigt")}});
        QCOMPARE(run("v3", with(voigt, {{s("y"), s("v_exact")}})), QString());
        QCOMPARE(run("down", with(voigt, {{s("y"), s("v_down")}, {s("kind"), s("minima")}})), QString());
        for (const auto& [name, value] :
             {std::pair{"x1", 20.}, {"x2", 24.}, {"x3", 45.}, {"h2", 6.}, {"w2", 5.}, {"m1", 0.3},
              {"m2", 0.3}, {"m3", 0.3}, {"b0", 2.}, {"b1", 0.05}}) {
            const auto up = doc.variableValue(s("v3/") + s(name));
            const auto down = doc.variableValue(s("down/") + s(name));
            const double sign = name[0] == 'h' || name[0] == 'b' ? -1 : 1;
            QVERIFY2(std::abs(up->number - value) < 1e-3 * value, name);
            QVERIFY2(std::abs(down->number - sign * value) < 1e-3 * value, name);
        }

        // the sum is the model, and each part is a function
        QStringList log;
        const auto left = evaluateExpression1D(
            doc, s("g3.model(x) - g3.baseline(x) - g3.peak1(x) - g3.peak2(x) - g3.peak3(x)"), log);
        QVERIFY2(left && left->size() == 121, qPrintable(log.join(QLatin1Char('|'))));
        for (double v : *left)
            QVERIFY(std::abs(v) < 1e-12);
        const auto rest = evaluateExpression1D(doc, s("g - g3.model(x) - g3.residuals"), log);
        QVERIFY(rest && std::abs((*rest)[40]) < 1e-12);
        const auto places = std::dynamic_pointer_cast<const Dataset1D>(doc.evaluated(s("g3/positions")));
        QVERIFY(places && places->data().size() == 3 && places->serr());
        QCOMPARE(places->data()[1], doc.variableValue(s("g3/x2"))->number);
        QCOMPARE((*places->serr())[1], doc.variableValue(s("g3/x2"))->error);
        // the bands: of the sum, and of a part at its top, where it is its height's
        QVERIFY(modelBand(doc, s("g3.model"), {20.}, 1, false).at(0) > 0);
        const double height = modelBand(doc, s("g3.peak3"),
                                        {doc.variableValue(s("g3/x3"))->number}, 1, false).at(0);
        QVERIFY(std::abs(height / 0.0417793730 - 1) < 0.02); // (with Student's t for 110)
        const QStringList lines = expressionEvaluator()->evaluateText(doc, s("SUMMARY(g3)"))
                                      .split(s("\\\\"));
        QCOMPARE(lines.size(), 5); // (the errors of the data are not known: no chi^2)
        QVERIFY2(lines[0].contains(s("20.0")) && lines[0].contains(s("10.1")), qPrintable(lines[0]));

        // one width for all; a fixed value; bounds; a place given
        QCOMPARE(run("one", with(line, {{s("y"), s("g")}, {s("onewidth"), true}})), QString());
        QVERIFY(doc.variableValue(s("one/w"))->error > 0);
        QVERIFY(!doc.variable(s("one/w1")));
        QCOMPARE(run("fix", with(line, {{s("y"), s("g_exact")},
                                        {s("start"), QVariantMap{{s("x2"), 24.}, {s("w2"), 5}}},
                                        {s("fixed"), QVariantList{s("w2")}},
                                        {s("lower"), QVariantMap{{s("h1"), 0.}}}})), QString());
        QVERIFY(is("fix/w2", 5, none));
        QVERIFY(std::abs(doc.variableValue(s("fix/x1"))->number - 20) < 1e-4);
        QVERIFY(std::abs(doc.variableValue(s("fix/x2"))->number - 24) < 1e-4);
        // (the first is the one bounded, wherever it is)
        QCOMPARE(run("order", with(line, {{s("y"), s("g_exact")},
                                          {s("lower"), QVariantMap{{s("x1"), 40}}},
                                          {s("upper"), QVariantMap{{s("x1"), 50}}}})), QString());
        QVERIFY(std::abs(doc.variableValue(s("order/x1"))->number - 45) < 1e-4);
        QVERIFY(std::abs(doc.variableValue(s("order/x2"))->number - 20) < 1e-4);

        // saved with its results
        Document again;
        const auto loaded = loadCommandScript(again, documentSaveText(doc));
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(!again.outOfDate(s("g3")));
        QCOMPARE(again.variableValue(s("g3/area2"))->error, doc.variableValue(s("g3/area2"))->error);
        QCOMPARE(again.analysis(s("g3"))->settings, doc.analysis(s("g3"))->settings);

        // what is wrong is told
        QVERIFY(run("bad", {}).contains(s("no data is chosen")));
        QVERIFY(run("bad", {{s("y"), s("g")}, {s("shape"), s("round")}}).contains(s("no peak shape")));
        QVERIFY(run("bad", {{s("y"), s("g")}, {s("peaks"), 51}}).contains(s("from 1 to 50")));
        QVERIFY(run("bad", {{s("y"), s("g")}, {s("peaks"), 1}, {s("start"), QVariantMap{{s("x2"), 1}}}})
                    .contains(s("no parameter 'x2'")));
        QVERIFY(run("bad", {{s("y"), s("g")}, {s("peaks"), 1}, {s("fixed"), QVariantList{s("w1")}}})
                    .contains(s("no value to start from")));
        QVERIFY(run("bad", {{s("y"), s("g")}, {s("peaks"), 40}, {s("max"), 20}}).contains(s("Too few")));
        ci.SetData(s("flat"), QVariantList{1, 1, 1, 1, 1, 1, 1, 1});
        QVERIFY(!run("bad", {{s("y"), s("flat")}, {s("x"), QString()}}).isEmpty());
#endif
    }

    // ... found without a word of where they are, as well as from the true
    // values: peaks that overlap, of many sizes, with noise
    void peakFitsFindTheirStart() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const auto s = [](const char* t) { return QString::fromLatin1(t); };
        std::mt19937 random(7);
        // (the distributions of the standard library differ by compiler)
        const auto from = [&](double a, double b) { return a + (b - a) * (random() / 4294967296.); };
        QVariantList xs;
        for (int i = 0; i < 200; ++i)
            xs << i * 0.5;
        ci.SetData(s("x"), xs);
        int cases = 0, found = 0;
        for (int round = 0; round < 100; ++round) {
            const int count = 2 + round % 4;
            const bool gauss = round % 2 == 0;
            QVariantMap truth{{s("b0"), from(-5, 5)}, {s("b1"), from(-0.05, 0.05)}};
            double at = from(8, 20);
            std::vector<std::array<double, 3>> peaks;
            for (int k = 1; k <= count; ++k) {
                const double w = from(4, 9), h = from(3, 10);
                peaks.push_back({at, h, w});
                truth[QStringLiteral("x%1").arg(k)] = at;
                truth[QStringLiteral("h%1").arg(k)] = h;
                truth[QStringLiteral("w%1").arg(k)] = w;
                at += w * from(0.9, 2.2);
            }
            QVariantList ys;
            for (int i = 0; i < 200; ++i) {
                const double x = i * 0.5;
                double y = truth[s("b0")].toDouble() + truth[s("b1")].toDouble() * x;
                for (const auto& [c, h, w] : peaks) {
                    const double u = (x - c) / w;
                    y += h * (gauss ? std::exp(-4 * std::log(2.) * u * u) : 1 / (1 + 4 * u * u));
                }
                double noise = -6;
                for (int k = 0; k < 12; ++k)
                    noise += from(0, 1);
                ys << y + 0.1 * noise;
            }
            ci.SetData(s("y"), ys);
            const QVariantMap settings{{s("x"), s("x")},
                                       {s("y"), s("y")},
                                       {s("peaks"), count},
                                       {s("shape"), gauss ? s("gaussian") : s("lorentzian")},
                                       {s("baseline"), s("line")}};
            const auto chi2 = [&](const QVariantMap& more) {
                QVariantMap all = settings;
                all.insert(more);
                try {
                    ci.AddOperation(s("p"), s("Fit peaks"), all);
                    ci.RunOperation(s("p"));
                } catch (const Error&) {
                    return std::numeric_limits<double>::infinity();
                }
                return doc.variableValue(s("p/chi2"))->number;
            };
            const double best = chi2({{s("start"), truth}});
            if (!std::isfinite(best))
                continue;
            ++cases;
            const double got = chi2({});
            if (got <= 1.001 * best)
                ++found;
            else
                qWarning("round %d: %d peaks, chi2 %g, from the true values %g", round, count, got, best);
        }
        qInfo("%d of %d", found, cases);
        QVERIFY(cases >= 90);
        QVERIFY(found >= cases * 97 / 100);
#endif
    }

    // (plan §7.6, step 5) a fit as an operation
    void fitOperationResults() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const auto run = [&](const char* script) {
            const auto r = loadCommandScript(doc, QString::fromUtf8(script));
            return r.ok ? QString() : r.error;
        };
        const auto map = [](std::initializer_list<std::pair<const char*, QVariant>> items) {
            QVariantMap out;
            for (const auto& [key, v] : items)
                out[QLatin1String(key)] = v.typeId() == QMetaType::QString ? v.toString() : v;
            return out;
        };
        // (an automatic one)
        const auto add = [&](const char* name, const QVariantMap& settings) {
            try {
                ci.AddOperation(QLatin1String(name), QStringLiteral("Fit"), settings,
                                QStringLiteral("auto"));
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        const auto value = [&](const char* name) {
            const auto v = doc.variableValue(QLatin1String(name));
            return v && v->ok ? v->number : std::numeric_limits<double>::quiet_NaN();
        };
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-5; };
        QCOMPARE(run("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                     "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0], symerr=[0.5, 0.5, 0.5, 0.5, 0.5, 0.5])\n"
                     "AddOperation('fit1', 'Fit', {'x': 'xd', 'y': 'yd', 'model': 'a + b*x'})\n"),
                 QString());
        // it waits to be run
        QVERIFY(doc.analysis(QStringLiteral("fit1"))->manual);
        QVERIFY(doc.outOfDate(QStringLiteral("fit1")));
        QVERIFY(!doc.variableValue(QStringLiteral("fit1/a"))->ok);
        ci.RunOperation(QStringLiteral("fit1"));
        QVERIFY(!doc.outOfDate(QStringLiteral("fit1")));
        QVERIFY(near(value("fit1/a"), 1.0380952380952));
        QVERIFY(near(value("fit1/b"), 1.9914285714286));
        QVERIFY(near(value("fit1/chi2"), 0.42819047619));
        QCOMPARE(value("fit1/dof"), 4.);
        QVERIFY(near(value("fit1/r2"), 0.9984599311));
        QVERIFY(near(value("fit1/r"), std::sqrt(0.9984599311)));
        // the errors of the data are known: the parameters' follow them
        QVERIFY(near(doc.variableValue(QStringLiteral("fit1/a"))->error, std::sqrt(0.25 * 55 / 105.)));
        ExpressionEvaluator* ev = expressionEvaluator();
        QStringList log;
        const auto at = evaluateExpression1D(doc, QStringLiteral("fit1.model(xd)"), log);
        QVERIFY(at && near((*at)[2], 1.0380952380952 + 2 * 1.9914285714286));
        const auto left = evaluateExpression1D(doc, QStringLiteral("fit1.residuals"), log);
        QVERIFY(left && near((*left)[0], 1.1 - 1.0380952380952));
        QCOMPARE(ev->evaluateText(doc, QStringLiteral("EQ(fit1.model, 'symbols')")),
                 QStringLiteral("y = a + bx"));
        const QStringList lines = ev->evaluateText(doc, QStringLiteral("SUMMARY(fit1)"))
                                      .split(QStringLiteral("\\\\"));
        QCOMPARE(lines.size(), 5);
        QCOMPARE(lines[0], QStringLiteral("y = a + bx"));
        QVERIFY2(lines[2].startsWith(QStringLiteral("b = 1.99 ± ")), qPrintable(lines[2]));
        QVERIFY2(lines[3].startsWith(QStringLiteral("R^{2} = 0.998")), qPrintable(lines[3]));

        // saved with its results, as they are used for its band too
        const auto band = [](const Document& d) {
            return modelBand(d, QStringLiteral("fit1.model"), {2.0}, 1, false);
        };
        const auto before = band(doc);
        // (known errors: sqrt(g C g) with C of the errors 0.5)
        QCOMPARE(before.size(), size_t(1));
        QVERIFY(near(before[0], std::sqrt(0.25 * (55 - 4 * 15 + 4 * 6) / 105.)));
        QVERIFY(modelBand(doc, QStringLiteral("fit1.model(x, a=2)"), {2.0}, 1, false).empty());
        Document again;
        const auto loaded = loadCommandScript(again, documentSaveText(doc));
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(!again.outOfDate(QStringLiteral("fit1")));
        QCOMPARE(again.variableValue(QStringLiteral("fit1/b"))->number, value("fit1/b"));
        QVERIFY(near(band(again)[0], before[0]));

        // out of date when the data change, or the function
        ci.SetData(QStringLiteral("yd"), QVariantList{2, 4, 6, 8, 10, 12.5});
        QVERIFY(doc.outOfDate(QStringLiteral("fit1")));
        QVERIFY(near(value("fit1/b"), 1.9914285714286));
        ci.RunOperation(QStringLiteral("fit1"));
        QVERIFY(!ev->evaluateText(doc, QStringLiteral("SUMMARY(fit1)")).contains(QStringLiteral("chi")));
        // no errors: theirs come from the scatter, whatever is assumed
        const double error = doc.variableValue(QStringLiteral("fit1/b"))->error;
        QCOMPARE(add("fit2", map({{"x", "xd"}, {"y", "yd"}, {"defErr", 7.0}, {"fitter", "lm"}})),
                 QString());
        QVERIFY2(doc.variableValue(QStringLiteral("fit2/b"))->ok,
                 qPrintable(doc.variableValue(QStringLiteral("fit2/b"))->problem()));
        QVERIFY2(near(doc.variableValue(QStringLiteral("fit2/b"))->error, error),
                 qPrintable(QStringLiteral("%1 %2")
                                .arg(doc.variableValue(QStringLiteral("fit2/b"))->error, 0, 'g', 12)
                                .arg(error, 0, 'g', 12)));
        QVERIFY(near(value("fit2/b"), value("fit1/b")));

        // a function of the document, from its own values; parameters
        // fixed, or named as a statistic
        Function grow;
        grow.over = {QStringLiteral("t")};
        grow.exprs = {QStringLiteral("r*t**2 + c")};
        grow.params = {{QStringLiteral("r"), QStringLiteral("2")},
                       {QStringLiteral("c"), QStringLiteral("1+1")}};
        doc.applyOperation(OperationPartsSet::one(QStringLiteral("grow"), grow));
        ci.SetData(QStringLiteral("sq"), QVariantList{1, 2, 5, 10, 17, 26});
        QCOMPARE(add("fit3", map({{"x", "xd"},
                                  {"y", "sq"},
                                  {"model", "grow"},
                                  {"fixed", QVariantList{QStringLiteral("c")}},
                                  {"start", map({{"c", 1.0}})}})),
                 QString());
        QCOMPARE(doc.analysis(QStringLiteral("fit3"))
                     ->settings.value(QStringLiteral("start")).toMap().value(QStringLiteral("r")),
                 QVariant(2.));
        QVERIFY(near(value("fit3/r"), 1.));
        QCOMPARE(value("fit3/c"), 1.);
        QVERIFY(std::isnan(doc.variableValue(QStringLiteral("fit3/c"))->error));
        QCOMPARE(doc.function(QStringLiteral("fit3/model"))->over, QStringList{QStringLiteral("t")});
        QVERIFY(!add("no", map({{"y", "yd"}, {"start", map({{"nothing", 1.0}})}})).isEmpty());
        // no line: no correlation
        QCOMPARE(add("fit4", map({{"y", "sq"}, {"model", "a*x**2"}})), QString());
        QVERIFY(!doc.variable(QStringLiteral("fit4/r")));
        QVERIFY(doc.variable(QStringLiteral("fit4/r2")));
        // in part of the data; the others have no residual
        QCOMPARE(add("fit5", map({{"x", "xd"}, {"y", "sq"}, {"min", 1.0}, {"max", 3.0}})),
                 QString());
        QCOMPARE(value("fit5/dof"), 1.);
        const auto part = evaluateExpression1D(doc, QStringLiteral("fit5.residuals"), log);
        QVERIFY(part && std::isnan((*part)[0]) && std::isfinite((*part)[1]) && std::isnan((*part)[4]));
        QCOMPARE(add("fit6", map({{"x", "xd"}, {"y", "sq"}, {"upper", map({{"b", 2.0}})}})),
                 QString());
        QVERIFY(doc.analysisResult(QStringLiteral("fit6"))->problem().contains(
            QStringLiteral("b is at its bound")));
        // a file for Veusz says what it loses
        CommandInterface plot(doc);
        plot.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("q")}});
        plot.To(QStringLiteral("/q"));
        plot.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}});
        plot.To(QStringLiteral("g"));
        plot.Add(QStringLiteral("function"),
                 {{QStringLiteral("name"), QStringLiteral("f")},
                  {QStringLiteral("function"), QStringLiteral("fit1.model")},
                  {QStringLiteral("Band/hide"), false}});
        const QString lost = feuszOnlyFeatures(doc).join(QLatin1Char('\n'));
        QVERIFY2(lost.contains(QStringLiteral("Band")), qPrintable(lost));
        // renamed with what it gives
        renamePart(doc, QStringLiteral("fit5"), QStringLiteral("steep"));
        QCOMPARE(doc.function(QStringLiteral("steep/model"))->params.at(QStringLiteral("a")),
                 QStringLiteral("steep.a"));
#endif
    }

    // (plan §7.6, D27) a fit widget made an operation and a function plot:
    // the page is the same
    // the parameters of a fit are not independent: what is calculated from
    // them has the error of the line there, which least squares give exactly
    void fitErrorsCorrelated() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("built without Python");
#else
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const QVariantList x{1.0, 2.0, 3.0, 4.0, 7.0};
        ci.SetData(QStringLiteral("xd"), x);
        ci.SetData(QStringLiteral("yd"), QVariantList{2.1, 3.9, 6.2, 7.8, 14.3},
                   QVariantList{0.2, 0.2, 0.2, 0.2, 0.2});
        ci.SetFunction(QStringLiteral("line"), QStringLiteral("a + b*x"), {QStringLiteral("x")},
                       {{QStringLiteral("a"), QStringLiteral("1")},
                        {QStringLiteral("b"), QStringLiteral("1")}});
        ci.AddOperation(QStringLiteral("fit1"), QStringLiteral("Fit"),
                        {{QStringLiteral("x"), QStringLiteral("xd")},
                         {QStringLiteral("y"), QStringLiteral("yd")},
                         {QStringLiteral("model"), QStringLiteral("line")},
                         {QStringLiteral("fitter"), QStringLiteral("lm")}},
                        QStringLiteral("auto"));
        double mean = 0, spread = 0;
        for (const QVariant& v : x)
            mean += v.toDouble() / double(x.size());
        for (const QVariant& v : x)
            spread += (v.toDouble() - mean) * (v.toDouble() - mean);
        const auto lineError = [&](double at) {
            return 0.2 * std::sqrt(1. / double(x.size()) + (at - mean) * (at - mean) / spread);
        };
        const auto error = [&](const char* expr) {
            ci.SetVariable(QStringLiteral("v"), QLatin1String(expr));
            const auto v = doc.variableValue(QStringLiteral("v"));
            return v->ok ? v->error : -1.;
        };
        const auto near = [](double got, double wanted) {
            const bool ok = std::abs(got - wanted) < 1e-5 + 1e-4 * wanted;
            if (!ok)
                qWarning("%g, not %g", got, wanted);
            return ok;
        };
        QVERIFY(near(error("fit1.b"), 0.2 / std::sqrt(spread)));
        for (const double at : {0., 3.4, 10.}) {
            const QString n = QString::number(at);
            QVERIFY(near(error(qPrintable(QStringLiteral("fit1.a + fit1.b*%1").arg(n))),
                         lineError(at)));
            QVERIFY(near(error(qPrintable(QStringLiteral("fit1.model(%1)").arg(n))), lineError(at)));
        }
        // through other variables, one with its own error added
        ci.SetVariable(QStringLiteral("slope10"), QStringLiteral("fit1.b*10"));
        ci.SetVariable(QStringLiteral("own"), 5.0, QStringLiteral("0.3"));
        ci.SetVariable(QStringLiteral("mixed"), QStringLiteral("slope10 + own"));
        QVERIFY(near(error("fit1.a + slope10"), lineError(10)));
        QVERIFY(near(error("fit1.a + mixed"), std::hypot(lineError(10), 0.3)));
        QVERIFY(near(error("mixed - own"), 10 * 0.2 / std::sqrt(spread)));
        QVERIFY(near(error("mixed - slope10 - own"), 0));
        // (errors that cancel, used again)
        ci.SetVariable(QStringLiteral("none"), QStringLiteral("own - own*1"));
        QVERIFY(near(error("none + own"), 0.3));
        // given: its own, whatever the value is made of
        ci.SetVariable(QStringLiteral("given"), QStringLiteral("own*2"), QStringLiteral("0.4"));
        QVERIFY(near(error("given - own"), 0.5));
        // in a dataset, with the errors of its own
        QStringList log;
        const auto ds = evaluateDataset1D(doc, QStringLiteral("fit1.a + fit1.b*(xd*2)"), log);
        QVERIFY(ds && ds->serr());
        for (size_t i = 0; i < ds->serr()->size(); ++i)
            QVERIFY(near(ds->serr()->at(i), lineError(2 * x[qsizetype(i)].toDouble())));
        // results kept in a file: also when they are out of date
        ci.AddOperation(QStringLiteral("fit1"), QStringLiteral("Fit"),
                        doc.analysis(QStringLiteral("fit1"))->settings, QStringLiteral("manual"));
        ci.RunOperation(QStringLiteral("fit1"));
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("fit1.a + slope10"));
        Document back;
        const LoadResult loaded = loadCommandScript(back, documentSaveText(doc));
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(near(back.variableValue(QStringLiteral("v"))->error, lineError(10)));
        CommandInterface(back).SetData(QStringLiteral("xd"), QVariantList{1, 2, 3, 4, 5});
        QVERIFY(near(back.variableValue(QStringLiteral("v"))->error, lineError(10)));
#endif
    }

    void fitConverted() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        const auto drawn = [](const Document& d) {
            QStringList out;
            const RenderResult page = renderTest(d, *pages(d)[0]);
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item)) {
                    QString line = p->fill ? p->fill->color.name(QColor::HexArgb) : QString();
                    if (p->stroke)
                        line += QStringLiteral(" w%1").arg(p->stroke->width);
                    for (int i = 0; i < p->path.elementCount(); ++i)
                        line += QStringLiteral(" %1,%2")
                                    .arg(p->path.elementAt(i).x, 0, 'f', 3)
                                    .arg(p->path.elementAt(i).y, 0, 'f', 3);
                    out << line;
                }
            return out;
        };
        for (const char* extra :
             {"Set('fit1/fitRange', True)\nSet('x/min', 1.0)\nSet('x/max', 4.0)\n",
              "Set('fit1/variable', 'y')\nSet('fit1/function', 'a+b*y')\n",
              "Set('fit1/fixed', ['a'])\nSet('fit1/fitMin', 1.0)\nSet('fit1/key', 'the fit')\n"
              "Set('/StyleSheet/fit/Line/width', '3pt')\n"}) {
            Document doc;
            doc.setTrusted(true);
            const auto r = loadCommandScript(
                doc, QStringLiteral("SetData('run/xd', [0, 1, 2, 3, 4, 5])\n"
                                    "SetData('run/yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0])\n"
                                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                    "Set('dataScope', '/run')\n"
                                    "Add('axis', name='x', autoadd=False)\n"
                                    "Add('axis', name='y', autoadd=False)\n"
                                    "Set('y/direction', 'vertical')\n"
                                    // (a fit adds its data to an automatic axis,
                                    // a function its values)
                                    "Set('x/min', 0.5)\nSet('x/max', 4.5)\n"
                                    "Set('y/min', 0.0)\nSet('y/max', 12.0)\n"
                                    "Add('label', name='out', autoadd=False)\n"
                                    "Set('out/hide', True)\n"
                                    "Add('xy', name='points', autoadd=False)\n"
                                    "Set('points/xData', 'xd')\nSet('points/yData', 'yd')\n"
                                    "Add('fit', name='fit1', autoadd=False)\n"
                                    "Set('fit1/xData', 'xd')\nSet('fit1/yData', 'yd*1')\n"
                                    "Set('fit1/Line/color', 'blue')\nSet('fit1/outLabel', 'out')\n"
                                    "Set('fit1/Band/hide', False)\n") +
                         QLatin1String(extra) +
                         QStringLiteral("Action('fit', widget='/page1/graph1/fit1')\n"));
            QVERIFY2(r.ok, qPrintable(r.error));
            const QStringList before = drawn(doc);
            const auto stats = fitStatistics(doc, QStringLiteral("/page1/graph1/fit1"));
            // (without the time it was saved at)
            const auto saved = [&] { return documentSaveText(doc).section(QLatin1Char('\n'), 3); };
            const QString old = saved();
            QString name;
            try {
                name = convertFit(doc, QStringLiteral("/page1/graph1/fit1"));
            } catch (const Error& e) {
                QFAIL(qPrintable(e.message()));
            }
            QCOMPARE(name, QStringLiteral("fit1"));
            const Widget* w = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/fit1"));
            QCOMPARE(w->typeName(), QStringLiteral("function"));
            QCOMPARE(drawn(doc), before);
            QVERIFY(!doc.outOfDate(name));
            for (size_t i = 0; i < stats.values.size(); ++i) {
                const auto v = doc.variableValue(QStringLiteral("fit1/") + stats.names[qsizetype(i)]);
                QCOMPARE(v->number, stats.values[i]);
                QVERIFY(stats.vary[i] ? std::abs(v->error - stats.stderrs[i]) < 1e-12
                                      : std::isnan(v->error));
            }
            QVERIFY(std::abs(doc.variableValue(QStringLiteral("fit1/chi2"))->number - stats.chisqr) <
                    1e-12);
            QCOMPARE(int(doc.variableValue(QStringLiteral("fit1/dof"))->number), stats.nfree);
            // another run changes nothing much
            CommandInterface(doc).RunOperation(name);
            QVERIFY(std::abs(doc.variableValue(QStringLiteral("fit1/b"))->number - stats.values[1]) <
                    1e-4);
            doc.undo();
            doc.undo();
            QCOMPARE(saved(), old);
        }
#endif
    }

    // (Feusz, plan §7.6) functions of the document plotted: over their own
    // domain, with parameters, as curves (x, y)(t) and F(x, y) = 0
    void documentFunctions() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        // the bounds of the lines drawn, in cm of a graph of 10 cm
        const auto bounds = [](const QString& script, int* points = nullptr) {
            Document doc;
            const auto r = loadCommandScript(
                doc, QStringLiteral(
                         "SetVariable('top', 2)\n"
                         "SetFunction('line', 'a*x + b', params={'a': 1, 'b': 0},"
                         " domain={'x': [0.5, 'top/2']})\n"
                         "SetFunction('circle', ['r*cos(s)', 'r*sin(s)'], over=['s'],"
                         " params={'r': 'top/2'}, domain={'s': [0, '2*pi']})\n"
                         "SetFunction('ring', 'x**2 + y**2 - 1', over=['x', 'y'], implicit=True)\n"
                         "Set('width', '10cm')\nSet('height', '10cm')\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                         "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                         "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                         "Set('Border/hide', True)\n"
                         "Add('axis', name='x', autoadd=False)\n"
                         "Add('axis', name='y', autoadd=False)\n"
                         "Set('x/min', 0.0)\nSet('x/max', 2.0)\n"
                         "Set('y/min', 0.0)\nSet('y/max', 2.0)\n"
                         "Set('y/direction', 'vertical')\n"
                         "Set('x/hide', True)\nSet('y/hide', True)\n") +
                         script);
            QRectF out;
            if (!r.ok) {
                qWarning() << r.error;
                return out;
            }
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            if (!page.skippedTypes.isEmpty()) {
                qWarning() << page.skippedTypes;
                return out;
            }
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                    out = out.united(p->path.boundingRect());
                    if (points)
                        *points += p->path.elementCount();
                }
            const double cm = 720.0 / 25.4;
            return QRectF(out.x() / cm, 10 - out.bottom() / cm, out.width() / cm, out.height() / cm);
        };
        const auto near = [](const QRectF& a, const QRectF& b) {
            const bool ok = std::abs(a.x() - b.x()) < 0.02 && std::abs(a.y() - b.y()) < 0.02 &&
                            std::abs(a.width() - b.width()) < 0.06 &&
                            std::abs(a.height() - b.height()) < 0.06;
            if (!ok)
                qWarning() << a << b;
            return ok;
        };
        const QString function = QStringLiteral("Add('function', name='f', autoadd=False)\nTo('f')\n"
                                                "Set('steps', 401)\n");
        // its own domain (0.5 to 1), unless the plot has one
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', 'line')\n")),
                     QRectF(2.5, 2.5, 2.5, 2.5)));
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', 'line(x, a=2, b=0.5)')\n"
                                                      "Set('max', 0.75)\n")),
                     QRectF(2.5, 7.5, 1.25, 2.5)));
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', 'line(x) + 0')\n")),
                     QRectF(0, 0, 10, 10)));
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', 'line')\nSet('variable', 'y')\n"
                                                      "Set('min', 0)\n")),
                     QRectF(0, 0, 5, 5)));
        // a curve: a quarter of the circle is on the page
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', 'circle')\n"
                                                      "Set('variable', 't')\n")),
                     QRectF(0, 0, 5, 5)));
        QVERIFY(near(bounds(function + QStringLiteral("Set('function', '1 + t, 0.5')\n"
                                                      "Set('variable', 't')\nSet('max', 0.5)\n")),
                     QRectF(5, 2.5, 2.5, 0)));
        // ... and it sets the ranges of its axes
        QVERIFY(near(bounds(QStringLiteral("Set('x/min', 'Auto')\nSet('x/max', 'Auto')\n"
                                           "Set('y/min', 'Auto')\nSet('y/max', 'Auto')\n"
                                           "Set('x/autoRange', 'exact')\nSet('y/autoRange', 'exact')\n") +
                            function +
                            QStringLiteral("Set('function', 'circle')\nSet('variable', 't')\n")),
                     QRectF(0, 0, 10, 10)));
        QVERIFY(near(bounds(QStringLiteral("Add('implicit', name='i', autoadd=False)\nTo('i')\n"
                                           "Set('function', 'ring')\n")),
                     QRectF(0, 0, 5, 5)));
        // (one coordinate is no curve, and a curve no value: told)
        Document doc;
        for (const char* set : {"Set('f/function', 't')\nSet('f/variable', 't')\n"}) {
            QVERIFY(loadCommandScript(doc, QStringLiteral("Add('page', name='page1')\nTo('page1')\n"
                                                          "Add('graph', name='g')\nTo('g')\n"
                                                          "Add('function', name='f')\n") +
                                               QLatin1String(set))
                        .ok);
            QVERIFY(renderTest(doc, *pages(doc)[0])
                        .skippedTypes.join(QString())
                        .contains(QLatin1String("2 coordinates")));
        }
#endif
    }

    // (Feusz, plan §8.4) implicit functions F(x, y) = 0: the zero contour
    // on a grid, refined where it crosses (quadtree), joined into lines
    void implicitCircle() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        // the stroked lines and how far their points are from the unit circle
        // (in data units: the axes from -2 to 2 over 10cm)
        const auto trace = [](const QString& extra, int& lines, double& error) {
            Document doc;
            if (!loadCommandScript(
                     doc,
                     QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                    "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                    "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                    "Set('Border/hide', True)\n"
                                    "Add('axis', name='x', autoadd=False)\n"
                                    "Add('axis', name='y', autoadd=False)\n"
                                    "Set('x/min', -2.0)\nSet('x/max', 2.0)\n"
                                    "Set('y/min', -2.0)\nSet('y/max', 2.0)\n"
                                    "Set('y/direction', 'vertical')\n"
                                    "Set('x/hide', True)\nSet('y/hide', True)\n"
                                    "Add('implicit', name='c', autoadd=False)\nTo('c')\n"
                                    "Set('function', 'x**2 + y**2 - 1')\nSet('steps', 10)\n") +
                         extra)
                     .ok)
                return false;
            const RenderResult page = renderTest(doc, *pages(doc)[0]);
            if (!page.skippedTypes.isEmpty())
                return false;
            const double cm = 720.0 / 25.4;
            lines = 0;
            error = 0;
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                    ++lines;
                    for (int i = 0; i < p->path.elementCount(); ++i) {
                        const double x = p->path.elementAt(i).x / (2.5 * cm) - 2;
                        const double y = 2 - p->path.elementAt(i).y / (2.5 * cm);
                        error = std::max(error, std::abs(std::hypot(x, y) - 1));
                    }
                }
            return true;
        };
        int lines = 0;
        double grid = 0, fine = 0;
        QVERIFY(trace({}, lines, grid));
        QCOMPARE(lines, 1);
        QVERIFY2(grid > 0.005 && grid < 0.05, qPrintable(QString::number(grid)));
        QVERIFY(
            trace(QStringLiteral("Set('precision', 'quadtree')\nSet('depth', 4)\n"), lines, fine));
        // (one closed line from the cells' pieces)
        QCOMPARE(lines, 1);
        QVERIFY2(fine < grid / 20, qPrintable(QString::number(fine)));
#endif
    }

    // many pieces are joined quickly; the curve stays within its axes; a
    // drawing that is not wanted any more stops
    void implicitLarge() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        const auto script = [](const QString& extra) {
            return QStringLiteral("Set('width', '10cm')\nSet('height', '10cm')\n"
                                  "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                  "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                  "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                  "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                  "Set('Border/hide', True)\n"
                                  "Add('axis', name='x', autoadd=False)\n"
                                  "Add('axis', name='y', autoadd=False)\n"
                                  "Set('x/min', -2.0)\nSet('x/max', 2.0)\n"
                                  "Set('y/min', -2.0)\nSet('y/max', 2.0)\n"
                                  "Set('y/direction', 'vertical')\n"
                                  "Set('x/hide', True)\nSet('y/hide', True)\n"
                                  "Add('implicit', name='c', autoadd=False)\nTo('c')\n"
                                  "Set('precision', 'quadtree')\n") +
                   extra;
        };
        const auto strokes = [](const RenderResult& r) {
            int n = 0;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item))
                    n += p->stroke.has_value();
            return n;
        };
        {
            // about 30000 cells crossed by closed curves
            Document doc;
            QVERIFY(loadCommandScript(doc, script(QStringLiteral(
                                               "Set('function', 'sin(20*x)+sin(20*y)-0.5')\n"
                                               "Set('steps', 600)\nSet('depth', 1)\n")))
                        .ok);
            QElapsedTimer timer;
            timer.start();
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            qInfo() << "joined" << strokes(r) << "lines in" << timer.elapsed() << "ms";
            // (ovals, some cut by the edges, and none in pieces)
            QVERIFY(strokes(r) > 100 && strokes(r) < 200);
            QVERIFY(timer.elapsed() < 5000);
        }
        {
            // a circle that reaches into cells between their corners
            Document doc;
            QVERIFY(loadCommandScript(doc, script(QStringLiteral(
                                               "Set('function', 'x**2+(y-0.5)**2-1.05**2')\n"
                                               "Set('steps', 4)\nSet('depth', 5)\n")))
                        .ok);
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            QCOMPARE(strokes(r), 1);
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                    const double unit = 2.5 * 720.0 / 25.4;
                    QVERIFY(std::abs(p->path.boundingRect().width() - 2.1 * unit) < 0.01 * unit);
                    QCOMPARE(p->path.elementAt(0).x, p->path.currentPosition().x());
                }
        }
        {
            // axes over a quarter of the graph
            Document doc;
            QVERIFY(loadCommandScript(doc, script(QStringLiteral(
                                               "Set('function', 'x-y')\nSet('steps', 20)\n"
                                               "Set('../x/upperPosition', 0.5)\n"
                                               "Set('../y/upperPosition', 0.5)\n")))
                        .ok);
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            QCOMPARE(strokes(r), 1);
            const double half = 5 * 720.0 / 25.4;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->stroke) {
                    const QRectF b = p->path.boundingRect();
                    QVERIFY(b.right() < half + 2 && b.top() > half - 2 && b.width() > half - 2);
                }
        }
#endif
    }

    // (Feusz, plan §8.4) relative stacking: each bar from the end of the
    // one beneath it, positive up and negative down; missing values add
    // nothing; the key's order reversed if asked
    void barsStackedRelative() {
        Document doc;
        QVERIFY(
            loadCommandScript(
                doc, QStringLiteral("SetData('a', [2.0, -1.0])\nSetData('b', [-1.0, nan])\n"
                                    "SetData('c', [1.0, -2.0])\n"
                                    "Set('width', '10cm')\nSet('height', '10cm')\n"
                                    "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                    "Set('leftMargin', '0cm')\nSet('rightMargin', '0cm')\n"
                                    "Set('topMargin', '0cm')\nSet('bottomMargin', '0cm')\n"
                                    "Add('axis', name='x', autoadd=False)\n"
                                    "Add('axis', name='y', autoadd=False)\n"
                                    "Set('y/direction', 'vertical')\n"
                                    "Set('y/min', -4.0)\nSet('y/max', 4.0)\n"
                                    "Add('bar', name='bar1', autoadd=False)\nTo('bar1')\n"
                                    "Set('lengths', ('a', 'b', 'c'))\n"
                                    "Set('keys', ('A', 'B', 'C'))\n"
                                    "Set('mode', 'stacked-relative')\nSet('keyOrder', 'reversed')\n"
                                    "To('..')\nAdd('key', name='key1', autoadd=False)\n"
                                    "Set('key1/Background/hide', True)\n"
                                    "Set('key1/Border/hide', True)\n"))
                .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        // the bars' value ranges (y: 4 at the top, -4 at the bottom of 10cm)
        const double cm = 720.0 / 25.4;
        const auto value = [&](double y) { return 4 - y / (10 * cm) * 8; };
        std::vector<std::pair<double, double>> bars; // (low, high) of each bar drawn
        QStringList keys;
        for (const Item& item : page.list.items()) {
            if (const auto* p = std::get_if<PathItem>(&item); p && p->fill) {
                // (not the key's symbols, nor the page)
                for (const QPolygonF& poly : p->path.toSubpathPolygons()) {
                    const QRectF b = poly.boundingRect();
                    if (b.height() > 0.5 * cm && b.height() < 9 * cm)
                        bars.emplace_back(std::round(value(b.bottom()) * 100) / 100,
                                          std::round(value(b.top()) * 100) / 100);
                }
            } else if (const auto* t = std::get_if<TextItem>(&item)) {
                if (t->text.size() == 1)
                    keys << t->text;
            }
        }
        // a: 0..2 and -1..0; b: -1..0 (the second missing); c: 2..3 and -3..-1
        const std::vector<std::pair<double, double>> expected{
            {0, 2}, {-1, 0}, {-1, 0}, {2, 3}, {-3, -1}};
        QCOMPARE(bars, expected);
        QCOMPARE(keys,
                 QStringList({QStringLiteral("C"), QStringLiteral("B"), QStringLiteral("A")}));
    }

    // ... where a value is missing (nan, infinite, or beyond the end of a
    // shorter dataset) nothing is drawn, not even an outline or an error
    // bar, and the axis covers all the bars there are
    void barsStackedRelativeMissing() {
        for (const char* direction : {"vertical", "horizontal"}) {
            const bool horz = QLatin1String(direction) == QLatin1String("horizontal");
            Document doc;
            const LoadResult loaded = loadCommandScript(
                doc, QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                    "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                    "Add('axis', name='x', autoadd=False)\n"
                                    "Add('axis', name='y', autoadd=False)\n"
                                    "Set('y/direction', 'vertical')\n"
                                    "Set('x/hide', True)\nSet('y/hide', True)\n"
                                    "Set('x/autoRange', 'exact')\nSet('y/autoRange', 'exact')\n"
                                    "Set('Border/hide', True)\nSet('Background/hide', True)\n"
                                    "Add('bar', name='bar1', autoadd=False)\nTo('bar1')\n"
                                    "Set('direction', '%1')\nSet('lengths', ('a', 'b', 'c'))\n"
                                    "Set('mode', 'stacked-relative')\n"
                                    "Set('errorstyle', 'barends')\nSet('ErrorBarLine/color', 'red')\n")
                         .arg(QLatin1String(direction)));
            QVERIFY2(loaded.ok, qPrintable(loaded.error));
            CommandInterface ci(doc);
            ci.SetData(QStringLiteral("a"), QVariantList{2, -1, 3, 4}, QVariantList{1, 1, 1, 1});
            ci.SetData(QStringLiteral("b"), QVariantList{-1, qQNaN(), qInf()}, QVariantList{1, 1, 1});
            ci.SetData(QStringLiteral("c"), QVariantList{1, -2, 1, 5});
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            int bars = 0, errors = 0;
            for (const Item& item : r.list.items()) {
                const auto* p = std::get_if<PathItem>(&item);
                if (!p)
                    continue;
                int parts = 0;
                for (int i = 0; i < p->path.elementCount(); ++i)
                    parts += p->path.elementAt(i).isMoveTo();
                if (p->stroke && p->stroke->color == QColor(Qt::red))
                    errors += parts;
                else if (p->fill && p->fill->color != QColor(Qt::white))
                    bars += parts;
            }
            QCOMPARE(errors, 3 * 5); // (a line and two ends for 4 of a and 1 of b)
            QCOMPARE(bars, 9);
            const auto range = r.axisDataRanges.at(horz ? QStringLiteral("/page1/g/x")
                                                        : QStringLiteral("/page1/g/y"));
            QCOMPARE(range[0], -3.0);
            QCOMPARE(range[1], 9.0);
        }
    }

    // (D23) the automatic range covers the bars beyond the end of the
    // shortest dataset, in all the stacked modes
    void barsStackedRange() {
        for (const char* mode : {"stacked", "stacked-area", "stacked-relative"}) {
            for (const char* axis : {"x", "y"}) {
                Document doc;
                const bool horz = QLatin1String(axis) == QLatin1String("x");
                const LoadResult loaded = loadCommandScript(
                    doc, QStringLiteral("SetData('a', [2.0, -1.0, 3.0, 9.0, -5.0])\n"
                                        "SetData('b', [1.0, nan])\nSetData('c', [1.0, 1.0, 1.0, 2.0])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='g')\nTo('g')\n"
                                        "Set('%1/autoRange', 'exact')\n"
                                        "Add('bar', name='bar1', autoadd=False)\n"
                                        "Set('bar1/direction', '%2')\n"
                                        "Set('bar1/lengths', ('a', 'b', 'c'))\nSet('bar1/mode', '%3')\n")
                             .arg(QLatin1String(axis),
                                  horz ? QStringLiteral("horizontal") : QStringLiteral("vertical"),
                                  QLatin1String(mode)));
                QVERIFY2(loaded.ok, qPrintable(loaded.error));
                const RenderResult r = renderTest(doc, *pages(doc)[0]);
                const auto range = r.axisDataRanges.at(QStringLiteral("/page1/g/") + QLatin1String(axis));
                QCOMPARE(range[0], -5.0);
                QCOMPARE(range[1], 11.0);
            }
        }
    }

    // (Feusz) iminuit as the fitter, as Veusz uses it when installed:
    // the same minimum, and its errors
    void fitMinuit() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#else
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("SetData('xd', [0, 1, 2, 3, 4, 5])\n"
                                        "SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0],\n"
                                        "        symerr=[0.5, 0.5, 0.5, 0.5, 0.5, 0.5])\n"
                                        "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                                        "Add('fit', name='fit1', autoadd=False)\nTo('fit1')\n"
                                        "Set('xData', 'xd')\nSet('yData', 'yd')\n"
                                        "Set('fitter', 'iminuit')\n"))
                    .ok);
        QStringList log;
        FitReport report;
        try {
            report = fitWidget(doc, QStringLiteral("/page1/graph1/fit1"), log);
        } catch (const Error& e) {
            if (e.message().contains(QStringLiteral("not installed")))
                QSKIP("iminuit is not installed");
            QFAIL(qPrintable(e.message()));
        }
        QVERIFY(log.contains(QStringLiteral("Fitting via Minuit:")));
        QCOMPARE(report.names, QStringList({QStringLiteral("a"), QStringLiteral("b")}));
        QVERIFY(std::abs(report.values[0] - 1.0381) < 1e-3);
        QVERIFY(std::abs(report.values[1] - 1.9914) < 1e-3);
        // sigma 0.5: errors sqrt(0.25 sxx / det) and sqrt(0.25 n / det)
        QVERIFY(std::abs(report.errors[0] - std::sqrt(0.25 * 55 / 105.)) < 1e-3);
        QVERIFY(std::abs(report.errors[1] - std::sqrt(0.25 * 6 / 105.)) < 1e-3);
        QCOMPARE(report.dof, 4);
#endif
    }

    // a vector field draws a line twice the base length per unit vector
    // through each cell centre; with arrows, a filled head on each
    void vectorFields() {
        const QString script = QStringLiteral(
            "SetData2D('dx', [[1.0, 0.0]], xrange=(0, 2), yrange=(0, 1))\n"
            "SetData2D('dy', [[0.0, 1.0]], xrange=(0, 2), yrange=(0, 1))\n"
            "Set('width', '10cm')\nSet('height', '5cm')\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\nTo('x')\n"
            "Set('min', 0.0)\nSet('max', 2.0)\nTo('..')\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
            "Add('vectorfield', name='v', autoadd=False)\nTo('v')\n"
            "Set('data1', 'dx')\nSet('data2', 'dy')\nSet('Line/color', 'red')\n");
        auto redPaths = [](const RenderResult& page) {
            std::vector<const PathItem*> out;
            for (const Item& item : page.list.items())
                if (const auto* p = std::get_if<PathItem>(&item);
                    p && p->stroke && p->stroke->color == QColor(Qt::red))
                    out.push_back(p);
            return out;
        };
        Document doc;
        QVERIFY(loadCommandScript(doc, script).ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        const auto lines = redPaths(page);
        QCOMPARE(lines.size(), size_t(1));
        const QPainterPath& p = lines[0]->path;
        QCOMPARE(p.elementCount(), 4);
        // (1, 0): horizontal, 20pt long; (0, 1): vertical, 20pt long
        QCOMPARE(p.elementAt(1).x - p.elementAt(0).x, 20.0);
        QCOMPARE(p.elementAt(1).y, p.elementAt(0).y);
        QCOMPARE(p.elementAt(2).y - p.elementAt(3).y, 20.0);
        QCOMPARE(p.elementAt(2).x, p.elementAt(3).x);
        QVERIFY(p.elementAt(3).x > p.elementAt(1).x); // in the second cell

        Document arrows;
        QVERIFY(
            loadCommandScript(arrows, script + QStringLiteral("Set('arrowfront', 'arrow')\n")).ok);
        const RenderResult page2 = renderTest(arrows, *pages(arrows)[0]);
        QCOMPARE(page2.skippedTypes, QStringList{});
        int heads = 0, shafts = 0;
        for (const PathItem* item : redPaths(page2))
            (item->fill ? heads : shafts)++;
        QCOMPARE(heads, 2);
        QCOMPARE(shafts, 2);

        // patterned arrow heads: hatched within each head, outlined
        Document hatched;
        QVERIFY(loadCommandScript(hatched,
                                  script + QStringLiteral("Set('arrowfront', 'arrow')\n"
                                                          "Set('Fill/style', 'forward diagonals')\n"
                                                          "Set('Fill/color', 'blue')\n"))
                    .ok);
        const RenderResult page3 = renderTest(hatched, *pages(hatched)[0]);
        QCOMPARE(page3.skippedTypes, QStringList{});
        int blue = 0, redFilled = 0;
        for (const Item& item : page3.list.items())
            if (const auto* pi = std::get_if<PathItem>(&item)) {
                blue += pi->stroke && pi->stroke->color == QColor(Qt::blue);
                redFilled += pi->fill && pi->fill->color == QColor(Qt::red);
            }
        QVERIFY(blue >= 2);     // hatching lines
        QCOMPARE(redFilled, 0); // (no solid heads)
        QCOMPARE(int(redPaths(page3).size()), 4);

        // the line hidden (Veusz: a NoPen): heads filled, no shafts
        Document noLine;
        QVERIFY(loadCommandScript(noLine, script + QStringLiteral("Set('arrowfront', 'arrow')\n"
                                                                  "Set('Line/hide', True)\n"
                                                                  "Set('Fill/color', 'green')\n"))
                    .ok);
        const RenderResult page4 = renderTest(noLine, *pages(noLine)[0]);
        QCOMPARE(page4.skippedTypes, QStringList{});
        int green = 0, stroked = 0;
        for (const Item& item : page4.list.items())
            if (const auto* pi = std::get_if<PathItem>(&item)) {
                green += pi->fill && pi->fill->color == QColor(0, 128, 0);
                stroked += pi->stroke && pi->stroke->color == QColor(Qt::red);
            }
        QCOMPARE(green, 2);
        QCOMPARE(stroked, 0);
    }

    // a key lists the plotters with keys in order, one row each, in
    // the bottom right corner by default; two columns split the entries
    void keys() {
        const QString script = QStringLiteral(
            "Set('width', '10cm')\nSet('height', '5cm')\n"
            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
            "Add('axis', name='x', autoadd=False)\nTo('x')\n"
            "Set('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
            "Add('axis', name='y', autoadd=False)\nTo('y')\n"
            "Set('direction', 'vertical')\nSet('min', 0.0)\nSet('max', 1.0)\nTo('..')\n"
            "Add('xy', name='a', autoadd=False)\nTo('a')\n"
            "Set('xData', [0.5])\nSet('yData', [0.5])\nSet('key', 'First')\nTo('..')\n"
            "Add('xy', name='b', autoadd=False)\nTo('b')\n"
            "Set('xData', [0.5])\nSet('yData', [0.5])\nTo('..')\n"
            "Add('xy', name='c', autoadd=False)\nTo('c')\n"
            "Set('xData', [0.5])\nSet('yData', [0.5])\nSet('key', 'Second')\nTo('..')\n"
            "Add('key', name='key1', autoadd=False)\nTo('key1')\n");
        auto keyTexts = [](const RenderResult& page) {
            std::vector<const TextItem*> out;
            for (const Item& item : page.list.items())
                if (const auto* t = std::get_if<TextItem>(&item);
                    t && (t->text == QLatin1String("First") || t->text == QLatin1String("Second")))
                    out.push_back(t);
            return out;
        };
        Document doc;
        QVERIFY(loadCommandScript(doc, script).ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(page.skippedTypes, QStringList{});
        auto texts = keyTexts(page);
        QCOMPARE(texts.size(), size_t(2));
        QCOMPARE(texts[0]->text, QStringLiteral("First"));
        QVERIFY(texts[1]->origin.y() > texts[0]->origin.y());
        QCOMPARE(texts[1]->origin.x(), texts[0]->origin.x());

        Document two;
        QVERIFY(loadCommandScript(two, script + QStringLiteral("Set('columns', 2)\n")).ok);
        const RenderResult page2 = renderTest(two, *pages(two)[0]);
        texts = keyTexts(page2);
        QCOMPARE(texts.size(), size_t(2));
        QCOMPARE(texts[1]->origin.y(), texts[0]->origin.y());
        QVERIFY(texts[1]->origin.x() > texts[0]->origin.x());
    }

    // Veusz' line and polygon clipping (qtloops)
    // a log axis takes its range from the values it can show, whatever
    // draws them
    void logAxisRanges() {
        const struct {
            const char* name;
            const char* commands;
            const char* axis;
            double lo, hi;
        } cases[] = {
            {"fit", "Add('fit', name='p', xData='i', yData='v', function='a+b*x')\n", "y", 2, 50},
            {"bar", "Add('bar', name='p')\nSet('p/lengths', ('v',))\n", "y", 2, 50},
            {"stacked", "Add('bar', name='p', mode='stacked')\nSet('p/lengths', ('v', 'v'))\n", "y", 2,
             100},
            {"bar positions",
             "Add('bar', name='p', posn='v')\nSet('p/lengths', ('i',))\n", "x", 2, 50},
            {"boxplot", "Add('boxplot', name='p')\nSet('p/values', ('v',))\n", "y", 2, 50},
            {"boxplot positions",
             "Add('boxplot', name='p', posn='zero')\nSet('p/values', ('v', 'i'))\n", "x", 3, 4},
            {"image", "Add('image', name='p', data='z')\n", "x", 5, 20},
            {"contour", "Add('contour', name='p', data='z')\n", "x", 5, 20},
            {"image centres", "Add('image', name='p', data='c')\n", "x", 1, 145},
            {"vectorfield", "Add('vectorfield', name='p', data1='z', data2='z')\n", "x", 5, 20},
        };
        for (const auto& c : cases) {
            Document doc;
            const auto r = loadCommandScript(
                doc, QStringLiteral(
                         "SetData('v', [2.0, -3.0, 0.0, 50.0])\nSetData('i', [1.0, 2.0, 3.0, 4.0])\n"
                         "SetData('zero', [0.0, 3.5])\n"
                         "SetData2D('z', [[1.0, 2.0], [3.0, 5.0], [3.0, 5.0]], xedge=[-10.0, 5.0, 20.0],"
                         " yedge=[1.0, 2.0, 3.0, 4.0])\n"
                         "SetData2D('c', [[1.0, 2.0, 1.0]], xcent=[1.0, 10.0, 100.0], ycent=[1.0])\n"
                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                         "Add('graph', name='g')\nTo('g')\n"
                         "Set('x/autoRange', 'exact')\nSet('y/autoRange', 'exact')\nSet('%1/log', True)\n")
                             .arg(QLatin1String(c.axis)) +
                         QLatin1String(c.commands));
            QVERIFY2(r.ok, c.name);
            const RenderResult res = renderTest(doc, *pages(doc)[0]);
            bool found = false;
            for (const AxisBox& b : res.axisBoxes)
                if (b.path == QStringLiteral("/page1/g/") + QLatin1String(c.axis)) {
                    found = true;
                    QVERIFY2(std::abs(b.inverse.v0 - c.lo) < 1e-6 &&
                                 std::abs(b.inverse.v1 - c.hi) < 1e-6,
                             qPrintable(QStringLiteral("%1: %2 to %3")
                                            .arg(QLatin1String(c.name))
                                            .arg(b.inverse.v0)
                                            .arg(b.inverse.v1)));
                }
            QVERIFY2(found, c.name);
        }
        // a missing value leaves the range of a fit's data as it is
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1., 2., qQNaN(), 7.});
        ci.SetData(QStringLiteral("y"), QVariantList{1., 2., 3., 4.});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Set(QStringLiteral("x/autoRange"), QStringLiteral("exact"));
        ci.Add(QStringLiteral("fit"));
        ci.Set(QStringLiteral("fit1/xData"), QStringLiteral("x"));
        ci.Set(QStringLiteral("fit1/yData"), QStringLiteral("y"));
        const RenderResult res = renderTest(doc, *pages(doc)[0]);
        for (const AxisBox& b : res.axisBoxes)
            if (b.horizontal) {
                QCOMPARE(b.inverse.v0, 1.);
                QCOMPARE(b.inverse.v1, 7.);
            }
    }

    // a value in the gap of a broken axis is at the gap, between the
    // values beside it, on a vertical axis too
    void brokenAxisGap() {
        for (const QString& axis : {QStringLiteral("x"), QStringLiteral("y")}) {
            std::vector<double> places;
            for (double value : {1., 5., 9.}) {
                Document doc;
                const QString at = QStringLiteral("Set('l/%1Pos', [%2])\n");
                const bool x = axis == QLatin1String("x");
                QVERIFY(loadCommandScript(
                            doc,
                            QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                           "Add('graph', name='g')\nTo('g')\nRemove('%1')\n"
                                           "Add('axis-broken', name='%1', direction='%2')\n"
                                           "Set('%1/breakPoints', [2.0, 8.0])\nSet('%1/breakPosns', [0.2])\n"
                                           "Set('x/min', 0.0)\nSet('x/max', 10.0)\n"
                                           "Set('y/min', 0.0)\nSet('y/max', 10.0)\n"
                                           "Add('label', name='l', label='MARK', positioning='axes')\n")
                                    .arg(axis, x ? QStringLiteral("horizontal") : QStringLiteral("vertical")) +
                                at.arg(QStringLiteral("x")).arg(x ? value : 5.) +
                                at.arg(QStringLiteral("y")).arg(x ? 5. : value))
                            .ok);
                const RenderResult r = renderTest(doc, *pages(doc)[0]);
                for (const Item& item : r.list.items())
                    if (const auto* t = std::get_if<TextItem>(&item);
                        t && t->text == QLatin1String("MARK"))
                        places.push_back(x ? t->origin.x() : -t->origin.y());
            }
            QCOMPARE(places.size(), size_t(3));
            QVERIFY2(places[0] < places[1] && places[1] < places[2], qPrintable(axis));
        }
    }

    // labels at the values of a reversed axis too
    void labelsReversedAxis() {
        const auto texts = [](const char* min, const char* max) {
            Document doc;
            if (!loadCommandScript(
                     doc, QStringLiteral("SetData('v', [1.0, 2.0, 3.0])\n"
                                         "SetDataText('t', ['one', 'two', 'three'])\n"
                                         "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                         "Add('graph', name='g')\nTo('g')\n"
                                         "Set('x/mode', 'labels')\nSet('x/min', %1)\nSet('x/max', %2)\n"
                                         "Add('xy', name='p', xData='v', yData='v', labels='t')\n"
                                         "Set('p/Label/hide', True)\n")
                              .arg(QLatin1String(min), QLatin1String(max)))
                     .ok)
                return -1;
            int n = 0;
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            for (const AxisBox& b : r.axisBoxes)
                if (b.horizontal && (b.inverse.v0 > b.inverse.v1) != (*min == '4'))
                    return -2;
            Document plain; // (the same without labels, to compare)
            if (!loadCommandScript(plain, documentSaveText(doc)).ok)
                return -3;
            CommandInterface(plain).Set(QStringLiteral("/page1/g/x/TickLabels/hide"), true);
            n = int(r.list.expanded().items().size()) -
                int(renderTest(plain, *pages(plain)[0]).list.expanded().items().size());
            return n;
        };
        const int up = texts("0.0", "4.0");
        QVERIFY2(up > 0, qPrintable(QString::number(up)));
        QCOMPARE(texts("4.0", "0.0"), up);
    }

    // an axis takes its range from the plots on every axis linked to it
    void severalLinkedAxes() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData('a', [1.0, 2.0])\nSetData('b', [50.0, 60.0])\n"
                             "SetData('c', [-90.0, -80.0])\nSetData('y', [1.0, 2.0])\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('graph', name='g')\nTo('g')\nSet('x/autoRange', 'exact')\n"
                             "Add('axis-function', name='f1', function='t', linked=True, linkedaxis='x')\n"
                             "Add('axis-function', name='f2', function='t', linked=True, linkedaxis='x')\n"
                             "Add('axis-function', name='f3', function='2*t', linked=True, linkedaxis='f1')\n"
                             "Add('xy', name='p0', xData='a', yData='y')\n"
                             "Add('xy', name='p1', xData='b', yData='y', xAxis='f1')\n"
                             "Add('xy', name='p2', xData='c', yData='y', xAxis='f2')\n"
                             "Add('xy', name='p3', xData='c', yData='y', xAxis='f3')\n"))
                    .ok);
        for (const auto& [hide, lo] : {std::pair{"", -90.}, std::pair{"p2", -45.}, std::pair{"p3", -90.}}) {
            CommandInterface ci(doc);
            for (const char* p : {"p2", "p3"})
                ci.Set(QStringLiteral("/page1/g/%1/hide").arg(QLatin1String(p)), std::strcmp(p, hide) == 0);
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            for (const AxisBox& b : r.axisBoxes)
                if (b.path == QLatin1String("/page1/g/x")) {
                    QVERIFY2(std::abs(b.inverse.v0 - lo) < 1e-3 && std::abs(b.inverse.v1 - 60) < 1e-3,
                             qPrintable(QStringLiteral("without '%1': %2 to %3")
                                            .arg(QLatin1String(hide))
                                            .arg(b.inverse.v0)
                                            .arg(b.inverse.v1)));
                }
        }
    }

    // the automatic colour of a plotter in a polar or ternary graph, told
    // for its settings, is the one drawn
    void autoPaletteNonOrth() {
        for (const QString& type : {QStringLiteral("polar"), QStringLiteral("ternary")}) {
            Document doc;
            QVERIFY(loadCommandScript(
                        doc, QStringLiteral("SetData('a', [0.2, 0.3])\nSetData('b', [0.3, 0.4])\n"
                                            "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                            "Add('%1', name='g')\nTo('g')\n")
                                 .arg(type) +
                                 QStringLiteral(
                                     "Add('nonorthpoint', name='p1', data1='a', data2='b')\n"
                                     "Add('nonorthpoint', name='p2', data1='b', data2='a')\n"
                                     "Set('p1/MarkerFill/color', 'auto:viridis')\n"
                                     "Set('p2/MarkerFill/color', 'auto:viridis')\n"))
                        .ok);
            const Widget& p1 = *doc.resolveWidget(nullptr, QStringLiteral("/page1/g/p1"));
            const Widget& p2 = *doc.resolveWidget(nullptr, QStringLiteral("/page1/g/p2"));
            QCOMPARE(autoColorNames(doc, p1).size(), 1);
            const Context ctx(doc, QSizeF(1, 1));
            const QString pal = QStringLiteral("viridis");
            const QColor c1 = ctx.color(autoPaletteColorName(doc, p1, pal));
            const QColor c2 = ctx.color(autoPaletteColorName(doc, p2, pal));
            QVERIFY(c1 != c2);
            std::set<QRgb> drawn;
            const DisplayList list = renderTest(doc, *pages(doc)[0]).list.expanded();
            for (const Item& item : list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->fill)
                    drawn.insert(p->fill->color.rgba());
            QVERIFY(drawn.count(c1.rgba()) && drawn.count(c2.rgba()));
        }
    }

    // a constant image on a log scale has a colour, and scales from high to
    // low go all the way
    void colorScaling() {
        const auto scaled = [](double v, const char* mode, double lo, double hi) {
            return applyScaling(v, QLatin1String(mode), lo, hi);
        };
        QCOMPARE(scaled(5, "log", 5, 5), 0.);
        QVERIFY(std::isnan(scaled(-1, "log", 5, 5)));
        QCOMPARE(scaled(10, "log", 1, 100), 0.5);
        for (const char* mode : {"linear", "sqrt", "squared", "log"}) {
            QCOMPARE(scaled(1, mode, 1, 9), 0.);
            QCOMPARE(scaled(9, mode, 1, 9), 1.);
            QCOMPARE(scaled(9, mode, 9, 1), 0.);
            QCOMPARE(scaled(1, mode, 9, 1), 1.);
        }
        QCOMPARE(scaled(5, "squared", 9, 1), 0.25);
        QCOMPARE(scaled(5, "squared", 1, 9), 0.25);
        QCOMPARE(scaled(0, "squared", 1, 9), 0.);
        QCOMPARE(scaled(10, "squared", 9, 1), 0.);
    }

    // a point that is not a number, or infinite, is a gap
    void clippingNotFinite() {
        const QRectF box(0, 0, 100, 100);
        for (double bad : {qQNaN(), qInf(), -qInf()}) {
            QPointF a(10, 10), b(bad, 20);
            QVERIFY(!clipLine(box, a, b));
            a = {10, 10};
            b = {20, bad};
            QVERIFY(!clipLine(box, b, a));
            const auto parts =
                clipPolyline(box, QPolygonF{{1, 1}, {5, 5}, {bad, 6}, {7, 7}, {9, 9}});
            QCOMPARE(parts.size(), 2);
            QCOMPARE(parts[0], QPolygonF(QList<QPointF>{{1, 1}, {5, 5}}));
            QCOMPARE(parts[1], QPolygonF(QList<QPointF>{{7, 7}, {9, 9}}));
        }
    }

    void roundingLimits() {
        QCOMPARE(round2delt(0.0, 0.1), 0.0);
        QVERIFY(!std::signbit(round2delt(0.0, 0.1)));
        QVERIFY(!std::signbit(round2delt(-0.0, 0.1)));
        const double most = std::numeric_limits<double>::max();
        QCOMPARE(round2delt(most, 1.0), most);
        QCOMPARE(round2delt(1.0, most), 1.0);
        QVERIFY(std::isfinite(roundNear(most, most / 2)));
    }

    // \\marker{...} in a text: the outline of the marker, in the text's
    // colour, as large as its letters
    void textMarkers() {
        Document doc;
        Context ctx(doc, QSizeF(100, 100));
        ctx.setMetrics(selfTestMetrics());
        Font font;
        font.size = 10;
        const auto paths = [&](const QString& text, double* width = nullptr) {
            DisplayList list(QSizeF(100, 100));
            TextRenderer r(ctx, font, Qt::red, 0, 0, text);
            const auto b = r.render(list);
            if (width)
                *width = b[2] - b[0];
            std::vector<PathItem> out;
            for (const Item& i : list.items())
                if (const auto* p = std::get_if<PathItem>(&i))
                    out.push_back(*p);
            return out;
        };
        const auto got = paths(QStringLiteral("a\\marker{square}b"));
        QCOMPARE(got.size(), size_t(1));
        QVERIFY(!got[0].fill);
        QCOMPARE(got[0].stroke->color, QColor(Qt::red));
        QCOMPARE(got[0].stroke->width, 0.5);
        const double ascent = ctx.metrics().ascent(font);
        const QRectF box = got[0].path.boundingRect();
        QVERIFY(std::abs(box.width() - 0.6 * ascent) < 1e-6);
        QVERIFY(std::abs(box.center().x() - (ctx.metrics().advance(font, QStringLiteral("a")) +
                                             ascent / 2)) < 1e-6);
        QCOMPARE(paths(QStringLiteral("\\color{blue}{\\marker{circle}}")).at(0).stroke->color,
                 QColor(Qt::blue));
        // (not a marker: its space only)
        double none = 0;
        QVERIFY(paths(QStringLiteral("\\marker{nonsense}"), &none).empty());
        QCOMPARE(none, ascent);
    }

    // a colour bar of the points in a polar graph
    void colorbarNonOrth() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral(
                             "SetData('a', [1.0, 2.0])\nSetData('b', [30.0, 60.0])\n"
                             "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                             "Add('grid', name='grid1', autoadd=False)\nTo('grid1')\n"
                             "Add('polar', name='g')\n"
                             "To('g')\nAdd('nonorthpoint', name='p', data1='a', data2='b')\n"
                             "Set('p/Color/points', 'a')\nSet('p/Color/min', 5.0)\n"
                             "Set('p/Color/max', 9.0)\nSet('p/MarkerFill/colorMap', 'heat')\n"
                             "To('..')\nAdd('colorbar', name='cb', widgetName='p')\n"))
                    .ok);
        const Widget& p = *doc.resolveWidget(nullptr, QStringLiteral("/page1/grid1/g/p"));
        QString why;
        const auto params = colorbarParameters(Context(doc, QSizeF(1, 1)), p, why);
        QCOMPARE(why, QString());
        QVERIFY(params);
        QCOMPARE(params->min, 5.);
        QCOMPARE(params->max, 9.);
        QCOMPARE(params->colorMap, QStringLiteral("heat"));
        const RenderResult r = renderTest(doc, *pages(doc)[0]);
        QCOMPARE(r.skippedTypes, QStringList{});
        const auto& items = r.list.items();
        QVERIFY(std::any_of(items.begin(), items.end(), [](const Item& i) {
            return std::holds_alternative<ImageItem>(i);
        }));
    }

    // the colour bar of points shows the map that is drawn: that of the
    // fill, or else of the border, the line or the error bars
    void colorbarLineMaps() {
        const auto map = [](const QString& settings) {
            Document doc;
            const LoadResult loaded = loadCommandScript(
                doc, QStringLiteral("SetData('a', [1.0, 2.0])\nAdd('page', name='page1', autoadd=False)\n"
                                    "To('page1')\nAdd('graph', name='g')\nTo('g')\n"
                                    "Add('xy', name='p', xData='a', yData='a')\nTo('p')\n"
                                    "Set('Color/points', 'a')\n") +
                         settings);
            if (!loaded.ok)
                return loaded.error;
            QString why;
            const auto p = colorbarParameters(
                Context(doc, QSizeF(1, 1)), *doc.resolveWidget(nullptr, QStringLiteral("/page1/g/p")), why);
            return p ? p->colorMap + (p->invert ? QStringLiteral(" inverted") : QString()) : why;
        };
        const QString maps = QStringLiteral(
            "Set('MarkerFill/colorMap', 'heat')\nSet('MarkerLine/colorMap', 'spectrum')\n"
            "Set('PlotLine/colorMap', 'viridis')\nSet('ErrorBarLine/colorMap', 'plasma')\n"
            "Set('PlotLine/colorMapInvert', True)\n");
        QCOMPARE(map({}), QStringLiteral("grey"));
        QCOMPARE(map(maps), QStringLiteral("heat"));
        QCOMPARE(map(maps + QStringLiteral("Set('MarkerFill/hide', True)\n")), QStringLiteral("spectrum"));
        QCOMPARE(map(maps + QStringLiteral("Set('marker', 'none')\n")), QStringLiteral("viridis inverted"));
        QCOMPARE(map(maps + QStringLiteral("Set('marker', 'none')\nSet('PlotLine/hide', True)\n")),
                 QStringLiteral("plasma"));
        QCOMPARE(map(QStringLiteral("Set('marker', 'none')\n")), QStringLiteral("grey"));
    }

    // numbers that are not finite have no suffix of a thousand
    void engineeringNotFinite() {
        QCOMPARE(formatNumber(qInf(), QStringLiteral("%VE")), QStringLiteral("inf"));
        QCOMPARE(formatNumber(qQNaN(), QStringLiteral("%VE")), QStringLiteral("nan"));
    }

    // automatic bins of data with a point far off: told, not billions
    void histoTooManyBins() {
        for (const char* binning : {"fd", "auto", "scott"}) {
            Document doc;
            QStringList values;
            for (int i = 0; i < 2000; ++i)
                values << QString::number(i / 2000.);
            values << QStringLiteral("1e8");
            QVERIFY(loadCommandScript(
                        doc, QStringLiteral("SetData('a', [%1])\nAdd('page', name='page1', autoadd=False)\n"
                                            "To('page1')\nAdd('graph', name='g')\nTo('g')\n"
                                            "Add('histo', name='h', data='a')\nSet('h/binning', '%2')\n")
                                 .arg(values.join(QLatin1Char(',')), QLatin1String(binning)))
                        .ok);
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            const bool many = QLatin1String(binning) != QLatin1String("scott");
            QCOMPARE(r.skippedTypes.join(QString()).contains(QLatin1String("bins")), many);
        }
    }

    // a surface of a million by a million steps: told, not drawn
    void surfaceTooManySteps() {
#ifndef FEUSZ_WITH_PYTHON
        QSKIP("needs Python");
#endif
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Add('scene3d')\nTo('scene3d1')\nAdd('graph3d', name='g')\nTo('g')\n"
                                        "Add('function3d', name='f')\nSet('f/mode', 'z=fn(x,y)')\n"
                                        "Set('f/fnz', 'x*y')\nSet('f/surfacesteps', 1000000)\n"))
                    .ok);
        const RenderResult r = renderPage(doc, *pages(doc)[0]);
        QCOMPARE(r.error, QString());
        QVERIFY(r.warnings.join(QString()).contains(QLatin1String("at most 2048 steps")));
    }

    // a ternary graph of no size, and bindings within graphs, draw nothing
    // that is not a number and are not reported
    void ternaryNoSize() {
        for (const char* graph : {"ternary", "polar", "graph"}) {
            Document doc;
            const bool ternary = QLatin1String(graph) == QLatin1String("ternary");
            QVERIFY(loadCommandScript(
                        doc, QStringLiteral("SetData('a', [10.0, 20.0])\nAdd('page', name='page1', autoadd=False)\n"
                                            "To('page1')\nAdd('binding')\nAdd('%1', name='g')\nTo('g')\n")
                                     .arg(QLatin1String(graph)) +
                                 (ternary ? QStringLiteral("Set('fracsize', 0.0)\n"
                                                           "Add('nonorthpoint', data1='a', data2='a')\n")
                                          : QString()))
                        .ok);
            const RenderResult r = renderTest(doc, *pages(doc)[0]);
            QCOMPARE(r.skippedTypes, QStringList{});
            for (const Item& item : r.list.items()) {
                if (const auto* p = std::get_if<PathItem>(&item)) {
                    for (int i = 0; i < p->path.elementCount(); ++i)
                        QVERIFY(std::isfinite(p->path.elementAt(i).x) &&
                                std::isfinite(p->path.elementAt(i).y));
                } else if (const auto* t = std::get_if<TextItem>(&item)) {
                    QVERIFY2(std::isfinite(t->origin.x()) && std::isfinite(t->origin.y()),
                             qPrintable(t->text));
                }
            }
        }
    }

    // a gradient from a transparent colour is drawn, in each output
    void transparentGradient() {
        DisplayList list(QSizeF(100, 20));
        QPainterPath path;
        path.addRect(0, 0, 100, 20);
        Fill fill{QColor(255, 0, 0, 0)};
        fill.gradient =
            Gradient{Gradient::Kind::Horizontal, QColor(255, 0, 0), path.boundingRect()};
        list.drawPath(path, fill, std::nullopt);
        QCOMPARE(list.items().size(), size_t(1));
        const QImage image = renderImage(list, 72, Qt::white);
        QVERIFY(image.pixelColor(97, 10).green() < 30);
        QVERIFY(image.pixelColor(2, 10).green() > 225);
        // nothing to see: left out
        fill.gradient->color2 = QColor(0, 0, 0, 0);
        DisplayList none(QSizeF(100, 20));
        none.drawPath(path, fill, std::nullopt);
        QVERIFY(none.items().empty());
    }

    // a click where a shape is cut off by its graph is not on it
    void clickOutsideClip() {
        DisplayList list(QSizeF(100, 100));
        QPainterPath shape, clip;
        shape.addRect(10, 10, 80, 80);
        clip.addRect(0, 0, 50, 100);
        list.pushOwner(QStringLiteral("/w"));
        list.beginClip(clip);
        list.strokePath(shape, Stroke{Qt::black, 1});
        list.endClip();
        list.popOwner();
        const auto inside = [](const QString&) { return true; };
        QCOMPARE(widgetsAt(list, QPointF(30, 50), 1, inside), QStringList{QStringLiteral("/w")});
        QVERIFY(widgetsAt(list, QPointF(70, 50), 1, inside).isEmpty());
    }

    // lines with steps too small to draw stay whole
    void clippingSmallSteps() {
        const QRectF box(0, 0, 100, 100);
        const auto length = [](const QPolygonF& p) {
            double l = 0;
            for (qsizetype i = 1; i < p.size(); ++i)
                l += QLineF(p[i - 1], p[i]).length();
            return l;
        };
        QPolygonF dense, mixed, through;
        for (int i = 0; i <= 20000; ++i) // (steps of 0.004)
            dense << QPointF(10 + i * 0.004, 50);
        for (int i = 0; i <= 80; ++i) // (each long step followed by a small one)
            mixed << QPointF(10 + i, 50) << QPointF(10 + i + 0.001, 50);
        for (const QPolygonF& p : {dense, mixed}) {
            const QList<QPolygonF> parts = clipPolyline(box, p);
            QCOMPARE(parts.size(), 1);
            QVERIFY(std::abs(length(parts[0]) - 80) < 0.02);
            QVERIFY(parts[0].size() < 10000); // (small steps are left out)
        }
        // out of the box and in again: two parts
        for (int i = 0; i <= 40000; ++i)
            through << QPointF(50 + i * 0.001, 60 + 60 * std::sin(i * 0.0004));
        const QList<QPolygonF> parts = clipPolyline(box, through);
        QVERIFY2(parts.size() >= 2 && parts.size() < 10, qPrintable(QString::number(parts.size())));
        // a line of no size is not drawn, as before
        QVERIFY(clipPolyline(box, QPolygonF{{5, 5}, {5.001, 5}}).isEmpty());
    }

    void clipping() {
        const QRectF box(0, 0, 10, 10);
        QPointF a(-5, 5), b(15, 5);
        QVERIFY(clipLine(box, a, b));
        QCOMPARE(a, QPointF(0, 5));
        QCOMPARE(b, QPointF(10, 5));
        QPointF c(-5, -5), d(-1, 20);
        QVERIFY(!clipLine(box, c, d));

        // a polyline leaving and entering the box gives two parts
        const QPolygonF zig{{1, 1}, {5, 5}, {5, 20}, {8, 20}, {8, 5}};
        const auto parts = clipPolyline(box, zig);
        QCOMPARE(parts.size(), 2);
        QCOMPARE(parts[0], QPolygonF({{1, 1}, {5, 5}, {5, 10}}));
        QCOMPARE(parts[1], QPolygonF(QList<QPointF>{{8, 10}, {8, 5}}));

        // a triangle cut by the box
        const QPolygonF tri = clipPolygon(QPolygonF{{5, 5}, {15, 5}, {5, 15}}, box);
        QCOMPARE(tri.boundingRect(), QRectF(5, 5, 5, 5));
    }

    // Veusz' marker shapes
    void markers() {
        QVERIFY(markerCodes().contains(QStringLiteral("circle")));
        QVERIFY(markerCodes().size() > 80);
        for (const QString& name : markerCodes())
            QVERIFY2(markerShape(name, 3, 0.5).has_value(), qPrintable(name));
        const auto circle = markerShape(QStringLiteral("circle"), 3, 0.5);
        QVERIFY(circle->fill);
        QCOMPARE(circle->path.boundingRect(), QRectF(-3, -3, 6, 6));
        QVERIFY(!markerShape(QStringLiteral("linecross"), 3, 0.5)->fill);
        QVERIFY(!markerShape(QStringLiteral("nonsense"), 3, 0.5));
        QCOMPARE(markerAreaScale(QStringLiteral("square")), 0.886);

        // markers at points, leaving out repeats and points outside
        DisplayList out;
        MarkerStyle style;
        style.name = QStringLiteral("square");
        style.size = 2;
        style.fill = Fill{Qt::red};
        plotMarkers(out, {10, 10, 20, 500}, {10, 10, 20, 20}, style, QRectF(0, 0, 100, 100));
        // (one item holding the shape once, at its points)
        QCOMPARE(out.items().size(), size_t(1));
        const auto& run = std::get<MarkerItem>(out.items()[0]);
        QCOMPARE(run.points, std::vector<QPointF>({{10, 10}, {20, 20}}));
        // as a path each, as drawn
        const DisplayList paths = out.expanded();
        QCOMPARE(paths.items().size(), size_t(2));
        QCOMPARE(std::get<PathItem>(paths.items()[1]).path.boundingRect(), QRectF(18, 18, 4, 4));
        QCOMPARE(std::get<PathItem>(paths.items()[1]).fill->color, QColor(Qt::red));

        // per-point colours: a transparent one leaves out that marker
        DisplayList colored;
        const std::vector<QColor> colors{QColor(Qt::blue), QColor(0, 0, 0, 0)};
        plotMarkers(colored, {10, 20}, {10, 20}, style, QRectF(0, 0, 100, 100), nullptr, false,
                    &colors);
        const DisplayList coloredPaths = colored.expanded();
        QCOMPARE(coloredPaths.items().size(), size_t(1));
        QCOMPARE(std::get<PathItem>(coloredPaths.items()[0]).fill->color, QColor(Qt::blue));

        // drawn as the paths are: the same pixels
        QImage a(40, 40, QImage::Format_ARGB32_Premultiplied), b = a;
        a.fill(Qt::white);
        b.fill(Qt::white);
        {
            QPainter pa(&a), pb(&b);
            replay(out, pa, true);
            replay(paths, pb, true);
        }
        QCOMPARE(a, b);
    }

    // Veusz DateTicks: whole days across a few days, whole months across a
    // year; dates formatted with %VD
    void dateTicks() {
        const double start = 0; // 2009-01-01
        DateTicks days;
        days.minval = start + 3600;
        days.maxval = start + 5 * 86400 + 3600;
        days.numticks = 5;
        days.extendmin = days.extendmax = true;
        QVERIFY(days.compute());
        QCOMPARE(days.autoformat, QStringLiteral("%VDY-%VDm-%VDd"));
        // extended a day beyond the rounded dates, as Veusz does: from the
        // day before the start (rounded down) to the day after the end
        QCOMPARE(days.minval, start - 86400);
        QCOMPARE(days.maxval, start + 6 * 86400);
        QCOMPARE(days.tickvals.size(), size_t(8));
        // (the hyphens are the format's own, not minus signs)
        QCOMPARE(formatNumber(days.tickvals[1], days.autoformat), QStringLiteral("2009-01-01"));

        DateTicks months;
        months.minval = 0;
        months.maxval = 365 * 86400; // 2010-01-01
        months.numticks = 6;
        QVERIFY(months.compute());
        QCOMPARE(months.autoformat, QStringLiteral("%VDY-%VDm"));
        QCOMPARE(months.tickvals.size(), size_t(7)); // every two months
        QCOMPARE(formatNumber(months.tickvals[1], QStringLiteral("%VDb")), QStringLiteral("Mar"));
        QCOMPARE(formatNumber(1.5, QStringLiteral("%VDVS")), QStringLiteral("1.5"));
    }

    // Veusz formatNumber()
    void numberFormat() {
        const QString minus = QString(QChar(0x2212));
        QCOMPARE(formatNumber(0.5, QStringLiteral("%Vg")), QStringLiteral("0.5"));
        QCOMPARE(formatNumber(-2, QStringLiteral("%Vg")), minus + QStringLiteral("2"));
        QCOMPARE(formatNumber(1e5, QStringLiteral("%Vg")), QStringLiteral("10^{5}"));
        QCOMPARE(formatNumber(1e-3, QStringLiteral("%Vg")),
                 QStringLiteral("10^{") + minus + QStringLiteral("3}"));
        QCOMPARE(formatNumber(25000, QStringLiteral("%Vg")),
                 QStringLiteral("2.5") + QChar(0x00d7) + QStringLiteral("10^{4}"));
        QCOMPARE(formatNumber(1500, QStringLiteral("%Ve")),
                 QStringLiteral("1.5") + QChar(0x00d7) + QStringLiteral("10^{3}"));
        QCOMPARE(formatNumber(1500, QStringLiteral("%VE")), QStringLiteral("1.5k"));
        QCOMPARE(formatNumber(3.14159, QStringLiteral("%.2f m")), QStringLiteral("3.14 m"));
        QCOMPARE(formatNumber(0.5, QStringLiteral("%g"), QLatin1Char(',')), QStringLiteral("0,5"));
        QCOMPARE(formatNumber(7.9, QStringLiteral("%d%%")), QStringLiteral("7%"));
        QCOMPARE(formatNumber(1, QStringLiteral("%x")), QStringLiteral("FormatError"));
        // (Feusz, Veusz #306) thousands grouped by the flag '
        QCOMPARE(formatNumber(1234567.891, QStringLiteral("%'.2f")), QStringLiteral("1,234,567.89"));
        QCOMPARE(formatNumber(-1200, QStringLiteral("%'d")), minus + QStringLiteral("1,200"));
        QCOMPARE(formatNumber(999, QStringLiteral("%'d")), QStringLiteral("999"));
        QCOMPARE(formatNumber(123456, QStringLiteral("$%'.0f")), QStringLiteral("$123,456"));
        QCOMPARE(formatNumber(1234.5, QStringLiteral("%'.1f"), QLatin1Char(',')),
                 QStringLiteral("1.234,5"));
        QCOMPARE(formatNumber(1.5e9, QStringLiteral("%'g")), QStringLiteral("1.5e+09"));
    }

    void hatching() {
        Document doc;
        QVERIFY(loadCommandScript(
                    doc, QStringLiteral("Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                                        "Set('Background/hide', False)\n"
                                        "Set('Background/style', 'cross')\n"
                                        "Set('Background/backhide', False)\n"
                                        "Set('Background/backcolor', 'yellow')\n"))
                    .ok);
        const RenderResult page = renderTest(doc, *pages(doc)[0]);
        const auto& items = page.list.items();
        // back fill, clip, the hatch lines, end of clip
        QCOMPARE(items.size(), size_t(4));
        QCOMPARE(std::get<PathItem>(items[0]).fill->color, QColor(Qt::yellow));
        QVERIFY(std::holds_alternative<ClipBegin>(items[1]));
        const auto& lines = std::get<PathItem>(items[2]);
        QVERIFY(lines.stroke && !lines.fill);
        QVERIFY(lines.path.elementCount() > 20);
        QVERIFY(std::holds_alternative<ClipEnd>(items[3]));
    }

    // Veusz' rich text, laid out with the self test's fixed metrics
    // (height = size, advance = size/2 per character, ascent 0.1 size)
    void richText() {
        Document doc;
        Context ctx(doc, QSizeF(100, 100));
        ctx.setMetrics(selfTestMetrics());
        Font font;
        font.size = 10;
        auto texts = [](const DisplayList& l) {
            std::vector<TextItem> out;
            for (const Item& i : l.items())
                if (const auto* t = std::get_if<TextItem>(&i))
                    out.push_back(*t);
            return out;
        };

        // superscript: 0.6 of the size, raised by 0.4 of the line height
        DisplayList list(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 0, 0, QStringLiteral("x^{2}_i\\alpha")).render(list);
        auto t = texts(list);
        QCOMPARE(t.size(), size_t(4));
        QCOMPARE(t[0].text, QStringLiteral("x"));
        // bottom-left alignment: the baseline is moved up by the ascent
        QCOMPARE(t[0].origin, QPointF(0, 0));
        QCOMPARE(t[1].text, QStringLiteral("2"));
        QCOMPARE(t[1].size, 6.0);
        QCOMPARE(t[1].origin, QPointF(5, -4));
        QCOMPARE(t[2].text, QStringLiteral("i"));
        QCOMPARE(t[2].origin, QPointF(5, 0.6)); // same x: a multiscript
        QCOMPARE(t[3].text, QString(QChar(0x3b1)));
        QCOMPARE(t[3].origin.x(), 8.0);

        // groups too deep to draw are not opened, and their text is kept
        DisplayList deep(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 0, 0,
                     QString(100000, QLatin1Char('{')) + QStringLiteral("x") +
                         QString(100000, QLatin1Char('}')) + QStringLiteral("^{y}"))
            .render(deep);
        const auto d = texts(deep);
        QCOMPARE(d.size(), size_t(2));
        QCOMPARE(d[0].text, QStringLiteral("x"));
        QCOMPARE(d[1].size, 6.0);

        // alignment: right and centred vertically on a digit's height
        TextRenderer right(ctx, font, Qt::black, 100, 50, QStringLiteral("ab"), 1, 0);
        const auto b = right.bounds();
        QCOMPARE(b[0], 90.0);
        QCOMPARE(b[1], 45.0);
        QCOMPARE(b[2], 100.0);
        QCOMPARE(b[3], 55.0);
        DisplayList l2(QSizeF(100, 100));
        right.render(l2);
        QCOMPARE(texts(l2)[0].origin, QPointF(90, 55));

        // non-ASCII characters count as XML references in the self test
        TextRenderer minus(ctx, font, Qt::black, 0, 0, QString(QChar(0x2212)) + QLatin1Char('1'));
        QCOMPARE(minus.dimensions().width(), 8 * 5.0 + 1);

        // lines, bold, fractions (a rule between the parts)
        DisplayList l3(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 0, 0, QStringLiteral("\\bold{a}\\\\\\frac{1}{2}"))
            .render(l3);
        t = texts(l3);
        QCOMPARE(t.size(), size_t(3));
        QVERIFY(t[0].bold);
        QCOMPARE(t[0].origin.y(), -10.0);         // the first line is above
        QCOMPARE(t[1].text, QStringLiteral("2")); // the denominator first
        QCOMPARE(t[1].size, 5.0);
        int strokes = 0;
        for (const Item& i : l3.items())
            strokes += std::holds_alternative<PathItem>(i);
        QCOMPARE(strokes, 1);

        // rotated text turns about its anchor
        DisplayList l4(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 50, 50, QStringLiteral("ab"), 0, 0, 90).render(l4);
        t = texts(l4);
        QCOMPARE(t[0].angle, 90.0);
        QCOMPARE(t[0].origin, QPointF(45, 45)); // reads downwards, centred

        // colours and sizes
        DisplayList l5(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 0, 0, QStringLiteral("\\color{red}{a}\\size{+2}{b}c"))
            .render(l5);
        t = texts(l5);
        QCOMPARE(t[0].color, QColor(Qt::red));
        QCOMPARE(t[1].size, 12.0);
        QCOMPARE(t[2].origin.x(), 11.0);

        QCOMPARE(latexEscape(QStringLiteral("a_b\\c{")), QStringLiteral("a\\_b{\\backslash}c\\{"));
        DisplayList l6(QSizeF(100, 100));
        TextRenderer(ctx, font, Qt::black, 0, 0, latexEscape(QStringLiteral("a_b\\c"))).render(l6);
        QString all;
        for (const TextItem& ti : texts(l6))
            all += ti.text;
        QCOMPARE(all, QStringLiteral("a_b\\c"));
    }

    void overlaps() {
        OverlapTester tester;
        tester.add(RotatedRect{0, 0, 10, 10, 0});
        QVERIFY(tester.willOverlap(RotatedRect{8, 0, 10, 10, 0}));
        QVERIFY(!tester.willOverlap(RotatedRect{11, 0, 10, 10, 0}));
        // a diamond fits in the corner gap of a square
        QVERIFY(!tester.willOverlap(RotatedRect{11, 11, 10, 10, std::numbers::pi / 4}));
    }

    // plan §10.3: the first page of each bundled example, laid out with
    // Veusz' self-test metrics, against Veusz' own self-test rendering.
    // Everything Feusz draws must be found there; how much of Veusz'
    // drawing Feusz covers is reported (FEUSZ_COMPARE_VERBOSE=1 for
    // details, FEUSZ_COMPARE_DUMP=<example> for all units of one).
    void veuszComparison() {
        // the bundled examples, then the documents of Veusz' self test
        // (tools/spec_extract/copy_selftests.py)
        struct File {
            QDir dir;
            QString name;
            bool extra = false;
        };
        std::vector<File> files;
        for (const char* d : {FEUSZ_GOLDEN_DIR, FEUSZ_SELFTEST_DIR}) {
            const QDir dir(QString::fromUtf8(d));
            for (const QString& f :
                 dir.entryList({QStringLiteral("*.selftest")}, QDir::Files, QDir::Name))
                files.push_back({dir, f});
        }
        QCOMPARE(files.size(), size_t(89));
        // FEUSZ_COMPARE_EXTRA=<dir>: also compare documents that cannot be
        // published (an owner's own, made with
        // tools/spec_extract/make_selftests.py): <dir> holds the
        // references, the documents are there or in its parent. They are
        // reported, but do not fail the test.
        if (const QString extra = qEnvironmentVariable("FEUSZ_COMPARE_EXTRA"); !extra.isEmpty()) {
            const QDir dir(extra);
            for (const QString& f :
                 dir.entryList({QStringLiteral("*.selftest")}, QDir::Files, QDir::Name))
                files.push_back({dir, f, true});
        }
        int extraUnmatched = 0, extraVeusz = 0, extraMatched = 0, extraCompared = 0;
        const bool verbose = qEnvironmentVariableIsSet("FEUSZ_COMPARE_VERBOSE");
        int unmatchedTotal = 0, veuszTotal = 0, matchedTotal = 0, compared = 0;
        QStringList problems, withoutData;
        for (const auto& [golden, f, extra] : files) {
            const QString base = f.chopped(QStringLiteral(".selftest").size());
            const QString name = extra ? QStringLiteral("extra/") + base : base;
            Document doc;
            // a .vsz, or a document saved as HDF5 (.vszh5)
            QString path;
            for (const QString& dir : {golden.path(), golden.filePath(QStringLiteral(".."))})
                for (const char* ext : {".vsz", ".vszh5"})
                    if (const QString p = QDir(dir).filePath(base + QLatin1String(ext));
                        path.isEmpty() && QFileInfo::exists(p))
                        path = p;
            if (path.isEmpty())
                continue;
            const LoadResult loaded = loadExample(doc, path);
            if (!loaded.ok)
                continue; // Python programs need the runtime
            const auto ps = pages(doc);
            if (ps.empty())
                continue;
            QFile file(golden.filePath(f));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QString error;
            const auto veusz = test::veuszUnits(file.readAll(), &error);
            QVERIFY2(error.isEmpty(), qPrintable(f + QStringLiteral(": ") + error));
            RenderOptions options;
            options.metrics = &selfTestMetrics();
            const RenderResult rendered = renderTest(doc, *ps[0], options);
            const auto feusz = test::listUnits(rendered.list);
            const test::Comparison c = test::compareUnits(feusz, veusz);
            // FEUSZ_COMPARE_DUMP=<example>: every Feusz unit, all points
            if (qEnvironmentVariable("FEUSZ_COMPARE_DUMP") == name) {
                for (const test::Unit& u : feusz) {
                    QString pts;
                    for (const QPointF& p : u.points)
                        pts += QStringLiteral(" %1,%2").arg(p.x(), 0, 'f', 2).arg(p.y(), 0, 'f', 2);
                    qInfo("  feusz %s:%s", qPrintable(u.describe()), qPrintable(pts));
                }
                for (const test::Unit& u : veusz) {
                    QString pts;
                    for (const QPointF& p : u.points)
                        pts += QStringLiteral(" %1,%2").arg(p.x(), 0, 'f', 2).arg(p.y(), 0, 'f', 2);
                    qInfo("  veusz %s:%s", qPrintable(u.describe()), qPrintable(pts));
                }
            }
            if (extra) {
                ++extraCompared;
                extraUnmatched += int(c.unmatched.size());
                extraVeusz += c.veuszUnits;
                extraMatched += c.matched;
            } else {
                ++compared;
                unmatchedTotal += int(c.unmatched.size());
                veuszTotal += c.veuszUnits;
                matchedTotal += c.matched;
            }
            // Feusz traces contours its own way (not with Veusz'
            // matplotlib tracer): its lines are Veusz', but labels along
            // them may go elsewhere (and so more or fewer of them fit)
            static const QStringList movedLabels{QStringLiteral("contour_labels")};
            const bool labelsMoved =
                movedLabels.contains(name) &&
                c.unmatched.filter(QRegularExpression(QStringLiteral("^text "))).size() ==
                    c.unmatched.size();
            // data Feusz cannot import yet (HDF5, FITS, import plugins):
            // the drawing differs where it depends on the data
            const bool dataMissing = loaded.preservedCount > 0;
            if (dataMissing)
                withoutData << name;
            // Surface corner triangles with coincident vertices can lose
            // their fill and stroke to rounding (two pairs on macOS).
            // Never spend that allowance on ordinary triangles.
            const int allowance = name == QLatin1String("3d_surface")
                                      ? std::min(4, c.missingCollapsedTriangles)
                                : name == QLatin1String("contour_labels") ? 8
                                // Veusz' "π/6" for 11π/6 (Veusz #848)
                                : name == QLatin1String("polar_units") ? 1
                                : name == QLatin1String("mathml") ? 122 : 0;
#ifdef FEUSZ_WITH_PYTHON
            if (!extra && !dataMissing && hdf5Supported() && c.veuszUnits - c.matched > allowance)
                problems << name + QStringLiteral(": missing %1 reference units (allowed %2), sample [%3]")
                                       .arg(c.veuszUnits - c.matched)
                                       .arg(allowance)
                                       .arg(c.missing.join(QStringLiteral(", ")));
#else
            Q_UNUSED(allowance);
#endif
            const bool radiansFixed =
                name == QLatin1String("polar_units") && c.unmatched.size() == 1 &&
                c.unmatched.first().startsWith(QStringLiteral("text '11&#960;/6'"));
            if (!c.unmatched.isEmpty() && !labelsMoved && !radiansFixed && !dataMissing && !extra)
                problems << name + QStringLiteral(": ") + c.unmatched.first();
            if (verbose) {
                qInfo("%s: %d/%d Veusz units drawn, %d Feusz units unmatched", qPrintable(name),
                      c.matched, c.veuszUnits, int(c.unmatched.size()));
                for (const QString& w : loaded.warnings)
                    qInfo("  load warning: %s", qPrintable(w));
                if (!rendered.skippedTypes.isEmpty())
                    qInfo("  not drawn: %s",
                          qPrintable(rendered.skippedTypes.join(QStringLiteral(", "))));
                for (const QString& u : c.unmatched)
                    qInfo("  unmatched %s", qPrintable(u));
                for (const QString& m : c.missing)
                    qInfo("  missing %s", qPrintable(m));
            }
        }
        qInfo("Veusz comparison: %d documents, %d of %d Veusz units drawn (%.1f%%), %d Feusz "
              "units unmatched",
              compared, matchedTotal, veuszTotal, 100.0 * matchedTotal / std::max(1, veuszTotal),
              unmatchedTotal);
        if (extraCompared > 0)
            qInfo("Extra documents: %d documents, %d of %d Veusz units drawn (%.1f%%), %d Feusz "
                  "units unmatched",
                  extraCompared, extraMatched, extraVeusz,
                  100.0 * extraMatched / std::max(1, extraVeusz), extraUnmatched);
        if (!withoutData.isEmpty())
            qInfo("data not imported (not checked): %s",
                  qPrintable(withoutData.join(QStringLiteral(", "))));
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
#ifdef FEUSZ_WITH_PYTHON
        if (hdf5Supported())
            QCOMPARE(compared, 89);
        else
#endif
            QVERIFY(compared > 30);
    }

    // every bundled example renders without problems
    void examples() {
        const QDir golden(QStringLiteral(FEUSZ_GOLDEN_DIR));
        const QStringList files =
            golden.entryList({QStringLiteral("*.vsz")}, QDir::Files, QDir::Name);
        QVERIFY(!files.isEmpty());
        int rendered = 0;
        for (const QString& f : files) {
            Document doc;
            if (!loadDocumentFile(doc, golden.filePath(f)).ok)
                continue; // Python programs need the runtime (test_golden covers it)
            for (const Widget* page : pages(doc)) {
                const RenderResult r = renderTest(doc, *page);
                QCOMPARE(r.list.openClips(), 0);
                QVERIFY2(r.list.pageSize().width() > 0, qPrintable(f));
                QVERIFY(!writeSvg(r.list).isEmpty());
                ++rendered;
            }
        }
        QVERIFY(rendered > 40);
    }

    // the tree that orders a 3D scene: triangles all seen edge-on are
    // split by the largest of them, not by whichever comes first
    void bspEdgeOn() {
        using namespace feusz::threed;
        const auto triangle = [](Vec3 a, Vec3 b, Vec3 c) {
            Fragment f;
            f.type = Fragment::FR_TRIANGLE;
            f.points[0] = a;
            f.points[1] = b;
            f.points[2] = c;
            return f;
        };
        const auto indices = [](FragmentVector& v) {
            return BSPBuilder(v, Vec3(0, 0, 1)).getFragmentIdxs(v);
        };
        // walls along the view (z), the first small and across the others
        FragmentVector walls{
            triangle(Vec3(0.41, 0.4, -5), Vec3(0.42, 0.41, -5), Vec3(0.42, 0.41, -5.01))};
        for (int i = 0; i < 40; ++i)
            walls.push_back(triangle(Vec3(i, -50, -5), Vec3(i, 50, -5), Vec3(i, 50, -9)));
        QCOMPARE(indices(walls).size(), size_t(41));
        QCOMPARE(walls.size(), size_t(41)); // (none split)

        // a triangle without an area, or with infinite points, has no
        // plane: the others are still ordered by theirs
        const double inf = std::numeric_limits<double>::infinity();
        for (const Fragment& bad :
             {triangle(Vec3(1, 1, -5), Vec3(1, 1, -5), Vec3(1, 1, -5)),
              triangle(Vec3(0, 0, -5), Vec3(inf, 0, -5), Vec3(0, inf, -5)),
              triangle(Vec3(0, 0, -5), Vec3(1e200, 0, -5), Vec3(0, 1e200, -5))}) {
            // (two walls beside each other, both edge-on; before, all three
            // were put in one node)
            FragmentVector two{bad,
                               triangle(Vec3(-50, 0, -6), Vec3(50, 0.001, -6), Vec3(50, 0.001, -8)),
                               triangle(Vec3(-1, 0.5, -4), Vec3(1, 0.5, -4), Vec3(1, 0.5, -20))};
            const BSPBuilder bsp(two, Vec3(0, 0, 1));
            QVERIFY(bsp.bsp_recs.size() > 1);
            QCOMPARE(bsp.getFragmentIdxs(two).size(), two.size());
        }

        // only such triangles: all kept, in one node
        FragmentVector none(3, triangle(Vec3(1, 1, -5), Vec3(1, 1, -5), Vec3(1, 1, -5)));
        QCOMPARE(indices(none), (IdxVector{0, 1, 2}));
    }

    // a cancelled rendering does not go on ordering a 3D scene
    void bspCancelled() {
        using namespace feusz::threed;
        FragmentVector v(200);
        for (size_t i = 0; i < v.size(); ++i) {
            v[i].type = Fragment::FR_TRIANGLE;
            v[i].points[0] = Vec3(0, 0, -5 - double(i));
            v[i].points[1] = Vec3(1, 0, -5 - double(i));
            v[i].points[2] = Vec3(0, 1, -5 - double(i));
        }
        std::atomic<bool> cancel{false};
        const feusz::CancelScope scope(&cancel);
        {
            const BSPBuilder all(v, Vec3(0, 0, 1));
            QVERIFY(all.bsp_recs.size() >= 200);
            QCOMPARE(all.getFragmentIdxs(v).size(), size_t(200));
        }
        cancel = true;
        const BSPBuilder stopped(v, Vec3(0, 0, 1));
        QCOMPARE(stopped.bsp_recs.size(), size_t(1));
        QCOMPARE(stopped.getFragmentIdxs(v).size(), size_t(0));
    }

    // values that are not finite, or are far too large, in
    // 3D plots (for the job with UBSan too)
    void extreme3D() {
        const auto scene = [](const QString& mode, const QString& light, const QString& plot) {
            return QStringLiteral(
                       "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                       "Add('scene3d', name='s', autoadd=False)\nTo('s')\n"
                       "Set('rendermode', '%1')\n%2"
                       "Add('graph3d', name='g', autoadd=False)\nTo('g')\n"
                       "Add('axis3d', name='x', autoadd=False)\n"
                       "Add('axis3d', name='y', autoadd=False)\nSet('y/direction', 'y')\n"
                       "Add('axis3d', name='z', autoadd=False)\nSet('z/direction', 'z')\n")
                       .arg(mode, light) +
                   plot;
        };
        const auto brightest = [](const RenderResult& r) {
            int most = -1;
            for (const Item& item : r.list.items())
                if (const auto* p = std::get_if<PathItem>(&item); p && p->fill)
                    most = std::max(most, p->fill->color.red());
            return most;
        };
        QString x = QStringLiteral("nan, inf, -inf, 1e300, -1e300, 1e30"), y = x, z = x, c = x;
        for (int i = 0; i < 4000; ++i) {
            const auto v = [i](int k, const char* bad) {
                return QStringLiteral(", ") +
                       (i % 97 == k ? QLatin1String(bad) : QString::number((i * (k + 3)) % 101));
            };
            x += v(0, "nan");
            y += v(1, "inf");
            z += v(2, "-inf");
            c += v(3, "nan");
        }
        for (const char* mode : {"painters", "bsp"}) {
            const QString m = QLatin1String(mode);
            for (const char* limits : {"", "Set('min', 0)\nSet('max', 100)\n"}) {
                QString axes;
                for (const char* a : {"x", "y", "z"})
                    axes += QStringLiteral("To('%1')\n%2To('..')\n")
                                .arg(QLatin1String(a), QLatin1String(limits));
                Document points;
                QVERIFY(loadCommandScript(
                            points,
                            scene(m, {},
                                  axes + QStringLiteral(
                                             "Add('point3d', name='p', autoadd=False)\nTo('p')\n"
                                             "Set('xData', [%1])\nSet('yData', [%2])\n"
                                             "Set('zData', [%3])\nSet('Color/points', [%4])\n"
                                             "Set('MarkerFill/colorMap', 'grey')\n"
                                             "Set('PlotLine/hide', False)\n"
                                             "Set('PlotLine/colorMap', 'grey')\n")
                                             .arg(x, y, z, c)))
                            .ok);
                const RenderResult rp = renderPage(points, *pages(points)[0]);
                QVERIFY2(rp.error.isEmpty(), qPrintable(rp.error));
                QVERIFY(rp.list.items().size() > 3000);
                QVERIFY(!writeSvg(rp.list).isEmpty());
            }

            // boxes, one without a colour, lit far beyond white
            const QString volume = QStringLiteral(
                "Add('volume3d', name='v', autoadd=False)\nTo('v')\n"
                "Set('xData', [0, 1, 0, 1, 0])\nSet('yData', [0, 0, 1, 1, 0])\n"
                "Set('zData', [0, 0, 1, 1, nan])\n"
                "Set('DataColor/points', [nan, 1, 1e300, inf, 1])\nSet('transparency', 0)\n");
            const auto lit = [&](const char* intensity) {
                Document doc;
                if (!loadCommandScript(doc, scene(m,
                                                  QStringLiteral("Set('Lighting1/enable', True)\n"
                                                                 "Set('Lighting1/intensity', %1)\n")
                                                      .arg(QLatin1String(intensity)),
                                                  volume))
                         .ok)
                    return -2;
                const RenderResult r = renderPage(doc, *pages(doc)[0]);
                return r.error.isEmpty() ? brightest(r) : -3;
            };
            QCOMPARE(lit("300"), 255);
            QCOMPARE(lit("400"), 255);
        }
    }
};

QTEST_MAIN(TestRender)
#include "test_render.moc"
