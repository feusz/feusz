// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/binding.h"
#include "core/clipboard.h"
#include "core/commandinterface.h"
#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <stdexcept>

using namespace feusz;

namespace {

// the document as saved, without the time in its second line
QString savedText(const Document& doc) {
    return documentSaveText(doc).section(QLatin1Char('\n'), 2);
}

} // namespace

class TestDocument : public QObject {
    Q_OBJECT

private slots:
    // review 9eb892f #12: a copy for another thread saves the same, and
    // does not change with the document
    void snapshot() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("xy1/xData"), QStringLiteral("x"));
        ci.Set(QStringLiteral("xy1/MarkerFill/color"), QStringLiteral("red"));
        ci.SetToReference(QStringLiteral("xy1/PlotLine/color"), QStringLiteral("../MarkerFill/color"));
        ci.Set(QStringLiteral("/StyleSheet/Font/size"), QStringLiteral("16pt"));
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("k"), QStringLiteral("2"));
        doc.setTrusted(true);

        const auto copy = doc.snapshot();
        const auto saved = [](const Document& d) {
            return documentSaveText(d).section(QLatin1Char('\n'), 2); // (after the time)
        };
        QCOMPARE(saved(*copy), saved(doc));
        QVERIFY(copy->isTrusted());
        QVERIFY(!copy->canUndo());
        QCOMPARE(copy->dataset(QStringLiteral("x")), doc.dataset(QStringLiteral("x")));
        QCOMPARE(copy->root()->children()[0]->document(), copy.get());

        ci.Set(QStringLiteral("xy1/MarkerFill/color"), QStringLiteral("blue"));
        ci.SetData(QStringLiteral("x"), QVariantList{4});
        CommandInterface cc(*copy);
        QCOMPARE(cc.Get(QStringLiteral("/page1/graph1/xy1/PlotLine/color")).toString(),
                 QStringLiteral("red"));
        QCOMPARE(copy->dataset(QStringLiteral("x"))->size(), qsizetype(3));
    }

    void addPageGraphAutoAddsAxes() {
        Document doc;
        CommandInterface ci(doc);
        QCOMPARE(ci.Add(QStringLiteral("page")), QStringLiteral("page1"));
        ci.To(QStringLiteral("page1"));
        QCOMPARE(ci.Add(QStringLiteral("graph")), QStringLiteral("graph1"));
        QCOMPARE(ci.GetChildren(QStringLiteral("graph1")),
                 (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
        QCOMPARE(ci.WidgetType(QStringLiteral("graph1/x")), QStringLiteral("axis"));
        // a second graph gets a unique name
        QCOMPARE(ci.Add(QStringLiteral("graph")), QStringLiteral("graph2"));
    }

    void autoaddFalseAndSharedGridAxes() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("autoadd"), false}});
        QVERIFY(ci.GetChildren(QStringLiteral("graph1")).isEmpty());

        // graph in a grid that already has an 'x' axis only adds 'y'
        ci.To(ci.Add(QStringLiteral("grid")));
        ci.Add(QStringLiteral("axis"), {{QStringLiteral("name"), QStringLiteral("x")}});
        ci.Add(QStringLiteral("graph"));
        QCOMPARE(ci.GetChildren(QStringLiteral("graph1")), QStringList{QStringLiteral("y")});
    }

    void parentTypeIsChecked() {
        Document doc;
        CommandInterface ci(doc);
        QVERIFY_THROWS_EXCEPTION(Error, ci.Add(QStringLiteral("xy")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Add(QStringLiteral("nonexistent")));
        QVERIFY(!doc.canUndo()); // failed operations are not recorded
    }

    void setGetAndValidation() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.To(ci.Add(QStringLiteral("xy")));

        QCOMPARE(ci.Get(QStringLiteral("marker")).toString(), QStringLiteral("circle"));
        ci.Set(QStringLiteral("marker"), QStringLiteral("square"));
        QCOMPARE(ci.Get(QStringLiteral("marker")).toString(), QStringLiteral("square"));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Set(QStringLiteral("marker"), QStringLiteral("no-such-marker")));

        ci.Set(QStringLiteral("markerSize"), QStringLiteral("5pt"));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Set(QStringLiteral("markerSize"), QStringLiteral("5 parsecs")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Set(QStringLiteral("markerSize"), 5));

        // sub-setting paths, both via Set and via Add keyword "__"
        ci.Set(QStringLiteral("PlotLine/width"), QStringLiteral("2pt"));
        QCOMPARE(ci.Get(QStringLiteral("PlotLine/width")).toString(), QStringLiteral("2pt"));
        ci.To(QStringLiteral(".."));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("MarkerFill__color"), QStringLiteral("red")}});
        QCOMPARE(ci.Get(QStringLiteral("xy2/MarkerFill/color")).toString(), QStringLiteral("red"));

        // bool/int follow Python semantics (bool accepts int)
        ci.Set(QStringLiteral("xy1/hide"), 1);
        QCOMPARE(ci.Get(QStringLiteral("xy1/hide")), QVariant(true));
    }

    void stylesheetAndReferenceResolution() {
        Document doc;
        CommandInterface ci(doc);
        // document width defaults to the stylesheet value
        const QString w = ci.Get(QStringLiteral("/width")).toString();
        QVERIFY(!w.isEmpty());
        QCOMPARE(ci.Get(QStringLiteral("/StyleSheet/document/width")).toString(), w);

        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.To(ci.Add(QStringLiteral("xy")));
        // changing the stylesheet changes widgets at their default
        ci.Set(QStringLiteral("/StyleSheet/xy/marker"), QStringLiteral("cross"));
        QCOMPARE(ci.Get(QStringLiteral("marker")).toString(), QStringLiteral("cross"));

        // explicit references (SetToReference), absolute and relative
        ci.SetToReference(QStringLiteral("MarkerFill/color"), QStringLiteral("../PlotLine/color"));
        ci.Set(QStringLiteral("PlotLine/color"), QStringLiteral("#123456"));
        QCOMPARE(ci.Get(QStringLiteral("MarkerFill/color")).toString(), QStringLiteral("#123456"));
    }

    // a batch is one change to listeners, and one undo step
    // (knowledge.md §3.1) edits of a group are one step; others that come
    // between are their own
    void stepGroups() {
        Document doc;
        CommandInterface ci(doc);
        const auto set = [&](const char* name) {
            ci.SetData(QLatin1String(name), QVariantList{1.0});
        };
        set("before");
        doc.setModified(false);
        const Document::StepGroup group(QStringLiteral("typed"));
        {
            const Document::StepGroup::Scope scope(doc, group);
            set("a");
            doc.applyBatch(QStringLiteral("inner"), [&] { set("b"); });
        }
        {
            const Document::StepGroup::Scope scope(doc, group);
            set("c");
        }
        QCOMPARE(doc.undoDescriptions().size(), 2);
        QCOMPARE(doc.undoDescription(), QStringLiteral("typed"));
        doc.undo();
        QCOMPARE(doc.datasets().size(), size_t(1));
        QVERIFY(!doc.isModified());
        doc.redo();
        QCOMPARE(doc.datasets().size(), size_t(4));
        set("other");
        {
            const Document::StepGroup::Scope scope(doc, group);
            set("d");
        }
        QCOMPARE(doc.undoDescriptions().size(), 4);
        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("other")) && !doc.dataset(QStringLiteral("d")));
    }

    void batchSignals() {
        Document doc;
        CommandInterface ci(doc);
        QSignalSpy about(&doc, &Document::aboutToChange);
        QSignalSpy changed(&doc, &Document::changed);
        QSignalSpy aborted(&doc, &Document::changeAborted);
        doc.beginBatch(QStringLiteral("two pages"));
        ci.Add(QStringLiteral("page"));
        ci.Add(QStringLiteral("page"));
        QCOMPARE(changed.count(), 0);
        doc.endBatch();
        QCOMPARE(about.count(), 1);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(doc.undoDescription(), QStringLiteral("two pages"));

        doc.beginBatch(QStringLiteral("nothing"));
        doc.endBatch();
        QCOMPARE(about.count(), 2);
        QCOMPARE(aborted.count(), 1);

        doc.beginBatch(QStringLiteral("aborted"));
        ci.Add(QStringLiteral("page"));
        doc.abortBatch();
        QCOMPARE(about.count(), 3);
        QCOMPARE(changed.count(), 2);
        QCOMPARE(ci.GetChildren(QStringLiteral("/")).size(), 2);
        QCOMPARE(doc.undoDescription(), QStringLiteral("two pages"));
    }

    // Feusz: an operation joined to the last step: one undo, one redo, the
    // step's description
    void joinedOperation() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        const QString descr = doc.undoDescription();
        const auto steps = doc.undoDescriptions().size();
        QSignalSpy changed(&doc, &Document::changed);
        doc.setModified(false);
        doc.applyOperationJoined(
            std::make_unique<OperationDataTag>(QStringLiteral("t"), QStringList{QStringLiteral("a")}));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(doc.undoDescriptions().size(), steps);
        QCOMPARE(doc.undoDescription(), descr);
        QCOMPARE(doc.datasets().at(QStringLiteral("a")).tags, QStringList{QStringLiteral("t")});
        // (one undo: the dataset and its tag gone; the page stays)
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("a")));
        QCOMPARE(ci.GetChildren(QStringLiteral("/")).size(), 1);
        doc.redo();
        QCOMPARE(doc.datasets().at(QStringLiteral("a")).tags, QStringList{QStringLiteral("t")});
        QVERIFY(!doc.canRedo());
        QVERIFY(doc.isModified());
        // (no step yet: a step of its own)
        Document fresh;
        CommandInterface(fresh).SetData(QStringLiteral("b"), QVariantList{1.0});
        fresh.clearHistory();
        fresh.applyOperationJoined(
            std::make_unique<OperationDataTag>(QStringLiteral("t"), QStringList{QStringLiteral("b")}));
        QCOMPARE(fresh.undoDescriptions().size(), 1);
    }

    void failedBatchKeepsRedo() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        doc.setModified(false);
        ci.Add(QStringLiteral("page"));
        doc.undo();
        const auto redo = doc.redoDescription();
        const auto fail = [&] {
            doc.applyBatch(QStringLiteral("cancelled"), [&] {
                ci.Add(QStringLiteral("page"));
                throw std::runtime_error("cancel");
            });
        };
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, fail());
        QVERIFY(!doc.isBatching());
        QVERIFY(!doc.isModified());
        QCOMPARE(doc.root()->children().size(), size_t(1));
        QVERIFY(doc.canRedo());
        QCOMPARE(doc.redoDescription(), redo);
        doc.redo();
        QVERIFY(doc.isModified());
        doc.undo();
        QVERIFY(!doc.isModified());
    }

    void savedHistoryPosition() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        doc.setModified(false);
        doc.beginBatch(QStringLiteral("pages"));
        ci.Add(QStringLiteral("page"));
        ci.Add(QStringLiteral("page"));
        doc.endBatch();
        QVERIFY(doc.isModified());
        const auto revision = doc.changeset();
        doc.undo();
        QVERIFY(!doc.isModified());
        QVERIFY(doc.changeset() > revision);
        doc.undo();
        QVERIFY(doc.isModified());
        doc.redo();
        QVERIFY(!doc.isModified());
        doc.beginBatch(QStringLiteral("cancelled"));
        ci.Add(QStringLiteral("page"));
        doc.abortBatch();
        QVERIFY(!doc.isModified());
        doc.undo();
        ci.Add(QStringLiteral("page")); // same depth, different branch
        QVERIFY(doc.isModified());
        doc.undo();
        doc.redo();
        QVERIFY(doc.isModified());
    }

    void undoRedo() {
        Document doc;
        CommandInterface ci(doc);
        QSignalSpy changed(&doc, &Document::changed);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"));
        ci.Set(QStringLiteral("graph1/leftMargin"), QStringLiteral("2cm"));
        QCOMPARE(changed.count(), 3);

        doc.undo();
        QVERIFY(ci.Get(QStringLiteral("graph1/leftMargin")).toString() != QStringLiteral("2cm"));
        doc.undo();
        QVERIFY(ci.GetChildren(QStringLiteral("/page1")).isEmpty());
        doc.undo();
        QVERIFY(ci.GetChildren(QStringLiteral("/")).isEmpty());
        QCOMPARE(ci.CurrentPath(), QStringLiteral("/")); // fell back to root
        QVERIFY(!doc.canUndo());

        doc.redo();
        doc.redo();
        doc.redo();
        QCOMPARE(ci.Get(QStringLiteral("/page1/graph1/leftMargin")).toString(), QStringLiteral("2cm"));
        QCOMPARE(ci.GetChildren(QStringLiteral("/page1/graph1")),
                 (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
        QVERIFY(!doc.canRedo());
    }

    void removeRenameMoveAreUndoable() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"));
        ci.Add(QStringLiteral("graph"));
        ci.Set(QStringLiteral("graph1/x/label"), QStringLiteral("time"));

        ci.Remove(QStringLiteral("graph1"));
        QCOMPARE(ci.GetChildren(), QStringList{QStringLiteral("graph2")});
        doc.undo();
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("graph1"), QStringLiteral("graph2")}));
        QCOMPARE(ci.Get(QStringLiteral("graph1/x/label")).toString(), QStringLiteral("time"));

        ci.Rename(QStringLiteral("graph1"), QStringLiteral("main"));
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("main"), QStringLiteral("graph2")}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Rename(QStringLiteral("main"), QStringLiteral("graph2")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.Rename(QStringLiteral("main"), QStringLiteral("a/b")));
        // (paths could not reach these)
        for (const char* name : {".", ".."}) {
            const QString n = QLatin1String(name);
            QVERIFY_THROWS_EXCEPTION(Error, ci.Rename(QStringLiteral("main"), n));
            QVERIFY_THROWS_EXCEPTION(
                Error, ci.Add(QStringLiteral("graph"), KwArgs{{QStringLiteral("name"), n}}));
        }
        doc.undo();
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("graph1"), QStringLiteral("graph2")}));
        doc.redo();
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("main"), QStringLiteral("graph2")}));

        ci.MoveWidget(QStringLiteral("graph2"), QStringLiteral("."), 0);
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("graph2"), QStringLiteral("main")}));
        doc.undo();
        QCOMPARE(ci.GetChildren(), (QStringList{QStringLiteral("main"), QStringLiteral("graph2")}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.MoveWidget(QStringLiteral("main"), QStringLiteral("main/x")));
    }

    void undoLimit() {
        Document doc;
        CommandInterface ci(doc);
        doc.setUndoLimit(3);
        for (int i = 0; i < 5; ++i)
            ci.Add(QStringLiteral("page"));
        int n = 0;
        while (doc.canUndo()) {
            doc.undo();
            ++n;
        }
        QCOMPARE(n, 3);
        QCOMPARE(ci.GetChildren(QStringLiteral("/")).size(), 2);
    }

    void uiTextConversion() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        Widget* x = doc.resolveWidget(ci.currentWidget(), QStringLiteral("x"));

        Setting* log = x->settings().setting(QStringLiteral("log"));
        QCOMPARE(log->toUIText(), QStringLiteral("False"));
        QCOMPARE(log->fromUIText(QStringLiteral(" yes ")), QVariant(true));
        QVERIFY_THROWS_EXCEPTION(Error, log->fromUIText(QStringLiteral("maybe")));

        Setting* mn = x->settings().setting(QStringLiteral("min"));
        QCOMPARE(mn->toUIText(), QStringLiteral("Auto"));
        QCOMPARE(mn->fromUIText(QStringLiteral("auto")), QVariant(QStringLiteral("Auto")));
        QCOMPARE(mn->fromUIText(QStringLiteral("1e-3")).toDouble(), 1e-3);
        QVERIFY_THROWS_EXCEPTION(Error, mn->fromUIText(QStringLiteral("abc")));
        // (Feusz, Veusz #40, #208) dates on date axes
        QCOMPARE(mn->fromUIText(QStringLiteral(" 2009-01-02 ")).toDouble(), 86400.0);
        Setting* ticks = x->settings().findSetting(QStringLiteral("MajorTicks/manualTicks"));
        QVERIFY(ticks);
        QCOMPARE(ticks->fromUIText(QStringLiteral("2009-01-02, 1.5")),
                 QVariant(QVariantList{86400.0, 1.5}));

        // Veusz DatasetExtended.fromUIText(): numbers make a list, even one
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("rect"), {{QStringLiteral("name"), QStringLiteral("r")}});
        Widget* r = doc.resolveWidget(nullptr, QStringLiteral("/page1/r"));
        Setting* xPos = r->settings().setting(QStringLiteral("xPos"));
        QCOMPARE(xPos->fromUIText(QStringLiteral(" 0.3 ")), QVariant(QVariantList{0.3}));
        QCOMPARE(xPos->fromUIText(QStringLiteral("0.1, 0.2 0.3")),
                 QVariant(QVariantList{0.1, 0.2, 0.3}));
        QCOMPARE(xPos->fromUIText(QStringLiteral("x+1")), QVariant(QStringLiteral("x+1")));
        QCOMPARE(xPos->fromUIText(QStringLiteral("0.1, x")), QVariant(QStringLiteral("0.1, x")));

        // Veusz FloatDict: a line "name = value" for each, sorted
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("fit"), {{QStringLiteral("name"), QStringLiteral("f")}});
        Setting* values = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/f"))
                              ->settings()
                              .setting(QStringLiteral("values"));
        QCOMPARE(values->toUIText(), QStringLiteral("a = 0\nb = 1"));
        const QVariant dict = values->fromUIText(QStringLiteral(" c = 2.5 \n\na=1e-3\n"));
        QCOMPARE(dict.toMap(),
                 (QVariantMap{{QStringLiteral("a"), 1e-3}, {QStringLiteral("c"), 2.5}}));
        values->setValue(dict);
        QCOMPARE(values->toUIText(), QStringLiteral("a = 0.001\nc = 2.5"));
        QVERIFY_THROWS_EXCEPTION(Error, values->fromUIText(QStringLiteral("a 1")));
        QVERIFY_THROWS_EXCEPTION(Error, values->fromUIText(QStringLiteral("a = x")));

        // uiFloatToString follows Veusz ui_floattostring
        QCOMPARE(uiFloatToString(0.5), QStringLiteral("0.5"));
        QCOMPARE(uiFloatToString(12345.0), QStringLiteral("12345"));
        QCOMPARE(uiFloatToString(1e-6), QStringLiteral("1e-6"));
        QCOMPARE(uiFloatToString(1.5e20), QStringLiteral("1.5e20"));
    }

    void pathResolution() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        QCOMPARE(ci.NodeType(QStringLiteral("x")), QStringLiteral("widget"));
        QCOMPARE(ci.NodeType(QStringLiteral("x/Label")), QStringLiteral("settinggroup"));
        QCOMPARE(ci.NodeType(QStringLiteral("x/Label/color")), QStringLiteral("setting"));
        QCOMPARE(ci.NodeType(QStringLiteral("../..")), QStringLiteral("widget"));
        QVERIFY_THROWS_EXCEPTION(Error, ci.NodeType(QStringLiteral("nope")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.To(QStringLiteral("x/Label")));
        QVERIFY(ci.NodeChildren(QStringLiteral("x"), QStringLiteral("settings")).contains(QStringLiteral("Label")));
        QCOMPARE(doc.findSetting(QStringLiteral("/page1/graph1/x/Label/color")),
                 doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/x/Label/color")));
        QCOMPARE(doc.findSetting(QStringLiteral("/page1/nothing")), nullptr);
    }

    // the history forgets its oldest steps beyond a memory limit (plan
    // §8.2), keeping the newest
    void undoMemoryLimit() {
        Document doc;
        CommandInterface ci(doc);
        const auto values = [](double v) { return QVariantList(100, v); };
        ci.SetData(QStringLiteral("a"), values(1));
        ci.SetData(QStringLiteral("a"), values(2));
        ci.SetData(QStringLiteral("a"), values(3));
        QCOMPARE(doc.undoDescriptions().size(), 3);
        // the two replaced datasets of 100 numbers
        QCOMPARE(doc.undoMemory(), qint64(1600));
        QVERIFY(!doc.historyTrimmed());
        doc.setUndoMemoryLimit(1000);
        QCOMPARE(doc.undoDescriptions().size(), 1);
        QVERIFY(doc.historyTrimmed());
        QCOMPARE(doc.undoMemory(), qint64(800));
        doc.undo();
        QCOMPARE(dynamic_cast<const Dataset1D&>(*doc.dataset(QStringLiteral("a"))).data()[0],
                 2.0);
        // the newest step is kept, whatever its size
        doc.setUndoMemoryLimit(10);
        ci.SetData(QStringLiteral("a"), values(4));
        QCOMPARE(doc.undoDescriptions().size(), 1);
        QVERIFY(!doc.canRedo());
        doc.setUndoMemoryLimit(0);
        ci.SetData(QStringLiteral("a"), values(5));
        QCOMPARE(doc.undoDescriptions().size(), 2);
    }

    // Veusz SettingType(), ResolveReference() and CloneWidget()
    void nodeCommands() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        QVERIFY(ci.NodeChildren(QStringLiteral("x"), QStringLiteral("settinggroup"))
                    .contains(QStringLiteral("Label")));
        QCOMPARE(ci.SettingType(QStringLiteral("x/Label/color")), QStringLiteral("color"));
        QCOMPARE(ci.SettingType(QStringLiteral("leftMargin")), QStringLiteral("distance"));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SettingType(QStringLiteral("x")));
        // linked to the stylesheet; then a value of its own; then a reference
        QCOMPARE(ci.ResolveReference(QStringLiteral("x/Label/color")).toString(),
                 QStringLiteral("/StyleSheet/axis/Label/color"));
        ci.Set(QStringLiteral("x/Label/color"), QStringLiteral("red"));
        QVERIFY(!ci.ResolveReference(QStringLiteral("x/Label/color")).isValid());
        ci.SetToReference(QStringLiteral("y/Label/color"),
                          QStringLiteral("/page1/graph1/x/Label/color"));
        QCOMPARE(ci.ResolveReference(QStringLiteral("y/Label/color")).toString(),
                 QStringLiteral("/page1/graph1/x/Label/color"));
        // clones: named as asked if free, one undoable step each
        ci.Set(QStringLiteral("leftMargin"), QStringLiteral("2cm"));
        QCOMPARE(ci.CloneWidget(QStringLiteral("."), QStringLiteral(".."), QStringLiteral("copy")),
                 QStringLiteral("/page1/copy"));
        QCOMPARE(ci.Get(QStringLiteral("/page1/copy/leftMargin")).toString(),
                 QStringLiteral("2cm"));
        const QString again =
            ci.CloneWidget(QStringLiteral("."), QStringLiteral(".."), QStringLiteral("copy"));
        QVERIFY(again != QStringLiteral("/page1/copy"));
        doc.undo();
        QCOMPARE(ci.GetChildren(QStringLiteral("/page1")),
                 (QStringList{QStringLiteral("graph1"), QStringLiteral("copy")}));
        // no colour maps without the drawing code
        CommandInterface::setColormapProvider({});
        QVERIFY_THROWS_EXCEPTION(Error, ci.GetColormap(QStringLiteral("grey")));
    }

    // Veusz generateWidgetsMime() (references from Veusz 4.2.1) and
    // OperationWidgetPaste: names kept unless taken, the nearest parent
    // that can hold each widget, one undo step; text that is not literal
    // calls is refused
    void widgetClipboard() {
        Document doc;
        CommandInterface ci(doc);
        const auto add = [&](const char* type, const char* name) {
            ci.Add(QLatin1String(type), KwArgs{{QStringLiteral("name"), QString::fromLatin1(name)},
                                               {QStringLiteral("autoadd"), false}});
        };
        add("page", "page1");
        ci.To(QStringLiteral("page1"));
        add("graph", "graph1");
        ci.To(QStringLiteral("graph1"));
        add("axis", "x");
        add("xy", "my xy");
        ci.Set(QStringLiteral("my xy/marker"), QStringLiteral("square"));
        ci.Set(QStringLiteral("my xy/xData"), QStringLiteral("a"));
        Widget* g = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"));
        Widget* xy = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/my xy"));
        const QString graphMime = widgetsMimeText({g});
        QCOMPARE(graphMime,
                 QStringLiteral("1\ngraph\n'graph1'\n'/page1/graph1'\n6\n"
                                "Add('axis', name='x', autoadd=False)\n"
                                "Add('xy', name='my xy', autoadd=False)\nTo('my xy')\n"
                                "Set('marker', 'square')\nSet('xData', 'a')\nTo('..')\n"));
        const QString twoMime = widgetsMimeText({xy, g});
        QCOMPARE(twoMime, QStringLiteral("2\nxy\n'my xy'\n'/page1/graph1/my xy'\n2\n"
                                         "graph\n'graph1'\n'/page1/graph1'\n6\n"
                                         "Set('marker', 'square')\nSet('xData', 'a')\n"
                                         "Add('axis', name='x', autoadd=False)\n"
                                         "Add('xy', name='my xy', autoadd=False)\nTo('my xy')\n"
                                         "Set('marker', 'square')\nSet('xData', 'a')\nTo('..')\n"));
        const auto parsed = mimeWidgets(twoMime);
        QVERIFY(parsed);
        QCOMPARE(parsed->size(), size_t(2));
        QCOMPARE((*parsed)[0].name, QStringLiteral("my xy"));
        QCOMPARE((*parsed)[1].path, QStringLiteral("/page1/graph1"));
        QVERIFY(!mimeWidgets(QStringLiteral("hello")));

        // pastable at the graph's axis (the graph and page hold them), not
        // at the root
        Widget* axis = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/x"));
        QVERIFY(isWidgetMimePastable(doc, axis, twoMime));
        QVERIFY(!isWidgetMimePastable(doc, doc.root(), graphMime));
        QCOMPARE(suitableParent(doc, QStringLiteral("xy"), axis), g);

        const QStringList pasted = pasteWidgets(doc, QStringLiteral("/page1/graph1/x"), twoMime);
        QCOMPARE(pasted, (QStringList{QStringLiteral("/page1/graph1/xy1"),
                                      QStringLiteral("/page1/graph2")}));
        QCOMPARE(doc.undoDescription(), QStringLiteral("paste widget"));
        Widget* pastedXy = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph2/my xy"));
        QCOMPARE(pastedXy->settings().findSetting(QStringLiteral("marker"))->value().toString(),
                 QStringLiteral("square"));
        doc.undo();
        QCOMPARE(doc.resolveWidget(nullptr, QStringLiteral("/page1"))->children().size(),
                 size_t(1));
        QCOMPARE(g->children().size(), size_t(2));
        doc.redo();
        QCOMPARE(g->children().size(), size_t(3));
        // (Veusz #338) the xy pasted at the axis is just after it, in the
        // graph; the graph after the graph holding the axis, in the page
        QCOMPARE(g->childIndex(g->child(QStringLiteral("xy1"))),
                 g->childIndex(g->child(QStringLiteral("x"))) + 1);
        const Widget* page = doc.resolveWidget(nullptr, QStringLiteral("/page1"));
        QCOMPARE(page->childIndex(page->child(QStringLiteral("graph2"))), 1);

        // only literal calls: nothing is run, nothing changes
        const QString undoBefore = doc.undoDescription();
        const QString evil =
            QStringLiteral("1\nxy\n'e'\n'/e'\n1\nSet('marker', __import__('os').getcwd())\n");
        QVERIFY_THROWS_EXCEPTION(Error, pasteWidgets(doc, QStringLiteral("/page1/graph1"), evil));
        // nor commands that no copied widget has
        const size_t before = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"))->children().size();
        for (const char* command :
             {"AddCustom('constant', 'pasted', '1')", "SetData('pasted', [1, 2])",
              "ImportFile('pasted.dat', 'x')", "AddImportPath('.')", "Remove('..')"}) {
            const QString text =
                QStringLiteral("1\nxy\n'pasted'\n'/page1/graph1/pasted'\n1\n%1\n")
                    .arg(QLatin1String(command));
            QVERIFY_THROWS_EXCEPTION(Error, pasteWidgets(doc, QStringLiteral("/page1/graph1"), text));
        }
        QCOMPARE(doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"))->children().size(), before);
        QVERIFY(!g->child(QStringLiteral("e")));
        QCOMPARE(doc.undoDescription(), undoBefore);
        // a widget that cannot go anywhere here
        QVERIFY_THROWS_EXCEPTION(Error, pasteWidgets(doc, QStringLiteral("/"), graphMime));
    }

    // Veusz Widget.moveChild(): up and down through the flattened tree,
    // into other parents (renamed on a clash), and back with undo
    void widgetMoveUpDown() {
        Document doc;
        CommandInterface ci(doc);
        const auto add = [&](const char* type, const char* name) {
            ci.Add(QLatin1String(type), KwArgs{{QStringLiteral("name"), QString::fromLatin1(name)},
                                               {QStringLiteral("autoadd"), false}});
        };
        add("page", "page1");
        ci.To(QStringLiteral("/page1"));
        add("graph", "graph1");
        add("graph", "graph2");
        ci.To(QStringLiteral("/page1/graph1"));
        add("axis", "x");
        add("xy", "xy1");
        ci.To(QStringLiteral("/page1/graph2"));
        add("xy", "xy1");
        Widget* page = doc.resolveWidget(nullptr, QStringLiteral("/page1"));
        Widget* xy = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/xy1"));

        // down: past the end of graph1, into graph2 (first), renamed
        auto op = moveUpDownOperation(doc, *xy, 1);
        QVERIFY(op);
        QCOMPARE(doc.applyOperation(std::move(op)).toString(), QStringLiteral("/page1/graph2/xy2"));
        Widget* g2 = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph2"));
        QCOMPARE(g2->children().front()->name(), QStringLiteral("xy2"));
        doc.undo();
        QCOMPARE(doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"))->childIndex(xy), 1);
        QCOMPARE(xy->name(), QStringLiteral("xy1"));

        // up within graph1: before the axis
        QCOMPARE(doc.applyOperation(moveUpDownOperation(doc, *xy, -1)).toString(),
                 QStringLiteral("/page1/graph1/xy1"));
        QCOMPARE(doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1"))->childIndex(xy), 0);
        // graphs move among pages' children; the first page cannot go up
        QVERIFY(!moveUpDownOperation(doc, *page, -1));
    }

    // Veusz generateDatasetsMime() and OperationDataPaste: datasets copied
    // as unlinked values and pasted under free names
    void copyPasteDatasets() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0, 2.5}, QVariantList{0.1, 0.2});
        ci.SetDataText(QStringLiteral("t"), QStringList{QStringLiteral("x"), QStringLiteral("y")});
        ci.SetDataRange(QStringLiteral("r"), 3, QVariantList{0.0, 1.0}, {}, {}, {}, true);
        const QStringList names{QStringLiteral("a"), QStringLiteral("r"), QStringLiteral("t")};
        QCOMPARE(datasetsPlainText(doc, names),
                 QStringLiteral("1\t0.1\n2.5\t0.2\n\n0\n0.5\n1\n\nx\ny\n"));
        // (Feusz, Veusz #622) as CSV, read back by the CSV import
        ci.SetData(QStringLiteral("e"), QVariantList{1.0 / 3, 2.0}, QVariantList{0.5, 0.25});
        ci.SetDataText(QStringLiteral("q"), QStringList{QStringLiteral("a, \"b\""), QString()});
        QCOMPARE(datasetsCsv(doc, {QStringLiteral("e"), QStringLiteral("t"), QStringLiteral("r")}),
                 QStringLiteral("e,+-,t(text),r\n0.3333333333333333,0.5,x,0.0\n2.0,0.25,y,0.5\n,,,1.0\n"));
        {
            QTemporaryDir dir;
            const QString csvFile = dir.filePath(QStringLiteral("out.csv"));
            QFile f(csvFile);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(datasetsCsv(doc, {QStringLiteral("e"), QStringLiteral("q")}).toUtf8());
            f.close();
            Document back;
            CommandInterface bci(back);
            bci.ImportFileCSV(csvFile, {});
            QCOMPARE(back.evaluated(QStringLiteral("e"))->size(), 2);
            const auto* e = dynamic_cast<const Dataset1D*>(back.evaluated(QStringLiteral("e")).get());
            QVERIFY(e && e->serr());
            QCOMPARE(e->data()[0], 1.0 / 3);
            QCOMPARE((*e->serr())[1], 0.25);
            const auto* q = dynamic_cast<const DatasetText*>(back.evaluated(QStringLiteral("q")).get());
            QVERIFY(q);
            QCOMPARE(q->data().front(), QStringLiteral("a, \"b\""));
        }
        const QString mime = datasetsMimeText(doc, names);
        // (the range as its values)
        QVERIFY(!mime.contains(QLatin1String("SetDataRange")));

        QCOMPARE(
            pasteDatasets(doc, mime),
            QStringList({QStringLiteral("a_2"), QStringLiteral("r_2"), QStringLiteral("t_2")}));
        QCOMPARE(doc.undoDescription(), QStringLiteral("paste data"));
        QCOMPARE(doc.evaluated(QStringLiteral("r_2"))->size(), 3);
        QCOMPARE(doc.evaluated(QStringLiteral("a_2"))->veuszClass(), QStringLiteral("Dataset"));
        doc.undo();
        QVERIFY(!doc.datasets().count(QStringLiteral("a_2")));

        // into another document: the names as copied
        Document other;
        QCOMPARE(pasteDatasets(other, mime), names);

        // never Python
        const QString evil =
            QStringLiteral("SetData('z', [1])\n__import__('os').system('echo hi')\n");
        QVERIFY_THROWS_EXCEPTION(Error, pasteDatasets(other, evil));
        // nor commands that no copied dataset has
        for (const char* command : {"SetData('q', [1.0])\nAdd('page')\n",
                                    "ImportFile('pasted.dat', 'q')\n", "AddImportPath('.')\n"})
            QVERIFY_THROWS_EXCEPTION(Error, pasteDatasets(other, QLatin1String(command)));
        QVERIFY(!other.datasets().count(QStringLiteral("z")));
    }

    // Veusz WidgetTreeView drag and drop: widgets moved into a parent that
    // holds them directly, at a row, as one step
    // (Feusz, colour design §2) bindings: the n-th target takes the n-th
    // value, after every change and in its undo step; too few values keep
    // or cycle; bindings of bindings; targets following renames and moves
    void bindings() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        for (int i = 0; i < 3; ++i)
            ci.Add(QStringLiteral("xy"));
        ci.SetDataText(QStringLiteral("names"), QVariantList{QStringLiteral("red"), QStringLiteral("blue")});
        auto text = [&](const QString& p) {
            return doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/") + p)->toUIText();
        };
        const Setting* c1 = doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/PlotLine/color"));
        const Setting* c3 = doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy3/PlotLine/color"));
        const QString before = text(QStringLiteral("xy3/PlotLine/color"));

        // where a binding of them goes, and its paths from there
        Widget* place = binding::placeFor(doc, {c1, c3});
        QVERIFY(place);
        QCOMPARE(place->path(), QStringLiteral("/page1/graph1"));
        QCOMPARE(binding::pathFrom(*place, *c1), QStringLiteral("../xy1/PlotLine/color"));
        QCOMPARE(binding::pathFrom(*doc.root()->child(QStringLiteral("page1")), *c1),
                 QStringLiteral("../graph1/xy1/PlotLine/color"));

        ci.Add(QStringLiteral("binding"));
        ci.Set(QStringLiteral("binding1/values"), QStringLiteral("names"));
        ci.Set(QStringLiteral("binding1/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../xy1/PlotLine/color"),
                                            QStringLiteral("../xy2/PlotLine/color"),
                                            QStringLiteral("../xy3/PlotLine/color")}}));
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/color")), QStringLiteral("red"));
        QCOMPARE(text(QStringLiteral("xy2/PlotLine/color")), QStringLiteral("blue"));
        QCOMPARE(text(QStringLiteral("xy3/PlotLine/color")), before); // (kept)
        const Widget* b = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding1"));
        QCOMPARE(binding::bindingOf(doc, *c1), b);
        QVERIFY(!binding::bindingOf(doc, *doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/markerSize"))));
        QVERIFY(binding::problems(doc, *b).join(u'\n').contains(QStringLiteral("2 values for 3 targets")));
        // one undo step: the targets with the setting
        doc.undo();
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/color")), before);
        doc.redo();
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/color")), QStringLiteral("red"));

        // cycling; the values changing
        ci.Set(QStringLiteral("binding1/onShort"), QStringLiteral("cycle"));
        QCOMPARE(text(QStringLiteral("xy3/PlotLine/color")), QStringLiteral("red"));
        QVERIFY(binding::problems(doc, *b).isEmpty());
        ci.SetDataText(QStringLiteral("names"), QVariantList{QStringLiteral("green")});
        QCOMPARE(text(QStringLiteral("xy2/PlotLine/color")), QStringLiteral("green"));

        // numbers, distances and booleans from a list
        ci.Add(QStringLiteral("binding"));
        ci.Set(QStringLiteral("binding2/values"), QStringLiteral("2pt, 1"));
        ci.Set(QStringLiteral("binding2/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../xy1/PlotLine/width"),
                                            QStringLiteral("../xy2/MarkerFill/hide")}}));
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/width")), QStringLiteral("2pt"));
        QCOMPARE(text(QStringLiteral("xy2/MarkerFill/hide")), QStringLiteral("True"));
        // a value that does not fit: that target keeps its own
        ci.Set(QStringLiteral("binding2/values"), QStringLiteral("wide, 0"));
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/width")), QStringLiteral("2pt"));
        QCOMPARE(text(QStringLiteral("xy2/MarkerFill/hide")), QStringLiteral("False"));
        QVERIFY(binding::problems(doc, *doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding2")))
                    .join(u'\n')
                    .contains(QStringLiteral("cannot take")));
        // a binding of a binding: binding3 chooses binding1's dataset (a
        // dataset's name quoted: the text)
        ci.SetDataText(QStringLiteral("other"), QVariantList{QStringLiteral("cyan")});
        ci.Add(QStringLiteral("binding"));
        ci.Set(QStringLiteral("binding3/values"), QStringLiteral("'other'"));
        ci.Set(QStringLiteral("binding3/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../binding1/values")}}));
        QCOMPARE(text(QStringLiteral("binding1/values")), QStringLiteral("other"));
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/color")), QStringLiteral("cyan"));
        // a setting bound twice: the first binding wins
        ci.Set(QStringLiteral("binding2/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../xy1/PlotLine/color")}}));
        QCOMPARE(text(QStringLiteral("xy1/PlotLine/color")), QStringLiteral("cyan"));
        QVERIFY(binding::problems(doc, *doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding2")))
                    .join(u'\n')
                    .contains(QStringLiteral("set by another binding")));

        // saved: for Veusz, the values only (the binding as comments)
        const QString veusz = documentSaveText(doc, {}, LinkedData::Linked, Dialect::Veusz);
        QVERIFY(veusz.contains(QStringLiteral("#feusz: Add('binding'")));
        QVERIFY(veusz.contains(QStringLiteral("Set('PlotLine/color', 'cyan')")));
        Document back;
        QVERIFY(loadCommandScript(back, documentSaveText(doc)).ok);
        QCOMPARE(binding::bindings(back).size(), size_t(3));

        // renamed and moved targets are followed (the user interface's
        // operations)
        doc.applyOperation(std::make_unique<OperationFollowLinks>(
            std::make_unique<OperationWidgetRename>(QStringLiteral("/page1/graph1/xy1"),
                                                    QStringLiteral("main"))));
        QCOMPARE(binding::targetPaths(*b)[0], QStringLiteral("../main/PlotLine/color"));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"));
        doc.applyOperation(std::make_unique<OperationFollowLinks>(std::make_unique<OperationWidgetMove>(
            QStringLiteral("/page1/graph1/xy3"), QStringLiteral("/page1/graph2"), 0)));
        QCOMPARE(binding::targetPaths(*b)[2], QStringLiteral("../../graph2/xy3/PlotLine/color"));
        QCOMPARE(binding::targets(doc, *b)[2], c3);
        doc.undo();
        QCOMPARE(binding::targetPaths(*b)[2], QStringLiteral("../xy3/PlotLine/color"));

        // removed: the targets keep their values
        // (binding2, which also names it, first: it would take over)
        ci.Remove(QStringLiteral("/page1/graph1/binding2"));
        ci.Remove(QStringLiteral("/page1/graph1/binding1"));
        QCOMPARE(text(QStringLiteral("main/PlotLine/color")), QStringLiteral("cyan"));

        // numbers to colours: through the series' place on its palette
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Set(QStringLiteral("binding3/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../main/Color/value")}}));
        ci.Set(QStringLiteral("binding3/values"), QStringLiteral("0.25"));
        QCOMPARE(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/main/Color/value"))
                     ->value()
                     .toDouble(),
                 0.25);

        // bindings setting one another's values: neither sets anything
        ci.Add(QStringLiteral("binding"), {{QStringLiteral("name"), QStringLiteral("loopA")}});
        ci.Add(QStringLiteral("binding"), {{QStringLiteral("name"), QStringLiteral("loopB")}});
        ci.Set(QStringLiteral("loopA/values"), QStringLiteral("a"));
        ci.Set(QStringLiteral("loopB/values"), QStringLiteral("b"));
        ci.Set(QStringLiteral("loopA/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../loopB/values")}}));
        QCOMPARE(text(QStringLiteral("loopB/values")), QStringLiteral("a"));
        ci.Set(QStringLiteral("loopB/targets"),
               QVariant::fromValue(PyTuple{{QStringLiteral("../loopA/values")}}));
        const Widget* loopA = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/loopA"));
        QCOMPARE(binding::inLoops(doc).size(), size_t(2));
        QVERIFY(binding::problems(doc, *loopA).join(u'\n').contains(QStringLiteral("it sets nothing")));
        QCOMPARE(text(QStringLiteral("loopA/values")), QStringLiteral("a"));
        QCOMPARE(text(QStringLiteral("loopB/values")), QStringLiteral("a"));
        // (a binding of a loop's setting from outside is no loop)
        QVERIFY(!binding::inLoops(doc).count(
            doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding3"))));

        // how Values reads, as X data: a dataset, a list, one number or
        // text, quoted texts as they are
        const Widget* b3 = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding3"));
        const auto reads = [&](const QString& v) {
            ci.Set(QStringLiteral("binding3/values"), v);
            return binding::readValues(doc, *b3);
        };
        binding::ValuesReading r = reads(QStringLiteral("names"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::Dataset));
        QCOMPARE(r.values, QStringList{QStringLiteral("green")});
        r = reads(QStringLiteral("red, 'names', \"a, b\", (1, 2)"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::List));
        QCOMPARE(r.values, (QStringList{QStringLiteral("red"), QStringLiteral("names"),
                                        QStringLiteral("a, b"), QStringLiteral("(1, 2)")}));
        QCOMPARE(int(reads(QStringLiteral("1.5")).kind), int(binding::ValuesKind::Number));
        r = reads(QStringLiteral("red"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::Text));
        QCOMPARE(r.values, QStringList{QStringLiteral("red")});
        QCOMPARE(reads(QStringLiteral("'names'")).values, QStringList{QStringLiteral("names")});
        QVERIFY(!reads(QString()).problem.isEmpty());
        QVERIFY(!binding::describe(reads(QStringLiteral("a, b"))).isEmpty());

        // older bindings' "Values from", Dataset and Values: as Values
        ci.Add(QStringLiteral("binding"), {{QStringLiteral("name"), QStringLiteral("old1")}});
        ci.Set(QStringLiteral("old1/dataset"), QStringLiteral("names"));
        QCOMPARE(text(QStringLiteral("old1/values")), QStringLiteral("names"));
        QVERIFY(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/old1/dataset"))->isDefault());
        ci.Add(QStringLiteral("binding"), {{QStringLiteral("name"), QStringLiteral("old2")}});
        ci.Set(QStringLiteral("old2/mode"), QStringLiteral("list"));
        ci.Set(QStringLiteral("old2/list"),
               QVariant::fromValue(PyTuple{{QStringLiteral("names"), QStringLiteral("it's")}}));
        QCOMPARE(text(QStringLiteral("old2/values")), QStringLiteral("'names', \"it's\""));
        QVERIFY(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/old2/mode"))->isDefault());
        QCOMPARE(binding::readValues(doc, *doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/old2"))).values,
                 (QStringList{QStringLiteral("names"), QStringLiteral("it's")}));
    }

    // (Feusz) links following widgets renamed and moved in the user
    // interface (OperationFollowLinks); Veusz' Rename leaves them
    void linksFollowWidgets() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("/page1/graph1/xy1/PlotLine/width"), QStringLiteral("3pt"));
        ci.SetToReference(QStringLiteral("/page1/graph1/xy2/PlotLine/width"),
                          QStringLiteral("../../../xy1/PlotLine/width"));
        ci.SetToReference(QStringLiteral("/page1/graph2/leftMargin"),
                          QStringLiteral("/page1/graph1/leftMargin"));
        auto ref = [&](const char* p) {
            return *doc.resolveSetting(nullptr, QLatin1String(p))->state().reference;
        };
        auto width = [&](const char* p) {
            return doc.resolveSetting(nullptr, QLatin1String(p))->toUIText();
        };
        QCOMPARE(width("/page1/graph1/xy2/PlotLine/width"), QStringLiteral("3pt"));

        // renamed: the relative link and the absolute one follow
        doc.applyOperation(std::make_unique<OperationFollowLinks>(
            std::make_unique<OperationWidgetRename>(QStringLiteral("/page1/graph1/xy1"),
                                                    QStringLiteral("main"))));
        QCOMPARE(ref("/page1/graph1/xy2/PlotLine/width"),
                 QStringLiteral("../../../main/PlotLine/width"));
        QCOMPARE(width("/page1/graph1/xy2/PlotLine/width"), QStringLiteral("3pt"));
        doc.applyOperation(std::make_unique<OperationFollowLinks>(
            std::make_unique<OperationWidgetRename>(QStringLiteral("/page1/graph1"),
                                                    QStringLiteral("top"))));
        QCOMPARE(ref("/page1/graph2/leftMargin"), QStringLiteral("/page1/top/leftMargin"));
        // (the relative one, inside the graph renamed, needs nothing)
        QCOMPARE(ref("/page1/top/xy2/PlotLine/width"),
                 QStringLiteral("../../../main/PlotLine/width"));
        // moved to the other graph: the link from it still reaches main
        doc.applyOperation(std::make_unique<OperationFollowLinks>(
            std::make_unique<OperationWidgetMove>(QStringLiteral("/page1/top/xy2"),
                                                  QStringLiteral("/page1/graph2"), -1)));
        QCOMPARE(ref("/page1/graph2/xy2/PlotLine/width"),
                 QStringLiteral("../../../../top/main/PlotLine/width"));
        QCOMPARE(width("/page1/graph2/xy2/PlotLine/width"), QStringLiteral("3pt"));
        // undone: as they were
        doc.undo();
        doc.undo();
        doc.undo();
        QCOMPARE(ref("/page1/graph1/xy2/PlotLine/width"),
                 QStringLiteral("../../../xy1/PlotLine/width"));
        QCOMPARE(ref("/page1/graph2/leftMargin"), QStringLiteral("/page1/graph1/leftMargin"));
        // Veusz' Rename: as before
        ci.Rename(QStringLiteral("/page1/graph1/xy1"), QStringLiteral("other"));
        QCOMPARE(ref("/page1/graph1/xy2/PlotLine/width"),
                 QStringLiteral("../../../xy1/PlotLine/width"));
    }

    void dropMoveWidgets() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("function"));
        ci.To(QStringLiteral("/page1/graph2"));
        ci.Add(QStringLiteral("xy"));
        auto children = [&](const QString& path) {
            QStringList out;
            for (const auto& c : doc.resolveWidget(nullptr, path)->children())
                out << c->name();
            return out;
        };
        QCOMPARE(children(QStringLiteral("/page1/graph1")),
                 QStringList({QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("xy1"),
                              QStringLiteral("function1")}));
        // within the parent: to the top, and down past itself
        doc.applyOperation(dropMoveOperation(doc, {QStringLiteral("/page1/graph1/function1")},
                                             QStringLiteral("/page1/graph1"), 0));
        QCOMPARE(doc.undoDescription(), QStringLiteral("move"));
        QCOMPARE(children(QStringLiteral("/page1/graph1")).front(), QStringLiteral("function1"));
        doc.applyOperation(dropMoveOperation(doc, {QStringLiteral("/page1/graph1/function1")},
                                             QStringLiteral("/page1/graph1"), 3));
        QCOMPARE(children(QStringLiteral("/page1/graph1")),
                 QStringList({QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("function1"),
                              QStringLiteral("xy1")}));
        // two into the other graph, at the end: xy1 is taken there
        doc.applyOperation(dropMoveOperation(
            doc, {QStringLiteral("/page1/graph1/xy1"), QStringLiteral("/page1/graph1/function1")},
            QStringLiteral("/page1/graph2"), -1));
        QCOMPARE(children(QStringLiteral("/page1/graph2")),
                 QStringList({QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("xy1"),
                              QStringLiteral("xy2"), QStringLiteral("function1")}));
        doc.undo();
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 4);
        QCOMPARE(children(QStringLiteral("/page1/graph2")).size(), 3);
        // a widget with one inside it: they move together
        doc.applyOperation(dropMoveOperation(
            doc, {QStringLiteral("/page1/graph1"), QStringLiteral("/page1/graph1/xy1")},
            QStringLiteral("/page1"), 2));
        QCOMPARE(children(QStringLiteral("/page1")),
                 QStringList({QStringLiteral("graph2"), QStringLiteral("graph1")}));
        QCOMPARE(children(QStringLiteral("/page1/graph1")).size(), 4);
        // not where they cannot be held directly, nor into themselves
        QVERIFY(!dropMoveOperation(doc, {QStringLiteral("/page1/graph1/xy1")},
                                   QStringLiteral("/page1"), -1));
        QVERIFY(!dropMoveOperation(doc, {QStringLiteral("/page1/graph1")},
                                   QStringLiteral("/page1/graph1"), -1));
        QVERIFY(!dropMoveOperation(doc, {QStringLiteral("/page1")}, QStringLiteral("/page1/graph2"),
                                   -1));

        // drop targets for copied widgets
        const QString xyMime = widgetsMimeText({doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/xy1"))});
        QVERIFY(isWidgetMimeDropable(doc, doc.resolveWidget(nullptr, QStringLiteral("/page1/graph2")), xyMime));
        QVERIFY(!isWidgetMimeDropable(doc, doc.resolveWidget(nullptr, QStringLiteral("/page1")), xyMime));
        QVERIFY(!isWidgetMimeDropable(doc, doc.root(), QStringLiteral("nonsense")));
    }

    // a widget moved under a new name another of its old siblings has
    void moveUnderNewName() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.Add(QStringLiteral("graph"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("xy"));
        const QString before = savedText(doc);
        QCOMPARE(doc.applyOperation(std::make_unique<OperationWidgetMove>(
                                        QStringLiteral("/page1/graph1/xy1"),
                                        QStringLiteral("/page1/graph2"), -1, QStringLiteral("xy2")))
                     .toString(),
                 QStringLiteral("/page1/graph2/xy2"));
        QVERIFY(doc.findWidget(QStringLiteral("/page1/graph1/xy2")));
        QVERIFY(!doc.findWidget(QStringLiteral("/page1/graph1/xy1")));
        doc.undo();
        QCOMPARE(savedText(doc), before);
        // (a name that is not valid: nothing changed)
        QVERIFY_THROWS_EXCEPTION(Error, doc.applyOperation(std::make_unique<OperationWidgetMove>(
                                            QStringLiteral("/page1/graph1/xy1"),
                                            QStringLiteral("/page1/graph2"), -1,
                                            QStringLiteral("a/b"))));
        QCOMPARE(savedText(doc), before);
    }

    // links from deep in the document to a setting near its root
    void linkToRootSetting() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("grid")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
        const Setting* from =
            doc.resolveSetting(nullptr, QStringLiteral("/page1/grid1/graph1/xy1/PlotLine/width"));
        const Setting* to = doc.resolveSetting(nullptr, QStringLiteral("/width"));
        const QString ref = OperationFollowLinks::referenceBetween(*from, *to, false);
        QVERIFY(!ref.isEmpty());
        QCOMPARE(from->followReference(ref), to);
    }

    // The history cannot be changed while a step is being made
    void historyInBatch() {
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.Add(QStringLiteral("page"));
        doc.undo();
        doc.beginBatch(QStringLiteral("batch"));
        ci.Add(QStringLiteral("page"));
        QVERIFY_THROWS_EXCEPTION(Error, doc.undo());
        QVERIFY_THROWS_EXCEPTION(Error, doc.redo());
        QVERIFY_THROWS_EXCEPTION(Error, doc.clearHistory());
        doc.abortBatch();
        QCOMPARE(doc.root()->children().size(), size_t(1));
        QVERIFY(doc.canUndo() && doc.canRedo());
    }

    // The compatibility level a file of commands sets is undone with them
    void compatLevelInBatch() {
        Document doc;
        doc.setCompatLevel(1);
        runCommandsOnDocument(doc, QStringLiteral("SetCompatLevel(0)\nAdd('page')\n"),
                              QStringLiteral("commands"));
        QCOMPARE(doc.compatLevel(), 0);
        doc.undo();
        QCOMPARE(doc.compatLevel(), 1);
        doc.redo();
        QCOMPARE(doc.compatLevel(), 0);
        doc.undo();
        QVERIFY_THROWS_EXCEPTION(
            Error, runCommandsOnDocument(doc, QStringLiteral("SetCompatLevel(0)\nTo('none')\n"),
                                         QStringLiteral("commands")));
        QCOMPARE(doc.compatLevel(), 1);
    }

    // A setting of older files, set and converted, is one undo step
    void oldSettingOneStep() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("xy"));
        ci.Add(QStringLiteral("binding"));
        for (const auto& [path, value] :
             {std::pair{"xy1/Color/palette", QVariant(QStringLiteral("viridis"))},
              std::pair{"binding1/dataset", QVariant(QStringLiteral("names"))}}) {
            const QString before = savedText(doc);
            const qsizetype steps = doc.undoDescriptions().size();
            ci.Set(QLatin1String(path), value);
            QVERIFY(savedText(doc) != before);
            QCOMPARE(doc.undoDescriptions().size(), steps + 1);
            doc.undo();
            QCOMPARE(savedText(doc), before);
        }
    }

    // Numbers of settings that are a choice or a number, and whole
    // numbers or Auto, as typed
    void choiceNumbersFromText() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("vectorfield"));
        const Setting* rotate =
            doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/vectorfield1/rotate"));
        QCOMPARE(rotate->spec().cls, QStringLiteral("FloatChoice"));
        QCOMPARE(rotate->fromUIText(QStringLiteral("90")).toDouble(), 90.0);
        QCOMPARE(rotate->fromUIText(QStringLiteral("12.5")).toDouble(), 12.5);
        QVERIFY_THROWS_EXCEPTION(Error, rotate->fromUIText(QStringLiteral("no")));
        // (no setting of a widget is of this class now)
        SettingSpec spec;
        spec.name = QStringLiteral("n");
        spec.cls = QStringLiteral("IntOrAuto");
        spec.defaultValue = QStringLiteral("Auto");
        spec.minval = 1;
        spec.maxval = 10;
        const Setting n(&spec, nullptr, nullptr);
        QCOMPARE(n.fromUIText(QStringLiteral(" auto")), QVariant(QStringLiteral("Auto")));
        QCOMPARE(n.fromUIText(QStringLiteral("7")).toLongLong(), 7);
        QVERIFY_THROWS_EXCEPTION(Error, n.fromUIText(QStringLiteral("7.5")));
        QVERIFY_THROWS_EXCEPTION(Error, n.fromUIText(QStringLiteral("11")));
        QVERIFY_THROWS_EXCEPTION(Error, n.normalize(0));
    }

    // a file loaded into a document that is not empty replaces all of it. (Its
    // names, one after the other: read after they are freed, before 2026-12-26.
    // Seen by the sanitizers only.)
    void loadedOverAnother() {
        Document doc;
        CommandInterface ci(doc);
        for (const char* name : {"a dataset with a long name", "another dataset"})
            ci.SetData(QString::fromLatin1(name), QVariantList{1, 2, 3});
        ci.SetVariable(QStringLiteral("a_variable_with_a_long_name"), 10);
        ci.SetVariable(QStringLiteral("another_variable"), 1.5);
        QCOMPARE(doc.parts().size(), size_t(2));
        QVERIFY(loadCommandScript(doc, QStringLiteral("SetData('x', [1.0])\n")).ok);
        QCOMPARE(doc.datasets().size(), size_t(1));
        QVERIFY(doc.dataset(QStringLiteral("x")));
        QVERIFY(doc.parts().empty());
    }

    // bindings: switches, quoted texts with quotes in them, and those
    // that set nothing
    void bindingDetails() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.Add(QStringLiteral("boxplot"));
        ci.Add(QStringLiteral("binding"));
        ci.Add(QStringLiteral("binding"));
        const auto targets = [](const char* path) {
            return QVariant::fromValue(PyTuple{{QString::fromLatin1(path)}});
        };
        ci.Set(QStringLiteral("boxplot1/calculate"), false);
        ci.Set(QStringLiteral("binding1/targets"), targets("../boxplot1/calculate"));
        ci.Set(QStringLiteral("binding1/values"), QStringLiteral("2"));
        QCOMPARE(ci.Get(QStringLiteral("boxplot1/calculate")), QVariant(true));

        const Widget* b = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding1"));
        const auto read = [&](const char* text) {
            ci.Set(QStringLiteral("binding1/values"), QString::fromUtf8(text));
            return binding::values(doc, *b);
        };
        QCOMPARE(read(R"('it\'s', "a, b", 'c')"),
                 (QStringList{QStringLiteral("it's"), QStringLiteral("a, b"), QStringLiteral("c")}));
        QCOMPARE(read(R"('it\'s, or "not"')"), QStringList{QStringLiteral("it's, or \"not\"")});
        QCOMPARE(read(R"('\alpha', 'b\\')"),
                 (QStringList{QStringLiteral("\\alpha"), QStringLiteral("b\\")}));

        // two that set each other's values: no binding of any setting
        ci.Set(QStringLiteral("binding1/targets"), targets("../binding2/values"));
        const Setting* v2 = doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/binding2/values"));
        QCOMPARE(binding::bindingOf(doc, *v2), b);
        ci.Set(QStringLiteral("binding2/targets"), targets("../binding1/values"));
        QVERIFY(!binding::bindingOf(doc, *v2));
        // (nor of its own)
        ci.Set(QStringLiteral("binding2/targets"), targets("values"));
        ci.Set(QStringLiteral("binding1/targets"), targets("../boxplot1/calculate"));
        QVERIFY(!binding::bindingOf(doc, *v2));
    }
};

QTEST_GUILESS_MAIN(TestDocument)
#include "test_document.moc"
