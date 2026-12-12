// SPDX-License-Identifier: GPL-3.0-or-later
// Parsing and running command scripts (.vsz / .fsz).
#include "core/commandinterface.h"
#include "core/document.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"

#include <QFile>
#include <QTest>

#include <cmath>

using namespace feusz;

class TestVszIO : public QObject {
    Q_OBJECT

private slots:
    // sets, as Veusz rrepr() writes them: set([...]), without duplicates
    void parsesSets() {
        const auto st = parseCommandScript(
            QStringLiteral("f(set(['b', 'a', 'b']), set(), set((1, 2.0, 1)))\nf(set(1))\n"));
        QCOMPARE(st.size(), size_t(2));
        QVERIFY2(st[0].isLiteralCall, qPrintable(st[0].problem));
        QCOMPARE(pyRepr(st[0].args[0].value), QStringLiteral("set(['a', 'b'])"));
        QCOMPARE(pyRepr(st[0].args[1].value), QStringLiteral("set([])"));
        QCOMPARE(pyRepr(st[0].args[2].value), QStringLiteral("set([1, 2.0])"));
        QVERIFY(pyEqual(st[0].args[0].value,
                        QVariant::fromValue(PySet{{QStringLiteral("a"), QStringLiteral("b")}})));
        QVERIFY(!st[1].isLiteralCall); // not a sequence
    }

    void parsesLiterals() {
        const auto st = parseCommandScript(QStringLiteral(
            "# comment\n"
            "Set('a', (1, -2.5, 'x'))  # trailing\n"
            "Set(u'b', [True, None, {'k': 1e3}])\n"
            "Set('c', \"it's\" 'joined'\n"
            "    )\n"
            "Set('d', '''multi\nline''');Set('e', r'\\alpha', )\n"
            "Set('f', (1,)); Set('g', ()); Set('h', '\\u00e9\\x41\\n')\n"
            "Set('i', 0x10); Set('j', nan)\n"));
        QCOMPARE(st.size(), size_t(10));
        for (const auto& s : st)
            QVERIFY2(s.isLiteralCall, qPrintable(s.problem));
        QCOMPARE(pyRepr(st[0].args[1].value), QStringLiteral("(1, -2.5, 'x')"));
        QCOMPARE(pyRepr(st[1].args[1].value), QStringLiteral("[True, None, {'k': 1000.0}]"));
        QCOMPARE(st[2].args[1].value.toString(), QStringLiteral("it'sjoined"));
        QCOMPARE(st[2].line, 4);
        QCOMPARE(st[3].args[1].value.toString(), QStringLiteral("multi\nline"));
        QCOMPARE(st[4].args[1].value.toString(), QStringLiteral("\\alpha"));
        QCOMPARE(pyRepr(st[5].args[1].value), QStringLiteral("(1,)"));
        QCOMPARE(pyRepr(st[6].args[1].value), QStringLiteral("()"));
        QCOMPARE(st[7].args[1].value.toString(), QStringLiteral("éA\n"));
        QCOMPARE(st[8].args[1].value, QVariant(qlonglong(16)));
        QVERIFY(std::isnan(st[9].args[1].value.toDouble()));
        // exact source is kept for preservation
        QCOMPARE(st[3].source, QStringLiteral("Set('d', '''multi\nline''')"));
    }

    void rejectsPrograms() {
        const QStringList programs = {
            QStringLiteral("x = 1\n"),
            QStringLiteral("Set('a', x)\n"),
            QStringLiteral("Set('a', 1 + 2)\n"),
            QStringLiteral("import os\n"),
            QStringLiteral("for i in range(3):\n    Add('page')\n"),
            QStringLiteral("__import__('os').system('echo hi')\n"),
            QStringLiteral("Set('a', ''.join(['x']))\n"),
            QStringLiteral("Set('a', f'{1}')\n"),
            QStringLiteral("print('hello')\n"),
        };
        for (const QString& p : programs) {
            Document doc;
            const LoadResult r = loadCommandScript(doc, p);
            QVERIFY2(!r.ok, qPrintable(p));
            QVERIFY2(r.needsTrustedPython, qPrintable(p));
            QVERIFY(doc.root()->children().empty());
        }
        Document doc;
        LoadResult r = loadCommandScript(doc, QStringLiteral("Set('a', 'unterminated)\n"));
        QVERIFY(!r.ok);
        QVERIFY(!r.needsTrustedPython);
        QCOMPARE(r.errorLine, 1);
        r = loadCommandScript(doc, QStringLiteral("Add('page'\n"));
        QVERIFY(!r.ok);
        // a failing command leaves an empty document
        r = loadCommandScript(doc, QStringLiteral("Add('page')\nAdd('xy')\n"));
        QVERIFY(!r.ok);
        QCOMPARE(r.errorLine, 2);
        QVERIFY(doc.root()->children().empty());
    }

    void loadsAndSaves() {
        Document doc;
        const LoadResult r = loadCommandScript(doc, QStringLiteral(
            "SetCompatLevel(1)\n"
            "ImportString('x(numeric)','''\n1\n2\n''')\n"
            "DatasetPlugin('Add', {'ds_in': u'x', 'ds_out': u'y', 'value': 1.0})\n"
            "Add('page', name='page1', autoadd=False)\n"
            "To('page1')\n"
            "Add('graph', name='graph1', autoadd=False)\n"
            "To('graph1')\n"
            "Set('leftMargin', '2cm')\n"
            "Add('xy', name=u'xy1', autoadd=False)\n"
            "To('xy1')\n"
            "Set('color', 'red')\n"
            "SetToReference('MarkerFill/color', '../PlotLine/color')\n"
            "To('..')\n"
            "To('..')\n"
            "To('..')\n"
            "Export('out.pdf')\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(doc.compatLevel(), 1);
        QCOMPARE(r.preservedCount, 1); // DatasetPlugin
        QCOMPARE(CommandInterface(doc).GetDatasets(), QStringList{QStringLiteral("x")});
        QCOMPARE(r.warnings.size(), 2); // preserved data + skipped Export
        QVERIFY(!doc.isModified());
        QVERIFY(!doc.canUndo());

        CommandInterface ci(doc);
        // compat level 1: FillBelow colour follows the line colour
        QCOMPARE(ci.Get(QStringLiteral("/page1/graph1/xy1/FillBelow/color")).toString(),
                 QStringLiteral("red"));

        const QString text = documentSaveText(doc);
        QVERIFY2(text.startsWith(QLatin1String("# Feusz saved document")), qPrintable(text));
        QVERIFY2(text.contains(QLatin1String(
            "SetCompatLevel(1)\n"
            "ImportString('x(numeric)','''\n1.000000e+00\n2.000000e+00\n''')\n"
            "DatasetPlugin('Add', {'ds_in': u'x', 'ds_out': u'y', 'value': 1.0})\n"
            // Veusz quirk, reproduced: its stylesheet copy of the
            // axis-function settings is never at the default
            "Set('StyleSheet/axis-function/autoRange', 'next-tick')\n"
            "Add('page', name='page1', autoadd=False)\n")), qPrintable(text));
        QVERIFY(text.contains(QLatin1String("Set('leftMargin', '2cm')\n")));
        QVERIFY(text.contains(
            QLatin1String("SetToReference('MarkerFill/color', '../PlotLine/color')\n")));
        QVERIFY(!text.contains(QLatin1String("Export")));
    }

    void backwardCompatSettings() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        ci.To(ci.Add(QStringLiteral("xy")));
        // old 'bezierJoin' is translated into 'interpType'
        ci.Set(QStringLiteral("PlotLine/bezierJoin"), true);
        QCOMPARE(ci.Get(QStringLiteral("PlotLine/interpType")).toString(),
                 QStringLiteral("loose-Bezier"));
        doc.undo();
        QCOMPARE(ci.Get(QStringLiteral("PlotLine/interpType")).toString(), QStringLiteral("linear"));
        // it is never written back
        ci.Set(QStringLiteral("PlotLine/bezierJoin"), true);
        const QString text = widgetSaveText(*doc.root());
        QVERIFY(!text.contains(QLatin1String("bezierJoin")));
        QVERIFY(text.contains(QLatin1String("Set('PlotLine/interpType', 'loose-Bezier')")));
    }

    void explicitDefaultIsNotSaved() {
        Document doc;
        CommandInterface ci(doc);
        ci.To(ci.Add(QStringLiteral("page")));
        // stylesheet-linked setting: any explicit value is saved (Veusz)
        ci.Set(QStringLiteral("width"), ci.Get(QStringLiteral("width")));
        QVERIFY(widgetSaveText(*doc.root()).contains(QLatin1String("Set('width'")));
        // linking back to the stylesheet is the default again
        ci.SetToReference(QStringLiteral("width"), QStringLiteral("/StyleSheet/page/width"));
        QVERIFY(!widgetSaveText(*doc.root()).contains(QLatin1String("width")));
    }

    // Veusz exportStyleSheet() (reference from Veusz 4.2.1, with two
    // settings changed) and OperationLoadStyleSheet
    void styleSheetExport() {
        Document doc;
        CommandInterface ci(doc);
        ci.Set(QStringLiteral("/StyleSheet/xy/marker"), QStringLiteral("square"));
        ci.Set(QStringLiteral("/StyleSheet/Font/size"), QStringLiteral("16pt"));
        QFile ref(QStringLiteral(FEUSZ_TEST_DATA_DIR "/stylesheet_export.txt"));
        QVERIFY(ref.open(QIODevice::ReadOnly));
        const QStringList expected = QString::fromUtf8(ref.readAll()).split(QLatin1Char('\n'));
        const QString text = styleSheetSaveText(doc);
        const QStringList got = text.split(QLatin1Char('\n'));
        QStringList differences;
        for (qsizetype i = 0; i < std::min(got.size(), expected.size()); ++i)
            if (got[i] != expected[i])
                differences << got[i] + QStringLiteral("  (Veusz: ") + expected[i] + u')';
        QVERIFY2(differences.isEmpty(), qPrintable(differences.join(QLatin1Char('\n'))));
        QCOMPARE(got.size(), expected.size());
        QVERIFY(styleSheetFileText(doc).startsWith(QLatin1String("# Feusz exported stylesheet")));

        Document other;
        runCommandsOnDocument(other, styleSheetFileText(doc), QStringLiteral("load stylesheet"));
        QCOMPARE(styleSheetSaveText(other), text);
        QCOMPARE(other.undoDescription(), QStringLiteral("load stylesheet"));
    }
};

QTEST_GUILESS_MAIN(TestVszIO)
#include "test_vszio.moc"
