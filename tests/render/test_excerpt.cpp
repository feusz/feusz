// SPDX-License-Identifier: GPL-3.0-or-later
// The copied part of a document as a document of its own (plan §7.5):
// drawn, it looks as that part of the page did.
#include "core/document.h"
#include "core/operations.h"
#include "core/setting.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"
#include "render/excerpt.h"
#include "render/export.h"
#include "render/painter.h"
#include "render/renderer.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>

using namespace feusz;
using namespace feusz::render;

namespace {

constexpr double kDpi = 144;

// Two graphs in a grid sharing the grid's x axis: the second one's data
// sets its range for both
const char kGrid[] = R"(SetData('x1', [1, 2, 3, 4])
SetData('y1', [1, 4, 2, 3])
SetData('x2', [10, 40, 70, 100])
SetData('y2', [5, 3, 6, 1])
Add('page', name='page1', autoadd=False)
To('page1')
Set('width', '15cm')
Set('height', '14cm')
Add('grid', name='grid1', autoadd=False)
To('grid1')
Set('rows', 2)
Set('columns', 1)
Add('axis', name='x', autoadd=False)
Set('x/label', 'shared')
Add('graph', name='graph1', autoadd=False)
To('graph1')
Add('axis', name='y', autoadd=False)
Set('y/direction', 'vertical')
Add('xy', name='xy1', autoadd=False)
Set('xy1/xData', 'x1')
Set('xy1/yData', 'y1')
To('..')
Add('graph', name='graph2', autoadd=False)
To('graph2')
Add('axis', name='y', autoadd=False)
Set('y/direction', 'vertical')
Add('xy', name='xy1', autoadd=False)
Set('xy1/xData', 'x2')
Set('xy1/yData', 'y2')
To('..')
To('..')
To('..')
Add('page', name='page2', autoadd=False)
To('page2')
Add('label', name='label1', autoadd=False)
Set('label1/label', 'second page')
To('..')
)";

// A page measured in fractions of itself: margins, a label and a box
// placed in fractions of the page, a line of a fraction of its width
const char kFractions[] = R"(SetData('x', [1, 2, 3])
SetData('y', [1, 3, 2])
Add('page', name='page1', autoadd=False)
To('page1')
Set('width', '16cm')
Set('height', '10cm')
Add('graph', name='graph1', autoadd=True)
To('graph1')
Set('leftMargin', '20%')
Set('rightMargin', '35%')
Set('topMargin', '1/20')
Set('bottomMargin', '0.15')
Set('Border/width', '0.4%')
Add('xy', name='xy1', autoadd=False)
Set('xy1/xData', 'x')
Set('xy1/yData', 'y')
Set('xy1/markerSize', '1%')
To('..')
Add('label', name='label1', autoadd=False)
Set('label1/label', 'note')
Set('label1/xPos', [0.75])
Set('label1/yPos', [0.6])
Set('label1/Text/size', '3%')
Add('rect', name='rect1', autoadd=False)
Set('rect1/xPos', [0.8])
Set('rect1/yPos', [0.3])
Set('rect1/width', [0.1])
Set('rect1/height', [0.2])
Add('line', name='line1', autoadd=False)
Set('line1/xPos', [0.7])
Set('line1/yPos', [0.1])
Set('line1/length', [0.2])
Set('line1/angle', [0.0])
To('..')
)";

std::unique_ptr<Document> load(const QString& text, const QString& dir = {}) {
    auto doc = std::make_unique<Document>();
    const LoadResult r = loadCommandScript(*doc, text, dir);
    if (!r.ok)
        qWarning() << r.error;
    return r.ok ? std::move(doc) : nullptr;
}

const Widget* widget(const Document& doc, const QString& path) {
    return doc.resolveWidget(nullptr, path);
}

// `rect` of a page as drawn (points), as an image at kDpi (on white: the
// edges of the cut are not whole pixels)
QImage drawnPart(const DisplayList& list, const QRectF& rect) {
    const double scale = kDpi / 72.0;
    QImage image(
        QSize(int(std::lround(rect.width() * scale)), int(std::lround(rect.height() * scale))),
        QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter p(&image);
    p.scale(scale, scale);
    p.translate(-rect.topLeft());
    replay(list, p, true);
    p.end();
    return image;
}

// The share of pixels that may differ. Qt's FreeType engine (Linux) puts
// glyphs at whole pixels, so text in the excerpt, whose edges are not whole
// pixels of the page, can lie a pixel away from where it is on the page.
// Core Text (macOS) does not quite place them the same either: 0.13% of a
// grid's graph differed on CI (Qt 6.12).
#if defined(Q_OS_WIN)
constexpr double kDiffering = 0.001;
#else
constexpr double kDiffering = 0.004;
#endif

// the share of pixels differing visibly
double differing(const QImage& a, const QImage& b) {
    if (a.size() != b.size())
        return 1;
    const QImage x = a.convertToFormat(QImage::Format_ARGB32);
    const QImage y = b.convertToFormat(QImage::Format_ARGB32);
    int n = 0;
    for (int j = 0; j < x.height(); ++j)
        for (int i = 0; i < x.width(); ++i) {
            const QRgb p = x.pixel(i, j), q = y.pixel(i, j);
            if (std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) +
                    std::abs(qBlue(p) - qBlue(q)) + std::abs(qAlpha(p) - qAlpha(q)) >
                64)
                ++n;
        }
    return double(n) / (x.width() * x.height());
}

} // namespace

class TestExcerpt : public QObject {
    Q_OBJECT

    // The excerpt of `paths`, drawn, compared with that part of the page
    // (`hidden`: widgets not copied in that part, hidden in the excerpt)
    void compare(const Document& doc, const QStringList& paths, const QStringList& hidden = {}) {
        std::vector<const Widget*> widgets;
        for (const QString& p : paths) {
            widgets.push_back(widget(doc, p));
            QVERIFY(widgets.back());
        }
        const Widget* page = widgets.front();
        while (page->typeName() != QLatin1String("page"))
            page = page->parent();
        auto shown = load(documentSaveText(doc));
        QVERIFY(shown);
        for (const QString& h : hidden)
            shown->applyOperation(OperationSettingSet::value(h + QStringLiteral("/hide"), true));
        const RenderResult drawn = renderPage(*shown, *widget(*shown, page->path()));
        QRectF area;
        auto excerpt = excerptDocument(doc, widgets, &area);
        QVERIFY(excerpt);
        // (as it is pasted: saved and read again, with no file near)
        auto pasted = load(documentSaveText(*excerpt));
        QVERIFY(pasted);
        QCOMPARE(pages(*pasted).size(), size_t(1));
        const DisplayList list = renderPage(*pasted, *pages(*pasted).front()).list;
        // that part of the page, holding all that the widgets drew
        QVERIFY(QRectF(QPointF(), drawn.list.pageSize()).contains(area));
        QVERIFY(std::abs(list.pageSize().width() - area.width()) < 0.01);
        QVERIFY(std::abs(list.pageSize().height() - area.height()) < 0.01);
        for (const Widget* w : widgets) {
            const QRectF bounds = drawnBounds(drawn.list, w->path());
            QVERIFY2(area.adjusted(-0.01, -0.01, 0.01, 0.01).contains(bounds),
                     qPrintable(QStringLiteral("%1 drew at %2,%3 %4x%5")
                                    .arg(w->path())
                                    .arg(bounds.x())
                                    .arg(bounds.y())
                                    .arg(bounds.width())
                                    .arg(bounds.height())));
        }
        const QImage copied = renderImage(list, kDpi, Qt::white);
        const QImage there = drawnPart(drawn.list, area);
        const double share = differing(copied, there);
        if (share > kDiffering) {
            qWarning() << paths << "differing" << share << area;
            if (const QByteArray dir = qgetenv("FEUSZ_EXCERPT_IMAGES"); !dir.isEmpty()) {
                const QString name = QString(paths.join(QLatin1Char('+')))
                                         .replace(QLatin1Char('/'), QLatin1Char('_'));
                copied.save(QString::fromLocal8Bit(dir) + QLatin1Char('/') + name +
                            QStringLiteral("-copied.png"));
                there.save(QString::fromLocal8Bit(dir) + QLatin1Char('/') + name +
                           QStringLiteral("-there.png"));
            }
        }
        QVERIFY(share <= kDiffering);
    }

private slots:
    void page() {
        auto doc = load(QString::fromUtf8(kGrid));
        QVERIFY(doc);
        compare(*doc, {QStringLiteral("/page2")});
        compare(*doc, {QStringLiteral("/page1")});
        // (the other page is left out)
        auto excerpt = excerptDocument(*doc, {widget(*doc, QStringLiteral("/page2"))});
        QVERIFY(excerpt);
        QCOMPARE(excerpt->root()->childNames(), QStringList{QStringLiteral("page2")});
    }

    // A graph of a grid: the rest of the grid is hidden, not removed, so
    // the cells and the shared axis's range stay
    void graphInGrid() {
        auto doc = load(QString::fromUtf8(kGrid));
        QVERIFY(doc);
        compare(*doc, {QStringLiteral("/page1/grid1/graph1")});
        // (a plot is copied with its graph)
        compare(*doc, {QStringLiteral("/page1/grid1/graph1/xy1")});
        compare(*doc, {QStringLiteral("/page1/grid1/graph2/y")});
        auto excerpt = excerptDocument(*doc, {widget(*doc, QStringLiteral("/page1/grid1/graph1"))});
        QVERIFY(excerpt);
        const auto hidden = [&](const char* path) {
            const Widget* w = widget(*excerpt, QString::fromLatin1(path));
            return w && w->settings().setting(QStringLiteral("hide"))->value().toBool();
        };
        QVERIFY(!hidden("/page1/grid1"));
        QVERIFY(!hidden("/page1/grid1/graph1"));
        QVERIFY(hidden("/page1/grid1/graph2"));
        QVERIFY(!hidden("/page1/grid1/x"));
    }

    // Widgets of one page together: the part holding them all
    void several() {
        auto doc = load(QString::fromUtf8(kFractions));
        QVERIFY(doc);
        compare(*doc, {QStringLiteral("/page1/label1"), QStringLiteral("/page1/rect1")});
        compare(*doc, {QStringLiteral("/page1/graph1/xy1"), QStringLiteral("/page1/line1")},
                {QStringLiteral("/page1/label1"), QStringLiteral("/page1/rect1")});
    }

    // Distances and places measured from the page are kept as they were
    // on the larger page
    void fractions() {
        auto doc = load(QString::fromUtf8(kFractions));
        QVERIFY(doc);
        compare(*doc, {QStringLiteral("/page1/graph1")});
        compare(*doc, {QStringLiteral("/page1/label1")});
        compare(*doc, {QStringLiteral("/page1/rect1")});
        compare(*doc, {QStringLiteral("/page1/line1")});
    }

    // Data read from a file is held as values: the excerpt needs no file
    // (a Veusz example: its grid of bar charts reads bar_labels.dat)
    void linkedData() {
        Document doc;
        const QString file = QStringLiteral(FEUSZ_GOLDEN_DIR "/bar_labels.vsz");
        QVERIFY(loadDocumentFile(doc, file).ok);
        compare(doc, {QStringLiteral("/page1/grid1/graph1")});
        compare(doc, {QStringLiteral("/page1")});
        auto excerpt = excerptDocument(doc, {widget(doc, QStringLiteral("/page1"))});
        QVERIFY(excerpt);
        const QString text = documentSaveText(*excerpt);
        QVERIFY(!text.contains(QLatin1String("ImportFile")));
        QVERIFY(!text.contains(QLatin1String("bar_labels.dat")));
        QVERIFY(text.contains(QLatin1String("ImportString")));
    }

    // A picture from a file is embedded
    void pictures() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(4, 3, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"));
        QFile f(dir.filePath(QStringLiteral("picture.png")));
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write(png) == png.size());
        f.close();
        auto doc = load(QStringLiteral("Add('page', name='page1', autoadd=False)\n"
                                       "To('page1')\n"
                                       "Add('imagefile', name='imagefile1', autoadd=False)\n"
                                       "Set('imagefile1/filename', 'picture.png')\n"),
                        dir.path());
        QVERIFY(doc);
        doc->setFileName(dir.filePath(QStringLiteral("doc.vsz")));
        auto excerpt = excerptDocument(*doc, {widget(*doc, QStringLiteral("/page1/imagefile1"))});
        QVERIFY(excerpt);
        const Widget* copied = widget(*excerpt, QStringLiteral("/page1/imagefile1"));
        QCOMPARE(copied->settings().setting(QStringLiteral("filename"))->value().toString(),
                 QStringLiteral("{embedded}"));
        QCOMPARE(QByteArray::fromBase64(copied->settings()
                                            .setting(QStringLiteral("embeddedImageData"))
                                            ->value()
                                            .toString()
                                            .toLatin1()),
                 png);
    }

    // Nothing for widgets of different pages, or drawing nothing
    void refused() {
        auto doc =
            load(QString::fromUtf8(kGrid) + QStringLiteral("Set('/page2/label1/hide', True)\n"));
        QVERIFY(doc);
        QVERIFY(!excerptDocument(*doc, {}));
        QVERIFY(!excerptDocument(*doc, {widget(*doc, QStringLiteral("/page1/grid1/graph1")),
                                        widget(*doc, QStringLiteral("/page2/label1"))}));
        QVERIFY(!excerptDocument(*doc, {widget(*doc, QStringLiteral("/page1")),
                                        widget(*doc, QStringLiteral("/page2"))}));
        QVERIFY(!excerptDocument(*doc, {widget(*doc, QStringLiteral("/page2/label1"))}));
        QVERIFY(!excerptDocument(*doc, {doc->root()}));
    }
};

// What is cut depends on how large text is: offscreen Qt has no fonts
// unless told where they are (on Windows, the system's)
int main(int argc, char** argv) {
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR") && !qEnvironmentVariableIsEmpty("WINDIR"))
        qputenv("QT_QPA_FONTDIR", qgetenv("WINDIR") + "/Fonts");
#endif
    QGuiApplication app(argc, argv);
    TestExcerpt test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "test_excerpt.moc"
