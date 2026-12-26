// SPDX-License-Identifier: GPL-3.0-or-later
// The embedded Python runtime: running documents that are Python
// programs, and evaluating dataset expressions. (The Veusz examples are
// compared with Veusz in test_golden.)
#include "core/binding.h"
#include "core/commandinterface.h"
#include "core/datasetrename.h"
#include "core/dataset.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"
#include "python/runtime.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QTest>

#include <atomic>
#include <thread>

#include <cmath>
#include <cstdio>
#include <patchlevel.h> // (Python's version)

using namespace feusz;

namespace {

LoadResult run(Document& doc, const QString& script) {
    return python::runCommandScript(doc, script, QStringLiteral("test.vsz"), QString());
}

// Values of a 1D dataset (data, or "serr" etc.)
Column valuesOf(const Document& doc, const QString& name, const QString& part = QStringLiteral("data")) {
    const auto* d = dynamic_cast<const Dataset1D*>(doc.evaluated(name).get());
    if (!d)
        return {-999};
    if (part == QLatin1String("data"))
        return d->data();
    const std::optional<Column>& c = part == QLatin1String("serr")   ? d->serr()
                                     : part == QLatin1String("nerr") ? d->nerr()
                                                                      : d->perr();
    return c ? *c : Column{-998};
}

// The problems found evaluating an expression in an untrusted document.
QString untrustedError(const QString& expr) {
    Document doc;
    CommandInterface ci(doc);
    ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
    ci.SetDataExpression(QStringLiteral("e"), expr, {}, {}, {}, true);
    if (!valuesOf(doc, QStringLiteral("e")).empty())
        return QStringLiteral("evaluated");
    return doc.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
}

} // namespace

class TestPython : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        // (untrustedLimits: a short deadline; Python reads it as it starts)
        qputenv("FEUSZ_UNTRUSTED_TIMEOUT", "2");
        QString error;
        QVERIFY2(python::initialize(&error), qPrintable(error));
        python::installExpressionEvaluator();
        QVERIFY(python::diagnostics().contains(QLatin1String("numpy")));
        // (where to install packages, also before there are any)
        QVERIFY(python::diagnostics().contains(QDir::toNativeSeparators(python::userPackagesDir())));
    }

    // The user's own packages (usersPackages(), in a program of its own:
    // Python looks for them as it starts)
    void usersPackagesFound() {
        QProcess child;
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--users-packages")});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray());
        QCOMPARE(child.exitCode(), 0);
    }

    // Feusz started where a virtual environment is active (its python3 the
    // first on the path): its own numpy is still found
    void insideVirtualEnvironment() {
#ifdef Q_OS_WIN
        QSKIP("Python does not look on the path on Windows");
#else
        QTemporaryDir venv;
        QVERIFY(QDir(venv.path()).mkdir(QStringLiteral("bin")));
        QFile cfg(venv.filePath(QStringLiteral("pyvenv.cfg")));
        QVERIFY(cfg.open(QIODevice::WriteOnly));
        cfg.write("home = /usr/bin\ninclude-system-site-packages = false\n");
        cfg.close();
        QFile python(venv.filePath(QStringLiteral("bin/python3")));
        QVERIFY(python.open(QIODevice::WriteOnly));
        python.write("#!/bin/sh\n");
        python.close();
        QVERIFY(python.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("PATH"), venv.filePath(QStringLiteral("bin")) + u':' +
                                               env.value(QStringLiteral("PATH")));
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--numpy")});
        QVERIFY(child.waitForFinished(30000));
        QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray());
        QCOMPARE(child.exitCode(), 0);
#endif
    }

    // FEUSZ_PYTHONHOME: what is no Python for this Feusz is refused
    void homeProblems() {
        QTemporaryDir root;
        QVERIFY(python::pythonHomeProblem(root.filePath(QStringLiteral("none")))
                    .contains(QLatin1String("no such folder")));
        QVERIFY(python::pythonHomeProblem(root.path()).contains(QLatin1String("standard library")));
        const auto write = [&](const QString& name, const QByteArray& text) {
            const QString path = root.filePath(name);
            QFile f(path);
            return QDir().mkpath(QFileInfo(path).path()) && f.open(QIODevice::WriteOnly) &&
                   f.write(text) == text.size();
        };
#ifdef Q_OS_WIN
        const QString dll =
            QStringLiteral("python%1%2.dll").arg(PY_MAJOR_VERSION).arg(PY_MINOR_VERSION);
        QVERIFY(write(QStringLiteral("Lib/os.py"), {}));
        QCOMPARE(python::pythonHomeProblem(root.path()), QString()); // (as the one bundled)
        QVERIFY(write(QStringLiteral("python3.dll"), {}));
        QCOMPARE(python::pythonHomeProblem(root.path()), QString());
        QVERIFY(write(QStringLiteral("python36.dll"), {}));
        QVERIFY(python::pythonHomeProblem(root.path()).contains(QLatin1String("python36.dll")));
        QVERIFY(write(dll, {}));
        QCOMPARE(python::pythonHomeProblem(root.path()), QString());
        // (a DLL for 32-bit ARM)
        QByteArray pe(70, '\0');
        pe.replace(0, 2, "MZ");
        pe[60] = 64;
        pe.replace(64, 6, QByteArray("PE\0\0\xc4\x01", 6));
        QVERIFY(write(dll, pe));
        QVERIFY(python::pythonHomeProblem(root.path()).contains(QLatin1String("processor")));
#else
        QVERIFY(write(QStringLiteral("lib/python3.6/os.py"), {}));
        QVERIFY(python::pythonHomeProblem(root.path()).contains(QLatin1String("needs")));
        QVERIFY(write(QStringLiteral("lib/python%1.%2/os.py")
                          .arg(PY_MAJOR_VERSION)
                          .arg(PY_MINOR_VERSION), {}));
        QCOMPARE(python::pythonHomeProblem(root.path()), QString());
#endif
        // (a program started with it says so, and does not end by itself)
        QProcess child;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("FEUSZ_PYTHONHOME"), root.filePath(QStringLiteral("none")));
        child.setProcessEnvironment(env);
        child.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--start-python")});
        QVERIFY(child.waitForFinished(20000));
        QCOMPARE(child.exitStatus(), QProcess::NormalExit);
        QCOMPARE(child.exitCode(), 3);
        QVERIFY(child.readAllStandardOutput().contains("FEUSZ_PYTHONHOME"));
    }

    // plan §11: the standard library shipped beside Feusz' program
    void bundledHome() {
        QTemporaryDir root;
        const QString app = root.filePath(QStringLiteral("bin"));
        QVERIFY(QDir().mkpath(app));
        QCOMPARE(python::bundledPythonHome(app), QString());
        // a standard library (os.py where Python looks for it; any 3.x)
        const auto make = [](const QString& home) {
            QStringList files = {QStringLiteral("Lib/os.py")};
            for (int minor = 0; minor < 40; ++minor)
                files << QStringLiteral("lib/python3.%1/os.py").arg(minor);
            for (const QString& f : files) {
                const QString path = QDir(home).filePath(f);
                if (!QDir().mkpath(QFileInfo(path).path()))
                    return false;
                QFile file(path);
                if (!file.open(QIODevice::WriteOnly))
                    return false;
            }
            return true;
        };
        // (an empty folder is not one)
        QVERIFY(QDir().mkpath(QDir(app).filePath(QStringLiteral("python"))));
        QCOMPARE(python::bundledPythonHome(app), QString());
        QVERIFY(make(root.filePath(QStringLiteral("lib/feusz/python"))));
        QCOMPARE(python::bundledPythonHome(app), root.filePath(QStringLiteral("lib/feusz/python")));
        QVERIFY(make(root.filePath(QStringLiteral("Resources/python"))));
        QCOMPARE(python::bundledPythonHome(app), root.filePath(QStringLiteral("Resources/python")));
        // beside the program first
        QVERIFY(make(QDir(app).filePath(QStringLiteral("python"))));
        QCOMPARE(python::bundledPythonHome(app), QDir(app).filePath(QStringLiteral("python")));
    }

    // numpy arrays, tuples and dicts reach the commands as literals would
    void values() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral(
            "x = linspace(0, 1, 3)\n"
            "SetData('x', x, symerr=0.5*ones(3))\n"
            "SetData2D('m', array([[1, 2], [3, 4]]), xrange=(0, 2), yrange=(float64(1), 3))\n"
            "SetDataText('t', ['a', 'b'])\n"
            "ImportString('n', '1\\n2\\n')\n"
            "ImportStringND('nd', '1 2\\n3 4\\n', shape=(4,))\n"
            "SetData('big', [2**70])\n"
            "TagDatasets('s', {'x', 't'})\n"));
        QVERIFY2(r.ok, qPrintable(r.error + QLatin1Char('\n') + r.details));
        QVERIFY(r.warnings.isEmpty());
        QCOMPARE(dataSaveText(doc).section(QLatin1Char('\n'), 0, 0),
                 QStringLiteral("ImportString('big(numeric)','''"));
        const auto* x = dynamic_cast<const Dataset1D*>(doc.dataset(QStringLiteral("x")).get());
        QVERIFY(x);
        QCOMPARE(x->data(), (Column{0.0, 0.5, 1.0}));
        QCOMPARE(*x->serr(), (Column{0.5, 0.5, 0.5}));
        QCOMPARE(doc.dataset(QStringLiteral("m"))->veuszClass(), QStringLiteral("Dataset2D"));
        QCOMPARE(doc.dataset(QStringLiteral("nd"))->size(), 4);
        // a Python set, as Veusz' set arguments are (e.g. twod_as_oned)
        QCOMPARE(doc.datasets().at(QStringLiteral("t")).tags, QStringList{QStringLiteral("s")});
        QCOMPARE(doc.datasets().at(QStringLiteral("x")).tags, QStringList{QStringLiteral("s")});
        QVERIFY(!doc.isModified());
        QVERIFY(!doc.canUndo());
    }

    // commands return what Veusz returns, so programs can use them
    void queries() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral(
            "p = Add('page')\n"
            "assert p == 'page1', p\n"
            "To(p)\n"
            "g = Add('graph', name='g')\n"
            "assert GetChildren() == ['g']\n"
            "assert sorted(GetChildren('g')) == ['x', 'y'], GetChildren('g')\n"
            "assert WidgetType('g') == 'graph'\n"
            "assert Get('g/y/direction') == 'vertical'\n"
            "SetData('a', [1, 2], poserr=[0.1, 0.2])\n"
            "d, s, n, pe = GetData('a')\n"
            "assert d == [1.0, 2.0] and s is None and pe == [0.1, 0.2], (d, s, n, pe)\n"
            "assert GetDatasets() == ['a']\n"
            "Set('g/leftMargin', '%dcm' % len(GetDatasets()))\n"));
        QVERIFY2(r.ok, qPrintable(r.error + QLatin1Char('\n') + r.details));
        QVERIFY(widgetSaveText(*doc.root()).contains(QLatin1String("Set('leftMargin', '1cm')")));
    }

    // Veusz embed.py nodes, as Root: the widgets and settings as a tree
    void nodes() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral(
            "page = Root.Add('page')\n"
            "g = page.Add('graph', name='g')\n"
            "assert g.path == '/page1/g' and g.widgettype == 'graph', g\n"
            "assert g.type == 'widget' and g.name == 'g'\n"
            "assert g.parent == page and Root['page1'] == page\n"
            "assert sorted(g.childnames_widgets) == ['x', 'y']\n"
            "assert 'Border' in g.childnames_settinggroups\n"
            "assert g.Border.type == 'settinggroup'\n"
            "assert g.leftMargin.settingtype == 'distance', g.leftMargin.settingtype\n"
            "g.leftMargin.val = '2cm'\n"
            "assert Get('/page1/g/leftMargin') == '2cm'\n"
            "assert not hasattr(g, 'nothing') and not hasattr(g.leftMargin, 'x')\n"
            "assert [w.path for w in Root.WalkWidgets(widgettype='axis')] == "
            "['/page1/g/x', '/page1/g/y']\n"
            "# a setting linked to the stylesheet is a reference to it\n"
            "lc = g.x.Line.color\n"
            "assert lc.isreference and lc.resolveReference().path == "
            "'/StyleSheet/axis/Line/color', lc.resolveReference()\n"
            "lc.val = 'red'\n"
            "assert not lc.isreference and lc.resolveReference() is None\n"
            "g.y.Line.color.setToReference(lc)\n"
            "SetVariable('w', 1.5)\n"
            "g.y.Line.width.setToExpression('w*2')\n"
            "assert g.y.Line.width.val == '3pt'\n"
            "assert g.y.Line.color.resolveReference() == lc\n"
            "c = g.Clone(page, newname='copy')\n"
            "assert c.path == '/page1/copy' and c.leftMargin.val == '2cm'\n"
            "c2 = g.Clone(page)\n"
            "assert c2.path != c.path and c2.widgettype == 'graph'\n"
            "c.Rename('other')\n"
            "assert c.path == '/page1/other'\n"
            "c.Remove()\n"
            "assert sorted(page.childnames_widgets) == sorted(['g', c2.name])\n"));
        QVERIFY2(r.ok, qPrintable(r.error + QLatin1Char('\n') + r.details));
    }

    // data commands Feusz cannot run (here a plugin it does not have) are
    // kept as their call
    void preserved() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral(
            "for i in range(2):\n"
            "    DatasetPlugin('Not In Feusz', {'ds_out': 'f%d' % i})\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.preservedCount, 2);
        QCOMPARE(doc.preservedStatements(),
                 (QStringList{QStringLiteral("DatasetPlugin('Not In Feusz', {'ds_out': 'f0'})"),
                              QStringLiteral("DatasetPlugin('Not In Feusz', {'ds_out': 'f1'})")}));
    }

    // errors give the document's line, and leave the document empty
    void errors() {
        Document doc;
        LoadResult r = run(doc, QStringLiteral("Add('page')\n\nx = 1/0\n"));
        QVERIFY(!r.ok);
        QCOMPARE(r.errorLine, 3);
        QVERIFY2(r.error.contains(QLatin1String("ZeroDivisionError")), qPrintable(r.error));
        QVERIFY(r.details.contains(QLatin1String("Traceback")));
        QVERIFY(doc.root()->children().empty());

        // a failing command is a Python exception the program can catch
        r = run(doc, QStringLiteral("try:\n"
                                    "    Add('nosuchwidget')\n"
                                    "except RuntimeError as e:\n"
                                    "    Add('page', name=str(e)[:7].replace(' ', '_'))\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(doc.root()->children().front()->name(), QStringLiteral("Unknown"));

        // (colour maps are drawing code, which this test does not have)
        r = run(doc, QStringLiteral("GetColormap('heat')\n"));
        QVERIFY(!r.ok);
        QCOMPARE(r.errorLine, 1);
        QVERIFY2(r.error.contains(QLatin1String("Colour maps are not available")),
                 qPrintable(r.error));

        r = run(doc, QStringLiteral("SetData('x', object())\n"));
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains(QLatin1String("TypeError")), qPrintable(r.error));

        r = run(doc, QStringLiteral("Add('page'\n"));
        QVERIFY(!r.ok);
        QVERIFY2(r.error.contains(QLatin1String("SyntaxError")), qPrintable(r.error));
    }

    // Veusz DatasetExpression: parts, errors, parametric datasets
    void expressions() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3}, QVariantList{0.5, 0.5, 0.5});
        ci.SetDataExpression(QStringLiteral("a"), QStringLiteral("x*2"), QStringLiteral("x"),
                             {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("a")), (Column{2, 4, 6}));
        QCOMPARE(valuesOf(doc, QStringLiteral("a"), QStringLiteral("serr")), (Column{0.5, 0.5, 0.5}));
        // explicit parts and `quoted` names
        ci.SetDataExpression(QStringLiteral("b"), QStringLiteral("x_serr + `x`"), QStringLiteral("0.1"),
                             {}, QStringLiteral("[1, 2]"), true);
        QCOMPARE(valuesOf(doc, QStringLiteral("b")), (Column{1.5, 2.5, 3.5}));
        QCOMPARE(valuesOf(doc, QStringLiteral("b"), QStringLiteral("serr")), (Column{0.1, 0.1, 0.1}));
        const Column perr = valuesOf(doc, QStringLiteral("b"), QStringLiteral("perr"));
        QCOMPARE(perr.size(), size_t(3));
        QCOMPARE(perr[1], 2.0);
        QVERIFY(std::isnan(perr[2])); // too short: NaN, as in Veusz
        // a single value is a one-point dataset
        ci.SetDataExpression(QStringLiteral("c"), QStringLiteral("pi"), {}, {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("c")), (Column{M_PI}));
        // parametric: t from min to max
        ci.SetDataExpression(QStringLiteral("p"), QStringLiteral("t**2"), {}, {}, {}, true,
                             QVariant::fromValue(PyTuple{{0.0, 1.0, qlonglong(3)}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("p")), (Column{0, 0.25, 1}));
        QCOMPARE(dataSaveText(doc).count(QLatin1String("SetDataExpression")), 4);
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "SetDataExpression('b', 'x_serr + `x`', symerr='0.1', poserr='[1, 2]', linked=True)\n")));
        QVERIFY(dataSaveText(doc).contains(
            QLatin1String("SetDataExpression('p', 't**2', parametric=(0.0, 1.0, 3), linked=True)\n")));

        // linked expressions follow their inputs, also through undo
        ci.SetData(QStringLiteral("x"), QVariantList{10});
        QCOMPARE(valuesOf(doc, QStringLiteral("a")), (Column{20}));
        doc.undo();
        QCOMPARE(valuesOf(doc, QStringLiteral("a")), (Column{2, 4, 6}));
        // unlinked ones keep the values they had
        ci.SetDataExpression(QStringLiteral("u"), QStringLiteral("a+1"));
        ci.SetData(QStringLiteral("x"), QVariantList{10});
        QCOMPARE(valuesOf(doc, QStringLiteral("u")), (Column{3, 5, 7}));
        QCOMPARE(doc.dataset(QStringLiteral("u"))->veuszClass(), QStringLiteral("Dataset"));

        // errors leave an empty dataset and a message
        ci.SetDataExpression(QStringLiteral("bad"), QStringLiteral("nosuchname+1"), {}, {}, {}, true);
        QVERIFY(valuesOf(doc, QStringLiteral("bad")).empty());
        QVERIFY2(doc.evaluationLog(QStringLiteral("bad")).join(QLatin1Char(' ')).contains(
                     QLatin1String("nosuchname")),
                 qPrintable(doc.evaluationLog(QStringLiteral("bad")).join(QLatin1Char(' '))));
        // datasets depending on themselves
        ci.SetDataExpression(QStringLiteral("loop1"), QStringLiteral("loop2+1"), {}, {}, {}, true);
        ci.SetDataExpression(QStringLiteral("loop2"), QStringLiteral("loop1+1"), {}, {}, {}, true);
        QVERIFY(valuesOf(doc, QStringLiteral("loop1")).empty());
    }

    // (Feusz) a failed expression still makes an empty dataset, as in
    // Veusz, but says why: these were silent
    void expressionWarnings() {
        Document doc;
        CommandInterface ci(doc);
        const auto one = [&](const char* name, const char* why) {
            const QStringList w = ci.takeWarnings();
            const bool ok = w.size() == 1 && w[0].contains(QLatin1String(name)) &&
                            w[0].contains(QLatin1String(why)) && !w[0].contains(QLatin1Char('\n'));
            if (!ok)
                qWarning() << w;
            return ok;
        };
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.SetDataExpression(QStringLiteral("good"), QStringLiteral("x*2"));
        QVERIFY(ci.takeWarnings().isEmpty());
        ci.SetDataExpression(QStringLiteral("a"), QStringLiteral("nosuch+1"));
        QVERIFY(one("'a'", "nosuch"));
        QVERIFY(valuesOf(doc, QStringLiteral("a")).empty());
        ci.SetDataExpression(QStringLiteral("a"), QStringLiteral("x+*2"));
        QVERIFY(one("'a'", "x+*2"));
        ci.SetDataExpression(QStringLiteral("a"), QStringLiteral("x.mean()"));
        QVERIFY(one("'a'", "unsafe"));
        // the error bars' expression
        ci.SetDataExpression(QStringLiteral("a"), QStringLiteral("x"), QStringLiteral("nosuch"));
        QVERIFY(one("'a'", "nosuch"));
        ci.SetData2DExpression(QStringLiteral("d"), QStringLiteral("nosuch*2"));
        QVERIFY(one("'d'", "nosuch"));
        ci.SetData2DExpressionXYZ(QStringLiteral("d"), QStringLiteral("x"), QStringLiteral("x"),
                                  QStringLiteral("nosuch"));
        QVERIFY(one("'d'", "nosuch"));
        const QVariant step = QVariant::fromValue(PyTuple{{0.0, 1.0, 0.5}});
        ci.SetData2DXYFunc(QStringLiteral("d"), step, step, QStringLiteral("x*nosuch"));
        QVERIFY(one("'d'", "nosuch"));

        // linked: nothing when defined (its data may come later), but
        // where it is used
        ci.SetDataExpression(QStringLiteral("l"), QStringLiteral("later*2"), {}, {}, {}, true);
        QVERIFY(ci.takeWarnings().isEmpty());
        {
            const EvaluationProblems outer;
            {
                const EvaluationProblems problems;
                doc.evaluated(QStringLiteral("l"));
                doc.evaluated(QStringLiteral("l")); // (computed before)
                doc.evaluated(QStringLiteral("good"));
                QCOMPARE(problems.messages(),
                         QStringList{doc.evaluationProblem(QStringLiteral("l"))});
            }
            QVERIFY(outer.messages().isEmpty());
        }
        ci.SetData(QStringLiteral("later"), QVariantList{1});
        QCOMPARE(doc.evaluationProblem(QStringLiteral("l")), QString());

        // loading: the line, and only for what failed
        const LoadResult r = loadCommandScript(
            doc, QStringLiteral("SetDataExpression('l', 'later*2', linked=True)\n"
                                "SetData('later', [1, 2])\n"
                                "SetDataExpression('ok', 'later+1')\n"
                                "SetDataExpression('a', 'nosuch+1')\n"));
        QVERIFY(r.ok);
        QCOMPARE(r.warnings.size(), 1);
        QVERIFY2(r.warnings[0].startsWith(QLatin1String("Line 4: Dataset 'a'")),
                 qPrintable(r.warnings[0]));
    }

    // Veusz Dataset2DExpression, Dataset2DXYZExpression, Dataset2DXYFunc
    void expressions2D() {
        Document doc;
        CommandInterface ci(doc);
        auto grid = [&](const QString& name) {
            return dynamic_cast<const Dataset2D*>(doc.evaluated(name).get());
        };
        ci.SetData2D(QStringLiteral("m"), QVariantList{QVariantList{1, 2}, QVariantList{3, 4}},
                     QVariant::fromValue(PyTuple{{0, 2}}), QVariant::fromValue(PyTuple{{0, 4}}));
        ci.SetData2DExpression(QStringLiteral("e"), QStringLiteral("m*2"), true);
        QVERIFY(grid(QStringLiteral("e")));
        QCOMPARE(grid(QStringLiteral("e"))->rows(), (std::vector<Column>{{2, 4}, {6, 8}}));
        // coordinates come from the first 2D dataset in the expression
        QCOMPARE(*grid(QStringLiteral("e"))->yAxis().range, (Dataset2D::Range{0, 4}));
        // a dataset name gives that dataset
        ci.SetData2DExpression(QStringLiteral("same"), QStringLiteral("m"), true);
        QCOMPARE(doc.evaluated(QStringLiteral("same")), doc.dataset(QStringLiteral("m")));
        // unlinked: a plain copy
        ci.SetData2DExpression(QStringLiteral("u"), QStringLiteral("m+1"));
        QCOMPARE(doc.dataset(QStringLiteral("u"))->veuszClass(), QStringLiteral("Dataset2D"));
        QCOMPARE(grid(QStringLiteral("u"))->rows(), (std::vector<Column>{{2, 3}, {4, 5}}));

        // x, y and z values on a regular grid; missing points are NaN
        ci.SetData(QStringLiteral("x"), QVariantList{0, 1, 0});
        ci.SetData(QStringLiteral("y"), QVariantList{0, 0, 1});
        ci.SetData(QStringLiteral("z"), QVariantList{1, 2, 3});
        ci.SetData2DExpressionXYZ(QStringLiteral("g"), QStringLiteral("x"), QStringLiteral("y"),
                                  QStringLiteral("z"), true);
        const Dataset2D* g = grid(QStringLiteral("g"));
        QCOMPARE(g->rowCount(), 2);
        QCOMPARE(g->rows()[0], (Column{1, 2}));
        QCOMPARE(g->rows()[1][0], 3.0);
        QVERIFY(std::isnan(g->rows()[1][1]));
        QCOMPARE(*g->xAxis().range, (Dataset2D::Range{-0.5, 1.5}));

        ci.SetData2DXYFunc(QStringLiteral("f"), QVariant::fromValue(PyTuple{{0, 1, 0.5}}),
                           QVariant::fromValue(PyTuple{{0, 1, 1}}), QStringLiteral("x+10*y"), true);
        QCOMPARE(grid(QStringLiteral("f"))->rows(), (std::vector<Column>{{0, 0.5, 1}, {10, 10.5, 11}}));
        QCOMPARE(*grid(QStringLiteral("f"))->xAxis().range, (Dataset2D::Range{-0.25, 1.25}));

        const QString saved = dataSaveText(doc);
        QVERIFY(saved.contains(QLatin1String("SetData2DExpression('e', 'm*2', linked=True)\n")));
        QVERIFY(saved.contains(
            QLatin1String("SetData2DExpressionXYZ('g', 'x', 'y', 'z', linked=True)\n")));
        QVERIFY(saved.contains(QLatin1String(
            "SetData2DXYFunc('f', (0, 1, 0.5), (0, 1, 1), 'x+10*y', linked=True)\n")));

        // Veusz evaluates these without any check; Feusz applies the
        // allow-list to untrusted documents
        ci.SetData2DXYFunc(QStringLiteral("bad"), QVariant::fromValue(PyTuple{{0, 1, 1}}),
                           QVariant::fromValue(PyTuple{{0, 1, 1}}), QStringLiteral("x.tofile('f')"), true);
        QCOMPARE(grid(QStringLiteral("bad"))->rowCount(), 0);
        QVERIFY(doc.evaluationLog(QStringLiteral("bad")).join(QLatin1Char(' ')).contains(QLatin1String("unsafe")));
    }

    // Veusz' dataset plugins, run by the embedded Python. The examples
    // check Add, Add Datasets, Extremes, Mean, Multiply, Subtract Datasets
    // and Thin against Veusz.
    void datasetPlugins() {
        Document doc;
        CommandInterface ci(doc);
        auto fields = [](std::initializer_list<std::pair<const char*, QVariant>> l) {
            QVariantMap m;
            for (const auto& [k, v] : l)
                m.insert(QString::fromLatin1(k), v);
            return m;
        };
        const QString x = QStringLiteral("x");
        ci.SetData(x, QVariantList{1, 2, 3, 4, 5}, QVariantList{1, 1, 1, 1, 1});
        ci.DatasetPlugin(QStringLiteral("Add"),
                         fields({{"ds_in", x}, {"ds_out", QStringLiteral("y")}, {"value", 1.0}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("y")), (Column{2, 3, 4, 5, 6}));
        QCOMPARE(valuesOf(doc, QStringLiteral("y"), QStringLiteral("serr")), (Column{1, 1, 1, 1, 1}));
        QCOMPARE(doc.dataset(QStringLiteral("y"))->veuszClass(), QStringLiteral("Dataset1DPlugin"));
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "DatasetPlugin('Add', {'ds_in': 'x', 'ds_out': 'y', 'value': 1.0})\n")));
        // outputs follow their inputs, also through undo
        ci.SetData(x, QVariantList{10});
        QCOMPARE(valuesOf(doc, QStringLiteral("y")), (Column{11}));
        doc.undo();
        QCOMPARE(valuesOf(doc, QStringLiteral("y")), (Column{2, 3, 4, 5, 6}));

        // missing fields get their defaults, and are saved
        ci.DatasetPlugin(QStringLiteral("MovingAverage"),
                         fields({{"ds_in", x}, {"ds_out", QStringLiteral("ma")}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("ma")), (Column{1.5, 2, 3, 4, 4.5}));
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "DatasetPlugin('MovingAverage', {'ds_in': 'x', 'ds_out': 'ma', 'weighterrors': True, "
            "'width': 1})\n")));
        // binning (Veusz qtloops.binData, here numpy)
        ci.DatasetPlugin(QStringLiteral("RebinXY"),
                         fields({{"ds_y", x}, {"ds_yout", QStringLiteral("rb")},
                                 {"mode", QStringLiteral("average")}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("rb")), (Column{1.5, 3.5, 5}));
        const Column rbErr = valuesOf(doc, QStringLiteral("rb"), QStringLiteral("serr"));
        QCOMPARE(rbErr.size(), size_t(3));
        QVERIFY(qFuzzyCompare(rbErr[0], std::sqrt(2.0) / 2) && rbErr[2] == 1.0);
        // text output, with Veusz' number formats
        ci.DatasetPlugin(QStringLiteral("NumbersToText"),
                         fields({{"ds_in", QStringLiteral("ma")}, {"ds_out", QStringLiteral("txt")}}));
        const auto* txt = dynamic_cast<const DatasetText*>(doc.evaluated(QStringLiteral("txt")).get());
        QVERIFY(txt);
        QCOMPARE(txt->data(), (QStringList{QStringLiteral("1.5"), QStringLiteral("2"),
                                           QStringLiteral("3"), QStringLiteral("4"),
                                           QStringLiteral("4.5")}));
        QCOMPARE(doc.dataset(QStringLiteral("txt"))->dataType(), QStringLiteral("text"));

        // several outputs: renamed or not made (datasetnames), saved by the
        // first one in the document
        ci.SetData(QStringLiteral("theta"), QVariantList{0, 0, 0, 0, 0});
        // (D23) Veusz ignores Reverse of text; numbers and text sort alike
        ci.SetDataText(QStringLiteral("st"), QVariantList{QStringLiteral("b"), QStringLiteral("c"),
                                                         QStringLiteral("a")});
        ci.SetData(QStringLiteral("sk"), QVariantList{3, 1, 2});
        const auto sorted = [&](const QString& by, bool reverse) {
            ci.DatasetPlugin(QStringLiteral("Sort Text"),
                             fields({{"ds_in", QStringLiteral("st")},
                                     {"ds_sort", by},
                                     {"reverse", reverse},
                                     {"ds_out", QStringLiteral("so")}}));
            const auto* t =
                dynamic_cast<const DatasetText*>(doc.evaluated(QStringLiteral("so")).get());
            return t ? t->data().join(QChar(u',')) : QString();
        };
        QCOMPARE(sorted(QString(), false), QStringLiteral("a,b,c"));
        QCOMPARE(sorted(QString(), true), QStringLiteral("c,b,a"));
        QCOMPARE(sorted(QStringLiteral("sk"), false), QStringLiteral("c,a,b"));
        QCOMPARE(sorted(QStringLiteral("sk"), true), QStringLiteral("b,a,c"));

        ci.DatasetPlugin(QStringLiteral("PolarToCartesian"),
                         fields({{"r_in", x}, {"theta_in", QStringLiteral("theta")},
                                 {"units", QStringLiteral("radians")},
                                 {"x_out", QStringLiteral("cx")}, {"y_out", QStringLiteral("cy")}}),
                         fields({{"cx", QStringLiteral("px")}, {"cy", QVariant()}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("px")), (Column{1, 2, 3, 4, 5}));
        QVERIFY(!doc.dataset(QStringLiteral("cx")) && !doc.dataset(QStringLiteral("cy")));
        QVERIFY2(dataSaveText(doc).contains(QLatin1String(
                     "'x_out': 'cx', 'y_out': 'cy'}, datasetnames={'cx': 'px', 'cy': None})\n")),
                 qPrintable(dataSaveText(doc)));
        QCOMPARE(dataSaveText(doc).count(QLatin1String("PolarToCartesian")), 1);

        // problems while running empty the outputs and are logged
        ci.DatasetPlugin(QStringLiteral("Add"), fields({{"ds_in", QStringLiteral("nothing")},
                                                        {"ds_out", QStringLiteral("bad")}}));
        QVERIFY(valuesOf(doc, QStringLiteral("bad")).empty());
        QCOMPARE(doc.evaluationLog(QStringLiteral("bad")), QStringList{QStringLiteral("Unknown dataset 'nothing'")});
        // unknown plugins and bad fields are errors of the command
        QVERIFY_THROWS_EXCEPTION(Error, ci.DatasetPlugin(QStringLiteral("Nothing"), {}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.DatasetPlugin(QStringLiteral("Add"),
                                                         fields({{"ds_in", x}})));

        // expressions given to plugins pass the allow-list in untrusted
        // documents
        ci.DatasetPlugin(QStringLiteral("FilterExpression"),
                         fields({{"ds_in", x}, {"filter", QStringLiteral("x > 2")},
                                 {"ds_out", QStringLiteral("fx")}}));
        QCOMPARE(valuesOf(doc, QStringLiteral("fx")), (Column{3, 4, 5}));
        ci.DatasetPlugin(QStringLiteral("FilterExpression"),
                         fields({{"ds_in", x}, {"filter", QStringLiteral("x.tofile('f') or x")},
                                 {"ds_out", QStringLiteral("fbad")}}));
        QVERIFY(valuesOf(doc, QStringLiteral("fbad")).empty());
        QVERIFY(doc.evaluationLog(QStringLiteral("fbad")).join(QLatin1Char(' ')).contains(
            QLatin1String("unsafe expression")));
    }

    // AddCustom definitions are used by expressions, saved and undoable
    void customs() {
        Document doc;
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("constant"), QStringLiteral("k"), QStringLiteral("2"));
        ci.AddCustom(QStringLiteral("function"), QStringLiteral("f(a, b)"), QStringLiteral("a*k+b"));
        ci.AddCustom(QStringLiteral("import"), QStringLiteral("numpy.fft"), QStringLiteral("fft"));
        ci.AddCustom(QStringLiteral("color"), QStringLiteral("mine"), QStringLiteral("#ff0000"));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("f(1, 3) + real(fft([1, 1]))"),
                             {}, {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("e")), (Column{7, 5}));
        QVERIFY(dataSaveText(doc).endsWith(QLatin1String(
            "AddCustom('import', 'numpy.fft', 'fft')\n"
            "AddCustom('definition', 'k', '2')\n"
            "AddCustom('definition', 'f(a, b)', 'a*k+b')\n"
            "AddCustom('color', 'mine', '#ff0000')\n")));

        // modes: replace keeps the place, append moves to the end
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("k"), QStringLiteral("3"),
                     QStringLiteral("replace"));
        QCOMPARE(doc.customs(CustomKind::Definition).front().second, QVariant(QStringLiteral("3")));
        QCOMPARE(valuesOf(doc, QStringLiteral("e")), (Column{8, 6}));
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("k"), QStringLiteral("4"),
                     QStringLiteral("append"));
        QCOMPARE(doc.customs(CustomKind::Definition).back().first, QStringLiteral("k"));
        doc.undo();
        doc.undo();
        QCOMPARE(valuesOf(doc, QStringLiteral("e")), (Column{7, 5}));
        ci.RemoveCustom(QStringLiteral("f(a, b)"));
        QVERIFY(valuesOf(doc, QStringLiteral("e")).empty());
        QVERIFY_THROWS_EXCEPTION(Error, ci.RemoveCustom(QStringLiteral("nothing")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.AddCustom(QStringLiteral("colormap"),
                                                     QStringLiteral("m"), QVariantList{}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.AddCustom(QStringLiteral("bogus"),
                                                     QStringLiteral("m"), QStringLiteral("1")));
    }

    // Veusz Float.fromUIText(): text not a number is evaluated, so a
    // constant alone works (Veusz #731, #767)
    void floatSettingExpressions() {
        Document doc;
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("constant"), QStringLiteral("xmax"), QStringLiteral("5"));
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph")));
        Widget* x = doc.resolveWidget(ci.currentWidget(), QStringLiteral("x"));
        const Setting* mx = x->settings().setting(QStringLiteral("max"));
        QCOMPARE(mx->fromUIText(QStringLiteral("xmax")).toDouble(), 5.0);
        QCOMPARE(mx->fromUIText(QStringLiteral(" xmax*2 ")).toDouble(), 10.0);
        QCOMPARE(mx->fromUIText(QStringLiteral("pi")).toDouble(), M_PI);
        QCOMPARE(mx->fromUIText(QStringLiteral("Auto")), QVariant(QStringLiteral("Auto")));
        QVERIFY_THROWS_EXCEPTION(Error, mx->fromUIText(QStringLiteral("nothing_defined")));
        QVERIFY_THROWS_EXCEPTION(Error, mx->fromUIText(QStringLiteral("1/0")));
        const Setting* scale = x->settings().setting(QStringLiteral("datascale"));
        QVERIFY(scale);
        QCOMPARE(scale->fromUIText(QStringLiteral("xmax/2")).toDouble(), 2.5);
    }

    // (Feusz, dataset hierarchy H3) expressions in a data scope: names
    // relative to it and strict, "/x" and "../b/x", the attribute notation
    // "run1.x"; derived datasets at the top level
    void dataScopes() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run1/x"), QVariantList{1, 2});
        ci.SetData(QStringLiteral("run2/x"), QVariantList{10, 20});
        ci.SetData(QStringLiteral("run2/sub/w"), QVariantList{7, 8});
        ci.SetData(QStringLiteral("y"), QVariantList{100, 200});
        QStringList log;
        auto eval = [&](const char* e) -> std::vector<double> {
            const auto d = evaluateDataset1D(doc, QString::fromLatin1(e), log);
            return d ? std::vector<double>(d->data().begin(), d->data().end())
                     : std::vector<double>{};
        };
        {
            const DataScopeGuard in(QStringLiteral("run1"));
            QCOMPARE(eval("x"), (std::vector<double>{1, 2}));
            QCOMPARE(eval("x*2"), (std::vector<double>{2, 4}));
            QCOMPARE(eval("x + `/y`"), (std::vector<double>{101, 202}));
            QCOMPARE(eval("`../run2/x` - x"), (std::vector<double>{9, 18}));
            // (strict: the top level's y is not looked for)
            QVERIFY(eval("y").empty());
            QVERIFY(eval("y*2").empty());
        }
        {
            const DataScopeGuard top{QString()};
            // the attribute notation, through folders
            QCOMPARE(eval("run2.x - run1.x"), (std::vector<double>{9, 18}));
            QCOMPARE(eval("run2.sub.w + 1"), (std::vector<double>{8, 9}));
            QCOMPARE(eval("max(run1.x) + y"), (std::vector<double>{102, 202}));
            // (a dataset first: y.mean() is y's; methods for trusted
            // documents)
            doc.setTrusted(true);
            QCOMPARE(eval("y + y.mean()"), (std::vector<double>{250, 350}));
            QCOMPARE(eval("float(run1.x.max()) + y"), (std::vector<double>{102, 202}));
            // in lambdas too
            QCOMPARE(eval("(lambda a: a + run1.x)(1)"), (std::vector<double>{2, 3}));
        }
        {
            const DataScopeGuard in(QStringLiteral("run2"));
            QCOMPARE(eval("sub.w"), (std::vector<double>{7, 8}));
        }
        // derived datasets: their names at the top level, whichever scope
        ci.SetDataExpression(QStringLiteral("run1/z"), QStringLiteral("y + 1"));
        {
            const DataScopeGuard in(QStringLiteral("run1"));
            QCOMPARE(eval("z"), (std::vector<double>{101, 201}));
        }
    }

    // (Feusz, Veusz #593) a plotter's data expression carries the errors
    // of the datasets in it when it works value by value
    void expressionErrors() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("X"), QVariantList{1, 2, 3}, QVariantList{0.1, 0.1, 0.1});
        ci.SetData(QStringLiteral("Y"), QVariantList{1, 2, 4}, {}, QVariantList{-0.1, -0.2, -0.3},
                   QVariantList{0.3, 0.3, 0.3});
        ci.SetData(QStringLiteral("P"), QVariantList{5, 6, 7});
        QStringList log;
        const auto near = [](const Column& c, std::vector<double> want) {
            if (c.size() != want.size())
                return false;
            for (size_t i = 0; i < c.size(); ++i)
                if (std::abs(c[i] - want[i]) > 1e-9)
                    return false;
            return true;
        };
        auto eval = [&](const char* e) {
            return evaluateDataset1D(doc, QString::fromLatin1(e), log);
        };
        // shifted: the errors as they were
        auto d = eval("X+1");
        QVERIFY(d && d->serr() && near(*d->serr(), {0.1, 0.1, 0.1}));
        QVERIFY(near(d->data(), {2, 3, 4}));
        d = eval("Y+1");
        QVERIFY(d && !d->serr() && d->perr() && d->nerr());
        QVERIFY(near(*d->perr(), {0.3, 0.3, 0.3}));
        QVERIFY(near(*d->nerr(), {-0.1, -0.2, -0.3}));
        // scaled, turned over, in a function of each value
        d = eval("-2*X");
        QVERIFY(d && near(*d->serr(), {0.2, 0.2, 0.2}));
        d = eval("-Y");
        QVERIFY(near(*d->perr(), {0.1, 0.2, 0.3}) && near(*d->nerr(), {-0.3, -0.3, -0.3}));
        d = eval("X**2");
        QVERIFY(near(*d->serr(), {0.2, 0.4, 0.6}));
        d = eval("log(X)");
        QVERIFY(d && d->serr() && std::abs((*d->serr())[1] - 0.05) < 1e-3);
        // two datasets in quadrature; a dataset without errors adds none
        d = eval("X+P");
        QVERIFY(near(*d->serr(), {0.1, 0.1, 0.1}));
        d = eval("X - X");
        QVERIFY(near(*d->serr(), {0, 0, 0}));
        // filtered: the filter's own datasets carry nothing
        d = eval("X[P>5]*10");
        QVERIFY(d && near(d->data(), {20, 30}) && near(*d->serr(), {1, 1}));
        // others as in Veusz: no errors
        for (const char* e : {"cumsum(X)", "X>1", "P+1", "sort(X)"}) {
            d = eval(e);
            QVERIFY2(d && !d->serr() && !d->perr() && !d->nerr(), e);
        }
        // a tuple still gives its own
        d = eval("(X, 0.5*X)");
        QVERIFY(d && near(*d->serr(), {0.5, 1, 1.5}));
    }

    // plan §6: expressions of untrusted documents only compute
    void bindingValues() {
        // (Feusz, colour design §2) a binding's Values as an expression:
        // numbers, or texts
        Document doc;
        CommandInterface ci(doc);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("/page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("/page1/graph1"));
        ci.Add(QStringLiteral("binding"));
        const Widget* b = doc.resolveWidget(nullptr, QStringLiteral("/page1/graph1/binding1"));
        QVERIFY(b);
        const auto reads = [&](const QString& v) {
            ci.Set(QStringLiteral("/page1/graph1/binding1/values"), v);
            return binding::readValues(doc, *b);
        };
        binding::ValuesReading r = reads(QStringLiteral("linspace(0, 1, 3)"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::Expression));
        QCOMPARE(r.values, (QStringList{QStringLiteral("0"), QStringLiteral("0.5"), QStringLiteral("1")}));
        r = reads(QStringLiteral("['red', 'blue']"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::Expression));
        QCOMPARE(r.values, (QStringList{QStringLiteral("red"), QStringLiteral("blue")}));
        // (an untrusted document's must pass the allow-list)
        r = reads(QStringLiteral("__import__('os').getcwd()"));
        QVERIFY2(r.problem.contains(QLatin1String("unsafe")), qPrintable(r.problem));
        // (not an expression: a text)
        r = reads(QStringLiteral("dark red"));
        QCOMPARE(int(r.kind), int(binding::ValuesKind::Text));
        QCOMPARE(r.values, QStringList{QStringLiteral("dark red")});
    }

    void untrusted() {
        QCOMPARE(untrustedError(QStringLiteral("sqrt(abs(x)) + sum(x)*pi")), QStringLiteral("evaluated"));
        QCOMPARE(untrustedError(QStringLiteral("where(x > 1, x, nan)")), QStringLiteral("evaluated"));
        for (const char* bad : {"__import__('os')", "x.tofile('f')", "(lambda: 1)()",
                                "[i for i in x]", "load('f.npy')", "9**9**9", "1 << 10**9",
                                "eval('1')", "open('f')", "f'{x}'", "vectorize(abs)(x)",
                                "sum(*x)", "getattr(x, 'size')"}) {
            const QString msg = untrustedError(QString::fromLatin1(bad));
            QVERIFY2(msg.contains(QLatin1String("unsafe")), qPrintable(QString::fromLatin1(bad) + QStringLiteral(": ") + msg));
        }
        // definitions are checked too, and modules outside the allow-list
        // are not imported
        Document doc;
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("function"), QStringLiteral("g(x)"), QStringLiteral("x.sum()"));
        ci.AddCustom(QStringLiteral("import"), QStringLiteral("os"), QStringLiteral("system"));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("1"), {}, {}, {}, true);
        const QString log = doc.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
        QVERIFY2(log.contains(QLatin1String("Unsafe definition 'g'")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("Did not import 'system' from module 'os'")), qPrintable(log));

        // a trusted document may use all of Python, as in Veusz
        doc.setTrusted(true);
        ci.SetDataExpression(QStringLiteral("t"), QStringLiteral("g(array([1, 2]))"), {}, {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("t")), (Column{3}));

        // Veusz #606: a lambda's or a comprehension's variable named as a
        // dataset is that variable, not the dataset; elsewhere it is
        ci.SetDataExpression(QStringLiteral("x"), QStringLiteral("999"), {}, {}, {}, true);
        ci.SetDataExpression(QStringLiteral("b"), QStringLiteral("(lambda x: x)(1)"), {}, {}, {},
                             true);
        QCOMPARE(valuesOf(doc, QStringLiteral("b")), (Column{1}));
        ci.SetDataExpression(QStringLiteral("c"), QStringLiteral("[x + 1 for x in x]"), {}, {},
                             {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("c")), (Column{1000}));
        ci.SetDataExpression(QStringLiteral("d"), QStringLiteral("(lambda q: q + x)(1)"), {}, {},
                             {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{1000}));
    }

    // texts by language, in an untrusted document too: a dict of texts
    // only there
    void untrustedLang() {
        Document doc;
        const auto text = [&](const char* expr) {
            return expressionEvaluator()->evaluateText(doc, QString::fromLatin1(expr));
        };
        QCOMPARE(text("LANG({'default': 'hello'})"), QStringLiteral("hello"));
        QCOMPARE(text("LANG({'default': 'a' 'b', 'xx': 'c'})"), QStringLiteral("ab"));
        for (const char* bad :
             {"{'default': 'hello'}", "str({1: 2})", "LANG({'default': [0]*10})", "LANG({**x})",
              "LANG({'default': {'a': 'b'}})", "LANG({x: 'a'})", "len({'a': 'b'})",
              "[{'a': 'b'}]*2", "LANG(opts={'default': open('f')})"})
            QVERIFY2(text(bad).startsWith(QLatin1String("* Evaluation error")), bad);
        doc.setTrusted(true);
        QCOMPARE(text("LANG({'default': 'he' + 'llo'})"), QStringLiteral("hello"));
    }

    // names of datasets in a text are text; the length of an untrusted
    // expression is that written, not that with the datasets put in
    void substitutionTexts() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1., 2.});
        const auto value = [&](const char* expr) {
            ci.SetDataExpression(QStringLiteral("e"), QString::fromLatin1(expr), {}, {}, {}, true);
            return valuesOf(doc, QStringLiteral("e"));
        };
        QCOMPARE(value("x + len('a x b')"), (Column{6, 7}));
        QCOMPARE(value("x + len(\"a `x` b\")"), (Column{8, 9}));
        QCOMPARE(value("`x` + len('it\\'s x ')"), (Column{8, 9}));
        QCOMPARE(value("(lambda q: q + len('a `x` b'))(x)"), (Column{8, 9}));

        doc.setTrusted(false);
        const auto sum = [](int n) {
            return QStringLiteral("sum([") + QStringLiteral("x,").repeated(n) + QStringLiteral("])");
        };
        // (took longer than the 10 s allowed with the sanitizers, before
        // the checks of the expression ran without the profile hook)
        const Column long2000 = value(sum(2000).toLatin1().constData());
        QVERIFY2(!long2000.empty(),
                 qPrintable(doc.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'))));
        QCOMPARE(long2000, (Column{2000, 4000}));
        const QString longer = sum(6000);
        value(longer.toLatin1().constData());
        const QString log = doc.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
        QVERIFY2(log.contains(QLatin1String("too long")), qPrintable(log));
    }

    // review 9eb892f #1: an untrusted document cannot compute for ever or
    // fill the memory: each evaluation has a deadline, and results that
    // would be too large are refused before they are made
    void untrustedLimits() {
        QElapsedTimer timer;
        timer.start();
        for (const char* bad :
             {"max(range(10**18))", "sum(range(10**15))", "ones(10**11)", "'a'*10**11",
              "[1]*10**10", "outer(arange(1e5), arange(1e5))", "arange(1e12)",
              "linspace(0, 1, 10**10)", "tile(x, 10**9)", "zeros((10**5, 10**5))",
              "repeat(x, 10**10)", "arange(4e6)[:, None] + arange(4e6)",
              "histogram(x, bins=10**10)[0]", "array(x, 'O') * 10", "'%s' % x",
              "int(1e300)", "123456789012345678901234567890 + x",
              // dtypes, given in either way
              "array([1, 2], 'O')", "array([1, 2], dtype='O')", "zeros(2, [('a', 'O')])",
              "zeros(3000, dtype='S100000')", "zeros(3000, 'S100000')",
              "zeros(4, '(1000,1000,10)f8')", "array(['a'*100000]*100000)",
              // arguments by name
              "outer(a=arange(1e5), b=arange(1e5))", "outer(arange(1e5), b=arange(1e5))",
              "tile(A=x, reps=10**9)", "arange(5, stop=1e12)", "zeros_like(x, shape=10**10)",
              "clip(arange(4e6)[:, None], a_min=arange(4e6), a_max=None)",
              // numpy's integers
              "[0]*int64(50000000)", "int64(50000000)*'a'", "repeat(arange(1e5), int64(1000))",
              // lists of lists, indexing, and Python's own functions
              "[[0]*4000000]*4000000", "array([[0]*4000]*4000)",
              "arange(4e6)[:, None][:, zeros(4000000, int)]",
              "max(arange(4e6)[:, None], arange(4e6))",
              "sum([arange(4e6)[:, None], arange(4e6)])",
              "[arange(4e6)[:, None]] == [arange(4e6)]",
              "ones((2000000, 2)) @ ones((2, 2000000))"}) {
            const QString msg = untrustedError(QString::fromLatin1(bad));
            QVERIFY2(msg != QLatin1String("evaluated"), bad);
        }
        // ints beyond 63 bits become floats, as numpy's would overflow
        QCOMPARE(untrustedError(QStringLiteral("x + 2**62*2**62*2**62")), QStringLiteral("evaluated"));
        // (and what computes in reasonable time still does)
        for (const char* good : {"x*2", "sin(x) + mean(x)", "arange(10)[1:3] + 1",
                                 "linspace(0, 1, 2) + x", "where(x > 1, 2**10, 3)",
                                 "outer(x, x)[0]", "sum(range(10))*x",
                                 // (int and float are dtypes too)
                                 "zeros(2, int) + x", "array(x, int)", "array(x, dtype=float)",
                                 "zeros(shape=(2,), dtype='f8') + x", "outer(a=x, b=x)[1:, 0]",
                                 "[1, 2]*int64(3)", "arange(1, 10, step=2)", "x[x > 1]",
                                 "outer(x, x)[array([0, 1]), 1]", "histogram(x, 'auto')[0]",
                                 "histogram(x, bins=[0, 2, 4])[0]", "percentile(x, [5, 95])",
                                 "concatenate([x, x])", "sum([x, x])", "max(1, 2)*x",
                                 "interp(x, [0, 5], [0, 10])", "meshgrid(x, x)[0][0]"})
            QCOMPARE(untrustedError(QString::fromLatin1(good)), QStringLiteral("evaluated"));

        // the grids of 2D datasets
        {
            Document grids;
            CommandInterface c(grids);
            c.SetData2DXYFunc(QStringLiteral("big"), QVariantList{0, 1, 1e-5},
                              QVariantList{0, 1, 1e-5}, QStringLiteral("x+y"), true);
            QVERIFY(!grids.evaluationLog(QStringLiteral("big")).isEmpty());
            QVERIFY(grids.evaluationLog(QStringLiteral("big")).last().contains(
                QLatin1String("too large")));
            c.SetData(QStringLiteral("p"), QVariantList{0, 1e-5, 1});
            c.SetData2DExpressionXYZ(QStringLiteral("xyz"), QStringLiteral("p"),
                                     QStringLiteral("p"), QStringLiteral("p"), true);
            QVERIFY(!grids.evaluationLog(QStringLiteral("xyz")).isEmpty());
            QVERIFY(grids.evaluationLog(QStringLiteral("xyz")).last().contains(
                QLatin1String("too large")));
            c.SetData2DXYFunc(QStringLiteral("small"), QVariantList{0, 1, 0.5},
                              QVariantList{0, 1, 0.5}, QStringLiteral("x+y"), true);
            QVERIFY(grids.evaluationLog(QStringLiteral("small")).isEmpty());
        }

        // a plugin joining a dataset with itself again and again
        {
            Document joins;
            CommandInterface c(joins);
            c.SetDataRange(QStringLiteral("j0"), 1000, QVariantList{0, 1});
            for (int i = 1; i <= 14; ++i) {
                const QString from = QStringLiteral("j%1").arg(i - 1);
                c.DatasetPlugin(i % 2 ? QStringLiteral("Concatenate") : QStringLiteral("Interleave"),
                                {{QStringLiteral("ds_in"), QStringList{from, from}},
                                 {QStringLiteral("ds_out"), QStringLiteral("j%1").arg(i)}});
            }
            QCOMPARE(valuesOf(joins, QStringLiteral("j12")).size(), size_t(4096000));
            QCOMPARE(valuesOf(joins, QStringLiteral("j14")).size(), size_t(0));
            QVERIFY(joins.evaluationLog(QStringLiteral("j13")).join(QLatin1Char(' ')).contains(
                QLatin1String("too large")));
            joins.setTrusted(true);
            QCOMPARE(valuesOf(joins, QStringLiteral("j13")).size(), size_t(8192000));
        }

        // definitions cannot replace the guards
        {
            Document guards;
            CommandInterface c(guards);
            c.SetData(QStringLiteral("x"), QVariantList{1, 2});
            c.AddCustom(QStringLiteral("definition"), QStringLiteral("_B_(o, a, b)"),
                        QStringLiteral("7"));
            c.AddCustom(QStringLiteral("definition"), QStringLiteral("f(_B_)"),
                        QStringLiteral("_B_"));
            c.SetDataExpression(QStringLiteral("e"), QStringLiteral("x + 1"), {}, {}, {}, true);
            QCOMPARE(valuesOf(guards, QStringLiteral("e")), (Column{2, 3}));
            const QString log = guards.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
            QCOMPARE(log.count(QLatin1String("names starting with '_'")), 2);
        }

        // definitions that call each other 2**40 times meet the deadline
        Document doc;
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("f0(n)"), QStringLiteral("n"));
        for (int i = 1; i <= 40; ++i)
            ci.AddCustom(QStringLiteral("definition"), QStringLiteral("f%1(n)").arg(i),
                         QStringLiteral("f%1(n) + f%1(n)").arg(i - 1));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("f40(1)"), {}, {}, {}, true);
        QVERIFY(valuesOf(doc, QStringLiteral("e")).empty());
        const QString log = doc.evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
        QVERIFY2(log.contains(QLatin1String("longer than")), qPrintable(log));
        // ... and a trusted document has no limits
        doc.setTrusted(true);
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("f10(1)"), {}, {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("e")), (Column{1024}));
        QVERIFY2(timer.elapsed() < 15000, qPrintable(QString::number(timer.elapsed())));
    }

    // review 9eb892f #12: work on another thread stops when cancelled,
    // trusted evaluations included (they have no deadline)
    void cancellation() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("f0(n)"), QStringLiteral("n"));
        for (int i = 1; i <= 40; ++i)
            ci.AddCustom(QStringLiteral("definition"), QStringLiteral("f%1(n)").arg(i),
                         QStringLiteral("f%1(n) + f%1(n)").arg(i - 1));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("f40(1)"), {}, {}, {}, true);
        const auto copy = doc.snapshot();
        std::atomic<bool> cancel{false};
        std::shared_ptr<const Dataset> result;
        QElapsedTimer timer;
        timer.start();
        std::thread worker([&] {
            const CancelScope scope(&cancel);
            result = copy->evaluated(QStringLiteral("e"));
        });
        QTest::qWait(300);
        cancel = true;
        worker.join();
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
        const QString log = copy->evaluationLog(QStringLiteral("e")).join(QLatin1Char('\n'));
        QVERIFY2(log.contains(QLatin1String("cancelled")), qPrintable(log));
        // (without a scope, nothing is cancelled)
        QVERIFY(!cancellable());
        QVERIFY(!cancelRequested());

        // a constant being computed then is not lost afterwards
        Document constants;
        constants.setTrusted(true);
        CommandInterface c(constants);
        c.AddCustom(QStringLiteral("definition"), QStringLiteral("g0(n)"), QStringLiteral("n"));
        for (int i = 1; i <= 20; ++i)
            c.AddCustom(QStringLiteral("definition"), QStringLiteral("g%1(n)").arg(i),
                        QStringLiteral("g%1(n) + g%1(n)").arg(i - 1));
        c.AddCustom(QStringLiteral("constant"), QStringLiteral("big"), QStringLiteral("g20(1)"));
        c.SetDataExpression(QStringLiteral("e"), QStringLiteral("big + arange(2)"), {}, {}, {}, true);
        const auto first = constants.snapshot();
        {
            std::atomic<bool> stop{false};
            std::thread stopping([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                stop = true;
            });
            const CancelScope scope(&stop);
            first->evaluated(QStringLiteral("e"));
            stopping.join();
        }
        QCOMPARE(valuesOf(constants, QStringLiteral("e")), (Column{1048576, 1048577}));
    }

    // (plan 7.6) only what depends on a change is computed again
    void onlyDependentsComputed() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        ci.SetData(QStringLiteral("z"), QVariantList{7});
        const auto expr = [&](const char* name, const char* e) {
            ci.SetDataExpression(QString::fromLatin1(name), QString::fromLatin1(e), {}, {}, {}, true);
        };
        expr("a", "x*2");
        expr("b", "a+1"); // (through a)
        expr("c", "z*3");
        ci.DatasetPlugin(QStringLiteral("Extremes"),
                         {{QStringLiteral("ds_in"), QStringList{QStringLiteral("a")}},
                          {QStringLiteral("ds_min"), QStringLiteral("lo")},
                          {QStringLiteral("ds_max"), QStringLiteral("hi")}});
        ci.FilterDatasets(QStringLiteral("z>1"), {QStringLiteral("z")}, QString(),
                          QStringLiteral("_f"));
        const QStringList names{QStringLiteral("a"),  QStringLiteral("b"),  QStringLiteral("c"),
                                QStringLiteral("lo"), QStringLiteral("hi"), QStringLiteral("z_f")};
        const auto values = [&] {
            std::map<QString, std::shared_ptr<const Dataset>> out;
            for (const QString& n : names)
                out[n] = doc.evaluated(n);
            return out;
        };
        const auto kept = [&](const std::map<QString, std::shared_ptr<const Dataset>>& before) {
            QStringList out;
            for (const auto& [n, ds] : values())
                if (before.at(n) == ds)
                    out << n;
            return out;
        };
        auto before = values();
        QCOMPARE(kept(before).size(), names.size());
        ci.SetData(QStringLiteral("x"), QVariantList{3});
        QCOMPARE(kept(before), (QStringList{QStringLiteral("c"), QStringLiteral("z_f")}));
        QCOMPARE(valuesOf(doc, QStringLiteral("b")), Column{7});
        QCOMPARE(valuesOf(doc, QStringLiteral("hi")), Column{6});
        before = values();
        ci.SetData(QStringLiteral("z"), QVariantList{8});
        QCOMPARE(kept(before), (QStringList{QStringLiteral("a"), QStringLiteral("b"),
                                            QStringLiteral("hi"), QStringLiteral("lo")}));
        QCOMPARE(valuesOf(doc, QStringLiteral("z_f")), Column{8});
        doc.undo();
        QCOMPARE(valuesOf(doc, QStringLiteral("c")), Column{21});
        // tags change no values
        before = values();
        ci.TagDatasets(QStringLiteral("t"), QStringList{QStringLiteral("x")});
        QCOMPARE(kept(before).size(), names.size());
        // a definition, and a name that comes to exist
        expr("d", "k*x + later");
        QVERIFY(!doc.evaluationProblem(QStringLiteral("d")).isEmpty());
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("k"), QStringLiteral("10"));
        QVERIFY(!doc.evaluationProblem(QStringLiteral("d")).isEmpty());
        ci.SetData(QStringLiteral("later"), QVariantList{1});
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), Column{31});
        doc.applyOperation(OperationDatasetsSet::remove(QStringLiteral("later")));
        QVERIFY(!doc.evaluationProblem(QStringLiteral("d")).isEmpty());
        // a dataset of another kind under the same name
        ci.SetDataText(QStringLiteral("z"), QStringList{QStringLiteral("t")});
        QVERIFY(!doc.evaluationProblem(QStringLiteral("c")).isEmpty());
        // colours are not used by expressions
        before = values();
        ci.AddCustom(QStringLiteral("color"), QStringLiteral("mine"), QStringLiteral("#123456"));
        QCOMPARE(kept(before).size(), names.size());
    }

    // (plan §7.6) Variables: numbers with errors, texts and dates that
    // follow what they refer to
    // every command there is can be called from a script
    void commandsKnownToScripts() {
        QStringList missing;
        for (const QString& name : ScriptRunner::knownCommands()) {
            Document doc;
            doc.setTrusted(true);
            const LoadResult r = run(doc, QStringLiteral("for i in range(1):\n"
                                                         "    try:\n"
                                                         "        %1()\n"
                                                         "    except Exception as e:\n"
                                                         "        SetDataText('e', [str(e)])\n")
                                              .arg(name));
            QVERIFY2(r.ok, qPrintable(name + r.error));
            const auto* e = dynamic_cast<const DatasetText*>(doc.dataset(QStringLiteral("e")).get());
            if (e && e->data().at(0).contains(QStringLiteral("not supported")))
                missing << name;
        }
        QCOMPARE(missing.join(QLatin1Char(' ')), QStringLiteral("List"));
        Document doc;
        doc.setTrusted(true);
        const LoadResult r = run(doc, QStringLiteral("SetData('y', [float(i) for i in range(5)])\n"
                                                     "AddOperation('s', 'Statistics', {'data': 'y'},"
                                                     " update='manual')\n"
                                                     "RunOperation('s')\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(!doc.outOfDate(QStringLiteral("s")));
    }

    // (plan §7.6, D33) settings that follow variables
    void settingExpressions() {
        Document doc;
        doc.setTrusted(true);
        const auto load = [&](Document& d, const QString& script) {
            const auto r = loadCommandScript(d, script);
            return r.ok ? QString() : r.error;
        };
        QCOMPARE(load(doc, QStringLiteral("Add('page', name='page1')\n"
                                          "To('page1')\n"
                                          "Add('graph', name='graph1')\n"
                                          "To('graph1')\n"
                                          "Add('xy', name='xy1')\n")),
                 QString());
        CommandInterface ci(doc);
        const QString axis = QStringLiteral("/page1/graph1/x/");
        const QString xy = QStringLiteral("/page1/graph1/xy1/");
        const auto follow = [&](const QString& path, const char* expr) {
            try {
                ci.SetToExpression(path, QString::fromUtf8(expr));
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        const auto get = [&](const QString& path) { return ci.Get(path); };
        const auto problem = [&](const QString& path) {
            return doc.resolveSetting(nullptr, path)->expressionProblem();
        };
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 6});
        ci.SetVariable(QStringLiteral("limit"), 10);
        ci.SetVariable(QStringLiteral("tone"), QStringLiteral("red"), {}, QStringLiteral("text"));
        ci.SetVariable(QStringLiteral("wide"), QStringLiteral("2cm"), {}, QStringLiteral("text"));
        // a number, a distance (points), a colour, a whole number
        QCOMPARE(follow(axis + QStringLiteral("max"), "limit*1.5 + max(y)"), QString());
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 21.);
        QCOMPARE(follow(xy + QStringLiteral("markerSize"), "limit/4"), QString());
        QCOMPARE(get(xy + QStringLiteral("markerSize")).toString(), QStringLiteral("2.5pt"));
        QCOMPARE(follow(xy + QStringLiteral("PlotLine/color"), "tone"), QString());
        QCOMPARE(get(xy + QStringLiteral("PlotLine/color")).toString(), QStringLiteral("red"));
        QCOMPARE(follow(QStringLiteral("/page1/graph1/leftMargin"), "wide"), QString());
        QCOMPARE(get(QStringLiteral("/page1/graph1/leftMargin")).toString(), QStringLiteral("2cm"));
        QCOMPARE(follow(xy + QStringLiteral("thinfactor"), "limit/3"), QString());
        QCOMPARE(get(xy + QStringLiteral("thinfactor")).toInt(), 3);
        // it follows a change of a variable and of a dataset, and undo
        ci.SetVariable(QStringLiteral("limit"), 20);
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 36.);
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 8});
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 38.);
        doc.undo();
        doc.undo();
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 21.);
        ci.Set(axis + QStringLiteral("max"), 5.);
        QVERIFY(!doc.resolveSetting(nullptr, axis + QStringLiteral("max"))->state().expression);
        doc.undo();
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 21.);
        // switches, choices and lists; expressions that give a text
        const auto steps = doc.undoDescriptions().size();
        const auto shown = [&](const QString& path) {
            const Setting* s = doc.resolveSetting(nullptr, path);
            return s->expressionProblem().isEmpty() ? s->toUIText() : s->expressionProblem();
        };
        const auto becomes = [&](const QString& path, const char* expr) {
            const QString problem = follow(path, expr);
            return problem.isEmpty() ? shown(path) : problem;
        };
        ci.SetVariable(QStringLiteral("n"), 5);
        ci.SetVariable(QStringLiteral("style"), QStringLiteral("dotted"), {}, QStringLiteral("text"));
        ci.SetVariable(QStringLiteral("some"), QStringLiteral("1, 2.5"), {}, QStringLiteral("text"));
        const QString hide = xy + QStringLiteral("hide");
        const QString style = xy + QStringLiteral("PlotLine/style");
        const QString ticks = axis + QStringLiteral("MajorTicks/manualTicks");
        const QString rotate = axis + QStringLiteral("TickLabels/rotate");
        QCOMPARE(becomes(hide, "n > 3"), QStringLiteral("True"));
        QCOMPARE(becomes(style, "'dashed' if max(y) > 3 else 'solid'"), QStringLiteral("dashed"));
        QCOMPARE(becomes(ticks, "[0, n, n*2.5]"), QStringLiteral("0, 5, 12.5"));
        // ... which follow
        ci.SetVariable(QStringLiteral("n"), 2);
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 3});
        QCOMPARE(shown(hide), QStringLiteral("False"));
        QCOMPARE(shown(style), QStringLiteral("solid"));
        QCOMPARE(shown(ticks), QStringLiteral("0, 2, 5"));
        doc.undo();
        doc.undo();
        QCOMPARE(shown(style), QStringLiteral("dashed"));
        {
            Document copy;
            copy.setTrusted(true);
            QCOMPARE(load(copy, documentSaveText(doc)), QString());
            QCOMPARE(copy.resolveSetting(nullptr, style)->value().toString(), QStringLiteral("dashed"));
            QCOMPARE(copy.resolveSetting(nullptr, hide)->value(), QVariant(true));
            const QString old = documentSaveText(doc, {}, LinkedData::Linked, Dialect::Veusz);
            QVERIFY2(old.contains(QStringLiteral("[0.0, 5.0, 12.5])")), qPrintable(old));
            QVERIFY(old.contains(QStringLiteral("hide', True)")));
        }
        QCOMPARE(becomes(style, "style"), QStringLiteral("dotted"));
        QCOMPARE(becomes(ticks, "y"), QStringLiteral("1, 2, 6"));
        QCOMPARE(becomes(ticks, "y[y > 1]/2"), QStringLiteral("1, 3"));
        QCOMPARE(becomes(ticks, "some"), QStringLiteral("1, 2.5"));
        QCOMPARE(becomes(ticks, "n"), QStringLiteral("5"));
        QCOMPARE(becomes(rotate, "9*n"), QStringLiteral("45"));
        QCOMPARE(becomes(rotate, "90/2"), QStringLiteral("45"));
        QCOMPARE(becomes(xy + QStringLiteral("PlotLine/color"), "'blue' if n > 3 else 'red'"),
                 QStringLiteral("blue"));
        QCOMPARE(becomes(xy + QStringLiteral("markerSize"), "'2cm' if n > 3 else '1cm'"),
                 QStringLiteral("2cm"));
        QCOMPARE(becomes(axis + QStringLiteral("max"), "'Auto' if n > 3 else 5"), QStringLiteral("Auto"));
        ci.SetVariable(QStringLiteral("n"), 2);
        QCOMPARE(shown(axis + QStringLiteral("max")), QStringLiteral("5"));
        // what it cannot be: told, with what it can
        QVERIFY(becomes(style, "'wavy'").contains(QStringLiteral("choices: solid, dashed")));
        QVERIFY(becomes(style, "n").contains(QStringLiteral("choices: solid")));
        QVERIFY(becomes(style, "['solid', 'dashed']").contains(QStringLiteral("2 values")));
        QVERIFY(becomes(ticks, "['a', 'b']").contains(QStringLiteral("manualTicks")));
        QVERIFY(becomes(hide, "missing > 3").contains(QStringLiteral("missing")));
        QVERIFY(becomes(ticks, "arange(20000)").contains(QStringLiteral("10000 at most")));
        QVERIFY(becomes(axis + QStringLiteral("max"), "missing*2").contains(QStringLiteral("missing")));
        while (doc.undoDescriptions().size() > steps)
            doc.undo();
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 21.);
        // one linked to it, and one that follows the style sheet
        ci.SetToReference(axis + QStringLiteral("min"), QStringLiteral("../max"));
        QCOMPARE(get(axis + QStringLiteral("min")).toDouble(), 21.);
        ci.Set(axis + QStringLiteral("min"), QStringLiteral("Auto"));

        // saved, opened, copied for drawing
        const QString saved = documentSaveText(doc);
        QVERIFY(saved.contains(QStringLiteral("SetToExpression('max', 'limit*1.5 + max(y)')")));
        Document again;
        again.setTrusted(true);
        QCOMPARE(load(again, saved), QString());
        QCOMPARE(again.resolveSetting(nullptr, axis + QStringLiteral("max"))->value().toDouble(), 21.);
        QCOMPARE(documentSaveText(again).section(QLatin1Char('\n'), 3),
                 saved.section(QLatin1Char('\n'), 3));
        // Veusz reads the value it has now, Feusz the expression
        const QString veusz = documentSaveText(doc, {}, LinkedData::Linked, Dialect::Veusz);
        QVERIFY(veusz.contains(QStringLiteral("\nSet('max', 21.0)\n")));
        QVERIFY(veusz.contains(QStringLiteral("\nSet('color', 'red')\n")) ||
                veusz.contains(QStringLiteral("\nSet('PlotLine/color', 'red')\n")));
        QVERIFY(!veusz.contains(QStringLiteral("\nSetToExpression")));
        QVERIFY(feuszOnlyFeatures(doc).contains(axis + QStringLiteral("max")));
        Document fromVeusz;
        fromVeusz.setTrusted(true);
        QCOMPARE(load(fromVeusz, veusz), QString());
        QCOMPARE(fromVeusz.resolveSetting(nullptr, axis + QStringLiteral("max"))
                     ->state().expression.value_or(QString()),
                 QStringLiteral("limit*1.5 + max(y)"));

        // renaming a variable or a dataset changes the expressions; where
        // each is used is known
        QCOMPARE(int(datasetReferences(doc, QStringLiteral("y")).size()), 2); // (yData too)
        QVERIFY(referencedDatasets(doc, {}).count(QStringLiteral("y")));
        ci.RenamePart(QStringLiteral("limit"), QStringLiteral("top"));
        doc.applyOperation(datasetRenameOperation(doc, QStringLiteral("y"), QStringLiteral("z"), true));
        QCOMPARE(doc.resolveSetting(nullptr, axis + QStringLiteral("max"))->state().expression.value(),
                 QStringLiteral("top*1.5 + max(z)"));
        QCOMPARE(get(axis + QStringLiteral("max")).toDouble(), 21.);

        // no value: the default, and why
        ci.RemovePart(QStringLiteral("top"));
        QCOMPARE(get(axis + QStringLiteral("max")).toString(), QStringLiteral("Auto"));
        QVERIFY2(problem(axis + QStringLiteral("max")).contains(QStringLiteral("top")),
                 qPrintable(problem(axis + QStringLiteral("max"))));
        {
            EvaluationProblems problems;
            get(axis + QStringLiteral("max"));
            QCOMPARE(problems.messages().size(), 1);
            QVERIFY(problems.messages().at(0).contains(axis + QStringLiteral("max")));
        }
        QCOMPARE(follow(xy + QStringLiteral("PlotLine/color"), "3"), QString());
        QVERIFY(problem(xy + QStringLiteral("PlotLine/color")).contains(QStringLiteral("not a colour")));
        QCOMPARE(follow(axis + QStringLiteral("max"), "z"), QString());
        QVERIFY(!problem(axis + QStringLiteral("max")).isEmpty()); // (three values)
        // not every setting can, nor nothing
        QVERIFY(follow(axis + QStringLiteral("label"), "wide").contains(QStringLiteral("cannot follow")));
        QVERIFY(!follow(axis + QStringLiteral("max"), " ").isEmpty());

        // a plot does not feed back into a calculation
        ci.SetVariable(QStringLiteral("back"), QStringLiteral("SETTING('/page1/graph1/x/max')"));
        QVERIFY(!doc.variableValue(QStringLiteral("back"))->ok);
        QVERIFY2(doc.variableValue(QStringLiteral("back"))->problem().contains(QStringLiteral("SETTING")),
                 qPrintable(doc.variableValue(QStringLiteral("back"))->problem()));
        // (through a dataset, which can as in Veusz: it ends)
        ci.SetDataExpression(QStringLiteral("loop"),
                             QStringLiteral("z*0 + SETTING('/page1/graph1/x/max')"), {}, {}, {}, true);
        QCOMPARE(follow(axis + QStringLiteral("max"), "max(loop)"), QString());
        get(axis + QStringLiteral("max"));

        // a document that is not trusted computes no more than others
        Document safe;
        QCOMPARE(load(safe, saved), QString());
        ci.SetVariable(QStringLiteral("limit"), 1);
        CommandInterface sci(safe);
        sci.SetToExpression(axis + QStringLiteral("max"),
                            QStringLiteral("__import__('os').getpid()"));
        QVERIFY(!safe.resolveSetting(nullptr, axis + QStringLiteral("max"))->expressionProblem().isEmpty());
        sci.SetToExpression(axis + QStringLiteral("max"), QStringLiteral("limit*2"));
        QCOMPARE(sci.Get(axis + QStringLiteral("max")).toDouble(), 20.);
    }

    void variables() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const auto text = [&](const char* name) {
            return ci.GetVariable(QLatin1String(name), QStringLiteral("text")).toString();
        };
        const auto value = [&](const char* name) { return ci.GetVariable(QLatin1String(name)); };
        const auto problem = [&](const char* name) {
            return doc.variableValue(QLatin1String(name))->problem();
        };
        ci.SetVariable(QStringLiteral("g"), 9.81, QStringLiteral("0.02"));
        QCOMPARE(value("g").toDouble(), 9.81);
        QCOMPARE(ci.GetVariable(QStringLiteral("g"), QStringLiteral("error")).toDouble(), 0.02);
        QCOMPARE(text("g"), QStringLiteral("9.810 \u00b1 0.020"));
        // an expression of a dataset and other variables, with their errors
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 6});
        ci.SetVariable(QStringLiteral("m"), QStringLiteral("mean(y)"));
        ci.SetVariable(QStringLiteral("p"), QStringLiteral("2*g + m"));
        QCOMPARE(value("m").toDouble(), 3.);
        QVERIFY(ci.GetVariable(QStringLiteral("m"), QStringLiteral("error")).isNull());
        QCOMPARE(value("p").toDouble(), 22.62);
        QVERIFY(std::abs(ci.GetVariable(QStringLiteral("p"), QStringLiteral("error")).toDouble() -
                         0.04) < 1e-9);
        // in a dataset, a function, a label and a 2D dataset
        ci.SetDataExpression(QStringLiteral("d"), QStringLiteral("y*g_serr + `m`"), {}, {}, {},
                             true);
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{3.02, 3.04, 3.12}));
        // (its error is every point's)
        const auto withErrors = [&] {
            QStringList log;
            return evaluateDataset1D(doc, QStringLiteral("y*g"), log);
        };
        QVERIFY(withErrors()->serr());
        QVERIFY(std::abs(withErrors()->serr()->at(2) - 0.12) < 1e-9);
        QStringList log;
        ExpressionEvaluator* ev = expressionEvaluator();
        QCOMPARE(ev->evaluateFunction(doc, QStringLiteral("m*x"), QStringLiteral("x"), {1, 2}, log),
                 (Column{3, 6}));
        // (x of a function is its own, whatever variable there is)
        ci.SetVariable(QStringLiteral("x"), 100);
        QCOMPARE(ev->evaluateFunction(doc, QStringLiteral("m*x"), QStringLiteral("x"), {1, 2}, log),
                 (Column{3, 6}));
        QCOMPARE(ev->evaluateFunction(doc, QStringLiteral("m*t"), QStringLiteral("t"), {1, 2}, log,
                                      {{QStringLiteral("m"), 5.}}),
                 (Column{5, 10}));
        QCOMPARE(ev->evaluateText(doc, QStringLiteral("g")), text("g"));
        QCOMPARE(ev->evaluateText(doc, QStringLiteral("m + 1")), QStringLiteral("4.0"));
        ci.SetData2DXYFunc(QStringLiteral("z"), QVariantList{0, 1, 1}, QVariantList{0, 1, 1},
                           QStringLiteral("m*x+y"), true);
        QCOMPARE(dynamic_cast<const Dataset2D&>(*doc.evaluated(QStringLiteral("z"))).rows().at(1),
                 (Column{1, 4}));
        // what depends on a change follows it, and undo
        ci.SetData(QStringLiteral("y"), QVariantList{2, 4, 12});
        QCOMPARE(value("p").toDouble(), 25.62);
        QCOMPARE(valuesOf(doc, QStringLiteral("d")).at(0), 6.04);
        doc.undo();
        QCOMPARE(value("p").toDouble(), 22.62);

        // a text with values in it, and dates
        ci.SetVariable(QStringLiteral("note"), QStringLiteral("g is %{{ g }}%"), {},
                       QStringLiteral("text"));
        QCOMPARE(text("note"), QStringLiteral("g is ") + text("g"));
        ci.SetVariable(QStringLiteral("start"), QStringLiteral("2026-12-25"), {},
                       QStringLiteral("date"));
        ci.SetVariable(QStringLiteral("stop"), QStringLiteral("start + 3600*12"), {},
                       QStringLiteral("date"));
        QCOMPARE(text("start"), QStringLiteral("2026-12-25"));
        QCOMPARE(value("stop").toString(), QStringLiteral("2026-12-25T12:00:00"));
        ci.SetVariable(QStringLiteral("stop"), QStringLiteral("start"), {}, QStringLiteral("date"),
                       QStringLiteral("%VDY"));
        QCOMPARE(text("stop"), QStringLiteral("2026"));
        // the format given, and large and small numbers
        ci.SetVariable(QStringLiteral("p"), QStringLiteral("2*g"), {}, QStringLiteral("number"),
                       QStringLiteral("%.1f"));
        QCOMPARE(text("p"), QStringLiteral("19.6 \u00b1 0.0"));
        ci.SetVariable(QStringLiteral("big"), QStringLiteral("1.234e8"), 2e6);
        QCOMPARE(text("big"), QStringLiteral("(1.234 \u00b1 0.020)\u00d710^{8}"));
        ci.SetVariable(QStringLiteral("big"), QStringLiteral("1234.5"), 78);
        QCOMPARE(text("big"), QStringLiteral("1230 \u00b1 80"));

        // problems are told, and passed on; never old values
        ci.SetVariable(QStringLiteral("bad"), QStringLiteral("y*2"));
        QVERIFY2(problem("bad").contains(QLatin1String("3 values")), qPrintable(problem("bad")));
        ci.SetVariable(QStringLiteral("worse"), QStringLiteral("bad + 1"));
        QVERIFY2(problem("worse").contains(QLatin1String("Variable 'bad'")),
                 qPrintable(problem("worse")));
        QVERIFY_THROWS_EXCEPTION(Error, value("worse"));
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("y*bad"), {}, {}, {}, true);
        QVERIFY(doc.evaluationLog(QStringLiteral("e")).join(QString())
                    .contains(QLatin1String("Variable 'bad'")));
        QVERIFY(ev->evaluateText(doc, QStringLiteral("bad")).contains(QLatin1String("error")));
        ci.SetVariable(QStringLiteral("bad"), QStringLiteral("note"));
        QVERIFY2(problem("bad").contains(QLatin1String("does not give a number")),
                 qPrintable(problem("bad")));
        // circles, also through datasets
        ci.SetVariable(QStringLiteral("bad"), QStringLiteral("worse"));
        QVERIFY2(problem("bad").contains(QLatin1String("depends on itself")),
                 qPrintable(problem("bad")));
        ci.SetVariable(QStringLiteral("bad"), QStringLiteral("sum(e)"));
        QVERIFY2(problem("bad").contains(QLatin1String("depends on itself")) ||
                     problem("bad").contains(QLatin1String("Variable 'bad'")),
                 qPrintable(problem("bad")));
        ci.SetVariable(QStringLiteral("bad"), 1);
        QCOMPARE(value("worse").toDouble(), 2.);
        QCOMPARE(valuesOf(doc, QStringLiteral("e")), (Column{1, 2, 6}));

        // names: one part's
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetVariable(QStringLiteral("y"), 1));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetData(QStringLiteral("g"), QVariantList{1}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetVariable(QStringLiteral("lambda"), 1));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetVariable(QStringLiteral("a_serr"), 1));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetVariable(QStringLiteral("a b"), 1));
        QVERIFY_THROWS_EXCEPTION(Error, ci.AddCustom(QStringLiteral("constant"), QStringLiteral("g"),
                                                     QStringLiteral("1"), QStringLiteral("append")));
        QVERIFY_THROWS_EXCEPTION(Error, doc.applyOperation(datasetRenameOperation(
                                            doc, QStringLiteral("y"), QStringLiteral("g"), true)));
        // (a variable takes the place of an old definition of its name)
        ci.AddCustom(QStringLiteral("constant"), QStringLiteral("k"), QStringLiteral("1"),
                     QStringLiteral("append"));
        ci.SetVariable(QStringLiteral("k"), 2);
        QVERIFY(doc.customs(CustomKind::Definition).empty());
        doc.undo();
        QCOMPARE(doc.customs(CustomKind::Definition).size(), size_t(1));
    }

    // Variables in folders, in data scopes, renamed, saved and read
    void variablesNamed() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run/y"), QVariantList{1, 2});
        ci.SetVariable(QStringLiteral("fit/a"), 3, 0.5);
        ci.SetVariable(QStringLiteral("b"), QStringLiteral("fit.a*2"));
        ci.SetDataExpression(QStringLiteral("d"), QStringLiteral("run.y*fit.a"), {}, {}, {}, true);
        ci.SetVariable(QStringLiteral("t"), QStringLiteral("a = %{{ fit.a }}%"), {},
                       QStringLiteral("text"));
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Set(QStringLiteral("dataScope"), QStringLiteral("run"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("xy1/yData"), QStringLiteral("y*b"));
        ci.Add(QStringLiteral("function"));
        ci.Set(QStringLiteral("function1/function"), QStringLiteral("fit.a*x"));
        ci.Add(QStringLiteral("label"));
        ci.Set(QStringLiteral("label1/label"), QStringLiteral("%{{ fit.a }}% and %{{ b }}%"));
        QCOMPARE(ci.GetVariable(QStringLiteral("b")).toDouble(), 6.);
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{3, 6}));
        {
            const ExpressionWidgetScope scope(*ci.currentWidget());
            QStringList log;
            QCOMPARE(evaluateDataset1D(doc, QStringLiteral("y*b"), log)->data(), (Column{6, 12}));
        }
        // where they are used
        QStringList where;
        for (const DatasetReference& r : datasetReferences(doc, QStringLiteral("fit/a")))
            where << r.where;
        where.sort();
        QCOMPARE(where, (QStringList{QStringLiteral("/page1/graph1/function1/function"),
                                     QStringLiteral("/page1/graph1/label1/label"),
                                     QStringLiteral("dataset d"), QStringLiteral("variable b"),
                                     QStringLiteral("variable t")}));
        where.clear();
        for (const DatasetReference& r : datasetReferences(doc, QStringLiteral("b")))
            where << r.where;
        where.sort();
        QCOMPARE(where, (QStringList{QStringLiteral("/page1/graph1/label1/label"),
                                     QStringLiteral("/page1/graph1/xy1/yData")}));

        const auto check = [](Document& d, const QString& name, double b) {
            CommandInterface c(d);
            QCOMPARE(c.GetVariable(name).toDouble(), b);
            QCOMPARE(valuesOf(d, QStringLiteral("d")), (Column{3, 6}));
            QCOMPARE(c.GetVariable(QStringLiteral("t")).toString(),
                     QStringLiteral("a = 3.0 \u00b1 0.5"));
        };
        // (Feusz' file, and Veusz' with the values for it)
        const QString saved = documentSaveText(doc);
        QVERIFY2(saved.contains(QLatin1String("SetVariable('fit/a', '3', error='0.5')")),
                 qPrintable(saved));
        for (const Dialect dialect : {Dialect::Feusz, Dialect::Veusz}) {
            const QString text = documentSaveText(doc, {}, LinkedData::Linked, dialect);
            Document again;
            const LoadResult r = loadCommandScript(again, text, {}, true);
            QVERIFY2(r.ok && r.warnings.isEmpty(), qPrintable(r.warnings.join(u'\n')));
            QCOMPARE(documentSaveText(again).section(u'\n', 3), saved.section(u'\n', 3));
            check(again, QStringLiteral("b"), 6);
        }
        QString veusz = documentSaveText(doc, {}, LinkedData::Linked, Dialect::Veusz);
        veusz.remove(QRegularExpression(QStringLiteral("(?m)^#feusz.*\n")));
        QVERIFY(!veusz.contains(QLatin1String("SetVariable")) &&
                !veusz.contains(QLatin1String("fit.a")));
        QVERIFY2(veusz.contains(QLatin1String("AddCustom('constant', 'fit_a', '3.0')")),
                 qPrintable(veusz));
        QVERIFY(veusz.contains(QLatin1String("Set('function', 'fit_a*x')")));
        QVERIFY(veusz.contains(QStringLiteral("Set('label', '3.0 \u00b1 0.5 and 6.0 \u00b1 1.0')")));
        QVERIFY(feuszOnlyFeatures(doc).contains(QStringLiteral("variable fit/a")));

        // renamed with what refers to it, in one step
        ci.RenamePart(QStringLiteral("fit/a"), QStringLiteral("slope"));
        check(doc, QStringLiteral("b"), 6);
        QCOMPARE(ci.Get(QStringLiteral("function1/function")).toString(), QStringLiteral("slope*x"));
        QCOMPARE(ci.Get(QStringLiteral("label1/label")).toString(),
                 QStringLiteral("%{{ slope }}% and %{{ b }}%"));
        ci.RenamePart(QStringLiteral("b"), QStringLiteral("new/b"));
        QCOMPARE(ci.Get(QStringLiteral("xy1/yData")).toString(), QStringLiteral("y*`new/b`"));
        doc.undo();
        doc.undo();
        QCOMPARE(documentSaveText(doc).section(u'\n', 3), saved.section(u'\n', 3));
        // (and a dataset, with the variables that use it)
        ci.SetVariable(QStringLiteral("m"), QStringLiteral("mean(run.y)"));
        doc.applyOperation(
            datasetRenameOperation(doc, QStringLiteral("run/y"), QStringLiteral("v"), true));
        QCOMPARE(doc.variable(QStringLiteral("m"))->value, QStringLiteral("mean(v)"));
        ci.RemovePart(QStringLiteral("m"));
        QCOMPARE(ci.GetParts(), (QStringList{QStringLiteral("b"), QStringLiteral("fit/a"),
                                             QStringLiteral("t")}));
        // the worker threads' copy has their values
        const auto copy = doc.snapshot();
        QCOMPARE(copy->variableValue(QStringLiteral("b"))->number, 6.);
    }

    // The limits of documents that are not trusted hold in variables
    void variablesUntrusted() {
        Document doc;
        CommandInterface ci(doc);
        for (const char* expr : {"__import__('os').getcwd()", "ones(10**9).sum()", "9**9**9",
                                 "(1).__class__", "open('x')"}) {
            ci.SetVariable(QStringLiteral("a"), QLatin1String(expr));
            QVERIFY2(!doc.variableValue(QStringLiteral("a"))->ok, expr);
            QVERIFY2(!doc.variableValue(QStringLiteral("a"))->log.isEmpty(), expr);
        }
        ci.SetVariable(QStringLiteral("a"), QStringLiteral("sqrt(4)*2"));
        QCOMPARE(doc.variableValue(QStringLiteral("a"))->number, 4.);
        // (a variable is a number of an expression, not a way around it)
        ci.SetVariable(QStringLiteral("n"), QStringLiteral("5000"));
        QStringList log;
        QVERIFY_THROWS_EXCEPTION(Error, expressionEvaluator()->evaluateFunction(
                                            doc, QStringLiteral("n**n**n*x"), QStringLiteral("x"),
                                            {1}, log));
        QCOMPARE(expressionEvaluator()->evaluateText(doc, QStringLiteral("a")), QStringLiteral("4"));
    }

    // (plan §7.6, step 4) Operations: what they make, following their inputs or
    // run by hand and then out of date, renamed, undone, saved
    void operations() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ExpressionEvaluator* ev = expressionEvaluator();
        const auto number = [](const Document& d, const char* name) {
            const auto v = d.variableValue(QLatin1String(name));
            return v && v->ok ? v->number : std::numeric_limits<double>::quiet_NaN();
        };
        const auto text = [&](const char* expr) {
            return ev->evaluateText(doc, QLatin1String(expr));
        };
        const auto refused = [&](const std::function<void()>& f) {
            try {
                f();
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        const auto name = [](const char* s) { return QString::fromLatin1(s); };
        ci.SetData(name("y"), QVariantList{1, 2, 3, 4});
        ci.AddOperation(name("s"), name("Statistics"), {{name("data"), name("y")}});
        QCOMPARE(number(doc, "s/mean"), 2.5);
        QCOMPARE(number(doc, "s/n"), 4.);
        QCOMPARE(number(doc, "s/median"), 2.5);
        QCOMPARE(number(doc, "s/q1"), 1.75);
        QVERIFY(qFuzzyCompare(number(doc, "s/std"), std::sqrt(5. / 3)));
        QVERIFY(qFuzzyCompare(doc.variableValue(name("s/mean"))->error, std::sqrt(5. / 12)));
        ci.SetVariable(name("twice"), name("2*s.mean"));
        QCOMPARE(number(doc, "twice"), 5.);
        QCOMPARE(text("s.mean"), QStringLiteral("2.5 \u00b1 0.6"));
        QVERIFY(text("SUMMARY(s)").contains(QLatin1String("median = 2.5")));
        QVERIFY(text("s + 1").contains(QLatin1String("not defined")));
        // it follows, and gives no old values if it fails
        ci.SetData(name("y"), QVariantList{2, 4, 6, 8});
        QCOMPARE(number(doc, "twice"), 10.);
        QVERIFY(!doc.outOfDate(name("s")));
        ci.SetDataExpression(name("y"), name("1/undefined"), {}, {}, {}, true);
        QVERIFY(std::isnan(number(doc, "twice")));
        QVERIFY2(doc.variableValue(name("twice"))->problem().contains(QLatin1String("undefined")),
                 qPrintable(doc.variableValue(name("twice"))->problem()));
        doc.undo();
        QCOMPARE(number(doc, "twice"), 10.);
        // one value has no spread
        ci.SetData(name("one"), QVariantList{3});
        ci.AddOperation(name("t"), name("Statistics"), {{name("data"), name("one")}});
        QCOMPARE(number(doc, "t/mean"), 3.);
        QVERIFY(std::isnan(doc.variableValue(name("t/mean"))->error));
        QVERIFY(doc.variableValue(name("t/std"))->problem().contains(QLatin1String("did not give")));
        // weighted by errors
        ci.SetData(name("w"), QVariantList{1, 3}, QVariantList{1, 2});
        ci.AddOperation(name("t"), name("Statistics"),
                        {{name("data"), name("w")}, {name("weighted"), true}});
        QCOMPARE(number(doc, "t/mean"), 1.4);
        QCOMPARE(doc.variableValue(name("t/mean"))->error, std::sqrt(0.8));

        // what it makes is changed with it alone
        QVERIFY(refused([&] { ci.SetVariable(name("s/mean"), 1); }).contains(QLatin1String("'s'")));
        QVERIFY(refused([&] { ci.RemovePart(name("s/mean")); }).contains(QLatin1String("'s'")));
        QVERIFY(refused([&] { ci.RenamePart(name("s/mean"), name("m")); })
                    .contains(QLatin1String("'s'")));
        QVERIFY(!refused([&] { ci.AddOperation(name("u"), name("Nothing")); }).isEmpty());
        QVERIFY(refused([&] {
                    ci.AddOperation(name("u"), name("Statistics"), {{name("dta"), 1}});
                }).contains(QLatin1String("'dta'")));
        ci.SetVariable(name("u/mean"), 1);
        QVERIFY(refused([&] {
                    ci.AddOperation(name("u"), name("Statistics"), {{name("data"), name("y")}});
                }).contains(QLatin1String("already")));
        QVERIFY(!doc.part(name("u")) && !doc.part(name("u/n")));
        ci.RemovePart(name("u/mean"));

        // datasets: Filter, Histogram, a plugin
        ci.SetData(name("x"), QVariantList{10, 20, 30, 40});
        ci.AddOperation(name("big"), name("Filter"),
                        {{name("expr"), name("y > 2*twice/5")},
                         {name("datasets"), QVariantList{name("x"), name("y")}}});
        QCOMPARE(valuesOf(doc, name("big/x")), (Column{30, 40}));
        QCOMPARE(valuesOf(doc, name("big/y")), (Column{6, 8}));
        QVERIFY(refused([&] { ci.SetData(name("big/x"), QVariantList{1}); })
                    .contains(QLatin1String("'big'")));
        ci.AddOperation(name("h"), name("Histogram"),
                        {{name("expr"), name("big.x")}, {name("bins"), 2}});
        QCOMPARE(valuesOf(doc, name("h/values")), (Column{1, 1}));
        ci.AddOperation(name("p"), name("Multiply"),
                        {{name("ds_in"), name("x")}, {name("factor"), 3.}}, name("manual"));
        QVERIFY(doc.outOfDate(name("p")));
        QVERIFY(doc.evaluationProblem(name("p/out")).contains(QLatin1String("not been calculated")));
        QCOMPARE(ci.RunOperation(), QStringList{name("p")});
        QCOMPARE(valuesOf(doc, name("p/out")), (Column{30, 60, 90, 120}));
        QVERIFY(!doc.outOfDate(name("p")));

        // by hand: kept until it is run again, and what uses it is as old
        ci.AddOperation(name("m"), name("Statistics"), {{name("data"), name("x")}}, name("manual"));
        ci.RunOperation(name("m"));
        ci.AddOperation(name("m2"), name("Statistics"), {{name("data"), name("[m.mean, 1]")}});
        QVERIFY(!doc.outOfDate(name("m2")));
        ci.SetData(name("other"), QVariantList{1});
        QVERIFY(!doc.outOfDate(name("m")));
        ci.SetData(name("x"), QVariantList{10, 20, 30, 80});
        QVERIFY(doc.outOfDate(name("m")) && doc.outOfDate(name("m2")));
        QCOMPARE(number(doc, "m/mean"), 25.);
        {
            OutOfDateWatch watch(doc);
            text("m2.max + 1");
            QCOMPARE(watch.names(), (QStringList{name("m"), name("m2")}));
        }
        doc.undo();
        QVERIFY(!doc.outOfDate(name("m")) && !doc.outOfDate(name("m2")));
        doc.redo();
        ci.RunOperation(name("m"));
        QCOMPARE(number(doc, "m/mean"), 35.);
        QVERIFY(!doc.outOfDate(name("m2")));
        // (other settings: out of date too; a failed run keeps the old one)
        ci.SetData(name("x"), QVariantList{});
        QVERIFY(refused([&] { ci.RunOperation(name("m")); }).contains(QLatin1String("no values")));
        QCOMPARE(number(doc, "m/mean"), 35.);
        doc.undo();

        // renamed with what refers to it, which leaves it up to date
        ci.Add(name("page"), {{name("name"), name("pg")}});
        ci.To(name("/pg"));
        ci.Add(name("label"), {{name("name"), name("l")},
                               {name("label"), name("%{{ m.mean }}% %{{ SUMMARY(m) }}%")}});
        ci.RenamePart(name("m"), name("res/m"));
        QCOMPARE(doc.resolveSetting(nullptr, name("/pg/l/label"))->value().toString(),
                 name("%{{ res.m.mean }}% %{{ SUMMARY(`res/m`) }}%"));
        QCOMPARE(doc.analysis(name("m2"))->settings.value(name("data")).toString(),
                 name("[res.m.mean, 1]"));
        QVERIFY(!doc.part(name("m/mean")) && doc.part(name("res/m/mean")));
        QVERIFY(!doc.outOfDate(name("res/m")) && !doc.outOfDate(name("m2")));
        doc.undo();
        QVERIFY(doc.part(name("m/mean")) && !doc.outOfDate(name("m")));
        doc.redo();
        doc.applyOperation(datasetRenameOperation(doc, name("x"), name("time"), true));
        QVERIFY(!doc.outOfDate(name("res/m")));
        QCOMPARE(doc.analysis(name("res/m"))->settings.value(name("data")).toString(), name("time"));
        // (a filter's outputs keep their names)
        QCOMPARE(valuesOf(doc, name("big/x")), (Column{30, 80}));

        // saved, and read again the same
        ci.AddOperation(name("p"), name("Multiply"),
                        {{name("ds_in"), name("time")}, {name("factor"), 3.}}, name("manual"));
        ci.RunOperation(name("p"));
        ci.SetData(name("time"), QVariantList{1, 2, 3, 4});
        for (const Dialect dialect : {Dialect::Feusz, Dialect::Veusz}) {
            const QString saved = documentSaveText(doc, {}, LinkedData::Linked, dialect);
            Document again;
            const LoadResult r = loadCommandScript(again, saved, {}, true);
            QVERIFY2(r.warnings.isEmpty(), qPrintable(r.warnings.join(u'\n') + saved));
            QCOMPARE(number(again, "res/m/mean"), 35.);
            QVERIFY(again.outOfDate(name("res/m")) && again.outOfDate(name("p")));
            QVERIFY(!again.outOfDate(name("s")));
            QCOMPARE(valuesOf(again, name("p/out")), (Column{30, 60, 90, 240}));
            QCOMPARE(valuesOf(again, name("big/x")), (Column{3, 4}));
            QCOMPARE(number(again, "twice"), 10.);
            QCOMPARE(documentSaveText(again).section(u'\n', 3), documentSaveText(doc).section(u'\n', 3));
            if (dialect == Dialect::Veusz) {
                // (Veusz reads the values)
                Document veusz;
                QString plain;
                for (const QString& l : saved.split(u'\n'))
                    if (!l.startsWith(QLatin1String("#feusz:")))
                        plain += l + u'\n';
                loadCommandScript(veusz, plain, {}, true);
                QCOMPARE(valuesOf(veusz, name("big/x")), (Column{3, 4}));
                QVERIFY(plain.contains(QLatin1String("AddCustom('constant', 's_mean', '5.0')")));
                QVERIFY(feuszOnlyFeatures(doc).contains(name("operation s")));
            }
        }
        // removed with what it makes
        ci.RemovePart(name("big"));
        QVERIFY(!doc.dataset(name("big/x")));
        doc.undo();
        QCOMPARE(valuesOf(doc, name("big/x")), (Column{3, 4}));
    }

    // A dataset plugin that also gives values, as variables of an operation
    void operationOfPlugin() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        QVERIFY(!expressionEvaluator()->datasetPlugins().empty());
        const LoadResult loaded = python::runCommandScript(
            doc,
            QStringLiteral("import feusz_datasetplugin as p, feusz_plugin_field as pf\n"
                           "class Both(p.DatasetPlugin):\n"
                           "    menu = ('Test', 'Both')\n"
                           "    name = 'BothTest'\n"
                           "    def __init__(self):\n"
                           "        self.fields = [pf.FieldDataset('ds_in', 'Input'),\n"
                           "                       pf.FieldDataset('ds_out', 'Output')]\n"
                           "    def getDatasets(self, fields):\n"
                           "        self.o = p.Dataset1D(fields['ds_out'])\n"
                           "        self.v = p.Constant('total')\n"
                           "        return [self.o, self.v]\n"
                           "    def updateDatasets(self, fields, helper):\n"
                           "        d = helper.getDataset(fields['ds_in'])\n"
                           "        self.o.update(data=d.data*2)\n"
                           "        self.v.update(d.data.sum(), err=0.5)\n"
                           "p.datasetpluginregistry.append(Both)\n"),
            QString(), QString());
        QVERIFY2(loaded.error.isEmpty(), qPrintable(loaded.error + loaded.details));
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        ci.AddOperation(QStringLiteral("b"), QStringLiteral("BothTest"),
                        {{QStringLiteral("ds_in"), QStringLiteral("x")}});
        QCOMPARE(valuesOf(doc, QStringLiteral("b/out")), (Column{2, 4}));
        QCOMPARE(doc.variableValue(QStringLiteral("b/total"))->number, 3.);
        QCOMPARE(doc.variableValue(QStringLiteral("b/total"))->error, 0.5);
        // one that cannot be read is told of, and the others work
        const LoadResult broken = python::runCommandScript(
            doc,
            QStringLiteral("import feusz_datasetplugin as p\n"
                           "class Broken(p.DatasetPlugin):\n"
                           "    name = 'BrokenTest'\n"
                           "    def __init__(self):\n"
                           "        raise ValueError('no such file')\n"
                           "p.datasetpluginregistry.append(Broken)\n"),
            QString(), QString());
        QVERIFY2(broken.error.isEmpty(), qPrintable(broken.error + broken.details));
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        ci.AddOperation(QStringLiteral("b2"), QStringLiteral("BothTest"),
                        {{QStringLiteral("ds_in"), QStringLiteral("x")}});
        QCOMPARE(valuesOf(doc, QStringLiteral("b2/out")), (Column{2, 4}));
        const auto reason = [&](const char* kind) {
            try {
                ci.AddOperation(QStringLiteral("b3"), QLatin1String(kind), {});
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        QVERIFY2(reason("BrokenTest").contains(QLatin1String("no such file")),
                 qPrintable(reason("BrokenTest")));
        QCOMPARE(reason("Nothing"), QStringLiteral("There is no kind of operation 'Nothing'"));
        QVERIFY(!python::runCommandScript(doc,
                                          QStringLiteral("import feusz_datasetplugin as p\n"
                                                         "p.datasetpluginregistry.pop()\n"),
                                          QString(), QString())
                     .error.size());
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        QVERIFY_THROWS_EXCEPTION(Error, ci.DatasetPlugin(QStringLiteral("BothTest"),
                                                         {{QStringLiteral("ds_in"), QStringLiteral("x")},
                                                          {QStringLiteral("ds_out"), QStringLiteral("o")}}));
    }

    // Points of one dataset have errors of their own: in differences of
    // neighbours they add up, and where one is used twice it is one error
    void errorsOfPoints() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("y"), QVariantList{1, 2, 4, 8}, QVariantList{0.3, 0.4, 0.3, 0.4});
        const auto errors = [&](const char* expr) {
            QStringList log;
            const auto ds = evaluateDataset1D(doc, QLatin1String(expr), log);
            return ds && ds->serr() ? *ds->serr() : Column{};
        };
        const auto near = [](const Column& got, const Column& wanted) {
            bool ok = got.size() == wanted.size();
            for (size_t i = 0; ok && i < got.size(); ++i)
                ok = std::abs(got[i] - wanted[i]) < 1e-9;
            if (!ok)
                for (double g : got)
                    qWarning("%g", g);
            return ok;
        };
        QVERIFY(near(errors("y[1:] - y[:-1]"), {0.5, 0.5, 0.5}));
        QVERIFY(near(errors("y - y[0]"), {0, 0.5, std::hypot(0.3, 0.3), 0.5}));
        QVERIFY(near(errors("(y*2)[1:] - y[:-1]"), {std::hypot(0.8, 0.3), std::hypot(0.6, 0.4),
                                                  std::hypot(0.8, 0.3)}));
        QVERIFY(near(errors("y[1:] + y[1:]"), {0.8, 0.6, 0.8}));
        QVERIFY(near(errors("y - y"), {0, 0, 0, 0}));
        QVERIFY(near(errors("y[y > 3] - y[0]"), {std::hypot(0.3, 0.3), 0.5}));
        // in a function, of what it is called with; with a variable
        ci.SetFunction(QStringLiteral("steps"), QStringLiteral("(x[1:] - x[:-1])*k"),
                       {QStringLiteral("x")}, {{QStringLiteral("k"), QStringLiteral("2")}});
        QVERIFY(near(errors("steps(y)"), {1, 1, 1}));
        QVERIFY(near(errors("steps(y, k=1) + y[1:]"), {std::hypot(0.8, 0.3), std::hypot(0.6, 0.4),
                                                      std::hypot(0.8, 0.3)}));
        ci.SetVariable(QStringLiteral("c"), 1.0, QStringLiteral("0.5"));
        QVERIFY(near(errors("y[y > 3*c]*1 + c"), {std::hypot(0.3, 0.5), std::hypot(0.4, 0.5)}));
        doc.setTrusted(false);
        QVERIFY(near(errors("y[1:] - y[:-1]"), {0.5, 0.5, 0.5}));
        QVERIFY(near(errors("sqrt((y[1:] - y[:-1])**2)"), {0.5, 0.5, 0.5}));
        doc.setTrusted(true);
        ci.SetVariable(QStringLiteral("step"), QStringLiteral("y[1] - y[0]"));
        QVERIFY(std::abs(doc.variableValue(QStringLiteral("step"))->error - 0.5) < 1e-9);
        // errors that differ up and down
        ci.SetData(QStringLiteral("u"), QVariantList{1, 2, 4}, {}, QVariantList{0.3, 0.3, 0.3},
                   QVariantList{-0.4, -0.4, -0.4});
        QStringList log;
        const auto ds = evaluateDataset1D(doc, QStringLiteral("u[1:] - u[:-1]"), log);
        QVERIFY(ds && ds->perr() && ds->nerr());
        QVERIFY(near(*ds->perr(), {0.5, 0.5}));
        QVERIFY(near(*ds->nerr(), {-0.5, -0.5}));
    }

    // (plan §7.6, step 3) Functions
    void functions() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ExpressionEvaluator* ev = expressionEvaluator();
        QStringList log;
        const auto line = [&](const char* expr, const Column& x) {
            return ev->evaluateFunction(doc, QLatin1String(expr), QStringLiteral("x"), x, log);
        };
        const auto fails = [&](const char* expr) {
            try {
                line(expr, {1, 2});
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        ci.SetVariable(QStringLiteral("fit/a"), 2, 0.5);
        ci.SetFunction(QStringLiteral("fit/line"), QStringLiteral("a*x + b"), {},
                       {{QStringLiteral("a"), QStringLiteral("fit.a")}, {QStringLiteral("b"), 1}},
                       {{QStringLiteral("x"), QVariantList{0, QStringLiteral("2*fit.a")}}});
        // alone, called, with other parameters, within an expression
        QCOMPARE(line("fit.line", {1, 2}), (Column{3, 5}));
        QCOMPARE(line("fit.line(x)", {1, 2}), (Column{3, 5}));
        QCOMPARE(line("fit.line(x, b=0) - fit.line(0)", {1, 2}), (Column{1, 3}));
        QCOMPARE(line("`fit/line`(x + 1, a=1)", {1, 2}), (Column{3, 4}));
        // ... which a fit gives
        QCOMPARE(ev->evaluateFunction(doc, QStringLiteral("fit.line"), QStringLiteral("x"), {1, 2},
                                      log, {{QStringLiteral("a"), 10.}}),
                 (Column{11, 21}));
        // (a function of x drawn as x(y))
        QCOMPARE(ev->evaluateFunction(doc, QStringLiteral("fit.line"), QStringLiteral("y"), {1}, log),
                 (Column{3}));
        QVERIFY(fails("fit.line(x, 2)").contains(QLatin1String("by name")));
        QVERIFY(fails("fit.line(x, c=2)").contains(QLatin1String("no parameter 'c'")));
        QVERIFY(fails("fit.line()").contains(QLatin1String("needs x")));
        // its parameters follow the variables; one that fails says so
        ci.SetVariable(QStringLiteral("fit/a"), 3, 0.5);
        QCOMPARE(line("fit.line", {1, 2}), (Column{4, 7}));
        ci.SetVariable(QStringLiteral("fit/a"), QStringLiteral("nothing"));
        QVERIFY2(fails("fit.line").contains(QLatin1String("fit/a")), qPrintable(fails("fit.line")));
        doc.undo();
        // of datasets, variables and other functions; in datasets
        ci.SetData(QStringLiteral("xs"), QVariantList{0, 10});
        ci.SetData(QStringLiteral("ys"), QVariantList{0, 100});
        ci.SetFunction(QStringLiteral("between"), QStringLiteral("interp(x, xs, ys) + fit.line(0)"));
        QCOMPARE(line("between", {5}), (Column{51}));
        ci.SetDataExpression(QStringLiteral("d"), QStringLiteral("between(xs/2)"), {}, {}, {}, true);
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{1, 51}));
        ci.SetFunction(QStringLiteral("fit/line"), QStringLiteral("x + 2"));
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{2, 52}));
        doc.undo();
        QCOMPARE(valuesOf(doc, QStringLiteral("d")), (Column{1, 51}));
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("fit.line(2)"));
        QCOMPARE(ci.GetVariable(QStringLiteral("v")).toDouble(), 7.);
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("fit.line"));
        QVERIFY(doc.variableValue(QStringLiteral("v"))->problem().contains(
            QLatin1String("is a function")));
        // errors go through a function: of what it is called with, what it
        // names, and what the parameters it has are (3 +- 0.5 here)
        ci.SetVariable(QStringLiteral("t"), 4, 0.1);
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("fit.line(t)"));
        QVERIFY(std::abs(ci.GetVariable(QStringLiteral("v"), QStringLiteral("error")).toDouble() -
                         std::hypot(0.3, 4 * 0.5)) < 1e-9);
        // (a parameter that is given has the error it is given with)
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("fit.line(t, a=3)"));
        QVERIFY(std::abs(ci.GetVariable(QStringLiteral("v"), QStringLiteral("error")).toDouble() -
                         0.3) < 1e-9);
        ci.SetFunction(QStringLiteral("off"), QStringLiteral("x + 10*t"));
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("off(1)"));
        QVERIFY(std::abs(ci.GetVariable(QStringLiteral("v"), QStringLiteral("error")).toDouble() -
                         1) < 1e-9);
        // circles
        ci.SetFunction(QStringLiteral("p"), QStringLiteral("q(x)"));
        ci.SetFunction(QStringLiteral("q"), QStringLiteral("p(x)"));
        QVERIFY(fails("p").contains(QLatin1String("depends on itself")));
        ci.SetVariable(QStringLiteral("v"), QStringLiteral("p(1)"));
        QVERIFY(!doc.variableValue(QStringLiteral("v"))->ok);

        // two variables: by their names, else in the order of the alphabet
        const auto grid = [&](const char* expr, const char* a, const char* b) {
            return ev->evaluateGrid(doc, QLatin1String(expr),
                                    {{QLatin1String(a), {1, 2}}, {QLatin1String(b), {10, 20}}}, 1, 2,
                                    log);
        };
        ci.SetFunction(QStringLiteral("s"), QStringLiteral("y - x"),
                       QVariantList{QStringLiteral("x"), QStringLiteral("y")});
        QCOMPARE(grid("s", "x", "y"), (Column{9, 18}));
        QCOMPARE(grid("s", "z", "x"), (Column{-9, -18}));
        QVERIFY(fails("s").contains(QLatin1String("runs over x, y")));
        ci.SetData2DXYFunc(QStringLiteral("z2"), QVariantList{0, 1, 1}, QVariantList{0, 1, 1},
                           QStringLiteral("s(x, y)"), true);
        QCOMPARE(dynamic_cast<const Dataset2D&>(*doc.evaluated(QStringLiteral("z2"))).rows().at(1),
                 (Column{1, 0}));
        // coordinates
        ci.SetFunction(QStringLiteral("circle"), QVariantList{QStringLiteral("r*cos(t)"),
                                                              QStringLiteral("r*sin(t)")},
                       QVariantList{QStringLiteral("t")}, {{QStringLiteral("r"), 2}},
                       {{QStringLiteral("t"), QVariantList{0, QStringLiteral("2*pi")}}});
        const auto points = ev->evaluatePoints(doc, QStringLiteral("circle"),
                                               {{QStringLiteral("t"), {0}}}, 2, log);
        QCOMPARE(points.size(), size_t(2));
        QCOMPARE(points[0], (Column{2}));
        QCOMPARE(points[1], (Column{0}));
        QCOMPARE(ev->evaluatePoints(doc, QStringLiteral("u, 2*u, 3"), {{QStringLiteral("u"), {1, 2}}},
                                    3, log),
                 (std::vector<Column>{{1, 2}, {2, 4}, {3, 3}}));
        QVERIFY_THROWS_EXCEPTION(Error, ev->evaluatePoints(doc, QStringLiteral("circle"),
                                                           {{QStringLiteral("t"), {0}}}, 3, log));
        QVERIFY(functionNamed(doc, QStringLiteral(" circle ")) != nullptr);
        QVERIFY(functionNamed(doc, QStringLiteral("fit.line(x, a=(1))")) != nullptr);
        QVERIFY(!functionNamed(doc, QStringLiteral("fit.line(x) + (1)")));
        QCOMPARE(*functionDomain(doc, *doc.function(QStringLiteral("circle")), QStringLiteral("t")).max,
                 2 * std::acos(-1.));

        // what cannot be one
        for (const QVariantList& over :
             {QVariantList{}, QVariantList{QStringLiteral("x"), QStringLiteral("x")},
              QVariantList{QStringLiteral("a b")}, QVariantList{QStringLiteral("lambda")}})
            QVERIFY_THROWS_EXCEPTION(
                Error, ci.SetFunction(QStringLiteral("bad"), QStringLiteral("1"), over));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetFunction(QStringLiteral("bad"), QVariantList{1, 1, 1, 1}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetFunction(QStringLiteral("bad"), 1, {}, {},
                                                       {{QStringLiteral("t"), QVariantList{0, 1}}}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetFunction(QStringLiteral("xs"), 1));
        QCOMPARE(ci.GetParts(QStringLiteral("function")).size(), 7);
        Function f;
        f.exprs = {QStringLiteral("amp*exp(-(x/tau)**2) + fit.a + 1e5 + xs + k(where=c)")};
        QCOMPARE(unknownNames(doc, f), (QStringList{QStringLiteral("amp"), QStringLiteral("tau"),
                                                    QStringLiteral("k"), QStringLiteral("c")}));
        // old definitions as parts
        const auto old = definitionPart(QStringLiteral("f(x, a)"), QStringLiteral("a*x"));
        QCOMPARE(std::get<Function>(*old).over, (QStringList{QStringLiteral("x"), QStringLiteral("a")}));
        QVERIFY(!definitionPart(QStringLiteral("f(*x)"), QStringLiteral("x")));
    }

    // EQ(): functions as formulas
    void equations() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        const auto eq = [&](const char* expr) {
            return expressionEvaluator()->evaluateText(doc, QLatin1String(expr));
        };
        ci.SetVariable(QStringLiteral("fit/a"), 2.3142, 0.04);
        ci.SetVariable(QStringLiteral("fit/b"), -0.4512, 0.02);
        ci.SetFunction(QStringLiteral("fit/line"), QStringLiteral("a*x + b"), {},
                       {{QStringLiteral("a"), QStringLiteral("fit.a")},
                        {QStringLiteral("b"), QStringLiteral("fit.b")}});
        QCOMPARE(eq("EQ(fit.line)"), QStringLiteral("y = 2.31x \u2212 0.451"));
        QCOMPARE(eq("EQ(fit.line, 'symbols')"), QStringLiteral("y = ax + b"));
        QCOMPARE(eq("fit.line"), eq("EQ(fit.line)"));
        ci.SetFunction(QStringLiteral("t"), QStringLiteral("a*x + b"), {},
                       {{QStringLiteral("a"), 2}, {QStringLiteral("b"), -3}}, {}, false,
                       QStringLiteral("v = {a}t + {b} {unit}"));
        QCOMPARE(eq("EQ(t)"), QStringLiteral("v = 2t \u2212 3 {unit}"));
        QCOMPARE(eq("EQ(t, 'symbols')"), QStringLiteral("v = at + b {unit}"));
        struct {
            const char* expr;
            const char16_t* shown;
        } const cases[] = {
            {"x**2 - 2*x*c", u"x^{2} \u2212 2xc"},
            {"-x**2", u"\u2212x^{2}"},
            {"(-x)**2", u"(\u2212x)^{2}"},
            {"(x + 1)*(x - 1)", u"(x + 1)(x \u2212 1)"},
            {"x - (c - 1)", u"x \u2212 (c \u2212 1)"},
            {"x + -c", u"x \u2212 c"},
            {"x - -c", u"x + c"},
            {"2*3*x", u"2\u00d73x"},
            {"x*2", u"x\u00d72"},
            {"amp*exp(-(x - x_0)**2/(2*sigma**2))",
             u"amp\u00b7e^{\u2212\\frac{(x \u2212 x_{0})^{2}}{2{\\sigma}^{2}}}"},
            {"sqrt(x + 1)", u"\u221a\\overline{x + 1}"},
            {"x**0.5", u"\u221a\\overline{x}"},
            {"x**(1/3)", u"x^{\\frac{1}{3}}"},
            {"(x**2)**3", u"(x^{2})^{3}"},
            {"sin(x)**2 + cos(2*x)", u"sin^{2}(x) + cos(2x)"},
            {"log(x)/log10(x)", u"\\frac{ln(x)}{log_{10}(x)}"},
            {"1.5e-7*x", u"1.5\u00d710^{\u22127}x"},
            {"1e5*x", u"10^{5}x"},
            {"pi*x", u"{\\pi}x"},
            {"1*x + 1", u"x + 1"},
            {"abs(x)/T_max_k", u"\\frac{|x|}{T_{max, k}}"},
            {"numpy.exp(x)", u"e^{x}"},
            // (none is known: the expression as it is)
            {"where(x > 0, x, 0)", u"where(x > 0, x, 0)"},
            {"x if x_1 else 0", u"x if x\\_1 else 0"},
        };
        for (const auto& c : cases) {
            ci.SetFunction(QStringLiteral("f"), QLatin1String(c.expr), {},
                           {{QStringLiteral("c"), 1}, {QStringLiteral("x_0"), 1},
                            {QStringLiteral("sigma"), 1}, {QStringLiteral("amp"), 1},
                            {QStringLiteral("T_max_k"), 1}, {QStringLiteral("x_1"), 1}});
            QCOMPARE(eq("EQ(f, 'symbols')"), QStringLiteral("y = ") + QString::fromUtf16(c.shown));
        }
        const QVariantList xy{QStringLiteral("x"), QStringLiteral("y")};
        ci.SetFunction(QStringLiteral("f"), QStringLiteral("x*y"), xy);
        QCOMPARE(eq("EQ(f)"), QStringLiteral("z = xy"));
        ci.SetFunction(QStringLiteral("f"), QStringLiteral("x**2 + y**2 - 1"), xy, {}, {}, true);
        QCOMPARE(eq("EQ(f)"), QStringLiteral("x^{2} + y^{2} \u2212 1 = 0"));
        ci.SetFunction(QStringLiteral("f"), QVariantList{QStringLiteral("cos(t)"),
                                                         QStringLiteral("t")},
                       QVariantList{QStringLiteral("t")});
        QCOMPARE(eq("EQ(f)"), QStringLiteral("x = cos(t), y = t"));
        ci.SetFunction(QStringLiteral("f_1"), QStringLiteral("t/2"),
                       QVariantList{QStringLiteral("t")});
        QCOMPARE(eq("EQ(f_1)"), QStringLiteral("f_{1}(t) = \\frac{t}{2}"));
        // an old definition too
        ci.AddCustom(QStringLiteral("definition"), QStringLiteral("g(x)"), QStringLiteral("3*x"),
                     QStringLiteral("append"));
        QCOMPARE(eq("EQ(g)"), QStringLiteral("y = 3x"));
        QVERIFY(eq("EQ(3)").contains(QLatin1String("needs a function")));
    }

    // Functions in data scopes, renamed, saved and read, also by Veusz
    void functionsNamed() {
        Document doc;
        doc.setTrusted(true);
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run/x"), QVariantList{1, 2});
        ci.SetData(QStringLiteral("run/k"), QVariantList{7, 7});
        ci.SetVariable(QStringLiteral("k"), 2);
        ci.SetVariable(QStringLiteral("fit/b"), 1);
        ci.SetFunction(QStringLiteral("fit/line"), QStringLiteral("a*x*k + fit.b"), {},
                       {{QStringLiteral("a"), QStringLiteral("k")}},
                       {{QStringLiteral("x"), QVariantList{QStringLiteral("k"), QVariant()}}});
        ci.SetFunction(QStringLiteral("twice"), QStringLiteral("2*fit.line(x, a=c)"), {},
                       {{QStringLiteral("c"), 3}}, {}, false, QStringLiteral("y = {c}"));
        ci.SetFunction(QStringLiteral("helix"),
                       QVariantList{QStringLiteral("cos(t)"), QStringLiteral("sin(t)"),
                                    QStringLiteral("t")},
                       QVariantList{QStringLiteral("t")});
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Set(QStringLiteral("dataScope"), QStringLiteral("run"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("xy1/yData"), QStringLiteral("fit.line(x)"));
        ci.Add(QStringLiteral("function"));
        ci.Set(QStringLiteral("function1/function"), QStringLiteral("twice"));
        ci.Add(QStringLiteral("label"));
        ci.Set(QStringLiteral("label1/label"), QStringLiteral("%{{ EQ(twice) }}%"));
        QStringList log;
        const auto y = [&](const Document& d) {
            // (the function's own names are those at the top level)
            const DataScopeGuard scope(QStringLiteral("run"));
            return evaluateDataset1D(d, QStringLiteral("fit.line(x)"), log)->data();
        };
        QCOMPARE(y(doc), (Column{5, 9}));
        QCOMPARE(partInputs(doc, QStringLiteral("fit/line")),
                 (QStringList{QStringLiteral("fit/b"), QStringLiteral("k")}));

        // renamed: a parameter "a" is not the variable "a"
        ci.SetVariable(QStringLiteral("a"), 100);
        ci.RenamePart(QStringLiteral("a"), QStringLiteral("a2"));
        QCOMPARE(doc.function(QStringLiteral("fit/line"))->exprs.first(),
                 QStringLiteral("a*x*k + fit.b"));
        ci.RenamePart(QStringLiteral("fit/line"), QStringLiteral("model"));
        QCOMPARE(doc.function(QStringLiteral("twice"))->exprs.first(),
                 QStringLiteral("2*model(x, a=c)"));
        QCOMPARE(doc.resolveSetting(nullptr, QStringLiteral("/page1/graph1/xy1/yData"))
                     ->value().toString(),
                 QStringLiteral("model(x)"));
        ci.RenamePart(QStringLiteral("k"), QStringLiteral("gain"));
        const Function f = *doc.function(QStringLiteral("model"));
        QCOMPARE(f.exprs.first(), QStringLiteral("a*x*gain + fit.b"));
        QCOMPARE(f.params.at(QStringLiteral("a")), QStringLiteral("gain"));
        QCOMPARE(f.domain.at(QStringLiteral("x")).min, QStringLiteral("gain"));
        // (a name a function has for itself would hide it)
        QVERIFY_THROWS_EXCEPTION(Error,
                                 ci.RenamePart(QStringLiteral("gain"), QStringLiteral("a")));
        ci.RenamePart(QStringLiteral("model"), QStringLiteral("fit/line"));

        const QString saved = documentSaveText(doc);
        Document back;
        QVERIFY(loadCommandScript(back, saved, {}, true).ok);
        QVERIFY(back.parts() == doc.parts());
        back.setTrusted(true);
        QCOMPARE(y(back), (Column{5, 9}));
        QVERIFY(feuszOnlyFeatures(doc).contains(QStringLiteral("function helix")));

        // for Veusz: the functions written out
        const QString veusz = documentSaveText(doc, {}, LinkedData::Linked, Dialect::Veusz);
        Document plain;
        plain.setTrusted(true);
        QVERIFY(loadCommandScript(plain,
                                  QString(veusz).remove(
                                      QRegularExpression(QStringLiteral("(?m)^#feusz.*\n"))),
                                  {}, true)
                    .ok);
        QVERIFY(plain.parts().empty());
        const QString fn = plain.resolveSetting(nullptr, QStringLiteral("/page1/graph1/function1/"
                                                                        "function"))
                               ->value().toString();
        QCOMPARE(expressionEvaluator()->evaluateFunction(plain, fn, QStringLiteral("x"), {1, 2}, log),
                 (Column{14, 26}));
        QCOMPARE(expressionEvaluator()->evaluateFunction(plain, QStringLiteral("fit_line(x)"),
                                                         QStringLiteral("x"), {1, 2}, log),
                 (Column{5, 9}));
        QCOMPARE(plain.resolveSetting(nullptr, QStringLiteral("/page1/graph1/label1/label"))
                     ->value().toString(),
                 QStringLiteral("y = 3"));
        Document restored;
        restored.setTrusted(true);
        QVERIFY(loadCommandScript(restored, veusz, {}, true).ok);
        QVERIFY(restored.parts() == doc.parts());
        QVERIFY(restored.customs(CustomKind::Definition).empty());
    }

    void functionsUntrusted() {
        Document doc;
        CommandInterface ci(doc);
        QStringList log;
        const auto call = [&](const char* expr) {
            return expressionEvaluator()->evaluateFunction(doc, QLatin1String(expr),
                                                           QStringLiteral("x"), {1, 2}, log);
        };
        ci.SetVariable(QStringLiteral("v"), 3);
        ci.SetData(QStringLiteral("d"), QVariantList{1, 2});
        ci.SetFunction(QStringLiteral("f"), QStringLiteral("a*x**2 + v"), {},
                       {{QStringLiteral("a"), QStringLiteral("sum(d)")}});
        QCOMPARE(call("f"), (Column{6, 15}));
        QCOMPARE(call("f(x, a=1) + 1"), (Column{5, 8}));
        for (const char* body : {"__import__('os').getcwd()", "x.__class__", "ones(10**9).sum()",
                                 "9**9**9", "open('x')", "(lambda: x)()", "f(x)", "d(x)",
                                 "[f][0](x)", "x._DS_('v', 'data')"}) {
            ci.SetFunction(QStringLiteral("bad"), QLatin1String(body));
            QVERIFY_THROWS_EXCEPTION(Error, (call("bad(f)"), call("bad"), call("bad*0 + f(d(1))")));
        }
        // each calls the one before it many times: stopped at the deadline
        // or refused, not left to run
        ci.SetFunction(QStringLiteral("g0"), QStringLiteral("x + 1"));
        for (int i = 1; i <= 40; ++i)
            ci.SetFunction(QStringLiteral("g%1").arg(i),
                           QStringLiteral("g%1(x) + g%1(x + 1)").arg(i - 1));
        QVERIFY_THROWS_EXCEPTION(Error, call("g40"));
        QCOMPARE(expressionEvaluator()->evaluateText(doc, QStringLiteral("EQ(f, 'symbols')")),
                 QStringLiteral("y = ax^{2} + v"));
    }

    void pluginValuesOfDocuments() {
        // the results of a plugin belong to each document, and are made
        // again when what they depend on changes
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2});
        ci.DatasetPlugin(QStringLiteral("Multiply"),
                         {{QStringLiteral("ds_in"), QStringLiteral("x")},
                          {QStringLiteral("factor"), 2.0},
                          {QStringLiteral("ds_out"), QStringLiteral("y")}});
        const auto old = doc.snapshot();
        ci.SetData(QStringLiteral("x"), QVariantList{5});
        std::vector<std::thread> threads;
        std::atomic<int> wrong{0};
        for (int t = 0; t < 4; ++t)
            threads.emplace_back([&, t] {
                for (int i = 0; i < 50; ++i) {
                    const auto copy = t % 2 ? old->snapshot() : nullptr;
                    if (copy && valuesOf(*copy, QStringLiteral("y")) != Column{2, 4})
                        ++wrong;
                }
            });
        for (int i = 0; i < 50; ++i) {
            doc.setTrusted(i % 2); // (made again)
            if (valuesOf(doc, QStringLiteral("y")) != Column{10})
                ++wrong;
        }
        for (std::thread& t : threads)
            t.join();
        QCOMPARE(int(wrong), 0);
        QCOMPARE(valuesOf(*old, QStringLiteral("y")), (Column{2, 4}));
    }

    // "#feusz: " lines in a Python program: only document commands run
    void programFeuszComments() {
        Document doc;
        const LoadResult r = run(doc, restoreFeuszStatements(QStringLiteral(
            "text = '''\n"
            "#feusz: Set('/a', 1)\n"
            "'''\n"
            "#feusz: raise RuntimeError('run')\n"
            "#feusz: SetData('no', [1]); raise RuntimeError('run')\n"
            "#feusz: SetData('no', [len(text)])\n"
            "#feusz: #feusz: SetData('no', [1])\n"
            "#feusz: SetData('yes', [1])\n"
            "if True:\n"
            "#feusz: SetData('no', [1])\n"
            "    SetData('n', [len(text)])\n")));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(!doc.dataset(QStringLiteral("no")));
        QCOMPARE(valuesOf(doc, QStringLiteral("yes")), (Column{1}));
        QCOMPARE(valuesOf(doc, QStringLiteral("n")), (Column{22}));
    }

    // GetData in a Python program gives the values of expressions
    void programExpressions() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral(
            "SetData('x', [1, 2])\n"
            "SetDataExpression('y', 'x.sum() + x', linked=True)\n"
            "assert GetData('y')[0] == [4.0, 5.0], GetData('y')\n"));
        QVERIFY2(r.ok, qPrintable(r.error + r.details));
        QVERIFY(doc.isTrusted());
    }

    // Export, Print and Save are skipped, as in a plain command file
    void unsafe() {
        Document doc;
        const LoadResult r = run(doc, QStringLiteral("Add('page')\nExport('x.pdf')\n"));
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY(r.warnings.join(QLatin1Char('\n')).contains(QLatin1String("Export")));
    }

    // The datasets a dataset plugin reads, in its fields, are in use
    void pluginReferences() {
        Document doc;
        CommandInterface ci(doc);
        for (const char* n : {"x", "y", "unused"})
            ci.SetData(QLatin1String(n), QVariantList{1, 2});
        ci.DatasetPlugin(QStringLiteral("Add"), {{QStringLiteral("ds_in"), QStringLiteral("x")},
                                                 {QStringLiteral("ds_out"), QStringLiteral("o")},
                                                 {QStringLiteral("value"), 1.0}});
        const std::vector<DatasetReference> refs = datasetReferences(doc, QStringLiteral("x"));
        QCOMPARE(refs.size(), size_t(1));
        QVERIFY(!refs[0].changeable);
        QCOMPARE(referencedDatasets(doc), std::set<QString>{QStringLiteral("x")});
    }

    // error bars without data: no values, and said so
    void expressionWithoutData() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral(" "), QStringLiteral("[1, 2]"), {},
                             {}, true);
        QVERIFY(valuesOf(doc, QStringLiteral("e")).empty());
        QVERIFY(!doc.evaluationLog(QStringLiteral("e")).isEmpty());
    }
};

// The user's own packages: a new one, and one Feusz has itself (its own is
// used). Returns what is wrong.
static QString usersPackages() {
    QStandardPaths::setTestModeEnabled(true);
    QDir own(python::userPackagesDir());
    if (!own.absolutePath().contains(QLatin1String("test")) ||
        !QDir().mkpath(own.absolutePath()))
        return QStringLiteral("no folder for the test: ") + own.absolutePath();
    const auto remove = qScopeGuard([&] {
        own.removeRecursively();
        QDir().rmdir(QFileInfo(own.absolutePath()).path());
    });
    for (const char* name : {"feusz_users_package", "numpy"}) {
        QFile f(own.filePath(QLatin1String(name) + QStringLiteral(".py")));
        if (!f.open(QIODevice::WriteOnly) || f.write("value = 42\n") < 0)
            return f.errorString();
    }
    QString error;
    if (!python::initialize(&error))
        return error;
    Document doc;
    return python::runCommandScript(doc,
                                    QStringLiteral("import feusz_users_package, numpy\n"
                                                   "assert feusz_users_package.value == 42\n"
                                                   "assert not hasattr(numpy, 'value')\n"
                                                   "Add('page')\n"),
                                    QStringLiteral("a.fsz"), {})
        .error;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    // (homeProblems: start Python and say what is wrong)
    if (app.arguments().value(1) == QLatin1String("--start-python")) {
        QString error;
        if (python::initialize(&error))
            return 0;
        std::puts(qPrintable(error));
        return 3;
    }
    if (app.arguments().value(1) == QLatin1String("--numpy")) {
        const QString found = python::diagnostics();
        if (!found.contains(QLatin1String("cannot be imported")))
            return 0;
        std::puts(qPrintable(found));
        return 1;
    }
    if (app.arguments().value(1) == QLatin1String("--users-packages")) {
        const QString error = usersPackages();
        std::puts(qPrintable(error));
        return error.isEmpty() ? 0 : 1;
    }
    TestPython test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}
#include "test_python.moc"
