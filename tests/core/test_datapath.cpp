// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz) Dataset names as paths, the dataset hierarchy's H1: the
// rules of names (canonical, valid), references resolved from a scope,
// and documents keeping their datasets by canonical names while finding
// them by any spelling.
#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"

#include <QtTest>

using namespace feusz;
namespace dp = feusz::datapath;

class TestDatapath : public QObject {
    Q_OBJECT

private slots:
    void canonical_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("canonical");
        QTest::newRow("plain") << "x" << "x";
        QTest::newRow("folder") << "run1/x" << "run1/x";
        QTest::newRow("absolute") << "/grp/x" << "grp/x";
        QTest::newRow("repeated") << "a//b///x" << "a/b/x";
        QTest::newRow("trailing") << "a/x/" << "a/x";
        QTest::newRow("spaces") << " a / b x " << "a/b x";
        QTest::newRow("inner spaces") << "sample A/x" << "sample A/x";
        QTest::newRow("dots") << "a/./../x" << "a/_/_/x";
        QTest::newRow("dot only") << "." << "_";
        QTest::newRow("dotted name") << "data.csv/x.y" << "data.csv/x.y";
        QTest::newRow("blank") << " / " << "";
        QTest::newRow("empty") << "" << "";
    }

    void canonical() {
        QFETCH(QString, name);
        QFETCH(QString, canonical);
        QCOMPARE(dp::canonical(name), canonical);
        // (canonical names are their own)
        QCOMPARE(dp::canonical(canonical), canonical);
    }

    void nameProblem_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("valid");
        QTest::newRow("plain") << "x" << true;
        QTest::newRow("folder") << "run1/x" << true;
        QTest::newRow("absolute") << "/run1/x" << true;
        QTest::newRow("repeated") << "a//x" << true;
        QTest::newRow("spaces") << "sample A / x" << true;
        QTest::newRow("Veusz' odd names") << "x (m/s)" << true;
        QTest::newRow("blank") << "  " << false;
        QTest::newRow("back-quote") << "a`b" << false;
        QTest::newRow("trailing") << "run1/" << false;
        QTest::newRow("only /") << "/" << false;
        QTest::newRow("dot") << "a/./x" << false;
        QTest::newRow("dots") << "../x" << false;
    }

    void nameProblem() {
        QFETCH(QString, name);
        QFETCH(bool, valid);
        QCOMPARE(dp::nameProblem(name).isEmpty(), valid);
    }

    void parts() {
        QCOMPARE(dp::folderOf(QStringLiteral("a/b/x")), QStringLiteral("a/b"));
        QCOMPARE(dp::folderOf(QStringLiteral("x")), QString());
        QCOMPARE(dp::leafOf(QStringLiteral("a/b/x")), QStringLiteral("x"));
        QCOMPARE(dp::leafOf(QStringLiteral("x")), QStringLiteral("x"));
        QCOMPARE(dp::joined(QString(), QStringLiteral("x")), QStringLiteral("x"));
        QCOMPARE(dp::joined(QStringLiteral("a"), QStringLiteral("b/x")), QStringLiteral("a/b/x"));
        QVERIFY(dp::isWithin(QStringLiteral("a/b/x"), QStringLiteral("a")));
        QVERIFY(dp::isWithin(QStringLiteral("a/b/x"), QStringLiteral("a/b")));
        QVERIFY(dp::isWithin(QStringLiteral("x"), QString()));
        QVERIFY(!dp::isWithin(QStringLiteral("ab/x"), QStringLiteral("a")));
        QVERIFY(!dp::isWithin(QStringLiteral("a"), QStringLiteral("a")));
        QCOMPARE(dp::folders({QStringLiteral("x"), QStringLiteral("a/b/x"), QStringLiteral("a/y"),
                              QStringLiteral("c/z")}),
                 (QStringList{QStringLiteral("a"), QStringLiteral("a/b"), QStringLiteral("c")}));
    }

    void resolve_data() {
        QTest::addColumn<QString>("ref");
        QTest::addColumn<QString>("scope");
        QTest::addColumn<QString>("path"); // (empty: none)
        QTest::newRow("root") << "x" << "" << "x";
        QTest::newRow("in scope") << "x" << "run1" << "run1/x";
        QTest::newRow("nested scope") << "sub/x" << "exp/run1" << "exp/run1/sub/x";
        QTest::newRow("absolute") << "/x" << "run1" << "x";
        QTest::newRow("absolute folder") << "/run2/x" << "run1" << "run2/x";
        QTest::newRow("up") << "../run2/x" << "run1" << "run2/x";
        QTest::newRow("up twice") << "../../x" << "a/b" << "x";
        QTest::newRow("dot") << "./x" << "run1" << "run1/x";
        QTest::newRow("above the root") << "../x" << "" << "";
        QTest::newRow("nothing") << "run1/.." << "" << "";
        QTest::newRow("spelling") << " run1 //x " << "" << "run1/x";
    }

    void resolve() {
        QFETCH(QString, ref);
        QFETCH(QString, scope);
        QFETCH(QString, path);
        const std::optional<QString> got = dp::resolve(ref, scope);
        QCOMPARE(got.value_or(QString()), path);
        if (got)
            // (the way back: a reference that resolves to the same path)
            QCOMPARE(dp::resolve(dp::reference(*got, scope), scope), got);
    }

    void reference() {
        QCOMPARE(dp::reference(QStringLiteral("run1/x"), QStringLiteral("run1")),
                 QStringLiteral("x"));
        QCOMPARE(dp::reference(QStringLiteral("run1/x"), QString()), QStringLiteral("run1/x"));
        QCOMPARE(dp::reference(QStringLiteral("run2/x"), QStringLiteral("run1")),
                 QStringLiteral("/run2/x"));
    }

    // the document keeps canonical names, and finds datasets by any
    // spelling (Veusz' HDF5 import names "/grp/x")
    void documentNames() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("/grp/x"), QVariantList{1, 2, 3});
        ci.SetData(QStringLiteral(" run1 // y "), QVariantList{4, 5});
        QCOMPARE(doc.datasets().size(), size_t(2));
        QVERIFY(doc.datasets().count(QStringLiteral("grp/x")));
        QVERIFY(doc.datasets().count(QStringLiteral("run1/y")));
        for (const char* spelt : {"grp/x", "/grp/x", "grp//x", " grp / x"}) {
            QVERIFY2(doc.dataset(QLatin1String(spelt)), spelt);
            QVERIFY2(doc.evaluated(QLatin1String(spelt)), spelt);
            QCOMPARE(doc.datasetKey(QLatin1String(spelt)), QStringLiteral("grp/x"));
        }
        QVERIFY(!doc.dataset(QStringLiteral("grp")));
        QCOMPARE(doc.datasetKey(QStringLiteral("x")), QString());

        // one dataset by either spelling: set again, tagged, removed
        ci.SetData(QStringLiteral("grp/x"), QVariantList{7});
        QCOMPARE(doc.datasets().size(), size_t(2));
        ci.TagDatasets(QStringLiteral("t"), QVariantList{QStringLiteral("/grp/x")});
        QCOMPARE(doc.datasets().at(QStringLiteral("grp/x")).tags, QStringList{QStringLiteral("t")});
        doc.applyOperation(OperationDatasetsSet::remove(QStringLiteral("/grp/x")));
        QVERIFY(!doc.dataset(QStringLiteral("grp/x")));
        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("grp/x")));

        QVERIFY_THROWS_EXCEPTION(Error, ci.SetData(QStringLiteral(" / "), QVariantList{1}));
    }

    // renaming: the new name is checked and made canonical, the old one
    // found by any spelling, and references in any spelling follow
    void renameSpellings() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("grp/x"), QVariantList{1, 2, 3});
        ci.SetData(QStringLiteral("y"), QVariantList{4, 5, 6});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("a")},
                                      {QStringLiteral("xData"), QStringLiteral("/grp/x")}});
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("b")},
                                      {QStringLiteral("xData"), QStringLiteral("`/grp/x`*2")}});

        for (const char* bad : {"run1/", "a/../x", "a`b", " "})
            QVERIFY_THROWS_EXCEPTION(
                Error, datasetRenameOperation(doc, QStringLiteral("grp/x"), QLatin1String(bad),
                                              true));
        QVERIFY_THROWS_EXCEPTION(Error, datasetRenameOperation(doc, QStringLiteral("/grp/x"),
                                                               QStringLiteral("/y"), true));

        doc.applyOperation(datasetRenameOperation(doc, QStringLiteral("/grp/x"),
                                                  QStringLiteral(" /run1//x "), true));
        QVERIFY(!doc.datasets().count(QStringLiteral("grp/x")));
        QVERIFY(doc.datasets().count(QStringLiteral("run1/x")));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/a/xData")), QVariant(QStringLiteral("run1/x")));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/b/xData")),
                 QVariant(QStringLiteral("`run1/x`*2")));
        doc.undo();
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/a/xData")), QVariant(QStringLiteral("/grp/x")));
    }

    // a Veusz document with an HDF5-style name: its widgets' references
    // in Veusz' spelling find it, and it is saved by its canonical name
    void veuszDocument() {
        Document doc;
        loadCommandScript(doc, QStringLiteral("SetData('/grp/x', [1, 2])\n"
                                              "SetData('a/./b', [1, 2])\n"
                                              "Add('page', name='page1')\n"
                                              "To('page1')\n"
                                              "Add('graph', name='g')\n"
                                              "To('g')\n"
                                              "Add('xy', name='p', xData='/grp/x', yData='/grp/x')\n"));
        QVERIFY(doc.dataset(QStringLiteral("grp/x")));
        QVERIFY(doc.dataset(QStringLiteral("a/_/b")));
        CommandInterface ci(doc);
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p/xData")), QVariant(QStringLiteral("/grp/x")));
        QVERIFY(doc.evaluated(ci.Get(QStringLiteral("/page1/g/p/xData")).toString()));
        const QString saved = dataSaveText(doc);
        // (in Veusz' quotes, as names with "/" need)
        QVERIFY2(saved.contains(QLatin1String("`grp/x`")), qPrintable(saved));
        QVERIFY2(!saved.contains(QLatin1String("`/grp/x`")), qPrintable(saved));
        Document again;
        loadCommandScript(again, saved);
        QVERIFY(again.datasets().count(QStringLiteral("grp/x")));
        QVERIFY(again.datasets().count(QStringLiteral("a/_/b")));
    }
};

QTEST_GUILESS_MAIN(TestDatapath)
#include "test_datapath.moc"
