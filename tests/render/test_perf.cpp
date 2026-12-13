// SPDX-License-Identifier: GPL-3.0-or-later
// Performance budgets (review 9eb892f #15): what a large plot costs, with
// budgets several times today's, to catch a regression by an order of
// magnitude (the review found SVG export 40x slower than it had to be, and
// a scatter plot holding 3.7 KB per marker). Set FEUSZ_SKIP_PERF to skip
// the timings (in sanitizer builds; Debug builds skip them too); the
// structure is checked always.
#include "core/commandinterface.h"
#include "core/document.h"
#include "core/widget.h"
#include "core/vszreader.h"
#include "render/displaylist.h"
#include "render/export.h"
#include "render/painter.h"
#include "render/renderer.h"
#include "render/svgwriter.h"

#include <QElapsedTimer>
#include <QTest>

#include <cmath>

using namespace feusz;
using namespace feusz::render;

namespace {

// A page with an xy plot of n points (markers and a line)
QString scatterScript(int n) {
    QStringList xs, ys;
    for (int i = 0; i < n; ++i) {
        xs << QString::number(i);
        ys << QString::number(std::sin(i * 0.01) * 100, 'g', 8);
    }
    return QStringLiteral("SetData('x', [%1])\nSetData('y', [%2])\n"
                          "Add('page', name='page1', autoadd=False)\nTo('page1')\n"
                          "Add('graph', name='graph1', autoadd=False)\nTo('graph1')\n"
                          "Add('axis', name='x', autoadd=False)\n"
                          "Add('axis', name='y', autoadd=False)\nTo('y')\n"
                          "Set('direction', 'vertical')\nTo('..')\n"
                          "Add('xy', name='xy1', autoadd=False)\nTo('xy1')\n"
                          "Set('xData', 'x')\nSet('yData', 'y')\n")
        .arg(xs.join(QLatin1Char(',')), ys.join(QLatin1Char(',')));
}

bool timed() {
#ifdef FEUSZ_PERF_UNOPTIMIZED
    return false; // (a Debug build: the budgets are for optimised code)
#else
    return qEnvironmentVariableIsEmpty("FEUSZ_SKIP_PERF");
#endif
}

void budget(const char* what, qint64 ms, qint64 limit) {
    qInfo("%s: %lld ms (budget %lld ms)", what, qlonglong(ms), qlonglong(limit));
    if (timed())
        QVERIFY2(ms < limit, what);
}

} // namespace

class TestPerf : public QObject {
    Q_OBJECT

private slots:
    void largeScatter() {
        constexpr int n = 100000;
        Document doc;
        QVERIFY(loadCommandScript(doc, scatterScript(n)).ok);
        QElapsedTimer t;
        t.start();
        const RenderResult page = renderPage(doc, *pages(doc)[0]);
        budget("render 100k points", t.elapsed(), 5000);

        // the markers are one item holding the shape once (#7)
        size_t markers = 0, items = page.list.items().size();
        for (const Item& item : page.list.items())
            if (const auto* m = std::get_if<MarkerItem>(&item))
                markers += m->size();
        QVERIFY2(markers > n / 2, qPrintable(QString::number(markers)));
        QVERIFY2(items < 2000, qPrintable(QString::number(items)));

        t.restart();
        const QImage image = renderImage(page.list, 96, Qt::white);
        QVERIFY(!image.isNull());
        budget("PNG of 100k points", t.elapsed(), 5000);

        t.restart();
        const QByteArray svg = writeSvg(page.list);
        budget("SVG of 100k points", t.elapsed(), 10000);
        // (a path element per marker, as before)
        QVERIFY(svg.count("<path") > n / 2);
    }

    // the page view copies the document at every change (review 9eb892f
    // #12): a document of 400 widgets
    void snapshot() {
        QString script = scatterScript(1000);
        for (int g = 0; g < 20; ++g) {
            script += QStringLiteral("To('/page1')\nAdd('graph', name='g%1')\nTo('g%1')\n").arg(g);
            for (int i = 0; i < 18; ++i)
                script += QStringLiteral("Add('xy', xData='x', yData='y', marker='square')\n");
        }
        Document doc;
        QVERIFY(loadCommandScript(doc, script).ok);
        QElapsedTimer t;
        t.start();
        constexpr int n = 20;
        for (int i = 0; i < n; ++i)
            QVERIFY(doc.snapshot());
        budget("snapshot of 400 widgets", t.elapsed() / n, 50);
    }

    void longPathSvg() {
        QPainterPath p;
        p.moveTo(0, 0);
        for (int i = 1; i < 500000; ++i)
            p.lineTo(i * 0.001, std::sin(i * 0.001));
        QElapsedTimer t;
        t.start();
        const QString d = svgPathData(p);
        budget("SVG data of a 500k-point line", t.elapsed(), 3000);
        QVERIFY(d.startsWith(QLatin1String("M 0 0 L 0.001 0.001")));
    }
};

QTEST_MAIN(TestPerf)
#include "test_perf.moc"
