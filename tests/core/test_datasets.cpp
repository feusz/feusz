// SPDX-License-Identifier: GPL-3.0-or-later
// Datasets: reading (ImportString & co.), saving and undo.
//
// The data_cases test replays edge cases recorded from Veusz itself
// (tests/data/data_cases.txt, made by tools/spec_extract/make_data_cases.py).
#include "core/expression.h"
#include "core/analysis.h"
#include "core/arrayimport.h"
#include "core/arrayshape.h"
#include "core/capture.h"
#include "core/commandinterface.h"
#include "core/datasetedit.h"
#include "core/datasetrename.h"
#include "core/dates.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/importplugins.h"
#include "core/inflate.h"
#include "core/linkedfile.h"
#include "core/operations.h"
#include "core/pastedata.h"
#include "core/pyrepr.h"
#include "core/readfits.h"
#include "core/readhdf5.h"
#include "core/reload.h"
#include "core/simpleread.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <cmath>
#include <functional>

using namespace feusz;

namespace {

const Dataset1D* oneD(const Document& doc, const QString& name) {
    return dynamic_cast<const Dataset1D*>(doc.evaluated(name).get());
}

// Equal within rounding, NaN equal to NaN.
bool near(const Column& a, const Column& b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (!(std::isnan(a[i]) && std::isnan(b[i])) &&
            !(std::abs(a[i] - b[i]) <= 1e-12 * std::max(1.0, std::abs(b[i]))))
            return false;
    return true;
}

struct DataCase {
    QString name, commands, expected;
    QVariantMap files; // name -> content
};

// See tools/spec_extract/make_data_cases.py for the format. Case headers
// are "=== <name>"; dataset headers in the expected text have a tab.
QList<DataCase> readCases() {
    QFile f(QStringLiteral(FEUSZ_DATA_CASES));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QString text = QString::fromUtf8(f.readAll());
    QList<DataCase> cases;
    enum { Commands, File, Expected } mode = Commands;
    QStringList commands;
    QString file, content;
    auto endFile = [&] {
        if (!file.isEmpty())
            cases.last().files.insert(file, content.chopped(1)); // extra newline
        file.clear();
        content.clear();
    };
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("=== ")) && !line.contains(QLatin1Char('\t'))) {
            cases.append({line.mid(4), {}, {}, {}});
            commands.clear();
            mode = Commands;
        } else if (mode != Expected && line.startsWith(QLatin1String("+++ "))) {
            if (mode == Commands)
                cases.last().commands = commands.join(QLatin1Char('\n'));
            endFile();
            file = line.mid(4);
            mode = File;
        } else if (mode != Expected && line == QLatin1String("---")) {
            if (mode == Commands)
                cases.last().commands = commands.join(QLatin1Char('\n'));
            endFile();
            mode = Expected;
        } else if (mode == Commands) {
            commands << line;
        } else if (mode == File) {
            content += line + QLatin1Char('\n');
        } else {
            cases.last().expected += line + QLatin1Char('\n');
        }
    }
    if (!cases.isEmpty())
        cases.last().expected.chop(1); // the file's final newline
    return cases;
}

// Saved data followed by the contents of every dataset, as recorded.
QString dataAndContents(const Document& doc, const QString& dir) {
    QString text = dataSaveText(doc, dir) + QStringLiteral("### contents\n");
    for (const auto& [name, entry] : doc.datasets()) {
        text += QStringLiteral("=== %1\t%2\n").arg(name, entry.dataset->veuszClass());
        if (!dynamic_cast<const DatasetRange*>(entry.dataset.get()))
            text += entry.dataset->saveText(name);
    }
    return text;
}

} // namespace

class TestDatasets : public QObject {
    Q_OBJECT

private slots:
    // (plan §7.6) Smooth, Derivative, Integral and Peaks. The numbers are
    // those of SciPy 1.15 (savgol_filter, cumulative_trapezoid, find_peaks,
    // peak_widths) and numpy.gradient
    void curveOperations() {
        Document doc;
        CommandInterface ci(doc);
        const auto s = [](const char* t) { return QString::fromLatin1(t); };
        const auto values = [&](const char* name) {
            const auto ds = doc.evaluated(s(name));
            const auto* d = dynamic_cast<const Dataset1D*>(ds.get());
            return d ? d->data() : Column{-999};
        };
        const auto errors = [&](const char* name) {
            const auto ds = doc.evaluated(s(name));
            const auto* d = dynamic_cast<const Dataset1D*>(ds.get());
            return d && d->serr() ? *d->serr() : Column{-999};
        };
        const auto near = [](const Column& got, const Column& want, double within = 1e-9) {
            bool ok = got.size() == want.size();
            for (size_t i = 0; ok && i < got.size(); ++i)
                ok = std::isnan(want[i]) ? std::isnan(got[i]) : std::abs(got[i] - want[i]) < within;
            if (!ok)
                for (double g : got)
                    qWarning("%.12g", g);
            return ok;
        };
        const auto run = [&](const char* kind, const QVariantMap& settings) {
            try {
                ci.AddOperation(s("o"), s(kind), settings);
            } catch (const Error& e) {
                return QStringLiteral("not added: ") + e.message();
            }
            return doc.analysisResult(s("o"))->problem();
        };
        const auto list = [](std::initializer_list<double> l) {
            QVariantList out;
            for (double v : l)
                out << v;
            return out;
        };
        const QVariantMap xy{{s("x"), s("x")}, {s("y"), s("y")}};
        const auto with = [](QVariantMap a, const QVariantMap& b) {
            a.insert(b);
            return a;
        };
        const double nan = std::numeric_limits<double>::quiet_NaN();
        ci.SetData(s("a"), list({0, 1, 3, 2, 2.5, 7, 4, 3.5, 3.6, 1, 0.5, 5, 5, 2, 0, 1.5, 1, 6, 2, 0.3}));

        QCOMPARE(run("Smooth", {{s("y"), s("a")}}), QString());
        QVERIFY(near(values("o/y"),
                     {-0.0714285714286, 1.38571428571, 2.27142857143, 2.17142857143, 3.7,
                      5.15714285714, 5.02, 3.62, 2.90571428571, 1.16285714286, 1.56285714286,
                      4.05714285714, 4.78571428571, 2.12857142857, 0.685714285714, 0.385714285714,
                      2.88571428571, 3.78857142857, 2.83428571429, 0.251428571429}));
        QCOMPARE(values("o/x").at(19), 20.);
        QCOMPARE(run("Derivative", {{s("y"), s("a")}, {s("points"), 7}, {s("degree"), 3}}), QString());
        QVERIFY(near({values("o/y").at(0), values("o/y").at(9), values("o/y").at(19)},
                     {0.327380952381, -0.401984126984, -5.50555555556}));
        QCOMPARE(run("Derivative",
                     {{s("y"), s("a")}, {s("points"), 7}, {s("degree"), 3}, {s("order"), 2}}),
                 QString());
        QVERIFY(near({values("o/y").at(0), values("o/y").at(9), values("o/y").at(19)},
                     {0.642857142857, 0.683333333333, -4.45714285714}));

        // spaced unevenly; falling x gives the same
        const auto load = [&](bool reversed, const Column& up = {}) {
            QVariantList x = list({0, 1, 2.5, 3, 4.2, 5, 7}), y = list({1, 2, 0, 4, 3, 7, 1}),
                         e = list({0.1, 0.2, 0.3, 0.1, 0.4, 0.2, 0.5});
            for (size_t i = 0; i < up.size(); ++i)
                y[qsizetype(i)] = y[qsizetype(i)].toDouble() + up[i];
            if (reversed)
                for (QVariantList* l : {&x, &y, &e})
                    std::reverse(l->begin(), l->end());
            ci.SetData(s("x"), x);
            ci.SetData(s("y"), y, e);
        };
        const Column slope{1.93333333333, 0.0666666666667, 5.66666666667, 5.40196078431,
                           2.66666666667, 2.71428571429, -8.71428571429};
        const Column sums{0, 1.5, 3, 4, 8.2, 12.2, 20.2};
        for (const bool reversed : {false, true}) {
            load(reversed);
            QCOMPARE(run("Derivative", xy), QString());
            QVERIFY(near(values("o/y"), reversed ? Column(slope.rbegin(), slope.rend()) : slope));
            QCOMPARE(run("Integral", xy), QString());
            QVERIFY(near(values("o/y"), sums));
            QVERIFY(near({doc.variableValue(s("o/area"))->number}, {20.2}));
        }
        // within a range, less the line through its ends: of 0.5 to 6 the
        // values there are 1.5 and 4
        load(false);
        QCOMPARE(run("Integral", with(xy, {{s("min"), 0.5}, {s("max"), 6}})), QString());
        const double part = 20.2 - 0.5 * (1 + 1.5) / 2 - 1 * (4 + 1) / 2.;
        QVERIFY(near({doc.variableValue(s("o/area"))->number}, {part}));
        QVERIFY(near(values("o/x"), {0.5, 1, 2.5, 3, 4.2, 5, 6}));
        QCOMPARE(run("Integral", with(xy, {{s("min"), 0.5}, {s("max"), 6}, {s("baseline"), s("ends")}})),
                 QString());
        QVERIFY(near({doc.variableValue(s("o/area"))->number}, {part - 5.5 * (1.5 + 4) / 2}));
        QVERIFY(near({values("o/y").front()}, {0}));
        // (between two points only)
        QCOMPARE(run("Integral", with(xy, {{s("min"), 1.5}, {s("max"), 2}, {s("baseline"), s("ends")}})),
                 QString());
        QVERIFY(near(values("o/y"), {0, 0}));

        // the errors: each value moved by its own, in quadrature
        const std::pair<const char*, QVariantMap> linear[] = {
            {"Smooth", {}},
            {"Smooth", {{s("degree"), 0}}},
            {"Derivative", {}},
            {"Integral", {}},
            {"Integral", {{s("min"), 0.5}, {s("max"), 6}, {s("baseline"), s("ends")}}},
            {"Integral", {{s("min"), 1.2}, {s("max"), 2.7}, {s("baseline"), s("ends")}}},
            {"Integral", {{s("min"), 1.2}, {s("max"), 2.2}}}};
        const Column own{0.1, 0.2, 0.3, 0.1, 0.4, 0.2, 0.5};
        for (const auto& [kind, more] : linear) {
            load(false);
            QCOMPARE(run(kind, with(xy, more)), QString());
            const Column plain = values("o/y"), given = errors("o/y");
            Column squares(plain.size(), 0.);
            for (size_t i = 0; i < own.size(); ++i) {
                Column up(own.size(), 0.);
                up[i] = own[i];
                load(false, up);
                const Column moved = values("o/y");
                for (size_t j = 0; j < plain.size(); ++j)
                    squares[j] += (moved[j] - plain[j]) * (moved[j] - plain[j]);
            }
            for (double& v : squares)
                v = std::sqrt(v);
            QVERIFY2(near(given, squares, 1e-7), kind);
            if (const auto area = doc.variableValue(s("o/area")))
                QVERIFY(near({area->error}, {given.back()}));
        }

        // peaks, by the number of the point
        const auto peaks = [&](const QVariantMap& more) {
            return run("Peaks", with({{s("y"), s("a")}, {s("refine"), false}}, more));
        };
        QCOMPARE(peaks({{s("prominence"), 1.5}}), QString());
        QVERIFY(near(values("o/x"), {6, 12, 18}));
        QVERIFY(near(values("o/y"), {7, 5, 6}));
        QVERIFY(near(values("o/prominence"), {7, 4.5, 5.7}));
        QVERIFY(near(values("o/width"), {2.77777777778, 2.25, 1.2825}));
        QCOMPARE(doc.variableValue(s("o/n"))->number, 3.);
        peaks({{s("prominence"), 2.5}, {s("kind"), s("minima")}});
        QVERIFY(near(values("o/x"), {11, 15}));
        QVERIFY(near(values("o/y"), {0.5, 0}));
        QVERIFY(near(values("o/prominence"), {4.5, 6}));
        QVERIFY(near(values("o/width"), {2.17307692308, 3.73333333333}));
        peaks({{s("prominence"), 0}, {s("height"), 3}});
        QVERIFY(near(values("o/x"), {3, 6, 9, 12, 18}));
        peaks({{s("prominence"), 0}, {s("distance"), 4}});
        QVERIFY(near(values("o/x"), {6, 12, 18}));
        peaks({{s("most"), 2}});
        QVERIFY(near(values("o/x"), {6, 18}));
        QCOMPARE(peaks({{s("prominence"), 100}}), QString());
        QCOMPARE(doc.variableValue(s("o/n"))->number, 0.);
        QCOMPARE(values("o/x").size(), 0u);
        // between the points: 5 - 2(x - 2.2)^2, falling x too
        QVariantList px = list({0, 1, 2, 3.5, 4}), py;
        for (const bool reversed : {false, true}) {
            py.clear();
            if (reversed)
                std::reverse(px.begin(), px.end());
            for (const QVariant& v : std::as_const(px))
                py << 5 - 2 * std::pow(v.toDouble() - 2.2, 2);
            ci.SetData(s("x"), px);
            ci.SetData(s("y"), py);
            QCOMPARE(run("Peaks", xy), QString());
            QVERIFY(near(values("o/x"), {2.2}));
            QVERIFY(near(values("o/y"), {5}));
        }

        // gaps are left out, and stay gaps
        ci.SetData(s("x"), list({1, 2, 3, nan, 5, 6}));
        ci.SetData(s("y"), list({2, 4, nan, 8, 10, 12}));
        QCOMPARE(run("Derivative", xy), QString());
        QVERIFY(near(values("o/y"), {2, 2, nan, nan, 2, 2}));
        // not in order: told, or sorted, each value at its own place
        ci.SetData(s("x"), list({3, 1, 2, 4}));
        ci.SetData(s("y"), list({9, 1, 4, 16}));
        QVERIFY(run("Derivative", xy).contains(s("Sort by x")));
        QVERIFY(run("Peaks", xy).contains(s("Sort by x")));
        QCOMPARE(run("Derivative", with(xy, {{s("sort"), true}})), QString());
        QVERIFY(near(values("o/y"), {6, 2, 4, 8}));
        // a closed loop has an area
        ci.SetData(s("x"), list({0, 1, 1, 0, 0}));
        ci.SetData(s("y"), list({0, 0, 1, 1, 0}));
        QCOMPARE(run("Integral", xy), QString());
        QCOMPARE(doc.variableValue(s("o/area"))->number, -1.);
        QVERIFY(run("Integral", with(xy, {{s("min"), 0.5}})).contains(s("Sort by x")));
        // the same x more than once
        ci.SetData(s("x"), list({1, 1, 1, 2}));
        ci.SetData(s("y"), list({1, 2, 3, 4}));
        QCOMPARE(run("Derivative", with(xy, {{s("degree"), 1}})), QString());
        QVERIFY(near(values("o/y"), {nan, nan, 1.5, 1.5}));
        QVERIFY(run("Derivative", xy).contains(s("same x")));
        ci.SetData(s("x"), list({1, 1, 1, 1}));
        QVERIFY(run("Derivative", xy).contains(s("same x")));

        // what cannot be
        ci.SetData(s("x"), list({1, 2, 3}));
        QVERIFY(run("Smooth", xy).contains(s("3 values and y has 4")));
        ci.SetData(s("y"), list({1, 2, 3}));
        QVERIFY(run("Smooth", xy).contains(s("too few")));
        QVERIFY(run("Smooth", with(xy, {{s("points"), 4}})).contains(s("odd")));
        QVERIFY(run("Smooth", with(xy, {{s("points"), 3}, {s("degree"), 3}})).contains(s("needs 4")));
        QVERIFY(run("Integral", with(xy, {{s("max"), 9}})).contains(s("beyond the data")));
        QVERIFY(run("Integral", with(xy, {{s("min"), 2}, {s("max"), 1}})).contains(s("empty")));
        QVERIFY(!run("Smooth", {}).isEmpty());

        // dates stay dates
        ci.SetDataDateTime(s("x"), list({0, 60, 120}));
        QCOMPARE(run("Derivative", xy), QString());
        QCOMPARE(doc.dataset(s("o/x"))->dataType(), s("date"));
        QCOMPARE(doc.evaluated(s("o/x"))->dataType(), s("date"));
        QVERIFY(near(values("o/y"), {1 / 60., 1 / 60., 1 / 60.}));
    }

    void dataCases_data() {
        QTest::addColumn<QString>("commands");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<QVariantMap>("files");
        const QList<DataCase> cases = readCases();
        QVERIFY2(cases.size() >= 35, "data cases missing");
        for (const DataCase& c : cases)
            QTest::newRow(c.name.toUtf8().constData()) << c.commands << c.expected << c.files;
    }

    // The same commands produce the same saved data and the same
    // datasets as in Veusz.
    void dataCases() {
        QFETCH(QString, commands);
        QFETCH(QString, expected);
        QFETCH(QVariantMap, files);
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
            QFile f(tmp.filePath(it.key()));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(it.value().toString().toUtf8());
        }
        Document doc;
        const LoadResult r = loadCommandScript(doc, commands, tmp.path());
        QVERIFY2(r.ok, qPrintable(r.error));
        QVERIFY2(r.warnings.isEmpty(), qPrintable(r.warnings.join(QLatin1Char('\n'))));
        // Intentional differences from Veusz's text fixtures: full
        // precision and explicit creation of an empty numeric column.
        if (qstrcmp(QTest::currentDataTag(), "small") == 0)
            expected.replace(QStringLiteral("1.234568e+08"), QStringLiteral("1.23456789e+08"));
        if (qstrcmp(QTest::currentDataTag(), "csv_dates") == 0)
            expected.replace(QStringLiteral("ImportString('`13/45/2000 00:00`(numeric)','''\n''')"),
                             QStringLiteral("SetData('13/45/2000 00:00', [])"));
        QCOMPARE(dataAndContents(doc, tmp.path()), expected);

        // and saving is stable
        Document again;
        QVERIFY(loadCommandScript(again, dataSaveText(doc, tmp.path()), tmp.path()).ok);
        QCOMPARE(dataAndContents(again, tmp.path()), expected);
    }

    // The import dialog's extras: tags given to datasets imported from
    // files (not to those from strings), the values a file import could
    // not convert, and previews of the start of a file
    void importTags() {
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        const QString csv = tmp.filePath(QStringLiteral("b.csv"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2\n3 x\n");
            QFile g(csv);
            QVERIFY(g.open(QIODevice::WriteOnly));
            g.write("c\n5\n");
        }
        Document doc;
        CommandInterface ci(doc);
        ci.setImportTags({QStringLiteral("t1"), QStringLiteral("t2")});
        ci.ImportFile(dat, QStringLiteral("x y"));
        QCOMPARE(ci.lastInvalidConversions().value(QStringLiteral("y")), 1);
        QCOMPARE(ci.lastInvalidConversions().value(QStringLiteral("x")), 0);
        ci.ImportFileCSV(csv, {});
        ci.ImportString(QStringLiteral("s"), QStringLiteral("1 2"));
        const auto& sets = doc.datasets();
        const QStringList tags{QStringLiteral("t1"), QStringLiteral("t2")};
        QCOMPARE(sets.at(QStringLiteral("x")).tags, tags);
        QCOMPARE(sets.at(QStringLiteral("c")).tags, tags);
        QVERIFY(sets.at(QStringLiteral("s")).tags.isEmpty());
        ci.setImportTags({});
        ci.ImportFile(dat, QStringLiteral("z"));
        QVERIFY(doc.datasets().at(QStringLiteral("z")).tags.isEmpty());

        QCOMPARE(readTextFile(dat, QStringLiteral("utf_8"), 3), QStringLiteral("1 2"));
        QCOMPARE(readTextFile(dat), QStringLiteral("1 2\n3 x\n"));
    }

    // Veusz OperationDataUntag: the tag taken off those that have it;
    // undone, put back on just those
    void untag() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("a"), QVariantList{1.0});
        ci.SetData(QStringLiteral("b"), QVariantList{2.0});
        const QStringList both{QStringLiteral("a"), QStringLiteral("b")};
        doc.applyOperation(std::make_unique<OperationDataTag>(QStringLiteral("t"),
                                                              QStringList{QStringLiteral("a")}));
        doc.applyOperation(std::make_unique<OperationDataTag>(QStringLiteral("u"), both));
        doc.applyOperation(std::make_unique<OperationDataUntag>(QStringLiteral("t"), both));
        QCOMPARE(doc.datasets().at(QStringLiteral("a")).tags, QStringList{QStringLiteral("u")});
        QCOMPARE(doc.undoDescription(), QStringLiteral("remove dataset tags"));
        doc.undo();
        QCOMPARE(doc.datasets().at(QStringLiteral("a")).tags,
                 (QStringList{QStringLiteral("t"), QStringLiteral("u")}));
        QCOMPARE(doc.datasets().at(QStringLiteral("b")).tags, QStringList{QStringLiteral("u")});
        QVERIFY_THROWS_EXCEPTION(feusz::Error,
                                 doc.applyOperation(std::make_unique<OperationDataUntag>(
                                     QStringLiteral("t"), QStringList{QStringLiteral("none")})));
    }

    // Veusz Document.reloadLinkedDatasets(): linked datasets read again
    // with their tags; unlinked datasets with the same names kept;
    // conversion errors counted; one undo step; a missing file reported
    void reloadLinked() {
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        const auto write = [&](const char* text) {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(text);
        };
        write("1 2\n3 4\n");
        Document doc;
        CommandInterface ci(doc);
        ci.ImportFile(dat, QStringLiteral("x y"), false, true);
        ci.SetData(QStringLiteral("u"), QVariantList{9.0});
        doc.applyOperation(std::make_unique<OperationDataTag>(QStringLiteral("t"),
                                                              QStringList{QStringLiteral("x")}));
        QCOMPARE(linkedFiles(doc).size(), size_t(1));
        const QSet<QString> other{QStringLiteral("other.dat")};
        QVERIFY(linkedFiles(doc, &other).empty());

        // the file changed: a new column, one clashing with "u", and a
        // bad value
        write("5 6 7 8\n7 z 9 10\n");
        {
            // (the link's descriptor is kept: x and y only)
            const ReloadResult r = reloadLinkedDatasets(doc);
            QCOMPARE(r.read, (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
            QCOMPARE(r.errors.value(QStringLiteral("y")), 1);
            QVERIFY(r.problems.isEmpty());
        }
        const auto data = [&](const char* n) {
            return std::dynamic_pointer_cast<const Dataset1D>(
                       doc.datasets().at(QLatin1String(n)).dataset)
                ->data();
        };
        QCOMPARE(data("x"), (Column{5.0, 7.0}));
        QCOMPARE(doc.datasets().at(QStringLiteral("x")).tags, QStringList{QStringLiteral("t")});
        QVERIFY(doc.datasets().at(QStringLiteral("y")).link);
        QCOMPARE(doc.datasets().at(QStringLiteral("x")).link,
                 doc.datasets().at(QStringLiteral("y")).link);
        QCOMPARE(doc.undoDescription(), QStringLiteral("reload linked datasets"));
        doc.undo();
        QCOMPARE(data("x"), (Column{1.0, 3.0}));
        doc.redo();

        // a descriptor naming an existing unlinked dataset: it is kept
        ci.ImportFile(dat, QStringLiteral("p q u2"), false, true);
        ci.SetData(QStringLiteral("q"), QVariantList{0.0}); // (unlinks q)
        write("1 2 3\n");
        const ReloadResult r2 = reloadLinkedDatasets(doc);
        QVERIFY(r2.read.contains(QStringLiteral("p")));
        QVERIFY(!r2.read.contains(QStringLiteral("q")));
        QCOMPARE(data("q"), (Column{0.0}));
        QCOMPARE(data("u"), (Column{9.0}));

        // missing file: datasets left, each one error
        QFile::remove(dat);
        const ReloadResult r3 = reloadLinkedDatasets(doc);
        QVERIFY(r3.read.isEmpty());
        QCOMPARE(r3.problems.size(), 2); // (two imports)
        QCOMPARE(r3.errors.value(QStringLiteral("x")), 1);
        QCOMPARE(data("x"), (Column{1.0}));
    }

    // Editing datasets as Veusz' dataset editor does: values set (adding
    // rows and columns), rows inserted and deleted, tags and links kept;
    // unlinking; what datasets are linked to
    void datasetEditing() {
        using namespace datasetedit;
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1\n2\n");
        }
        Document doc;
        CommandInterface ci(doc);
        ci.setImportTags({QStringLiteral("t")});
        ci.ImportFile(dat, QStringLiteral("x"), false, true);
        ci.setImportTags({});
        const auto entry = [&](const char* n) { return doc.datasets().at(QLatin1String(n)); };
        const auto one = [&](const char* n) {
            return std::dynamic_pointer_cast<const Dataset1D>(entry(n).dataset);
        };
        QVERIFY(datasetEditable(*entry("x").dataset));
        QVERIFY(datasetCanUnlink(entry("x")));
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("x")),
                 QStringLiteral("Linked file: ") + dat);

        // a value, then one in a new row and a new column
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withValue(*entry("x").dataset, 0, 1, 5.0), QStringLiteral("e")));
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withValue(*entry("x").dataset, 2, 2, 0.5), QStringLiteral("e")));
        QCOMPARE(one("x")->data(), (Column{1, 5, 0}));
        QVERIFY(!one("x")->serr());
        QCOMPARE(*one("x")->nerr(), (Column{0, 0, -0.5})); // (stored negative)
        QCOMPARE(entry("x").tags, QStringList{QStringLiteral("t")});
        QVERIFY(entry("x").link);
        doc.undo();
        QCOMPARE(one("x")->data(), (Column{1, 5}));
        doc.redo();
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withRowsInserted(*entry("x").dataset, 1, 2), QStringLiteral("e")));
        QCOMPARE(one("x")->data(), (Column{1, 0, 0, 5, 0}));
        QCOMPARE(*one("x")->nerr(), (Column{0, 0, 0, 0, -0.5}));
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withRowsDeleted(*entry("x").dataset, 3, 5), QStringLiteral("e")));
        QCOMPARE(one("x")->data(), (Column{1, 0, 0}));
        QVERIFY_THROWS_EXCEPTION(Error, withValue(*entry("x").dataset, 0, 4, 1.0));
        QVERIFY_THROWS_EXCEPTION(Error, withValue(*entry("x").dataset, 4, 0, 1.0));
        // (Veusz #640) a symmetric error typed by mistake, then cleared:
        // the column goes; the negative errors stay
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withValue(*entry("x").dataset, 1, 0, 0.3), QStringLiteral("e")));
        QCOMPARE(*one("x")->serr(), (Column{0.3, 0, 0}));
        doc.applyOperation(std::make_unique<OperationDatasetEdit>(
            QStringLiteral("x"), withValue(*entry("x").dataset, 1, 0, 0.0), QStringLiteral("e")));
        QVERIFY(!one("x")->serr());
        QVERIFY(one("x")->nerr());

        // text and date/time datasets
        ci.SetDataText(QStringLiteral("t"), QStringList{QStringLiteral("a")});
        auto t = withRowsInserted(*withValue(*entry("t").dataset, 0, 1, QStringLiteral("b")), 0, 1);
        QCOMPARE(dynamic_cast<const DatasetText&>(*t).data(),
                 (QStringList{QString(), QStringLiteral("a"), QStringLiteral("b")}));
        auto d = withValue(DatasetDateTime({}), 0, 0, 86400.0);
        QCOMPARE(dynamic_cast<const DatasetDateTime&>(*d).data(), (Column{86400}));
        QCOMPARE(dynamic_cast<const DatasetDateTime&>(*withRowsDeleted(*d, 0, 1)).data().size(),
                 size_t(0));

        // 2D: row 0 at the bottom, the axes kept
        ci.ImportString2D(QStringLiteral("z"),
                          QStringLiteral("xrange 0 2\nyrange 0 1\n1 2\n3 4\n"));
        const auto& z = dynamic_cast<const Dataset2D&>(*entry("z").dataset);
        const auto z2 = std::dynamic_pointer_cast<const Dataset2D>(with2DValue(z, 0, 1, 9));
        QCOMPARE(z2->rows(), (std::vector<Column>{{3, 9}, {1, 2}}));
        QCOMPARE(z2->xAxis().range, z.xAxis().range);

        // unlinking: from the file, or a derived dataset's values
        doc.applyOperation(std::make_unique<OperationDatasetUnlink>(QStringLiteral("x")));
        QVERIFY(!entry("x").link);
        QCOMPARE(entry("x").tags, QStringList{QStringLiteral("t")});
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("x")),
                 QStringLiteral("Linked file: None"));
        QVERIFY(!datasetCanUnlink(entry("x")));
        const QString x = QStringLiteral("x");
        QVERIFY_THROWS_EXCEPTION(Error,
                                 doc.applyOperation(std::make_unique<OperationDatasetUnlink>(x)));
        doc.undo();
        QVERIFY(entry("x").link);

        ci.SetDataRange(QStringLiteral("r"), 3, QVariant::fromValue(PyTuple{{0.0, 1.0}}),
                        QVariant::fromValue(PyTuple{{1.0, 1.0}}), {}, {}, true);
        QVERIFY(!datasetEditable(*entry("r").dataset));
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("r")),
                 QStringLiteral("Linked range dataset\nData: 0:1\nSym. errors: 1:1"));
        doc.applyOperation(std::make_unique<OperationDatasetUnlink>(QStringLiteral("r")));
        QCOMPARE(entry("r").dataset->veuszClass(), QStringLiteral("Dataset"));
        QCOMPARE(one("r")->data(), (Column{0, 0.5, 1}));
        QVERIFY(datasetEditable(*entry("r").dataset));

        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("r"), {}, {}, QStringLiteral("r"),
                             true);
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("e")),
                 QStringLiteral("Linked expression dataset\nData: r\nPos. errors: r"));
        QCOMPARE(datasetCopy(doc, QStringLiteral("e"))->veuszClass(), QStringLiteral("Dataset"));
        ci.SetData2DExpression(QStringLiteral("z3"), QStringLiteral("z*3"), true);
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("z3")),
                 QStringLiteral("Linked 2D expression: z*3"));
        ci.CreateHistogram(QStringLiteral("r"), QStringLiteral("hb"), QStringLiteral("hv"),
                           QVariant::fromValue(PyTuple{{qlonglong(4), 0.0, QStringLiteral("Auto"),
                                                        false}}));
        QCOMPARE(datasetLinkedInformation(doc, QStringLiteral("hv")),
                 QStringLiteral("Histogram of 'r' with 4 bins from 0.0 to Auto (bin values)"));
        QVERIFY(!datasetCanUnlink(entry("hb")));
        QVERIFY(!datasetEditable(*entry("hb").dataset));
    }

    // Feusz (dataset_editor.md §8.3, §8.4): a pasted table guessed, then
    // made datasets
    void pasteAsDatasets() {
        using Type = PastedColumn::Type;
        using Role = PastedColumn::Role;
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1.0});
        const QList<QStringList> rows{
            {QStringLiteral("x"), QStringLiteral("+-"), QStringLiteral("y"),
             QStringLiteral("y_err"), QStringLiteral("when"), QStringLiteral("label"),
             QStringLiteral("+")},
            {QStringLiteral("1"), QStringLiteral("0.1"), QStringLiteral("2"), QStringLiteral("0.2"),
             QStringLiteral("2024-01-02"), QStringLiteral("a b"), QStringLiteral("5")},
            {QStringLiteral("3"), QStringLiteral(""), QStringLiteral("nan"), QStringLiteral("0.4"),
             QStringLiteral("2024-01-03"), QStringLiteral("c")}};
        const PastePlan plan = guessPaste(rows, doc);
        QVERIFY(plan.header);
        QCOMPARE(plan.columns.size(), size_t(7));
        QCOMPARE(plan.columns[0].name, QStringLiteral("x_2")); // (x exists)
        QVERIFY(plan.columns[0].role == Role::Data);
        QVERIFY(plan.columns[1].role == Role::SymErr);
        QCOMPARE(plan.columns[2].name, QStringLiteral("y"));
        QVERIFY(plan.columns[3].role == Role::SymErr); // (y_err after y)
        QVERIFY(plan.columns[4].type == Type::Date);
        QVERIFY(plan.columns[5].type == Type::Text);
        // ("+" after a text column: no numeric data column to join)
        QVERIFY(plan.columns[6].role == Role::Data);

        // no names: numbers in the first row
        const QList<QStringList> plain{{QStringLiteral("1,5"), QStringLiteral("2,5")},
                                       {QStringLiteral("3"), QStringLiteral("4")}};
        PastePlan p2 = guessPaste(plain, doc, QLatin1Char(','));
        QVERIFY(!p2.header);
        QCOMPARE(p2.columns[0].name, QStringLiteral("pasted"));
        QCOMPARE(p2.columns[1].name, QStringLiteral("pasted_2"));
        auto sets = pastedDatasets(plain, p2, doc, QLatin1Char(','));
        QCOMPARE(dynamic_cast<const Dataset1D&>(*sets.at(QStringLiteral("pasted"))).data(),
                 (Column{1.5, 3}));
        // (a "." is not a decimal point where "," is)
        QVERIFY(!pastedNumber(QStringLiteral("1.5"), QLatin1Char(',')));
        QVERIFY(guessPaste(plain, doc, QLatin1Char(','), true).header);

        // the datasets: errors joined, NaN where not a number, dates, text
        sets = pastedDatasets(rows, plan, doc);
        QCOMPARE(sets.size(), size_t(5));
        const auto& x = dynamic_cast<const Dataset1D&>(*sets.at(QStringLiteral("x_2")));
        QCOMPARE(x.data(), (Column{1, 3}));
        QCOMPARE(x.serr()->at(0), 0.1);
        QVERIFY(std::isnan(x.serr()->at(1)));
        QVERIFY(
            std::isnan(dynamic_cast<const Dataset1D&>(*sets.at(QStringLiteral("y"))).data().at(1)));
        QCOMPARE(*dynamic_cast<const Dataset1D&>(*sets.at(QStringLiteral("y"))).serr(),
                 (Column{0.2, 0.4}));
        QCOMPARE(dynamic_cast<const DatasetText&>(*sets.at(QStringLiteral("label"))).data(),
                 (QStringList{QStringLiteral("a b"), QStringLiteral("c")}));
        QCOMPARE(dynamic_cast<const DatasetDateTime&>(*sets.at(QStringLiteral("when"))).data(),
                 (Column{dateStringToDate(QStringLiteral("2024-01-02")),
                         dateStringToDate(QStringLiteral("2024-01-03"))}));
        // the user's changes: names checked
        PastePlan bad = plan;
        bad.columns[2].name = QStringLiteral("x");
        QVERIFY_THROWS_EXCEPTION(Error, pastedDatasets(rows, bad, doc));
        bad.columns[2].name = QStringLiteral("x_2");
        QVERIFY_THROWS_EXCEPTION(Error, pastedDatasets(rows, bad, doc));
        bad.columns[2].name = QStringLiteral("a`b");
        QVERIFY_THROWS_EXCEPTION(Error, pastedDatasets(rows, bad, doc));
        // a role changed: y's errors
        PastePlan joined = plan;
        joined.columns[3].role = Role::NegErr;
        sets = pastedDatasets(rows, joined, doc);
        QCOMPARE(*dynamic_cast<const Dataset1D&>(*sets.at(QStringLiteral("y"))).nerr(),
                 (Column{-0.2, -0.4}));
    }

    // Feusz (dataset_editor.md E8): the order sorting by a column, and the
    // rows of other datasets put in it
    void datasetSorting() {
        using namespace datasetedit;
        const double nan = std::nan("");
        const Dataset1D x({3, nan, 1, 2}, Column{0.3, 0, 0.1, 0.2});
        QCOMPARE(sortOrder(x, 0, false), (std::vector<qsizetype>{2, 3, 0, 1}));
        QCOMPARE(sortOrder(x, 0, true), (std::vector<qsizetype>{0, 3, 2, 1}));
        QCOMPARE(sortOrder(x, 1, false), (std::vector<qsizetype>{1, 2, 3, 0}));
        QVERIFY_THROWS_EXCEPTION(Error, sortOrder(x, 2, false)); // (no such column)
        // (stable: equal keys keep their order)
        const DatasetText t(
            {QStringLiteral("b"), QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("a")});
        QCOMPARE(sortOrder(t, 0, false), (std::vector<qsizetype>{1, 3, 0, 2}));

        const auto sorted = withRowsOrdered(x, sortOrder(x, 0, false));
        const auto& s = dynamic_cast<const Dataset1D&>(*sorted);
        QCOMPARE(s.data()[0], 1.0);
        QCOMPARE(s.data()[2], 3.0);
        QVERIFY(std::isnan(s.data()[3]));
        QCOMPARE(*s.serr(), (Column{0.1, 0.2, 0.3, 0}));
        const auto st = withRowsOrdered(t, {3, 2, 1, 0});
        QCOMPARE(dynamic_cast<const DatasetText&>(*st).data(),
                 (QStringList{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("a"),
                              QStringLiteral("b")}));
        const DatasetDateTime dt({20, 10});
        QCOMPARE(dynamic_cast<const DatasetDateTime&>(*withRowsOrdered(dt, sortOrder(dt, 0, false)))
                     .data(),
                 (Column{10, 20}));
        QVERIFY_THROWS_EXCEPTION(Error, withRowsOrdered(x, {0, 1}));
    }

    // Feusz: a 1D dataset's type changed in the editor's header
    void datasetKindChanged() {
        using namespace datasetedit;
        const double nan = std::nan("");
        const Dataset1D x({1.5, nan, 2}, Column{0.1, 0.1, 0.1});
        QCOMPARE(kindOf(x), Kind1D::Numeric);
        QVERIFY(!withKind(x, Kind1D::Numeric)); // (nothing to change)
        const auto t = withKind(x, Kind1D::Text);
        QCOMPARE(dynamic_cast<const DatasetText&>(*t).data(),
                 (QStringList{QStringLiteral("1.5"), QString(), QStringLiteral("2")}));
        QCOMPARE(kindOf(*t), Kind1D::Text);
        // (all the digits of numbers the editor shows shorter, so that they
        // come back the same)
        const Dataset1D precise({1.0 / 3.0, 0.1, 123456.789012345678});
        const auto pt = withKind(precise, Kind1D::Text);
        QCOMPARE(dynamic_cast<const DatasetText&>(*pt).data()[1], QStringLiteral("0.1"));
        const auto back = withKind(*pt, Kind1D::Numeric);
        QCOMPARE(dynamic_cast<const Dataset1D&>(*back).data(), precise.data());
        // (back: error columns dropped, texts that are no number NaN)
        const DatasetText words({QStringLiteral(" 3 "), QStringLiteral("abc")});
        const auto numbers = withKind(words, Kind1D::Numeric);
        const auto& n = dynamic_cast<const Dataset1D&>(*numbers);
        QCOMPARE(n.data()[0], 3.0);
        QVERIFY(std::isnan(n.data()[1]));
        QVERIFY(!n.serr());
        // (dates: ISO text, values kept as numbers)
        const DatasetText iso({QStringLiteral("2009-01-02"), QStringLiteral("x")});
        const auto d = withKind(iso, Kind1D::Date);
        const auto& dd = dynamic_cast<const DatasetDateTime&>(*d);
        QCOMPARE(dd.data()[0], 86400.0);
        QVERIFY(std::isnan(dd.data()[1]));
        QCOMPARE(dynamic_cast<const DatasetText&>(*withKind(*d, Kind1D::Text)).data(),
                 (QStringList{QStringLiteral("2009-01-02T00:00:00"), QString()}));
        QCOMPARE(dynamic_cast<const Dataset1D&>(*withKind(*d, Kind1D::Numeric)).data()[0],
                 86400.0);
        // (not a plain 1D dataset)
        const Dataset2D grid({{1, 2}}, {}, {}, {}, {}, {}, {});
        QVERIFY(!kindOf(grid));
        QVERIFY_THROWS_EXCEPTION(Error, withKind(grid, Kind1D::Text));
    }

    // Feusz (dataset_editor.md §5): the kind and marks the Data pane shows
    void datasetAppearances() {
        using Kind = DatasetAppearance::Kind;
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 0.1\n2 0.2\n");
        }
        Document doc;
        CommandInterface ci(doc);
        ci.ImportFile(dat, QStringLiteral("x,+-"), false, true);
        ci.SetData(QStringLiteral("y"), QVariantList{1.0, 2.0});
        ci.SetDataText(QStringLiteral("t"), QStringList{QStringLiteral("a")});
        ci.SetDataRange(QStringLiteral("r"), 3, QVariant::fromValue(PyTuple{{0.0, 1.0}}), {}, {},
                        {}, true);
        ci.ImportString2D(QStringLiteral("z"), QStringLiteral("1 2\n3 4\n"));
        ci.SetDataExpression(QStringLiteral("bad"), QStringLiteral("nosuch+1"), {}, {}, {}, true);
        ci.Add(QStringLiteral("page"));
        ci.To(QStringLiteral("page1"));
        ci.Add(QStringLiteral("graph"));
        ci.To(QStringLiteral("graph1"));
        ci.Add(QStringLiteral("xy"));
        ci.Set(QStringLiteral("/page1/graph1/xy1/yData"), QStringLiteral("y*2"));

        const auto look = [&](const char* n) { return datasetAppearance(doc, QLatin1String(n)); };
        QVERIFY(look("x").linked);
        QVERIFY(look("x").errors);
        QVERIFY(!look("x").derived);
        QVERIFY(look("x").used); // (the xy's default xData)
        QCOMPARE(look("x").kind, Kind::Numeric);
        QVERIFY(look("y").used); // (in an expression)
        QVERIFY(!look("y").errors && !look("y").linked);
        QCOMPARE(look("t").kind, Kind::Text);
        QVERIFY(!look("t").used);
        QVERIFY(look("r").derived);
        QVERIFY(!look("r").broken);
        QCOMPARE(look("z").kind, Kind::Grid);
        QVERIFY(look("bad").derived);
        QVERIFY(look("bad").broken);
        QVERIFY(!look("nothere").used);
        // one walk finds the same as datasetReferences() for each
        const std::set<QString> used = referencedDatasets(doc);
        for (const auto& [name, entry] : doc.datasets()) {
            QCOMPARE(used.count(name) > 0, !datasetReferences(doc, name).empty());
            QCOMPARE(datasetAppearance(doc, name, &used).used,
                     look(name.toUtf8().constData()).used);
        }
    }

    // ImportFileND as Veusz' import dialog makes it: reshaped, read with
    // the encoding, both saved in the link
    void importNDShape() {
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("n.dat"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2 3\n4 5 6\n");
        }
        Document doc;
        CommandInterface ci(doc);
        CommandInterface::FileNDImport m;
        m.linked = true;
        ci.ImportFileND(dat, QStringLiteral("plain"), m);
        m.shape = QVariant::fromValue(PyTuple{{3, 2}});
        m.encoding = QStringLiteral("latin_1");
        ci.ImportFileND(dat, QStringLiteral("shaped"), m);
        const auto shapeOf = [&](const QString& name) {
            return dynamic_cast<const DatasetND&>(*doc.evaluated(name)).shape();
        };
        QCOMPARE(shapeOf(QStringLiteral("plain")), (std::vector<qsizetype>{2, 3}));
        QCOMPARE(shapeOf(QStringLiteral("shaped")), (std::vector<qsizetype>{3, 2}));
        const QString saved = dataSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QStringLiteral("ImportFileND('n.dat', 'shaped', "
                                               "encoding='latin_1', linked=True, shape=(3, 2))")),
                 qPrintable(saved));
        QVERIFY(saved.contains(QStringLiteral("ImportFileND('n.dat', 'plain', linked=True)")));
    }

    // What the import dialog shows of plugins: their fields and previews
    // (Veusz ImportPlugin.getPreview()); fields as the dialog passes
    // them are saved in links as Veusz saves them (only those not false)
    void importPluginPreviews() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto write = [&](const QString& name, const QByteArray& bytes) -> QString {
            QFile f(tmp.filePath(name));
            if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
                return {}; // (the checks below then fail)
            return tmp.filePath(name);
        };
        QStringList names;
        for (const ImportPluginInfo& p : feusz::importPlugins())
            names << p.name;
        QCOMPARE(names, (QStringList{QStringLiteral("Numpy NPY import"),
                                     QStringLiteral("Numpy NPZ import"), QStringLiteral("QDP import"),
                                     QStringLiteral("Binary import"),
                                     QStringLiteral("Gnuplot 2D data import plugin")}));
        for (const QString& n : names)
            QVERIFY(hasImportPlugin(n));

        // a Fortran-ordered 2x2 array
        QByteArray npy("\x93NUMPY\x01\x00", 8);
        QByteArray header = "{'descr': '<f8', 'fortran_order': True, 'shape': (2, 2), }";
        header.append(QByteArray(63 - header.size(), ' ')).append('\n');
        npy.append(char(header.size())).append('\0').append(header);
        for (double v : {1.0, 2.0, 3.5, 4.0})
            npy.append(reinterpret_cast<const char*>(&v), sizeof v); // (little-endian hosts)
        const QString npyFile = write(QStringLiteral("a.npy"), npy);
        const QString utf8 = QStringLiteral("utf_8");
        ImportPluginPreview p =
            importPluginPreview(QStringLiteral("Numpy NPY import"), npyFile, utf8, {});
        QVERIFY(p.ok);
        QCOMPARE(p.text, QStringLiteral("Array shape: (2, 2)\nArray datatype: <f8 (float64)\n"
                                        "[[1. 3.5]\n [2. 4.]]"));
        p = importPluginPreview(QStringLiteral("Numpy NPZ import"), npyFile, utf8, {});
        QCOMPARE(p.text, QStringLiteral("Not an NPZ file"));
        QVERIFY(!p.ok);
        const QString junk = write(QStringLiteral("junk.npy"), "junk");
        p = importPluginPreview(QStringLiteral("Numpy NPY import"), junk, utf8, {});
        QCOMPARE(p.text, QStringLiteral("Cannot read file"));
        QVERIFY(!p.ok);

        // binary: a hex dump
        const QString bin = write(QStringLiteral("x.bin"), QByteArray("AB\0", 3));
        p = importPluginPreview(QStringLiteral("Binary import"), bin, utf8, {});
        QVERIFY(p.ok);
        QCOMPARE(p.text, QStringLiteral("File length: 3 bytes\n0000  41 42 00   AB."));
        // text plugins: the text
        const QString qdp = write(QStringLiteral("a.qdp"), "1 2\n");
        p = importPluginPreview(QStringLiteral("QDP import"), qdp, utf8, {});
        QVERIFY(p.ok);
        QCOMPARE(p.text, QStringLiteral("1 2\n"));

        Document doc;
        CommandInterface ci(doc);
        CommandInterface::FilePluginImport args;
        args.linked = true;
        args.fields = {{QStringLiteral("name"), QStringLiteral("b")},
                       {QStringLiteral("datatype"), QStringLiteral("uint8")},
                       {QStringLiteral("endian"), QStringLiteral("little")},
                       {QStringLiteral("offset"), 0},
                       {QStringLiteral("length"), -1}};
        QCOMPARE(ci.ImportFilePlugin(QStringLiteral("Binary import"), bin, args),
                 QStringList{QStringLiteral("b")});
        QCOMPARE(oneD(doc, QStringLiteral("b"))->data(), (Column{65, 66, 0}));
        const QString saved = dataSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QStringLiteral(
                     "ImportFilePlugin('Binary import', 'x.bin', datatype='uint8', "
                     "endian='little', length=-1, linked=True, name='b')\n")),
                 qPrintable(saved));
    }

    // Veusz' bundled import plugins, read natively (importplugins.h)
    // RFC 1951 streams as zlib writes them (qCompress(): a 4-byte size,
    // the zlib header, the stream, the Adler-32): stored, fixed and
    // dynamic Huffman blocks, and NPZ files of deflated members
    // (numpy.savez_compressed())
    void compressedNpz() {
        auto raw = [](const QByteArray& data, int level) {
            const QByteArray z = qCompress(data, level);
            return z.mid(6, z.size() - 10);
        };
        QByteArray text;
        for (int i = 0; i < 2000; ++i)
            text += QByteArray::number(i * i % 977) + (i % 7 ? ' ' : '\n');
        for (int level : {0, 1, 9}) {
            QCOMPARE(inflateRaw(raw(text, level), text.size()), text);
            QCOMPARE(inflateRaw(raw("ab", level), 2), QByteArray("ab"));
        }
        QCOMPARE(crc32("123456789"), std::uint32_t(0xcbf43926));
        // too large, cut short, not valid
        QVERIFY_THROWS_EXCEPTION(Error, inflateRaw(raw(text, 9), text.size() - 1));
        QVERIFY_THROWS_EXCEPTION(Error, inflateRaw(raw(text, 9).chopped(20), text.size()));
        QVERIFY_THROWS_EXCEPTION(Error, inflateRaw(QByteArray("\xff\xff\xff", 3), 100));

        // an NPZ file: a ZIP of NPY files, one deflated
        auto npy = [](const std::vector<double>& v) {
            QByteArray header = QStringLiteral("{'descr': '<f8', 'fortran_order': False, "
                                               "'shape': (%1,), }")
                                    .arg(v.size())
                                    .toLatin1();
            while ((10 + header.size() + 1) % 64)
                header += ' ';
            header += '\n';
            QByteArray out("\x93NUMPY\x01\x00", 8);
            char len[2];
            qToLittleEndian<quint16>(quint16(header.size()), len);
            out.append(len, 2);
            out += header;
            for (double x : v) {
                char b[8];
                qToLittleEndian<double>(x, b);
                out.append(b, 8);
            }
            return out;
        };
        struct Member {
            QByteArray name, data;
            bool deflate;
        };
        auto u16 = [](QByteArray& b, int v) {
            char c[2];
            qToLittleEndian<quint16>(quint16(v), c);
            b.append(c, 2);
        };
        auto u32 = [](QByteArray& b, quint32 v) {
            char c[4];
            qToLittleEndian<quint32>(v, c);
            b.append(c, 4);
        };
        // (zip64: the sizes, offsets and counts in ZIP64 records, as
        // Python's zipfile writes them for large files)
        auto zip = [&](const std::vector<Member>& members, bool zip64 = false) {
            auto u64 = [](QByteArray& b, quint64 v) {
                char c[8];
                qToLittleEndian<quint64>(v, c);
                b.append(c, 8);
            };
            QByteArray out, central;
            for (const Member& m : members) {
                const QByteArray stored = m.deflate ? raw(m.data, 6) : m.data;
                const quint32 offset = quint32(out.size());
                for (QByteArray* b : {&out, &central}) {
                    const bool dir = b == &central;
                    u32(*b, dir ? 0x02014b50 : 0x04034b50);
                    if (dir)
                        u16(*b, 20); // made by
                    u16(*b, 20);
                    u16(*b, 0);
                    u16(*b, m.deflate ? 8 : 0);
                    u32(*b, 0); // time, date
                    u32(*b, crc32(m.data));
                    const bool big64 = zip64 && dir;
                    u32(*b, big64 ? 0xffffffff : quint32(stored.size()));
                    u32(*b, big64 ? 0xffffffff : quint32(m.data.size()));
                    u16(*b, int(m.name.size()));
                    u16(*b, big64 ? 4 + 4 + 24 : 0);
                    if (dir) {
                        u16(*b, 0); // comment, disk, attributes
                        u16(*b, 0);
                        u16(*b, 0);
                        u32(*b, 0);
                        u32(*b, big64 ? 0xffffffff : offset);
                    }
                    *b += m.name;
                    if (big64) {
                        u16(*b, 0x5455); // another block first
                        u16(*b, 0);
                        u16(*b, 0x0001);
                        u16(*b, 24);
                        u64(*b, quint64(m.data.size()));
                        u64(*b, quint64(stored.size()));
                        u64(*b, offset);
                    }
                    if (!dir)
                        *b += stored;
                }
            }
            const quint32 at = quint32(out.size());
            out += central;
            if (zip64) {
                const quint64 record = quint64(out.size());
                u32(out, 0x06064b50);
                u64(out, 44);
                u16(out, 45);
                u16(out, 45);
                u32(out, 0);
                u32(out, 0);
                u64(out, members.size());
                u64(out, members.size());
                u64(out, quint64(central.size()));
                u64(out, at);
                u32(out, 0x07064b50); // the locator
                u32(out, 0);
                u64(out, record);
                u32(out, 1);
            }
            u32(out, 0x06054b50);
            u32(out, 0);
            u16(out, zip64 ? 0xffff : int(members.size()));
            u16(out, zip64 ? 0xffff : int(members.size()));
            u32(out, quint32(central.size()));
            u32(out, zip64 ? 0xffffffff : at);
            u16(out, 0);
            return out;
        };
        std::vector<double> big;
        for (int i = 0; i < 500; ++i)
            big.push_back(std::sin(i * 0.1));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        {
            QFile f(tmp.filePath(QStringLiteral("c.npz")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(zip({{"x.npy", npy(big), true}, {"y.npy", npy({1.5, 2.5}), false}}));
        }
        Document doc;
        QVERIFY(loadCommandScript(doc,
                                  QStringLiteral("ImportFilePlugin('Numpy NPZ import', 'c.npz')\n"),
                                  tmp.path())
                    .ok);
        QVERIFY(oneD(doc, QStringLiteral("x")));
        QCOMPARE(oneD(doc, QStringLiteral("x"))->data(), big);
        QCOMPARE(oneD(doc, QStringLiteral("y"))->data(), (std::vector<double>{1.5, 2.5}));

        // the same as ZIP64
        {
            QFile f(tmp.filePath(QStringLiteral("z.npz")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(zip({{"x.npy", npy(big), true}, {"y.npy", npy({1.5, 2.5}), false}}, true));
        }
        Document doc64;
        QVERIFY(loadCommandScript(doc64,
                                  QStringLiteral("ImportFilePlugin('Numpy NPZ import', 'z.npz')\n"),
                                  tmp.path())
                    .ok);
        QVERIFY(doc64.dataset(QStringLiteral("x")));
        QCOMPARE(oneD(doc64, QStringLiteral("x"))->data(), big);
        QCOMPARE(oneD(doc64, QStringLiteral("y"))->data(), (std::vector<double>{1.5, 2.5}));

        // small files that would use up the memory: the problem, if any
        const auto problem = [&](const QByteArray& file) {
            const QString path = tmp.filePath(QStringLiteral("large.npz"));
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(file) != file.size())
                return QStringLiteral("not written");
            f.close();
            try {
                Document d;
                CommandInterface(d).ImportFilePlugin(QStringLiteral("Numpy NPZ import"), path, {});
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        const auto array = [&](const char* type, int count, int size) {
            QByteArray a = npy({});
            a.replace("'<f8'", type).replace("(0,)", "(" + QByteArray::number(count) + ",)");
            const int header = 10 + (uchar(a[8]) | uchar(a[9]) << 8);
            // (the header's length is kept by its padding)
            a = a.leftJustified(header, ' ', true);
            return a + QByteArray(qsizetype(count) * size, '\0');
        };
        const QString tooLarge = QStringLiteral("too large");
        // much smaller packed, but not large
        QCOMPARE(problem(zip({{"a.npy", array("'|b1'", 5000000, 1), true}})), QString());
        // a size stated as 2 GB: refused before unpacking
        QByteArray one = zip({{"a.npy", npy(big), true}});
        const qsizetype central = one.indexOf("PK\x01\x02");
        QByteArray stated = one;
        qToLittleEndian<quint32>(0x7fffffff, stated.data() + central + 24);
        QVERIFY(problem(stated).contains(tooLarge));
        // 30 MB of text, for which strings would take 2 GB
        QVERIFY(problem(zip({{"a.npy", array("'|S1'", 35000000, 1), true}})).contains(tooLarge));
        // many members with the same data
        const qsizetype end = one.indexOf("PK\x05\x06");
        const QByteArray entry = one.mid(central, end - central);
        QByteArray shared = one.left(central) + entry.repeated(1000) + one.mid(end);
        qToLittleEndian<quint16>(1000, shared.data() + shared.size() - 12);
        QCOMPARE(problem(shared), QStringLiteral("File is not in NPZ format"));
    }

    // Veusz cnvtImportNumpyArray(): datetime64 arrays as date datasets,
    // seconds from 2009-01-01 rounded down (values from numpy 2.5)
    void npyDates() {
        auto npy = [](const QString& descr, const std::vector<qint64>& v) {
            QByteArray header = QStringLiteral("{'descr': '%1', 'fortran_order': False, "
                                               "'shape': (%2,), }")
                                    .arg(descr)
                                    .arg(v.size())
                                    .toLatin1();
            while ((10 + header.size() + 1) % 64)
                header += ' ';
            header += '\n';
            QByteArray out("\x93NUMPY\x01\x00", 8);
            char len[2];
            qToLittleEndian<quint16>(quint16(header.size()), len);
            out.append(len, 2);
            out += header;
            for (qint64 x : v) {
                char b[8];
                qToLittleEndian<qint64>(x, b);
                out.append(b, 8);
            }
            return out;
        };
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto load = [&](const QString& descr, const std::vector<qint64>& v) {
            QFile f(tmp.filePath(QStringLiteral("d.npy")));
            if (!f.open(QIODevice::WriteOnly))
                return std::vector<double>{};
            f.write(npy(descr, v));
            f.close();
            Document doc;
            loadCommandScript(
                doc, QStringLiteral("ImportFilePlugin('Numpy NPY import', 'd.npy', name='t')\n"),
                tmp.path());
            const auto* d =
                dynamic_cast<const DatasetDateTime*>(doc.dataset(QStringLiteral("t")).get());
            return d ? d->data() : std::vector<double>{};
        };
        using V = std::vector<double>;
        const qint64 nat = std::numeric_limits<qint64>::min();
        QCOMPARE(load(QStringLiteral("<M8[ms]"), {1230768001500, -304948799750, nat}),
                 (V{1.0, -1535716800.0, -9.223372036854776e+18}));
        QCOMPARE(load(QStringLiteral("<M8[ms]"), {-1500, 1500}), (V{-1230768002.0, -1230767999.0}));
        QCOMPARE(load(QStringLiteral("<M8[Y]"), {40, -1}), (V{31536000.0, -1262304000.0}));
        QCOMPARE(load(QStringLiteral("<M8[M]"), {482, -2}), (V{36633600.0, -1236038400.0}));
        QCOMPARE(load(QStringLiteral("<M8[D]"), {14246}), (V{86400.0}));
        QCOMPARE(load(QStringLiteral("<M8[ns]"), {1230768000999999999}), (V{0.0}));
        QCOMPARE(load(QStringLiteral("<M8[2h]"), {1}), (V{-1230760800.0}));
    }

    // numeric npy elements of each size, in both byte orders
    void npyNumbers() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        // raw element bytes as written by numpy (each byte order spelled out)
        auto load = [&](const QString& descr, int n, const QByteArray& raw) {
            QByteArray header = QStringLiteral("{'descr': '%1', 'fortran_order': False, "
                                               "'shape': (%2,), }")
                                    .arg(descr)
                                    .arg(n)
                                    .toLatin1();
            while ((10 + header.size() + 1) % 64)
                header += ' ';
            header += '\n';
            QByteArray out("\x93NUMPY\x01\x00", 8);
            char len[2];
            qToLittleEndian<quint16>(quint16(header.size()), len);
            out.append(len, 2);
            out += header;
            out += raw;
            QFile f(tmp.filePath(QStringLiteral("n.npy")));
            if (!f.open(QIODevice::WriteOnly))
                return std::vector<double>{};
            f.write(out);
            f.close();
            Document doc;
            loadCommandScript(
                doc, QStringLiteral("ImportFilePlugin('Numpy NPY import', 'n.npy', name='t')\n"),
                tmp.path());
            const auto* d = dynamic_cast<const Dataset1D*>(doc.dataset(QStringLiteral("t")).get());
            return d ? d->data() : std::vector<double>{};
        };
        using V = std::vector<double>;
        using B = QByteArray;
        QCOMPARE(load(QStringLiteral(">i4"), 3, B("\0\0\0\x01\xff\xff\xff\xfe\0\0\x01\x2c", 12)),
                 (V{1, -2, 300}));
        QCOMPARE(load(QStringLiteral("<i2"), 2, B("\x01\0\xfe\xff", 4)), (V{1, -2}));
        QCOMPARE(load(QStringLiteral("|i1"), 2, B("\x05\xfb", 2)), (V{5, -5}));
        QCOMPARE(load(QStringLiteral(">i8"), 1, B("\xff\xff\xff\xff\xff\xff\xff\xfd", 8)),
                 (V{-3}));
        QCOMPARE(load(QStringLiteral("<u2"), 2, B("\x07\0\xff\xff", 4)), (V{7, 65535}));
        QCOMPARE(load(QStringLiteral(">u4"), 1, B("\xff\xff\xff\xff", 4)), (V{4294967295.0}));
        QCOMPARE(load(QStringLiteral(">f8"), 2, B("\x3f\xf8\0\0\0\0\0\0\xc0\0\0\0\0\0\0\0", 16)),
                 (V{1.5, -2.0}));
        QCOMPARE(load(QStringLiteral("<f4"), 1, B("\0\0\x50\x40", 4)), (V{3.25}));
        QCOMPARE(load(QStringLiteral(">f4"), 1, B("\x40\x50\0\0", 4)), (V{3.25}));
        QCOMPARE(load(QStringLiteral("|b1"), 3, B("\x01\0\x01", 3)), (V{1, 0, 1}));
    }

    void importPlugins() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        auto write = [&](const QString& name, const QByteArray& bytes) {
            QFile f(tmp.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(bytes);
        };
        // QDP: error columns (serr, then terr with the larger error
        // positive), comments, continued lines and missing values
        write(QStringLiteral("a.qdp"), "read serr 1\nread terr 2\n! comment\n"
                                       "1 0.1 5 1 -2\n2 0.2 6-\n -3 2\nno no no no no\n");
        // groups split by "no" lines, and 2D data with its axis
        write(QStringLiteral("b.qdp"), "skip single\n1 2\nno no\n3 4\n");
        write(QStringLiteral("c.qdp"), "xax lin 10 2\ndg 1 1 1 2 2\n1 2\n3 4\n");
        // NPY: a Fortran-ordered 2x2 array, as data with errors
        QByteArray npy("\x93NUMPY\x01\x00", 8);
        QByteArray header = "{'descr': '<f8', 'fortran_order': True, 'shape': (2, 2), }";
        header.append(QByteArray(63 - header.size(), ' ')).append('\n');
        npy.append(char(header.size())).append('\0').append(header);
        for (double v : {1.0, 2.0, 3.0, 4.0})
            npy.append(reinterpret_cast<const char*>(&v), sizeof v); // (little-endian hosts)
        write(QStringLiteral("d.npy"), npy);
        // Gnuplot 2D: blocks of rows, sorted by y then x
        write(QStringLiteral("e.dat"), "# z(x, y)\n0 0 1\n0 1 2\n\n1 0 3\n1 1 4\n");

        Document doc;
        const LoadResult r = loadCommandScript(doc, QStringLiteral(
            "ImportFilePlugin('QDP import', 'a.qdp', linked=True)\n"
            "ImportFilePlugin('QDP import', 'b.qdp', names=('a',), linked=True)\n"
            "ImportFilePlugin('QDP import', 'c.qdp', names=('img',))\n"
            "ImportFilePlugin('Numpy NPY import', 'd.npy', name='n', linked=True)\n"
            "ImportFilePlugin('Gnuplot 2D data import plugin', 'e.dat', name='g', "
            "subtract=1.0, mult=2, linked=True)\n"
            "ImportFilePlugin('Some other plugin', 'e.dat')\n"), tmp.path());
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.preservedCount, 1); // the plugin Feusz does not have

        const double nan = std::nan("");
        auto same = [](const Column& a, const Column& b) {
            if (a.size() != b.size())
                return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i]))))
                    return false;
            return true;
        };
        const Dataset1D* v1 = oneD(doc, QStringLiteral("vec1"));
        const Dataset1D* v2 = oneD(doc, QStringLiteral("vec2"));
        QVERIFY(v1 && v2);
        QVERIFY(same(v1->data(), {1, 2, nan}));
        QVERIFY(same(*v1->serr(), {0.1, 0.2, nan}));
        QVERIFY(same(v2->data(), {5, 6, nan}));
        QVERIFY(same(*v2->perr(), {1, 2, nan}));
        QVERIFY(same(*v2->nerr(), {-2, -3, nan}));
        QVERIFY(same(oneD(doc, QStringLiteral("a_1"))->data(), {1}));
        QVERIFY(same(oneD(doc, QStringLiteral("vec2_1"))->data(), {2}));
        QVERIFY(same(oneD(doc, QStringLiteral("a_2"))->data(), {3}));
        const auto* img = dynamic_cast<const Dataset2D*>(doc.dataset(QStringLiteral("img")).get());
        QVERIFY(img);
        QCOMPARE(img->rows(), (std::vector<Column>{{1, 3}, {2, 4}}));
        QCOMPARE(img->xAxis().range, std::optional(Dataset2D::Range(9, 13)));
        QCOMPARE(img->yAxis().range, std::optional(Dataset2D::Range(0, 2))); // (default)

        const Dataset1D* n = oneD(doc, QStringLiteral("n"));
        QVERIFY(n);
        QVERIFY(same(n->data(), {1, 2}));
        QVERIFY(same(*n->serr(), {3, 4}));

        const auto* g = dynamic_cast<const Dataset2D*>(doc.dataset(QStringLiteral("g")).get());
        QVERIFY(g);
        QCOMPARE(g->rows(), (std::vector<Column>{{0, 4}, {2, 6}}));
        QCOMPARE(g->xAxis().range, std::optional(Dataset2D::Range(0, 1)));
        QCOMPARE(g->yAxis().range, std::optional(Dataset2D::Range(0, 1)));

        // linked imports are saved as Veusz LinkedFilePlugin does: the
        // plugin's fields as given, sorted with the other parameters
        const QString saved = dataSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QStringLiteral(
                     "ImportFilePlugin('QDP import', 'b.qdp', linked=True, names=('a',))\n")),
                 qPrintable(saved));
        QVERIFY(saved.contains(QStringLiteral(
            "ImportFilePlugin('Numpy NPY import', 'd.npy', linked=True, name='n')\n")));
        QVERIFY(saved.contains(QStringLiteral("ImportFilePlugin('Gnuplot 2D data import plugin', "
                                              "'e.dat', linked=True, mult=2, name='g', "
                                              "subtract=1.0)\n")));
        QVERIFY(saved.contains(QStringLiteral("ImportFilePlugin('Some other plugin', 'e.dat')")));

        // NPZ (Veusz' self-test file): every array, named by its member
        Document npz;
        QVERIFY(loadCommandScript(npz,
                                  QStringLiteral("ImportFilePlugin('Numpy NPZ import', "
                                                 "'testdat.npz', errorsin2d=False)\n"),
                                  QStringLiteral(FEUSZ_SELFTEST_DIR))
                    .ok);
        QCOMPARE(npz.datasets().size(), size_t(4));
        QCOMPARE(oneD(npz, QStringLiteral("a"))->size(), qsizetype(10));
        const auto* d =
            dynamic_cast<const Dataset2D*>(npz.dataset(QStringLiteral("d")).get());
        QVERIFY(d);
        QCOMPARE(d->rows()[0], (Column{0.1, 1, -2}));

        // a file that is not valid: the command is kept, with a warning
        write(QStringLiteral("bad.npy"), "not numpy");
        Document bad;
        const LoadResult rb = loadCommandScript(
            bad, QStringLiteral("ImportFilePlugin('Numpy NPY import', 'bad.npy', name='x')\n"),
            tmp.path());
        QVERIFY(rb.ok);
        QCOMPARE(rb.preservedCount, 1);
        QVERIFY(!rb.warnings.isEmpty());
    }

    void arraySizes() {
        using S = std::vector<qsizetype>;
        const qsizetype big = qsizetype(1) << 32;
        QCOMPARE(arraySize(S{}), std::optional<qsizetype>(1));
        QCOMPARE(arraySize(S{2, 3, 4}), std::optional<qsizetype>(24));
        QCOMPARE(arraySize(S{3, 0}), std::optional<qsizetype>(0));
        QCOMPARE(arraySize(S{0, 5000000}), std::optional<qsizetype>(0));
        QVERIFY(!arraySize(S{-1, -4}));
        QVERIFY(!arraySize(S{big, big}));
        QVERIFY(!arraySize(S{big, big, 0}));
        QVERIFY(!arraySize(S{big, 0})); // (too many empty rows)
        QVERIFY(!arraySize(S{0, big}));
        QCOMPARE(arraySize(S(64, 1)), std::optional<qsizetype>(1));
        QVERIFY(!arraySize(S(65, 1)));
    }

    // Blank lines together add dimensions
    void manyDimensions() {
        const auto rank = [](int blankLines) {
            Document doc;
            CommandInterface ci(doc);
            const QString blank(blankLines, QLatin1Char('\n'));
            ci.ImportStringND(QStringLiteral("n"),
                              QStringLiteral("1 2\n") + blank + QStringLiteral("3 4\n"));
            return int(static_cast<const DatasetND&>(*doc.datasets().at(QStringLiteral("n")).dataset)
                           .shape()
                           .size());
        };
        QCOMPARE(rank(1), 3);
        QCOMPARE(rank(62), 64);
        QVERIFY_THROWS_EXCEPTION(Error, rank(63));
        QVERIFY_THROWS_EXCEPTION(Error, rank(100000));
    }

    // Undefined values are NaN: BLANK in images (as astropy 8.0.3 gives
    // them), TNULLn in tables (Veusz keeps the number, D23)
    void fitsUndefined() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("null.fits"));
        using Cards = std::vector<std::pair<QByteArray, QByteArray>>;
        const auto header = [](const Cards& cards) {
            QByteArray h;
            for (const auto& [key, value] : cards)
                h += (key.leftJustified(8, ' ') + "= " + value).leftJustified(80, ' ');
            return (h + "END").leftJustified(2880, ' ');
        };
        const auto bytes = [](auto... values) {
            QByteArray out;
            const auto add = [&out](auto v) {
                char b[sizeof v];
                qToBigEndian(v, b);
                out.append(b, sizeof v);
            };
            (add(values), ...);
            return out;
        };
        // the values as text, to compare NaN
        const auto read = [&](const QByteArray& file) {
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(file) != file.size())
                return QStringLiteral("cannot write");
            f.close();
            Document doc;
            const LoadResult r = loadCommandScript(
                doc, QStringLiteral("ImportFileFITS('null.fits', ['/'])\n"), tmp.path());
            if (!r.ok || doc.datasets().size() != 1)
                return r.error + r.warnings.join(QLatin1Char(' '));
            QStringList out;
            for (double v : oneD(doc, doc.datasets().begin()->first)->data())
                out << QString::number(v, 'g', 17);
            return out.join(QLatin1Char(' '));
        };
        const auto image = [&](const char* bitpix, const QByteArray& data, const Cards& extra) {
            Cards cards{{"SIMPLE", "T"}, {"BITPIX", bitpix}, {"NAXIS", "1"},
                        {"NAXIS1", QByteArray::number(data.size() * 8 /
                                                      std::abs(QByteArray(bitpix).toInt()))}};
            cards.insert(cards.end(), extra.begin(), extra.end());
            return read(header(cards) + data.leftJustified(2880, '\0'));
        };
        const QByteArray shorts = bytes(qint16(-32768), qint16(1), qint16(-1));
        QCOMPARE(image("16", shorts, {{"BLANK", "-32768"}, {"BSCALE", "0.5"}}),
                 QStringLiteral("nan 0.5 -0.5"));
        QCOMPARE(image("16", shorts, {{"BLANK", "-32768"}}), QStringLiteral("nan 1 -1"));
        // (the number stored, not the scaled one)
        QCOMPARE(image("16", shorts, {{"BLANK", "-1"}, {"BZERO", "32768"}}),
                 QStringLiteral("0 32769 nan"));
        QCOMPARE(image("8", bytes(quint8(0), quint8(255)), {{"BLANK", "255"}}),
                 QStringLiteral("0 nan"));
        QCOMPARE(image("32", bytes(qint32(-7), qint32(7)), {{"BLANK", "-7"}}),
                 QStringLiteral("nan 7"));
        // (neighbours that are the same as doubles)
        const qint64 large = qint64(1) << 62;
        QCOMPARE(image("64", bytes(large, large + 1), {{"BLANK", QByteArray::number(large)}}),
                 QStringLiteral("nan 4.6116860184273879e+18"));
        // not a value of the image, not an integer, not an integer image
        QCOMPARE(image("16", shorts, {{"BLANK", "65535"}}), QStringLiteral("-32768 1 -1"));
        QCOMPARE(image("16", shorts, {{"BLANK", "'-1'"}}), QStringLiteral("-32768 1 -1"));
        QCOMPARE(image("-32", bytes(0.0f, 5.0f), {{"BLANK", "5"}}), QStringLiteral("0 5"));

        const auto table = [&](const char* type, const char* form, int rows,
                               const QByteArray& data, const Cards& extra) {
            Cards cards{{"XTENSION", type}, {"BITPIX", "8"}, {"NAXIS", "2"},
                        {"NAXIS1", QByteArray::number(data.size() / rows)},
                        {"NAXIS2", QByteArray::number(rows)}, {"PCOUNT", "0"}, {"GCOUNT", "1"},
                        {"TFIELDS", "1"}, {"TTYPE1", "'a'"}, {"TBCOL1", "1"}, {"TFORM1", form}};
            cards.insert(cards.end(), extra.begin(), extra.end());
            return read(header({{"SIMPLE", "T"}, {"BITPIX", "8"}, {"NAXIS", "0"}}) +
                        header(cards) + data.leftJustified(2880, ' '));
        };
        const char* const bin = "'BINTABLE'";
        const char* const ascii = "'TABLE   '";
        QCOMPARE(table(bin, "'I'", 2, bytes(qint16(-99), qint16(1)), {{"TNULL1", "-99"}}),
                 QStringLiteral("nan 1"));
        QCOMPARE(table(bin, "'J'", 2, bytes(qint32(-99), qint32(1)),
                       {{"TNULL1", "-99"}, {"TSCAL1", "0.5"}, {"TZERO1", "2"}}),
                 QStringLiteral("nan 2.5"));
        QCOMPARE(table(bin, "'I'", 2, bytes(qint16(-99), qint16(1)), {{"TNULL2", "-99"}}),
                 QStringLiteral("-99 1"));
        QCOMPARE(table(bin, "'E'", 2, bytes(-99.0f, 1.0f), {{"TNULL1", "-99"}}),
                 QStringLiteral("-99 1"));
        QCOMPARE(table(ascii, "'I5'", 3, "  -99    7     ",
                       {{"TNULL1", "'  -99'"}, {"TSCAL1", "2"}}),
                 QStringLiteral("nan 14 nan"));
        QCOMPARE(table(ascii, "'F5.1'", 2, "  ***  7.5", {{"TNULL1", "'***'"}}),
                 QStringLiteral("nan 7.5"));
    }

    // Damaged files whose sizes are not true are refused, and nothing
    // outside them is read (review of a8a5a30: each of these crashed or
    // did not end)
    void damagedArrayFiles() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString path = tmp.filePath(QStringLiteral("damaged"));
        auto write = [&](const QByteArray& bytes) {
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        auto fails = [](const std::function<void()>& run) {
            try {
                run();
            } catch (const Error& e) {
                return !e.message().isEmpty();
            }
            return false;
        };

        // FITS: a header block for each HDU, then a block of zeros
        using Cards = std::vector<std::pair<const char*, const char*>>;
        auto header = [](const Cards& cards) {
            QByteArray h;
            for (const auto& [key, value] : cards)
                h += (QByteArray(key).leftJustified(8, ' ') + "= " + value).leftJustified(80, ' ');
            return (h + "END").leftJustified(2880, ' ');
        };
        auto fitsFails = [&](const QByteArray& bytes) {
            return write(bytes) && fails([&] {
                FitsImportParams p;
                p.items = {QStringLiteral("/")};
                feusz::importFits(path, p);
            });
        };
        auto table = [&](const char* rowBytes, const char* rows, const char* form,
                         const char* gcount = "1", const char* type = "'BINTABLE'") {
            return header({{"SIMPLE", "T"}, {"BITPIX", "8"}, {"NAXIS", "0"}}) +
                   header({{"XTENSION", type}, {"BITPIX", "8"}, {"NAXIS", "2"},
                           {"NAXIS1", rowBytes}, {"NAXIS2", rows}, {"PCOUNT", "0"},
                           {"GCOUNT", gcount}, {"TFIELDS", "1"}, {"TTYPE1", "'a'"},
                           {"TBCOL1", "1"}, {"TFORM1", form}}) +
                   QByteArray(2880, '\0');
        };
        // (the file itself is right)
        QVERIFY(write(table("8", "2", "'1D'")));
        FitsImportParams all;
        all.items = {QStringLiteral("/")};
        QCOMPARE(feusz::importFits(path, all).size(), size_t(1));
        for (const char* form : {"'2D'", "'100000000D'", "'2000000000A'", "'2000000000X'",
                                 "'9000000000000000000M'"})
            QVERIFY2(fitsFails(table("8", "2", form)), form);
        QVERIFY(fitsFails(table("-5760", "1", "'1D'")));
        QVERIFY(fitsFails(table("8", "-1", "'1D'")));
        QVERIFY(fitsFails(table("4294967296", "4294967296", "'1D'")));
        QVERIFY(fitsFails(table("0", "1000000000000", "'0A'")));
        QVERIFY(fitsFails(table("8", "1000", "'1D'", "0")));
        QVERIFY(fitsFails(table("8", "1", "'1D'", "-720")));
        QVERIFY(fitsFails(table("8", "2", "'E16.7'", "1", "'TABLE'")));
        QVERIFY(fitsFails(header({{"SIMPLE", "T"}, {"BITPIX", "8"},
                                  {"NAXIS", "1000000000000"}})));
        QVERIFY(fitsFails(header({{"SIMPLE", "T"}, {"BITPIX", "0"}, {"NAXIS", "1"},
                                  {"NAXIS1", "100000"}})));
        QVERIFY(fitsFails(header({{"SIMPLE", "T"}, {"BITPIX", "8"}, {"NAXIS", "0"}}) +
                          header({{"XTENSION", "'IMAGE'"}, {"BITPIX", "-64"}, {"NAXIS", "1"},
                                  {"NAXIS1", "100000"}, {"PCOUNT", "0"}, {"GCOUNT", "0"}})));

        // NPY
        auto npyFails = [&](const QByteArray& descr, const QByteArray& shape) {
            const QByteArray h = "{'descr': '" + descr + "', 'fortran_order': False, 'shape': " +
                                 shape + ", }\n";
            return write(QByteArray("\x93NUMPY\x01\x00", 8) + char(h.size()) + '\0' + h +
                         QByteArray(16, '\0')) &&
                   fails([&] {
                       importWithPlugin(QStringLiteral("Numpy NPY import"), path, QString(),
                                        {{QStringLiteral("name"), QStringLiteral("x")}});
                   });
        };
        QVERIFY(!npyFails("<f8", "(2,)"));
        QVERIFY(npyFails("<f8", "(3,)"));
        QVERIFY(npyFails("<f8", "(4294967296, 4294967296)"));
        QVERIFY(npyFails("<f8", "(1000000000000, 0)"));
        QVERIFY(npyFails("<M8", "(2,)"));

        // QDP: 2D groups are counted from 1
        auto qdpFails = [&](const QByteArray& group) {
            return write("dg " + group + "\n1 2 3\n4 5 6\n") && fails([&] {
                       importWithPlugin(
                           QStringLiteral("QDP import"), path, QStringLiteral("utf_8"),
                           {{QStringLiteral("names"), QVariantList{QStringLiteral("a")}}});
                   });
        };
        QVERIFY(!qdpFails("1 1 1 2 2"));
        QVERIFY(qdpFails("0 1 1 2 2"));
        QVERIFY(qdpFails("-900000 1 1 2 2"));
        QVERIFY(qdpFails("1 1 -2147483648 2 2"));

        // n-dimensional text
        auto ndFails = [&](const QString& shape) {
            return fails([&] {
                Document doc;
                CommandInterface(doc).ImportStringND(QStringLiteral("x"),
                                                     QStringLiteral("shape %1\n1 2 3 4\n").arg(shape));
            });
        };
        QVERIFY(!ndFails(QStringLiteral("2 -1")));
        QVERIFY(ndFails(QStringLiteral("-1 -4")));
        QVERIFY(ndFails(QStringLiteral("-2 -2")));
        QVERIFY(ndFails(QStringLiteral("4294967296 4294967296 4")));
    }

    // What the import dialog shows of Veusz' FITS self-test file: as
    // Veusz' dialog_fits.constructTree() makes it (recorded with Veusz
    // 4.2.1 and astropy 7.1.0)
    void fitsTreeOfSelfTestFile() {
        const ImportTreeNode root =
            fitsTree(QStringLiteral(FEUSZ_SELFTEST_DIR) + QStringLiteral("/fits_test.fits"));
        QStringList lines;
        const std::function<void(const ImportTreeNode&, int)> walk = [&](const ImportTreeNode& n,
                                                                         int depth) {
            static const char* const kinds[] = {"Group", "Table", "Data", "Empty"};
            QString line = QString(depth * 2, QLatin1Char(' ')) +
                           QStringLiteral("%1 %2 [%3]")
                               .arg(QLatin1String(kinds[int(n.type)]), n.name, n.fullName);
            QStringList shape;
            for (qsizetype s : n.shape)
                shape << QString::number(s);
            if (n.type == ImportTreeNode::Type::Data)
                line += QStringLiteral(" %1 %2").arg(n.dataType, n.rawType);
            if (!shape.isEmpty())
                line += QStringLiteral(" (%1)").arg(shape.join(QLatin1Char(',')));
            for (auto it = n.attrs.constBegin(); it != n.attrs.constEnd(); ++it)
                line += QStringLiteral(" %1=%2").arg(it.key(), it.value().toString());
            lines << line;
            for (const ImportTreeNode& c : n.children)
                walk(c, depth + 1);
        };
        walk(root, 0);
        const QStringList expected = {
            QStringLiteral("Group / [/]"),
            QStringLiteral("  Data primary [0] [/primary] numeric -64 (5,5)"),
            QStringLiteral("  Table hdu1 [1] [/hdu1] (3)"),
            QStringLiteral("    Data target [/hdu1/target] text 20A (3)"),
            QStringLiteral("    Data v_mag [/hdu1/v_mag] numeric E (3)"),
            QStringLiteral("  Table hdu2 [2] [/hdu2] (10)"),
            QStringLiteral("    Data x [/hdu2/x] numeric E (10)"),
            QStringLiteral("    Data y [/hdu2/y] numeric E (10)"),
            QStringLiteral("    Data yerr [/hdu2/yerr] numeric E (10) name=y (+-)"),
            QStringLiteral("    Data ycomb [/hdu2/ycomb] numeric 2E (10,2) twod_as_oned=1"),
            QStringLiteral("  Data wcstest42 [3] [/wcstest42] numeric -64 (8,8)"),
        };
        QCOMPARE(lines, expected);
    }

    // FITS files (Veusz ImportFileFITS), read by Feusz itself: Veusz'
    // self-test file has an image, two tables (text, numbers, VEUSZ
    // keywords, a 2-element column) and an image with WCS keywords
    void importFits() {
        const QString dir = QStringLiteral(FEUSZ_SELFTEST_DIR);
        Document doc;
        LoadResult r = loadCommandScript(
            doc, QStringLiteral("ImportFileFITS('fits_test.fits', ['/'], linked=True)\n"), dir);
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));
        const auto* img =
            dynamic_cast<const Dataset2D*>(doc.dataset(QStringLiteral("primary")).get());
        QVERIFY(img);
        QCOMPARE(img->rows().size(), size_t(5));
        QCOMPARE(img->rows()[0], (Column{0, 1, 2, 3, 4}));
        const auto* names =
            dynamic_cast<const DatasetText*>(doc.dataset(QStringLiteral("target")).get());
        QVERIFY(names);
        QCOMPARE(names->data(), (QStringList{QStringLiteral("NGC1001"), QStringLiteral("NGC1002"),
                                             QStringLiteral("NGC1003")}));
        QCOMPARE(oneD(doc, QStringLiteral("v_mag"))->data()[1], double(12.3f));
        // "yerr: NAME=y (+-)" makes yerr the errors of y; "ycomb:
        // twod_as_oned=1" reads the 2-element column as data and errors
        QVERIFY(!doc.dataset(QStringLiteral("yerr")));
        QCOMPARE((*oneD(doc, QStringLiteral("y"))->serr())[1], double(0.1f));
        QVERIFY(oneD(doc, QStringLiteral("ycomb"))->serr());
        // linear WCS: the ranges of the pixels' edges
        const auto* wcs =
            dynamic_cast<const Dataset2D*>(doc.dataset(QStringLiteral("wcstest42")).get());
        QVERIFY(wcs);
        QCOMPARE(wcs->xAxis().range, std::optional(Dataset2D::Range(2.875, 4.875)));
        QCOMPARE(wcs->yAxis().range, std::optional(Dataset2D::Range(18.25, 22.25)));
        QVERIFY(dataSaveText(doc, dir).contains(
            QStringLiteral("ImportFileFITS('fits_test.fits', ['/'], linked=True)\n")));

        // a slice through the image (a column), under another name
        Document sliced;
        QVERIFY(loadCommandScript(sliced,
                                  QStringLiteral("ImportFileFITS('fits_test.fits', ['/primary'], "
                                                 "namemap={'/primary': 's'}, slices={'/primary': "
                                                 "((None, None, None), 2)})\n"),
                                  dir)
                    .ok);
        QCOMPARE(oneD(sliced, QStringLiteral("s"))->data(), (Column{2, 4, 6, 8, 10}));

        // Veusz' old command: an HDU by its EXTNAME (in pixels), and table
        // columns with errors
        Document old;
        r = loadCommandScript(old, QStringLiteral(
            "ImportFITSFile('w', 'fits_test.fits', 'WCSTEST', linked=True)\n"
            "ImportFITSFile('m', 'fits_test.fits', 2, datacol='y', symerrcol='yerr')\n"), dir);
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));
        const auto* w = dynamic_cast<const Dataset2D*>(old.dataset(QStringLiteral("w")).get());
        QVERIFY(w);
        QCOMPARE(w->xAxis().range, std::optional(Dataset2D::Range(0, 8)));
        QVERIFY(oneD(old, QStringLiteral("m"))->serr());
        QVERIFY(dataSaveText(old, dir).contains(QStringLiteral(
            "ImportFileFITS('fits_test.fits', ['/wcstest42'], linked=True, namemap={'/wcstest42': "
            "'w'}, wcsmodes={'/wcstest42': 'pixel'})\n")));

        // a scaled integer image and an ASCII table, in a file made here
        auto header = [](const QStringList& cards) {
            QByteArray h;
            for (const QString& c : cards + QStringList{QStringLiteral("END")})
                h += c.leftJustified(80, QLatin1Char(' ')).toLatin1();
            return h.leftJustified((h.size() + 2879) / 2880 * 2880, ' ');
        };
        auto card = [](const char* key, const QString& value) {
            return QString::fromLatin1(key).leftJustified(8, QLatin1Char(' ')) +
                   QStringLiteral("= ") + value;
        };
        QByteArray fits = header({card("SIMPLE", QStringLiteral("T")),
                                  card("BITPIX", QStringLiteral("16")),
                                  card("NAXIS", QStringLiteral("1")),
                                  card("NAXIS1", QStringLiteral("3")),
                                  card("BSCALE", QStringLiteral("0.5")),
                                  card("BZERO", QStringLiteral("1.0D1")),
                                  card("VEUSZ", QStringLiteral("'name=scaled'"))});
        QByteArray image;
        for (qint16 v : {2, 4, -2}) {
            char b[2];
            qToBigEndian(v, b);
            image.append(b, 2);
        }
        fits += image.leftJustified(2880, '\0');
        fits += header({card("XTENSION", QStringLiteral("'TABLE   '")),
                        card("BITPIX", QStringLiteral("8")),
                        card("NAXIS", QStringLiteral("2")),
                        card("NAXIS1", QStringLiteral("8")),
                        card("NAXIS2", QStringLiteral("2")),
                        card("PCOUNT", QStringLiteral("0")),
                        card("GCOUNT", QStringLiteral("1")),
                        card("TFIELDS", QStringLiteral("2")),
                        card("TTYPE1", QStringLiteral("'a'")),
                        card("TFORM1", QStringLiteral("'I3'")),
                        card("TBCOL1", QStringLiteral("1")),
                        card("TTYPE2", QStringLiteral("'b'")),
                        card("TFORM2", QStringLiteral("'A5'")),
                        card("TBCOL2", QStringLiteral("4"))});
        fits += QByteArray("  1hello 22x    ").leftJustified(2880, ' ');
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QFile f(tmp.filePath(QStringLiteral("t.fits")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(fits);
        f.close();
        Document made;
        r = loadCommandScript(made, QStringLiteral("ImportFileFITS('t.fits', ['/'])\n"),
                              tmp.path());
        QVERIFY2(r.ok && r.warnings.isEmpty(),
                 qPrintable(r.error + r.warnings.join(QLatin1Char(' '))));
        QCOMPARE(oneD(made, QStringLiteral("scaled"))->data(), (Column{11, 12, 9}));
        QCOMPARE(oneD(made, QStringLiteral("a"))->data(), (Column{1, 22}));
        const auto* b = dynamic_cast<const DatasetText*>(made.dataset(QStringLiteral("b")).get());
        QVERIFY(b);
        QCOMPARE(b->data(), (QStringList{QStringLiteral("hello"), QStringLiteral("x")}));

        // an HDU that is not there: the command is kept, with a warning
        Document missing;
        r = loadCommandScript(missing, QStringLiteral("ImportFileFITS('t.fits', ['/nothing'])\n"),
                              tmp.path());
        QVERIFY(r.ok);
        QCOMPARE(r.preservedCount, 1);
        QVERIFY(!r.warnings.isEmpty());
    }

    // Built without the HDF5 library (test_hdf5 tests it otherwise): HDF5
    // imports are kept, with a warning, and saved again
    void importHdf5Unsupported() {
        if (hdf5Supported())
            QSKIP("built with HDF5: see test_hdf5");
        Document doc;
        const LoadResult r = loadCommandScript(
            doc, QStringLiteral("ImportFileHDF5('hdftest.hdf5', ['/nd'], linked=True)\n"),
            QStringLiteral(FEUSZ_SELFTEST_DIR));
        QVERIFY(r.ok);
        QCOMPARE(r.preservedCount, 1);
        QVERIFY(!r.warnings.isEmpty());
        QVERIFY(dataSaveText(doc).contains(
            QStringLiteral("ImportFileHDF5('hdftest.hdf5', ['/nd'], linked=True)")));
        // a document saved as HDF5 cannot be opened, and says why
        Document h5;
        const LoadResult r2 =
            loadDocumentFile(h5, QStringLiteral(FEUSZ_SELFTEST_DIR "/hdf5_doc.vszh5"));
        QVERIFY(!r2.ok);
        QVERIFY2(r2.error.contains(QLatin1String("without HDF5")), qPrintable(r2.error));
    }

    void importUndoRedo() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.TagDatasets(QStringLiteral("t"), QVariantList{QStringLiteral("x")});
        const QStringList names =
            ci.ImportString(QStringLiteral("x y(text)"), QStringLiteral("5 a\n6 b\n"));
        QCOMPARE(names, (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
        QCOMPARE(doc.dataset(QStringLiteral("x"))->size(), 2);
        QVERIFY(doc.datasets().at(QStringLiteral("x")).tags.isEmpty());
        QCOMPARE(doc.dataset(QStringLiteral("y"))->dataType(), QStringLiteral("text"));

        doc.undo();
        QCOMPARE(ci.GetDatasets(), QStringList{QStringLiteral("x")});
        QCOMPARE(doc.dataset(QStringLiteral("x"))->size(), 3);
        QCOMPARE(doc.datasets().at(QStringLiteral("x")).tags, QStringList{QStringLiteral("t")});
        doc.undo(); // tag
        QVERIFY(doc.datasets().at(QStringLiteral("x")).tags.isEmpty());
        doc.redo();
        doc.redo();
        QCOMPARE(ci.GetDatasets(), (QStringList{QStringLiteral("x"), QStringLiteral("y")}));

        doc.applyOperation(OperationDatasetsSet::remove(QStringLiteral("y")));
        QCOMPARE(ci.GetDatasets(), QStringList{QStringLiteral("x")});
        doc.undo();
        QCOMPARE(ci.GetDatasets(), (QStringList{QStringLiteral("x"), QStringLiteral("y")}));
    }

    void errors() {
        Document doc;
        CommandInterface ci(doc);
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetData(QStringLiteral("x"), QVariantList{1, 2},
                                                   QVariantList{1}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetData(QStringLiteral("x"),
                                                   QVariantList{QStringLiteral("a")}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetDataRange(QStringLiteral("r"), 0,
                                                        QVariantList{0, 1}));
        QVERIFY_THROWS_EXCEPTION(Error, ci.TagDatasets(QStringLiteral("t"),
                                                       QVariantList{QStringLiteral("nope")}));
        QVERIFY(ci.GetDatasets().isEmpty());
        QVERIFY(!doc.canUndo());
    }

    // Veusz CaptureStream and SimpleRead as used by data capture: expected
    // values from Veusz 4.2.1 given the same text in the same pieces
    void capture() {
        auto values = [](const std::shared_ptr<const Dataset>& ds) {
            return std::dynamic_pointer_cast<const Dataset1D>(ds)->data();
        };
        // only complete lines are read
        DataCapture c(QStringLiteral(" x y,+- "));
        c.addData(QStringLiteral("1 2 0.1\n3 4"));
        c.addData(QStringLiteral(" 0.2\n5 6 0.3\n7 8"));
        QCOMPARE(c.linesRead(), qsizetype(3));
        auto ds = c.datasets();
        QCOMPARE(ds.size(), size_t(2));
        QCOMPARE(values(ds.at(QStringLiteral("x"))), (Column{1, 3, 5}));
        const auto y = std::dynamic_pointer_cast<const Dataset1D>(ds.at(QStringLiteral("y")));
        QCOMPARE(y->data(), (Column{2, 4, 6}));
        QCOMPARE(*y->serr(), (Column{0.1, 0.2, 0.3}));
        QCOMPARE(c.counts().at(QStringLiteral("y")), qsizetype(3));
        // (Windows line ends, even split)
        DataCapture w(QStringLiteral("x"));
        w.addData(QStringLiteral("1\r"));
        w.addData(QStringLiteral("\n2\r\n"));
        QCOMPARE(values(w.datasets().at(QStringLiteral("x"))), (Column{1, 2}));

        // stopping after a number of lines
        DataCapture m(QStringLiteral("x y,+-"));
        m.setMaxLines(3);
        m.addData(QStringLiteral("1 2 0.1\n3 4"));
        QVERIFY(!m.maxLinesRead());
        m.addData(QStringLiteral(" 0.2\n5 6 0.3\n7 8 0.4\n"));
        QVERIFY(m.maxLinesRead());
        QCOMPARE(m.linesRead(), qsizetype(3));
        QCOMPARE(values(m.datasets().at(QStringLiteral("x"))), (Column{1, 3, 5}));

        // only the latest values kept, of all read; errors and text too
        DataCapture t(QStringLiteral("x y,+-"));
        t.setTail(2);
        t.addData(QStringLiteral("1 2 0.1\n3 4 0.2\n5 6 0.3\n7 8 0.4\n"));
        ds = t.datasets();
        QCOMPARE(values(ds.at(QStringLiteral("x"))), (Column{5, 7}));
        QCOMPARE(*std::dynamic_pointer_cast<const Dataset1D>(ds.at(QStringLiteral("y")))->serr(),
                 (Column{0.3, 0.4}));
        QCOMPARE(t.counts().at(QStringLiteral("x")), qsizetype(4));
        DataCapture text(QStringLiteral("a(text) b"));
        text.setTail(1);
        text.addData(QStringLiteral("p 1\nq 2\nr 3\n"));
        QCOMPARE(
            std::dynamic_pointer_cast<const DatasetText>(text.datasets().at(QStringLiteral("a")))
                ->data(),
            QStringList{QStringLiteral("r")});
    }

    void invalidConversions() {
        const SimpleReadResult r =
            simpleRead(QStringLiteral("x"), QStringLiteral("1\nfoo\nbar\n2\n"));
        QCOMPARE(r.invalidConversions.value(QStringLiteral("x")), 2);
        QCOMPARE(r.datasets.at(QStringLiteral("x"))->size(), 4);
    }

    void pythonFloat() {
        QCOMPARE(*pyFloatFromString(QStringLiteral(" 1_000.5 ")), 1000.5);
        QCOMPARE(*pyFloatFromString(QStringLiteral("-Infinity")), -INFINITY);
        QVERIFY(std::isnan(*pyFloatFromString(QStringLiteral("NaN"))));
        QCOMPARE(*pyFloatFromString(QStringLiteral("1e999")), INFINITY);
        QCOMPARE(*pyFloatFromString(QStringLiteral(".5")), 0.5);
        QCOMPARE(*pyFloatFromString(QStringLiteral("5.")), 5.0);
        QVERIFY(!pyFloatFromString(QStringLiteral("1__0")));
        QVERIFY(!pyFloatFromString(QStringLiteral("_1")));
        QVERIFY(!pyFloatFromString(QStringLiteral("0x10")));
        QVERIFY(!pyFloatFromString(QStringLiteral("")));
    }

    void dates() {
        QCOMPARE(dateStringToDate(QStringLiteral("2009-01-01")), 0.0);
        QCOMPARE(dateStringToDate(QStringLiteral("2009-01-02T00:00:01.25")), 86401.25);
        QCOMPARE(dateStringToDate(QStringLiteral("2008-12-31")), -86400.0);
        QVERIFY(std::isnan(dateStringToDate(QStringLiteral("2009-02-30"))));
        QCOMPARE(dateFloatToString(-0.5), QStringLiteral("2008-12-31T23:59:59.500000"));
        QCOMPARE(dateFloatToString(86401.25), QStringLiteral("2009-01-02T00:00:01.250000"));
        QCOMPARE(dateFloatToString(NAN), QStringLiteral("nan"));
        QVERIFY(isDateTime(QStringLiteral("12:00:00")));
        QVERIFY(!isDateTime(QStringLiteral("")));
    }

    // Veusz date arithmetic for axis ticks (utils/dates.py)
    void dateArithmetic() {
        const DateParts d = *floatToDateParts(dateStringToDate(QStringLiteral("2009-03-17T13:45:30")));
        QCOMPARE(d, (DateParts{2009, 3, 17, 13, 45, 30, 0}));
        QCOMPARE(datePartsToFloat(d), dateStringToDate(QStringLiteral("2009-03-17T13:45:30")));
        QVERIFY(!floatToDateParts(NAN));
        // rounding down keeps whole multiples of the last non-zero part
        QCOMPARE(roundDownToTimeTuple(d, {0, 0, 7, 0, 0, 0, 0}), (DateParts{2009, 3, 15, 0, 0, 0, 0}));
        QCOMPARE(roundDownToTimeTuple(d, {0, 4, 0, 0, 0, 0, 0}), (DateParts{2009, 1, 1, 0, 0, 0, 0}));
        QCOMPARE(roundDownToTimeTuple(d, {0, 0, 0, 0, 15, 0, 0}),
                 (DateParts{2009, 3, 17, 13, 45, 0, 0}));
        // months roll over years; a missing day fails as in Python
        QCOMPARE(*addTimeTuple({2009, 11, 1}, {0, 3, 0, 0, 0, 0, 0}), (DateParts{2010, 2, 1}));
        QCOMPARE(*addTimeTuple({2009, 1, 1}, {0, -1, 0, 0, 0, 0, 0}), (DateParts{2008, 12, 1}));
        QCOMPARE(*addTimeTuple({2009, 12, 31, 23}, {0, 0, 0, 2, 0, 0, 0}),
                 (DateParts{2010, 1, 1, 1}));
        QVERIFY(!addTimeTuple({2009, 1, 31}, {0, 1, 0, 0, 0, 0, 0}));
        QCOMPARE(strftime(d, QStringLiteral("%Y-%m-%d %H:%M:%S %a %b %j %%")),
                 QStringLiteral("2009-03-17 13:45:30 Tue Mar 076 %"));
    }

    // Veusz DatasetHistoGenerator; the examples check counts and
    // fractions against Veusz, these the other options
    void histograms() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{0, 1, 1, 2, 3, qQNaN()});
        const QVariant bins3 = QVariant::fromValue(PyTuple{{qlonglong(3), qlonglong(0), qlonglong(3), false}});
        ci.CreateHistogram(QStringLiteral("x"), QStringLiteral("p"), QStringLiteral("h"), bins3);
        // the last bin holds its right edge; NaN is dropped
        QVERIFY(near(oneD(doc, QStringLiteral("h"))->data(), {1, 2, 2}));
        QVERIFY(!oneD(doc, QStringLiteral("h"))->perr());
        QVERIFY(near(oneD(doc, QStringLiteral("p"))->data(), {0.5, 1.5, 2.5}));
        QVERIFY(near(*oneD(doc, QStringLiteral("p"))->nerr(), {-0.5, -0.5, -0.5}));
        QVERIFY(near(*oneD(doc, QStringLiteral("p"))->perr(), {0.5, 0.5, 0.5}));
        QVERIFY(dataSaveText(doc).contains(
            QLatin1String("CreateHistogram('x', 'p', 'h', binparams=(3, 0, 3, False), "
                          "binmanual=None, method='counts', cumulative='none', errors=False)\n")));
        // the bins dataset is saved by the values dataset only
        QCOMPARE(dataSaveText(doc).count(QLatin1String("CreateHistogram")), 1);

        // more bins than can be held: refused when evaluated
        for (const QVariant& n : {QVariant(qlonglong(10000000000)), QVariant(1e300)}) {
            ci.CreateHistogram(QStringLiteral("x"), QString(), QStringLiteral("many"),
                               QVariant::fromValue(PyTuple{{n, qlonglong(0), qlonglong(3), false}}));
            QVERIFY(oneD(doc, QStringLiteral("many"))->data().empty());
            QVERIFY(doc.evaluationProblem(QStringLiteral("many"))
                        .contains(QLatin1String("at most 10000000")));
        }
        ci.CreateHistogram(QStringLiteral("x"), QString(), QStringLiteral("e"), bins3, {},
                           QStringLiteral("counts"), QStringLiteral("none"), true);
        QVERIFY(!doc.dataset(QString()));
        QVERIFY(near(*oneD(doc, QStringLiteral("e"))->perr(),
                     {1 + std::sqrt(1.75), 1 + std::sqrt(2.75), 1 + std::sqrt(2.75)}));
        QVERIFY(near(*oneD(doc, QStringLiteral("e"))->nerr(),
                     {-std::sqrt(0.75), -std::sqrt(1.75), -std::sqrt(1.75)}));
        ci.CreateHistogram(QStringLiteral("x"), QString(), QStringLiteral("d"), bins3, {},
                           QStringLiteral("density"));
        QVERIFY(near(oneD(doc, QStringLiteral("d"))->data(), {0.2, 0.4, 0.4}));

        // (D23) the errors of a density are those of the counts, divided by
        // the number of values and the bin's width as the counts are; Veusz
        // divides by the number of bins. 100 values, 50 in each bin of 0.5:
        QVariantList hundred;
        for (int i = 0; i < 100; ++i)
            hundred << (i + 0.5) / 100;
        ci.SetData(QStringLiteral("u"), hundred);
        const auto density = [&](const QVariant& params, const QVariant& manual = {},
                                 const QString& cumulative = QStringLiteral("none")) {
            ci.CreateHistogram(QStringLiteral("u"), QString(), QStringLiteral("ud"), params, manual,
                               QStringLiteral("density"), cumulative, true);
            return oneD(doc, QStringLiteral("ud"));
        };
        const auto up = [](double count) { return 1 + std::sqrt(count + 0.75); };
        const auto down = [](double count) { return -std::sqrt(count - 0.25); };
        const QVariant halves =
            QVariant::fromValue(PyTuple{{qlonglong(2), qlonglong(0), qlonglong(1), false}});
        auto u = density(halves);
        QVERIFY(near(u->data(), {1, 1}));
        QVERIFY(near(*u->perr(), {up(50) / 50, up(50) / 50}));     // 0.16
        QVERIFY(near(*u->nerr(), {down(50) / 50, down(50) / 50})); // -0.14
        // bins of other widths, one empty, and values outside the bins
        u = density({}, QVariantList{0, 0.1, 0.5, 0.501});
        QVERIFY(near(u->data(), {2, 2, 0}));
        QVERIFY(near(*u->perr(), {up(10) / 5, up(40) / 20, up(0) / 0.05}));
        QVERIFY(near(*u->nerr(), {down(10) / 5, down(40) / 20, 0}));
        // (D23) cumulative densities are integrals, which end at 1 whatever
        // the bins; Veusz adds the densities without the widths of the bins
        u = density(halves, {}, QStringLiteral("smalltolarge"));
        QVERIFY(near(u->data(), {0.5, 1}));
        QVERIFY(near(*u->perr(), {up(50) / 100, up(100) / 100}));
        QVERIFY(near(*u->nerr(), {down(50) / 100, down(100) / 100}));
        u = density({}, QVariantList{0, 0.1, 0.5, 0.501}, QStringLiteral("smalltolarge"));
        QVERIFY(near(u->data(), {0.2, 1, 1}));
        QVERIFY(near(*u->perr(), {up(10) / 50, up(50) / 50, up(50) / 50}));
        u = density({}, QVariantList{0, 0.1, 0.5, 0.501}, QStringLiteral("largetosmall"));
        QVERIFY(near(u->data(), {1, 0.8, 0}));
        QVERIFY(near(*u->nerr(), {down(50) / 50, down(40) / 50, 0}));
        u = density({}, QVariantList{5, 6}, QStringLiteral("smalltolarge"));
        QVERIFY(near(u->data(), {qQNaN()}));
        // no value in any bin: no density, no errors
        u = density({}, QVariantList{5, 6});
        QVERIFY(near(u->data(), {qQNaN()}));
        QVERIFY(near(*u->perr(), {qQNaN()}));
        QVERIFY(near(*u->nerr(), {qQNaN()}));
        ci.CreateHistogram(QStringLiteral("x"), QString(), QStringLiteral("c"), bins3, {},
                           QStringLiteral("fractions"), QStringLiteral("largetosmall"));
        QVERIFY(near(oneD(doc, QStringLiteral("c"))->data(), {1.0, 0.8, 0.4}));
        // review 9eb892f #4: automatic edges reach the largest value
        // exactly (as numpy.linspace), so it is counted
        ci.SetData(QStringLiteral("a"), QVariantList{0.1, 0.4, 0.5, 0.97});
        ci.CreateHistogram(QStringLiteral("a"), QString(), QStringLiteral("ah"),
                           QVariant::fromValue(PyTuple{{qlonglong(3), QStringLiteral("Auto"),
                                                        QStringLiteral("Auto"), false}}));
        QVERIFY(near(oneD(doc, QStringLiteral("ah"))->data(), {1, 2, 1}));
        // review 9eb892f #8: an edit that changes no data keeps what was
        // derived; one that changes its input derives it again
        const auto derived = doc.evaluated(QStringLiteral("ah"));
        ci.Add(QStringLiteral("page"));
        ci.Set(QStringLiteral("/page1/width"), QStringLiteral("10cm"));
        QCOMPARE(doc.evaluated(QStringLiteral("ah")), derived);
        ci.SetData(QStringLiteral("a"), QVariantList{0.1, 0.2, 0.5, 0.97});
        QVERIFY(doc.evaluated(QStringLiteral("ah")) != derived);
        QVERIFY(near(oneD(doc, QStringLiteral("ah"))->data(), {2, 1, 1}));
        ci.CreateHistogram(QStringLiteral("x"), QStringLiteral("mp"), QStringLiteral("m"), {},
                           QVariantList{0, 2, 4});
        QVERIFY(near(oneD(doc, QStringLiteral("m"))->data(), {3, 2}));
        QVERIFY(near(oneD(doc, QStringLiteral("mp"))->data(), {1, 3}));
        ci.SetData(QStringLiteral("y"), QVariantList{2, 50});
        ci.CreateHistogram(QStringLiteral("y"), QStringLiteral("lp"), QStringLiteral("l"),
                           QVariant::fromValue(PyTuple{{qlonglong(2), 1.0, 100.0, true}}));
        QVERIFY(near(oneD(doc, QStringLiteral("lp"))->data(), {std::sqrt(10.0), std::sqrt(1000.0)}));
        QVERIFY(near(oneD(doc, QStringLiteral("l"))->data(), {1, 1}));
        // default bins: 10 from the smallest to the largest value
        ci.CreateHistogram(QStringLiteral("y"), QStringLiteral("ap"), QStringLiteral("a"));
        QCOMPARE(oneD(doc, QStringLiteral("a"))->data().size(), size_t(10));
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "CreateHistogram('y', 'ap', 'a', binparams=(10, 'Auto', 'Auto', False), binmanual=None")));

        // the histogram follows its input; undo removes both datasets
        ci.SetData(QStringLiteral("x"), QVariantList{0.5});
        QVERIFY(near(oneD(doc, QStringLiteral("h"))->data(), {1, 0, 0}));
        doc.undo();
        QVERIFY(near(oneD(doc, QStringLiteral("h"))->data(), {1, 2, 2}));
        // an input that is not there gives empty datasets
        ci.CreateHistogram(QStringLiteral("nothing"), QStringLiteral("np"), QStringLiteral("n"));
        QVERIFY(oneD(doc, QStringLiteral("n"))->data().empty());
        QVERIFY(oneD(doc, QStringLiteral("np"))->data().empty());
        doc.undo();
        QVERIFY(!doc.dataset(QStringLiteral("n")) && !doc.dataset(QStringLiteral("np")));
    }

    // Veusz DatasetFilterGenerator
    void filters() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3}, QVariantList{0.1, 0.2, 0.3});
        ci.SetDataText(QStringLiteral("t"), QVariantList{QStringLiteral("a"), QStringLiteral("b"),
                                                       QStringLiteral("c"), QStringLiteral("d")});
        ci.SetData(QStringLiteral("m"), QVariantList{1, 0, qQNaN()});
        ci.FilterDatasets(QStringLiteral("m"), {QStringLiteral("x"), QStringLiteral("t")},
                          QStringLiteral("f_"));
        QVERIFY(near(oneD(doc, QStringLiteral("f_x"))->data(), {1, 3})); // NaN is true
        QVERIFY(near(*oneD(doc, QStringLiteral("f_x"))->serr(), {0.1, 0.3}));
        const auto* t = dynamic_cast<const DatasetText*>(doc.evaluated(QStringLiteral("f_t")).get());
        QVERIFY(t);
        QCOMPARE(t->data(), (QStringList{QStringLiteral("a"), QStringLiteral("c")}));
        QCOMPARE(doc.dataset(QStringLiteral("f_t"))->dataType(), QStringLiteral("text"));
        // one FilterDatasets() for all its outputs
        QVERIFY(dataSaveText(doc).contains(QLatin1String("FilterDatasets('m', ['t', 'x'], prefix='f_')\n")));
        QCOMPARE(dataSaveText(doc).count(QLatin1String("FilterDatasets")), 1);

        ci.FilterDatasets(QStringLiteral("m"), {QStringLiteral("x"), QStringLiteral("t")}, {},
                          QStringLiteral("_b"), false, true);
        QVERIFY(near(oneD(doc, QStringLiteral("x_b"))->data(), {1, qQNaN(), 3}));
        QCOMPARE(dynamic_cast<const DatasetText*>(doc.evaluated(QStringLiteral("t_b")).get())->data(),
                 (QStringList{QStringLiteral("a"), QString(), QStringLiteral("c")}));
        ci.FilterDatasets(QStringLiteral("m"), {QStringLiteral("x")}, QStringLiteral("i_"), {}, true);
        QVERIFY(near(oneD(doc, QStringLiteral("i_x"))->data(), {2}));
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "FilterDatasets('m', ['t', 'x'], suffix='_b', replaceblanks=True)\n")));
        QVERIFY(dataSaveText(doc).contains(QLatin1String(
            "FilterDatasets('m', ['x'], prefix='i_', invert=True)\n")));

        // outputs follow the filter; a deleted output leaves the others
        ci.SetData(QStringLiteral("m"), QVariantList{0, 1, 1});
        QVERIFY(near(oneD(doc, QStringLiteral("f_x"))->data(), {2, 3}));
        doc.applyOperation(OperationDatasetsSet::remove(QStringLiteral("f_t")));
        QVERIFY(dataSaveText(doc).contains(QLatin1String("FilterDatasets('m', ['x'], prefix='f_')\n")));

        // a missing filter gives empty datasets and a message
        ci.FilterDatasets(QStringLiteral("nothing"), {QStringLiteral("x")}, QStringLiteral("z_"));
        QVERIFY(oneD(doc, QStringLiteral("z_x"))->data().empty());
        QVERIFY(doc.evaluationLog(QStringLiteral("z_x")).contains(
            QStringLiteral("Invalid filter expression: 'nothing'")));
        QVERIFY_THROWS_EXCEPTION(Error, ci.FilterDatasets(QStringLiteral("m"), {QStringLiteral("x")}));
    }

    // Feusz (dataset_editor.md E9): dataset names in expressions, as
    // Veusz substituteDatasets() finds them
    void datasetNamesInExpressions() {
        const QString x = QStringLiteral("x");
        QVERIFY(expressionNamesDataset(QStringLiteral("x+1"), x));
        QVERIFY(expressionNamesDataset(QStringLiteral("2*x_serr"), x));
        QVERIFY(expressionNamesDataset(QStringLiteral("`x`**2"), x));
        QVERIFY(!expressionNamesDataset(QStringLiteral("xx+1"), x));
        QVERIFY(!expressionNamesDataset(QStringLiteral("y_x"), x));
        QVERIFY(expressionNamesDataset(QStringLiteral("`my data`+1"), QStringLiteral("my data")));
        QVERIFY(!expressionNamesDataset(QStringLiteral("my data"), QStringLiteral("my data")));

        auto rename = [&](const char* expr, const char* to, bool* ok = nullptr) {
            return renameDatasetInExpression(QLatin1String(expr), x, QLatin1String(to), ok);
        };
        QCOMPARE(rename("x+x_serr*2+`x`-xx", "u"), QStringLiteral("u+u_serr*2+`u`-xx"));
        QCOMPARE(rename("sin(x)", "my data"), QStringLiteral("sin(`my data`)"));
        QCOMPARE(rename("x+1", "u_data"), QStringLiteral("`u_data`+1")); // (not a part)
        bool ok = true;
        QCOMPARE(rename("x_serr", "my data", &ok), QStringLiteral("x_serr"));
        QVERIFY(!ok);
    }

    // Feusz (dataset_editor.md E9): renaming a dataset, with what refers
    // to it, in one undo step
    void dottedReferences() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("run/x"), QVariantList{1, 2});
        const QString expr = QStringLiteral("run.x.mean() + run.x_serr + x");
        const QString from = QStringLiteral("run/x");
        QVERIFY(expressionNamesDataset(expr, from, {}, &doc));
        QCOMPARE(renameDatasetInExpression(expr, from, QStringLiteral("old/run/y"), nullptr,
                                           {}, &doc),
                 QStringLiteral("old.run.y.mean() + old.run.y_serr + x"));
        QVERIFY(!expressionNamesDataset(expr, QStringLiteral("mean"), {}, &doc));
        QCOMPARE(renameDatasetInExpression(QStringLiteral("run . x + 'keep run.x here'"), from,
                                           QStringLiteral("new/y")),
                 QStringLiteral("new.y + 'keep run.x here'"));
        QCOMPARE(renameDatasetInExpression(QStringLiteral("run.x"), from,
                                           QStringLiteral("folder with spaces/z")),
                 QStringLiteral("`folder with spaces/z`"));
        ci.SetData(QStringLiteral("run"), QVariantList{3, 4});
        QVERIFY(!expressionNamesDataset(expr, from, {}, &doc));
    }

    void datasetRename() {
        Document doc;
        CommandInterface ci(doc);
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.SetData(QStringLiteral("y"), QVariantList{4, 5, 6});
        ci.SetData(QStringLiteral("m"), QVariantList{1, 0, 1});
        ci.To(ci.Add(QStringLiteral("page")));
        ci.To(ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}}));
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("a")}}); // (x, y)
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("b")},
                                      {QStringLiteral("xData"), QStringLiteral("x*2")}});
        ci.Add(QStringLiteral("bar"), {{QStringLiteral("name"), QStringLiteral("c")},
                                       {QStringLiteral("lengths"),
                                        QVariantList{QStringLiteral("x"), QStringLiteral("y")}}});
        ci.Add(QStringLiteral("xy"), {{QStringLiteral("name"), QStringLiteral("d")},
                                      {QStringLiteral("xData"), QStringLiteral("zz")},
                                      {QStringLiteral("labels"), QStringLiteral("x")}});
        ci.SetDataExpression(QStringLiteral("e"), QStringLiteral("x*2"), QStringLiteral("x_serr"),
                             {}, {}, true);
        ci.CreateHistogram(QStringLiteral("x"), QStringLiteral("hb"), QStringLiteral("hv"));
        ci.FilterDatasets(QStringLiteral("x>1"), {QStringLiteral("y")}, QStringLiteral("f_"));
        ci.FilterDatasets(QStringLiteral("m"), {QStringLiteral("x")}, QStringLiteral("g_"));

        const auto refs = datasetReferences(doc, QStringLiteral("x"));
        QStringList where;
        for (const DatasetReference& r : refs)
            where << r.where + QLatin1Char(':') + r.what + (r.changeable ? "" : "!");
        where.sort();
        QCOMPARE(where, (QStringList{
                            QStringLiteral("/page1/g/a/xData:xData"),
                            QStringLiteral("/page1/g/b/xData:xData"),
                            QStringLiteral("/page1/g/c/lengths:lengths"),
                            QStringLiteral("/page1/g/d/labels:labels"),
                            QStringLiteral("dataset e:expression"),
                            QStringLiteral("dataset e:symmetric error"),
                            QStringLiteral("dataset f_y:filter expression"),
                            QStringLiteral("dataset g_x:filter input!"),
                            QStringLiteral("dataset hb:histogram input"),
                            QStringLiteral("dataset hv:histogram input"),
                        }));
        // a name that does not exist: what would refer to it
        QCOMPARE(datasetReferences(doc, QStringLiteral("zz")).size(), size_t(1));
        // a part cannot follow a name needing quotes
        for (const DatasetReference& r :
             datasetReferences(doc, QStringLiteral("x"), QStringLiteral("my x")))
            QCOMPARE(r.changeable, r.what != QLatin1String("symmetric error") &&
                                       r.what != QLatin1String("filter input"));

        const auto get = [&](const char* path) { return ci.Get(QLatin1String(path)); };
        doc.applyOperation(
            datasetRenameOperation(doc, QStringLiteral("x"), QStringLiteral("u"), true));
        QVERIFY(!doc.dataset(QStringLiteral("x")));
        QVERIFY(doc.dataset(QStringLiteral("u")));
        QCOMPARE(doc.undoDescription(), QStringLiteral("rename dataset"));
        QCOMPARE(get("/page1/g/a/xData"), QVariant(QStringLiteral("u")));
        QCOMPARE(get("/page1/g/a/yData"), QVariant(QStringLiteral("y")));
        QCOMPARE(get("/page1/g/b/xData"), QVariant(QStringLiteral("u*2")));
        QVariantList lengths;
        QVERIFY(pySequence(get("/page1/g/c/lengths"), &lengths));
        QCOMPARE(lengths, (QVariantList{QStringLiteral("u"), QStringLiteral("y")}));
        QCOMPARE(get("/page1/g/d/labels"), QVariant(QStringLiteral("u")));
        const auto* e =
            dynamic_cast<const DatasetExpression*>(doc.dataset(QStringLiteral("e")).get());
        QVERIFY(e);
        QCOMPARE(e->parts().data, QStringLiteral("u*2"));
        QCOMPARE(e->parts().serr, QStringLiteral("u_serr"));
        const auto* hb =
            dynamic_cast<const DatasetHistoBins*>(doc.dataset(QStringLiteral("hb")).get());
        const auto* hv =
            dynamic_cast<const DatasetHistoValues*>(doc.dataset(QStringLiteral("hv")).get());
        QVERIFY(hb && hv);
        QCOMPARE(hb->params()->expr, QStringLiteral("u"));
        QCOMPARE(hb->params(), hv->params()); // (still one histogram)
        const auto* f =
            dynamic_cast<const DatasetFiltered*>(doc.dataset(QStringLiteral("f_y")).get());
        QVERIFY(f);
        QCOMPARE(f->params()->expr, QStringLiteral("u>1"));
        const auto* g =
            dynamic_cast<const DatasetFiltered*>(doc.dataset(QStringLiteral("g_x")).get());
        QCOMPARE(g->input(), QStringLiteral("x")); // (not changed)
        QVERIFY(dataSaveText(doc).contains(QLatin1String("CreateHistogram('u', 'hb', 'hv'")));

        doc.undo();
        QVERIFY(doc.dataset(QStringLiteral("x")));
        QVERIFY(!doc.dataset(QStringLiteral("u")));
        QCOMPARE(get("/page1/g/b/xData"), QVariant(QStringLiteral("x*2")));
        QVERIFY(doc.resolveSetting(nullptr, QStringLiteral("/page1/g/a/xData"))->isDefault());
        QCOMPARE(dynamic_cast<const DatasetExpression*>(doc.dataset(QStringLiteral("e")).get())
                     ->parts()
                     .data,
                 QStringLiteral("x*2"));

        // the name only
        doc.applyOperation(
            datasetRenameOperation(doc, QStringLiteral("x"), QStringLiteral("u"), false));
        QCOMPARE(get("/page1/g/b/xData"), QVariant(QStringLiteral("x*2")));
        QVERIFY(doc.resolveSetting(nullptr, QStringLiteral("/page1/g/a/xData"))->isDefault());
        doc.undo();

        // a style sheet setting is changed where widgets follow it
        ci.Set(QStringLiteral("/StyleSheet/xy/yData"), QStringLiteral("y"));
        doc.applyOperation(
            datasetRenameOperation(doc, QStringLiteral("y"), QStringLiteral("v"), true));
        QCOMPARE(get("/StyleSheet/xy/yData"), QVariant(QStringLiteral("v")));
        QVERIFY(doc.resolveSetting(nullptr, QStringLiteral("/page1/g/a/yData"))->isDefault());
        QCOMPARE(get("/page1/g/a/yData"), QVariant(QStringLiteral("v")));
        doc.undo();

        // names that cannot be used
        for (const char* bad : {"y", "", " ", "a`b"})
            QVERIFY_THROWS_EXCEPTION(
                Error, datasetRenameOperation(doc, QStringLiteral("x"), QLatin1String(bad), true));
        QVERIFY_THROWS_EXCEPTION(
            Error, datasetRenameOperation(doc, QStringLiteral("nope"), QStringLiteral("n"), true));
        // a filtered dataset is named after its input again when opened
        QVERIFY(!datasetRenameCaveat(doc, QStringLiteral("g_x")).isEmpty());
        QVERIFY(datasetRenameCaveat(doc, QStringLiteral("x")).isEmpty());
    }

    // Veusz OperationDatasetRename: a linked file remembers the rename
    void linkedDatasetRename() {
        QTemporaryDir tmp;
        const QString dat = tmp.filePath(QStringLiteral("a.dat"));
        {
            QFile f(dat);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("1 2\n3 4\n");
        }
        Document doc;
        CommandInterface ci(doc);
        ci.ImportFile(dat, QStringLiteral("p q"), false, true);
        auto rename = [&](const char* from, const char* to) {
            doc.applyOperation(
                datasetRenameOperation(doc, QLatin1String(from), QLatin1String(to), true));
        };
        rename("p", "p2");
        QCOMPARE(doc.datasets().at(QStringLiteral("p2")).link,
                 doc.datasets().at(QStringLiteral("q")).link); // (still one file)
        QVERIFY(dataSaveText(doc).contains(QLatin1String("renames={'p': 'p2'}")));
        QCOMPARE(dataSaveText(doc).count(QLatin1String("ImportFile(")), 1);
        rename("p2", "p3");
        QVERIFY(dataSaveText(doc).contains(QLatin1String("renames={'p': 'p3'}")));
        // read again under the new name
        const ReloadResult r = reloadLinkedDatasets(doc);
        QCOMPARE(r.read, (QStringList{QStringLiteral("p3"), QStringLiteral("q")}));
        rename("p3", "p");
        QVERIFY(!dataSaveText(doc).contains(QLatin1String("renames")));
        QVERIFY(datasetRenameCaveat(doc, QStringLiteral("p")).isEmpty());
    }

    // Numbers out of the range of a slice, and texts that are not Python
    void slicesAndLiterals() {
        const ImportArray a{{4}, {0, 1, 2, 3}, std::nullopt};
        constexpr qlonglong big = std::numeric_limits<qlonglong>::max();
        const auto slice = [&](const QVariant& start, const QVariant& stop, qlonglong step) {
            return applySlices(a, QVariant::fromValue(PyTuple{
                                      {QVariant::fromValue(PyTuple{{start, stop, step}})}}))
                .values;
        };
        QCOMPARE(slice(1, QVariant(), big), (Column{1}));
        QCOMPARE(slice(QVariant(), QVariant(), -big), (Column{3}));
        QCOMPARE(slice(-big, big, 2), (Column{0, 2}));
        QCOMPARE(slice(QVariant(), QVariant(), -1), (Column{3, 2, 1, 0}));
        for (const char* t : {"(1, 2", "'open", "a b", ")"})
            QCOMPARE(literalOrText(QLatin1String(t)), QVariant(QLatin1String(t)));
        QCOMPARE(literalOrText(QStringLiteral("3")).toLongLong(), 3);
    }

    // Numbers far outside the years of dates (one gave a day of 2008)
    void datesFarAway() {
        QCOMPARE(floatToDateParts(213503982.0 * 86400).value().year, 8000);
        QCOMPARE(floatToDateParts(-213503983.0 * 86400).value().year, 8000);
        // (no such day: not a name read from beyond the names)
        DateParts none{};
        none.year = 0;
        QCOMPARE(strftime(none, QStringLiteral("%a%A")), QString());
    }

    // What cannot be made says so
    void invalidDefinitions() {
        Document doc;
        CommandInterface ci(doc);
        QVERIFY_THROWS_EXCEPTION(Error, ci.SetDataRange(QStringLiteral("r"), 3, QVariant()));
        // coordinates of another size than the grid
        const std::vector<Column> rows{{1, 2, 3}, {4, 5, 6}};
        const auto grid = [&](std::optional<Column> xedge, std::optional<Column> ycent) {
            return Dataset2D(rows, std::nullopt, std::nullopt, std::move(xedge), std::nullopt,
                             std::nullopt, std::move(ycent));
        };
        QVERIFY_THROWS_EXCEPTION(Error, grid(Column{0, 1, 5}, std::nullopt));
        QVERIFY_THROWS_EXCEPTION(Error, grid(std::nullopt, Column{0, 1, 5}));
        QVERIFY(grid(Column{0, 1, 5, 7}, Column{1, 3}).xAxis().edge);
        // bins that are not numbers
        ci.SetData(QStringLiteral("x"), QVariantList{1, 2, 3});
        ci.CreateHistogram(QStringLiteral("x"), QStringLiteral("bins"), QStringLiteral("vals"), {},
                           QVariantList{0.0, std::nan(""), 4.0});
        doc.evaluated(QStringLiteral("vals"));
        QVERIFY2(doc.evaluationLog(QStringLiteral("vals"))
                     .join(QLatin1Char(' '))
                     .contains(QLatin1String("not a number")),
                 qPrintable(doc.evaluationLog(QStringLiteral("vals")).join(QLatin1Char(' '))));
        // a column there is not
        for (int column : {-1, 4})
            QVERIFY_THROWS_EXCEPTION(
                Error, datasetedit::sortOrder(Dataset1D(Column{2, 1}), column, false));
    }

    // A dataset whose evaluation throws is evaluated again (it was said to
    // depend on itself)
    void evaluationThrows() {
        struct Failing : DerivedDataset {
            std::shared_ptr<const Dataset> compute(const Document&, QStringList&) const override {
                throw Error(QStringLiteral("no"));
            }
            QString dataType() const override { return QStringLiteral("numeric"); }
            QString veuszClass() const override { return QStringLiteral("Dataset"); }
            int dimensions() const override { return 1; }
            QString saveText(const QString&) const override { return {}; }
        };
        Document doc;
        doc.applyOperation(
            OperationDatasetsSet::one(QStringLiteral("f"), std::make_shared<Failing>()));
        QVERIFY_THROWS_EXCEPTION(Error, doc.evaluated(QStringLiteral("f")));
        QVERIFY_THROWS_EXCEPTION(Error, doc.evaluated(QStringLiteral("f")));
    }

    // Fields of import plugins that are false or 0 are saved if the
    // plugin's own default is not
    void falsePluginFields() {
        QTemporaryDir tmp;
        QFile f(tmp.filePath(QStringLiteral("g.dat")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("0 0 1\n0 1 2\n\n1 0 3\n1 1 4\n");
        f.close();
        Document doc;
        CommandInterface ci(doc);
        CommandInterface::FilePluginImport m;
        m.linked = true;
        m.fields = {{QStringLiteral("name"), QStringLiteral("g")},
                    {QStringLiteral("mult"), 0.0},
                    {QStringLiteral("subtract"), 0.0}};
        ci.ImportFilePlugin(QStringLiteral("Gnuplot 2D data import plugin"), f.fileName(), m);
        const QString saved = dataSaveText(doc, tmp.path());
        QVERIFY2(saved.contains(QLatin1String("mult=0.0")), qPrintable(saved));
        QVERIFY(!saved.contains(QLatin1String("subtract")));
        Document again;
        QVERIFY(loadCommandScript(again, saved, tmp.path()).ok);
        QCOMPARE(dataSaveText(again, tmp.path()), saved);
    }

    // ImportFileND() uses its shape and encoding, and saves them
    void importNDCommand() {
        QTemporaryDir tmp;
        QFile f(tmp.filePath(QStringLiteral("n.dat")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("1 2 3\n4 5 6\n");
        f.close();
        Document doc;
        const QString command = QStringLiteral("ImportFileND('n.dat', 'n', encoding='latin_1', "
                                               "linked=True, shape=(3, 2))\n");
        const LoadResult r = loadCommandScript(doc, command, tmp.path());
        QVERIFY2(r.ok && r.warnings.isEmpty(), qPrintable(r.error + r.warnings.join(u' ')));
        QCOMPARE(dynamic_cast<const DatasetND&>(*doc.dataset(QStringLiteral("n"))).shape(),
                 (std::vector<qsizetype>{3, 2}));
        QVERIFY(dataSaveText(doc, tmp.path()).contains(command));
        QVERIFY(ScriptRunner::knownCommands().contains(QStringLiteral("ImportFileFITS")));
    }

    // Positions that are not numbers, and a place before the file's start
    void importPluginProblems() {
        QTemporaryDir tmp;
        QFile f(tmp.filePath(QStringLiteral("g.dat")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("0 0 1\n0 nan 2\n\n1 0 3\nnan 1 4\n");
        f.close();
        const auto problem = [&](const char* plugin, const QVariantMap& fields) {
            try {
                importWithPlugin(QLatin1String(plugin), f.fileName(), QStringLiteral("utf_8"),
                                 fields);
            } catch (const Error& e) {
                return e.message();
            }
            return QString();
        };
        QString p = problem("Gnuplot 2D data import plugin", {});
        QVERIFY2(p.contains(QLatin1String("position")), qPrintable(p));
        p = problem("Binary import", {{QStringLiteral("name"), QStringLiteral("b")},
                                      {QStringLiteral("offset"), -8}});
        QVERIFY2(p.contains(QLatin1String("offset")), qPrintable(p));
    }

    // Header names that cannot be datasets are made names that can
    void pastedNames() {
        Document doc;
        doc.applyOperation(OperationDatasetsSet::one(QStringLiteral("a/b"),
                                                     std::make_shared<Dataset1D>(Column{1})));
        const QList<QStringList> rows{
            {QStringLiteral("a//b"), QStringLiteral("m/s/"), QStringLiteral(".."),
             QStringLiteral("/"), QStringLiteral("/m/s")},
            {QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4"),
             QStringLiteral("5")}};
        const PastePlan plan = guessPaste(rows, doc);
        QStringList names;
        for (const PastedColumn& c : plan.columns)
            names << c.name;
        QCOMPARE(names, (QStringList{QStringLiteral("a/b_2"), QStringLiteral("m/s"),
                                     QStringLiteral("_"), QStringLiteral("pasted"),
                                     QStringLiteral("m/s_2")}));
        QCOMPARE(pastedDatasets(rows, plan, doc).size(), size_t(5));
    }

    // The HDU of a FITS file by its number, of either type
    void fitsHduByNumber() {
        const QString file = QStringLiteral(FEUSZ_SELFTEST_DIR) + QStringLiteral("/fits_test.fits");
        QCOMPARE(fitsHduIndex(file, qlonglong(1)), 1);
        QCOMPARE(fitsHduIndex(file, 1), 1);
        QCOMPARE(fitsHduIndex(file, -1), fitsHduNames(file).size() - 1);
    }
};

QTEST_GUILESS_MAIN(TestDatasets)
#include "test_datasets.moc"
