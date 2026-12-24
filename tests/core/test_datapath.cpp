// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz) Dataset names as paths, the dataset hierarchy's H1: the
// rules of names (canonical, valid), references resolved from a scope,
// and documents keeping their datasets by canonical names while finding
// them by any spelling.
#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/dataset.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/linkedfile.h"
#include "core/operations.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"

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

    // (H2) folders renamed and datasets moved: the references follow, one
    // undo step; names taken, a folder into itself and odd folders refused
    // (Feusz, dataset hierarchy H2) ImportFile(blockfolders=True): each
    // block in a folder "blockN", after the folders of the prefix
    void blockFolders() {
        Document doc;
        CommandInterface ci(doc);
        const QString text = QStringLiteral("1 2\n3 4\n\n5 6\n");
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QFile f(tmp.filePath(QStringLiteral("b.dat")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(text.toUtf8());
        f.close();
        ci.ImportFile(f.fileName(), QStringLiteral("x y"), true, true, QStringLiteral("run/p_"),
                      {}, false, QStringLiteral("utf_8"), {}, true);
        QStringList names;
        for (const auto& kv : doc.datasets())
            names << kv.first;
        QCOMPARE(names, (QStringList{QStringLiteral("run/block1/p_x"),
                                     QStringLiteral("run/block1/p_y"),
                                     QStringLiteral("run/block2/p_x"),
                                     QStringLiteral("run/block2/p_y")}));
        // (no descriptor: "col1"..., in the prefix' folder)
        Document cols;
        CommandInterface cc(cols);
        cc.ImportFile(f.fileName(), QString(), true, false, QStringLiteral("run/"), {}, false,
                      QStringLiteral("utf_8"), {}, true);
        QVERIFY(cols.dataset(QStringLiteral("run/block2/col1")));
        // (Veusz' names without it)
        Document plain;
        CommandInterface pc(plain);
        pc.ImportFile(f.fileName(), QStringLiteral("x y"), true);
        QVERIFY(plain.dataset(QStringLiteral("x_2")));
        // the link keeps it, read again the same
        const auto& link = doc.datasets().at(QStringLiteral("run/block1/p_x")).link;
        QVERIFY(link);
        QCOMPARE(link->params().value(QStringLiteral("blockfolders")), QVariant(true));
        const QString saved = documentSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QLatin1String("blockfolders=True")), qPrintable(saved));
        Document again;
        QVERIFY(loadCommandScript(again, saved, tmp.path()).ok);
        QVERIFY(again.dataset(QStringLiteral("run/block2/p_y")));
    }

    // (Feusz, dataset hierarchy H5) a CSV file's rows split into folders
    // by a column's values; kept by the link
    void csvSplitByColumn() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QFile f(tmp.filePath(QStringLiteral("s.csv")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("sample,x,+-,name\nA,1,0.1,p\nB,2,0.2,q\nA,3,0.3,r\na/b,4,0.4,s\n");
        f.close();
        Document doc;
        LoadResult r = loadCommandScript(
            doc,
            QStringLiteral("ImportFileCSV('s.csv', dsprefix='run/', linked=True, "
                           "splitcolumn='sample')\n"),
            tmp.path());
        QVERIFY2(r.ok, qPrintable(r.error));
        QStringList names;
        for (const auto& kv : doc.datasets())
            names << kv.first;
        QCOMPARE(names, (QStringList{QStringLiteral("run/A/name"), QStringLiteral("run/A/x"),
                                     QStringLiteral("run/B/name"), QStringLiteral("run/B/x"),
                                     QStringLiteral("run/a_b/name"), QStringLiteral("run/a_b/x")}));
        const auto* ax = dynamic_cast<const Dataset1D*>(doc.dataset(QStringLiteral("run/A/x")).get());
        QVERIFY(ax);
        QCOMPARE(ax->data(), (Column{1, 3}));
        QCOMPARE(*ax->serr(), (Column{0.1, 0.3}));
        const auto* bn =
            dynamic_cast<const DatasetText*>(doc.dataset(QStringLiteral("run/B/name")).get());
        QVERIFY(bn);
        QCOMPARE(bn->data(), QStringList{QStringLiteral("q")});
        const QString saved = documentSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QLatin1String("splitcolumn='sample'")), qPrintable(saved));
        Document again;
        QVERIFY(loadCommandScript(again, saved, tmp.path()).ok);
        QVERIFY(again.dataset(QStringLiteral("run/a_b/x")));
        // a column that is not there
        Document none;
        QVERIFY(!loadCommandScript(none, QStringLiteral("ImportFileCSV('s.csv', splitcolumn='z')\n"),
                                   tmp.path())
                     .ok ||
                none.datasets().empty());
    }

    // (Feusz, dataset hierarchy H3) widgets' effective data scopes, and
    // names resolved in them
    void dataScopes() {
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral(
                                           "SetData('run1/x', [1])\nSetData('run1/a/x', [2])\n"
                                           "SetData('x', [3])\n"
                                           "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                           "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                           "Add('xy', name='xy', autoadd=False)\n"))
                    .ok);
        const Widget* page = doc.resolveWidget(nullptr, QStringLiteral("/p"));
        const Widget* graph = doc.resolveWidget(nullptr, QStringLiteral("/p/g"));
        const Widget* xy = doc.resolveWidget(nullptr, QStringLiteral("/p/g/xy"));
        QVERIFY(page && graph && xy);
        QCOMPARE(effectiveDataScope(*xy), QString());
        CommandInterface ci(doc);
        auto set = [&](const QString& path, const QString& v) {
            ci.Set(path + QStringLiteral("/dataScope"), v);
        };
        set(QStringLiteral("/p"), QStringLiteral("run1"));
        QCOMPARE(effectiveDataScope(*xy), QStringLiteral("run1"));
        set(QStringLiteral("/p/g"), QStringLiteral("a"));
        QCOMPARE(effectiveDataScope(*xy), QStringLiteral("run1/a"));
        set(QStringLiteral("/p/g/xy"), QStringLiteral(".."));
        QCOMPARE(effectiveDataScope(*xy), QStringLiteral("run1"));
        set(QStringLiteral("/p/g/xy"), QStringLiteral("/"));
        QCOMPARE(effectiveDataScope(*xy), QString());
        set(QStringLiteral("/p/g/xy"), QStringLiteral("../../.."));
        QCOMPARE(effectiveDataScope(*xy), QString(kNoDataScope));
        set(QStringLiteral("/p/g/xy"), QString());
        // names written in it ("Use as")
        QCOMPARE(scopedReference(*xy, QStringLiteral("run1/a/x")), QStringLiteral("x"));
        QCOMPARE(scopedReference(*xy, QStringLiteral("x")), QStringLiteral("/x"));
        QCOMPARE(scopedReference(*page, QStringLiteral("run1/a/x")), QStringLiteral("a/x"));
        {
            const ExpressionWidgetScope in(*xy);
            QCOMPARE(expressionWidgetPath(), QStringLiteral("/p/g/xy"));
            QCOMPARE(doc.scopedKey(QStringLiteral("x")), QStringLiteral("run1/a/x"));
            QCOMPARE(doc.scopedKey(QStringLiteral("../x")), QStringLiteral("run1/x"));
            QCOMPARE(doc.scopedKey(QStringLiteral("/x")), QStringLiteral("x"));
            QCOMPARE(doc.scopedNames(), QStringList{QStringLiteral("x")});
            {
                // (a derived dataset's, or a dialog's: the top level)
                const DataScopeGuard top{QString()};
                QCOMPARE(doc.scopedKey(QStringLiteral("x")), QStringLiteral("x"));
                QCOMPARE(expressionWidgetPath(), QStringLiteral("/p/g/xy"));
            }
        }
        QCOMPARE(doc.scopedKey(QStringLiteral("x")), QStringLiteral("x"));
        // (none above the top level)
        {
            const DataScopeGuard none{QString(kNoDataScope)};
            QVERIFY(doc.scopedKey(QStringLiteral("x")).isEmpty());
            QCOMPARE(doc.scopedKey(QStringLiteral("/x")), QStringLiteral("x"));
            QVERIFY(doc.scopedNames().isEmpty());
        }
        // saved as a Feusz setting, when set
        set(QStringLiteral("/p"), QString());
        set(QStringLiteral("/p/g"), QString());
        QVERIFY(!documentSaveText(doc).contains(QLatin1String("dataScope")));
        set(QStringLiteral("/p/g"), QStringLiteral("run1"));
        QVERIFY(documentSaveText(doc).contains(QLatin1String("Set('dataScope', 'run1')")));
    }

    // (Feusz, dataset hierarchy H3) renames follow references in data
    // scopes: relative while in it, else from the top level; a folder
    // moved moves the scopes naming it, and their names stay relative
    void scopedRenames() {
        Document doc;
        QVERIFY(loadCommandScript(doc, QStringLiteral(
                                           "SetData('run1/x', [1])\nSetData('run2/x', [2])\n"
                                           "SetData('run1/sub/w', [3])\n"
                                           "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                           "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                           "Set('dataScope', 'run1')\n"
                                           "Add('xy', name='a', autoadd=False)\nTo('a')\n"
                                           "Set('xData', 'x')\nSet('yData', '/run2/x')\n"
                                           "To('..')\n"
                                           "Add('xy', name='b', autoadd=False)\nTo('b')\n"
                                           "Set('dataScope', 'sub')\nSet('xData', 'w*2')\n"
                                           "Set('yData', '`../x`')\nTo('..')\nTo('..')\n"
                                           "Add('graph', name='top', autoadd=False)\nTo('top')\n"
                                           "Add('xy', name='c', autoadd=False)\nTo('c')\n"
                                           "Set('xData', '`run1/x`+1')\n"))
                    .ok);
        auto value = [&](const char* path) {
            return doc.resolveSetting(nullptr, QString::fromLatin1(path))->value().toString();
        };
        // a dataset renamed in its folder: relative still
        doc.applyOperation(datasetRenameOperation(doc, QStringLiteral("run1/x"),
                                                  QStringLiteral("run1/x2"), true));
        QCOMPARE(value("/p/g/a/xData"), QStringLiteral("x2"));
        // (outside b's scope, run1/sub: from the top level)
        QCOMPARE(value("/p/g/b/yData"), QStringLiteral("`/run1/x2`"));
        QCOMPARE(value("/p/top/c/xData"), QStringLiteral("`run1/x2`+1"));
        // out of the scope: from the top level
        doc.applyOperation(datasetRenameOperation(doc, QStringLiteral("run1/x2"),
                                                  QStringLiteral("other/x2"), true));
        QCOMPARE(value("/p/g/a/xData"), QStringLiteral("/other/x2"));
        QCOMPARE(value("/p/g/b/yData"), QStringLiteral("`/other/x2`"));
        doc.undo();
        doc.undo();
        QCOMPARE(value("/p/g/a/xData"), QStringLiteral("x"));

        // a folder renamed: the scopes follow, the names in them stay
        applyRenames(doc, folderRenames(doc, QStringLiteral("run1"), QStringLiteral("runA")), true,
                     QStringLiteral("rename folder"),
                     {{QStringLiteral("run1"), QStringLiteral("runA")}});
        QCOMPARE(value("/p/g/dataScope"), QStringLiteral("runA"));
        QCOMPARE(value("/p/g/b/dataScope"), QStringLiteral("sub"));
        QCOMPARE(value("/p/g/a/xData"), QStringLiteral("x"));
        QCOMPARE(value("/p/g/a/yData"), QStringLiteral("/run2/x"));
        QCOMPARE(value("/p/g/b/xData"), QStringLiteral("w*2"));
        QCOMPARE(value("/p/g/b/yData"), QStringLiteral("`../x`"));
        QCOMPARE(value("/p/top/c/xData"), QStringLiteral("`runA/x`+1"));
        // a folder in a scope moved elsewhere: absolute
        applyRenames(doc, folderRenames(doc, QStringLiteral("runA/sub"), QStringLiteral("subs/s")),
                     true, QStringLiteral("move folder"),
                     {{QStringLiteral("runA/sub"), QStringLiteral("subs/s")}});
        QCOMPARE(value("/p/g/b/dataScope"), QStringLiteral("/subs/s"));
        QCOMPARE(value("/p/g/b/xData"), QStringLiteral("w*2"));
        // (one undo step each)
        doc.undo();
        QCOMPARE(value("/p/g/b/dataScope"), QStringLiteral("sub"));
        doc.undo();
        QCOMPARE(value("/p/g/dataScope"), QStringLiteral("run1"));
        QCOMPARE(value("/p/top/c/xData"), QStringLiteral("`run1/x`+1"));
    }

    void moveAndRenameFolders() {
        Document doc;
        CommandInterface ci(doc);
        for (const char* n : {"a/x", "a/b/y", "z", "c/x"})
            ci.SetData(QLatin1String(n), QVariantList{1, 2});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("p")},
                                      {QStringLiteral("xData"), QStringLiteral("a/x")},
                                      {QStringLiteral("yData"), QStringLiteral("`a/b/y`+z")}});
        const auto names = [&] {
            QStringList out;
            for (const auto& kv : doc.datasets())
                out << kv.first;
            return out.join(QLatin1Char(' '));
        };

        const DatasetRenames r = folderRenames(doc, QStringLiteral("a"), QStringLiteral("run1/a"));
        QCOMPARE(r.size(), size_t(2));
        applyRenames(doc, r, true, QStringLiteral("rename folder"));
        QCOMPARE(names(), QStringLiteral("c/x run1/a/b/y run1/a/x z"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p/xData")), QVariant(QStringLiteral("run1/a/x")));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p/yData")),
                 QVariant(QStringLiteral("`run1/a/b/y`+z")));
        QCOMPARE(doc.undoDescription(), QStringLiteral("rename folder"));
        doc.undo();
        QCOMPARE(names(), QStringLiteral("a/b/y a/x c/x z"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/g/p/xData")), QVariant(QStringLiteral("a/x")));

        // to the top level, and datasets moved by their last names
        applyRenames(doc, folderRenames(doc, QStringLiteral("a/b"), QStringLiteral("/")), true,
                     QStringLiteral("move"));
        QCOMPARE(names(), QStringLiteral("a/x c/x y z"));
        doc.undo();
        applyRenames(doc,
                     moveRenames(doc, {QStringLiteral("z"), QStringLiteral("a/b/y")},
                                 QStringLiteral("d")),
                     true, QStringLiteral("move"));
        QCOMPARE(names(), QStringLiteral("a/x c/x d/y d/z"));
        doc.undo();
        // (one already there: left out)
        QCOMPARE(moveRenames(doc, {QStringLiteral("a/x")}, QStringLiteral("a")).size(), size_t(0));

        // refused, nothing changed
        QVERIFY_THROWS_EXCEPTION(Error, folderRenames(doc, QStringLiteral("a"), QStringLiteral("c")));
        QVERIFY_THROWS_EXCEPTION(Error,
                                 folderRenames(doc, QStringLiteral("a"), QStringLiteral("a/b/q")));
        QVERIFY_THROWS_EXCEPTION(Error, folderRenames(doc, QStringLiteral("no"), QStringLiteral("q")));
        QVERIFY_THROWS_EXCEPTION(Error,
                                 folderRenames(doc, QStringLiteral("a"), QStringLiteral("q/../r")));
        QVERIFY_THROWS_EXCEPTION(
            Error, moveRenames(doc, {QStringLiteral("a/x"), QStringLiteral("c/x")},
                               QStringLiteral("e")));
        QVERIFY_THROWS_EXCEPTION(Error, moveRenames(doc, {QStringLiteral("q")}, QStringLiteral("e")));
        QCOMPARE(names(), QStringLiteral("a/b/y a/x c/x z"));

        // datasets that take each other's names go in turn: "y" leaves
        // "d/y" free for... (a chain, not a swap)
        ci.SetData(QStringLiteral("d/y"), QVariantList{1});
        applyRenames(doc, {{QStringLiteral("a/b/y"), QStringLiteral("d/y")},
                           {QStringLiteral("d/y"), QStringLiteral("e/y")}},
                     true, QStringLiteral("chain"));
        QVERIFY(doc.dataset(QStringLiteral("e/y")) && doc.dataset(QStringLiteral("d/y")));
        doc.undo();
        QVERIFY_THROWS_EXCEPTION(Error,
                                 applyRenames(doc,
                                              {{QStringLiteral("a/x"), QStringLiteral("c/x")},
                                               {QStringLiteral("c/x"), QStringLiteral("a/x")}},
                                              true, QStringLiteral("swap")));
        QCOMPARE(names(), QStringLiteral("a/b/y a/x c/x d/y z"));
    }

    // (Feusz, dataset hierarchy H5) the folder commands: listing, renaming,
    // moving and deleting, references and data scopes following, one undo
    // step each; names as written in a widget's scope
    void folderCommands() {
        Document doc;
        CommandInterface ci(doc);
        for (const char* n : {"run1/x", "run1/sub/y", "run2/x", "t"})
            ci.SetData(QLatin1String(n), QVariantList{1.0});
        QCOMPARE(ci.GetDatasets().size(), 4);
        QCOMPARE(ci.GetDatasets(QStringLiteral("run1")),
                 (QStringList{QStringLiteral("run1/sub/y"), QStringLiteral("run1/x")}));
        QCOMPARE(ci.GetDatasets(QStringLiteral("/run1"), false),
                 QStringList{QStringLiteral("run1/x")});
        QCOMPARE(ci.GetDatasets(QString(), false), QStringList{QStringLiteral("t")});
        QCOMPARE(ci.GetFolders(), (QStringList{QStringLiteral("run1"), QStringLiteral("run1/sub"),
                                               QStringLiteral("run2")}));
        QCOMPARE(ci.GetFolders(QString(), false),
                 (QStringList{QStringLiteral("run1"), QStringLiteral("run2")}));
        QCOMPARE(ci.GetFolders(QStringLiteral("run1")), QStringList{QStringLiteral("run1/sub")});

        ci.To(ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("p")}}));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Set(QStringLiteral("dataScope"), QStringLiteral("run1"));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("a")},
                                      {QStringLiteral("xData"), QStringLiteral("x")},
                                      {QStringLiteral("yData"), QStringLiteral("`/run2/x`")}});
        QCOMPARE(ci.DatasetReference(QStringLiteral("run1/sub/y"), QStringLiteral("/p/g/a")),
                 QStringLiteral("sub/y"));
        QCOMPARE(ci.DatasetReference(QStringLiteral("t"), QStringLiteral("/p/g")),
                 QStringLiteral("/t"));
        QCOMPARE(ci.DatasetReference(QStringLiteral("t"), QStringLiteral("/p")),
                 QStringLiteral("t"));

        // renamed: the scope follows, the relative name stays
        ci.RenameFolder(QStringLiteral("run1"), QStringLiteral("old/run1"));
        QVERIFY(doc.dataset(QStringLiteral("old/run1/sub/y")));
        QCOMPARE(ci.Get(QStringLiteral("/p/g/dataScope")).toString(),
                 QStringLiteral("old/run1"));
        QCOMPARE(ci.Get(QStringLiteral("/p/g/a/xData")).toString(), QStringLiteral("x"));
        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("run1/x")));
        QCOMPARE(ci.Get(QStringLiteral("/p/g/dataScope")).toString(), QStringLiteral("run1"));

        // moved: the reference follows
        ci.MoveDatasets({QStringLiteral("run2/x")}, QStringLiteral("/run3"));
        QVERIFY(doc.dataset(QStringLiteral("run3/x")) && !doc.dataset(QStringLiteral("run2/x")));
        QCOMPARE(ci.Get(QStringLiteral("/p/g/a/yData")).toString(), QStringLiteral("`/run3/x`"));
        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("run2/x")));

        // deleted, in one step
        ci.DeleteFolder(QStringLiteral("run1"));
        QCOMPARE(ci.GetDatasets(), (QStringList{QStringLiteral("run2/x"), QStringLiteral("t")}));
        doc.undo();
        QCOMPARE(ci.GetDatasets().size(), 4);
        QVERIFY_THROWS_EXCEPTION(Error, ci.DeleteFolder(QStringLiteral("nothing")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.DeleteFolder(QString()));
        QVERIFY_THROWS_EXCEPTION(Error, ci.RenameFolder(QStringLiteral("run1"),
                                                        QStringLiteral("run1/in")));

        // in a script
        // (as typed in the console)
        ScriptRunner run(doc, ScriptRunner::Live{});
        auto statement = [](const char* text) {
            return parseCommandScript(QString::fromLatin1(text)).front();
        };
        QCOMPARE(run.run(statement("GetFolders('run1')")).toStringList(),
                 QStringList{QStringLiteral("run1/sub")});
        run.run(statement("MoveDatasets(('t',), folder='run2')"));
        QVERIFY(doc.dataset(QStringLiteral("run2/t")));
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

    // A folder moved to another depth: references out of it ("../x") name
    // the same datasets still
    void referencesOutOfMovedFolder() {
        Document doc;
        const LoadResult r = loadCommandScript(
            doc, QStringLiteral("SetData('a/x', [1])\nSetData('a/b/y', [2])\nSetData('x', [9])\n"
                                "Add('page', name='p', autoadd=False)\nTo('p')\n"
                                "Add('graph', name='g', autoadd=False)\nTo('g')\n"
                                "Set('dataScope', 'a/b')\n"
                                "Add('xy', name='s', autoadd=False)\nTo('s')\n"
                                "Set('xData', '../x')\nSet('yData', '`../x`*y + `/a/x`')\n"
                                "To('..')\n"
                                "Add('xy', name='t', autoadd=False)\nTo('t')\n"
                                "Set('xData', '../b/y')\nSet('yData', 'y')\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        auto value = [&](const char* path) {
            return doc.resolveSetting(nullptr, QString::fromLatin1(path))->value().toString();
        };
        const QString before = documentSaveText(doc).section(u'\n', 2);
        applyRenames(doc, folderRenames(doc, QStringLiteral("a/b"), QStringLiteral("c")), true,
                     QStringLiteral("move folder"), {{QStringLiteral("a/b"), QStringLiteral("c")}});
        QCOMPARE(value("/p/g/dataScope"), QStringLiteral("c"));
        QCOMPARE(value("/p/g/s/xData"), QStringLiteral("/a/x"));
        QCOMPARE(value("/p/g/s/yData"), QStringLiteral("`/a/x`*y + `/a/x`"));
        QCOMPARE(value("/p/g/t/xData"), QStringLiteral("y"));
        QCOMPARE(value("/p/g/t/yData"), QStringLiteral("y"));
        doc.undo();
        QCOMPARE(documentSaveText(doc).section(u'\n', 2), before);
    }
};

QTEST_GUILESS_MAIN(TestDatapath)
#include "test_datapath.moc"
