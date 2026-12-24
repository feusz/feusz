// SPDX-License-Identifier: GPL-3.0-or-later
// Preferences kept as checked, versioned JSON (plan §6).
#include "core/error.h"
#include "core/preferences.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using feusz::Preferences;

class TestPreferences : public QObject {
    Q_OBJECT

private:
    static void write(const QString& filename, const QByteArray& text) {
        QFile f(filename);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    }

private slots:
    void saveAndLoad() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("sub/preferences.json"));
        {
            Preferences p(file);
            QVERIFY(p.recentFiles().isEmpty());
            p.addRecentFile(tmp.filePath(QStringLiteral("a.vsz")));
            QCOMPARE(p.saveError(), QString());
        }
        Preferences p(file);
        QCOMPARE(p.recentFiles(),
                 QStringList{QDir::cleanPath(tmp.filePath(QStringLiteral("a.vsz")))});

        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject top = QJsonDocument::fromJson(f.readAll()).object();
        QCOMPARE(top.value(QLatin1String("format")).toString(),
                 QStringLiteral("feusz-preferences"));
        QCOMPARE(top.value(QLatin1String("version")).toInt(), 1);
    }

    // Veusz addRecentFile(): the newest first, no duplicates, at most 10
    void recentFiles() {
        QTemporaryDir tmp;
        Preferences p(tmp.filePath(QStringLiteral("p.json")));
        for (int i = 0; i < 12; ++i)
            p.addRecentFile(tmp.filePath(QStringLiteral("f%1.vsz").arg(i)));
        p.addRecentFile(tmp.filePath(QStringLiteral("f5.vsz")));
        const QStringList recent = p.recentFiles();
        QCOMPARE(recent.size(), 10);
        QVERIFY(recent[0].endsWith(QLatin1String("/f5.vsz")));
        QVERIFY(recent[1].endsWith(QLatin1String("/f11.vsz")));
        QCOMPARE(recent.count(recent[0]), 1);
        // the same file by another spelling
        p.addRecentFile(tmp.filePath(QStringLiteral("x/../f11.vsz")));
        QVERIFY(p.recentFiles()[0].endsWith(QLatin1String("/f11.vsz")));
        QCOMPARE(p.recentFiles().size(), 10);
        p.removeRecentFile(tmp.filePath(QStringLiteral("f11.vsz")));
        QVERIFY(p.recentFiles()[0].endsWith(QLatin1String("/f5.vsz")));
    }

    // only checked JSON is taken: never evaluated, other formats, other
    // versions, unknown keys and values of the wrong type are ignored
    void checkedOnLoad() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("p.json"));
        write(file, "main_recentfiles = __import__('os').getcwd()");
        QVERIFY(Preferences(file).recentFiles().isEmpty());
        write(file, R"({"format": "other", "version": 1,
                        "values": {"main_recentfiles": ["a"]}})");
        QVERIFY(Preferences(file).recentFiles().isEmpty());
        write(file, R"({"format": "feusz-preferences", "version": 2,
                        "values": {"main_recentfiles": ["a"]}})");
        QVERIFY(Preferences(file).recentFiles().isEmpty());
        write(file, R"({"format": "feusz-preferences", "version": 1,
                        "values": {"main_recentfiles": ["a", 3], "external_ghostscript": "gs"}})");
        QVERIFY(Preferences(file).recentFiles().isEmpty());
        write(file, R"({"format": "feusz-preferences", "version": 1,
                        "values": {"main_recentfiles": ["a", "b", "a"]}})");
        QCOMPARE(Preferences(file).recentFiles(), (QStringList{"a", "b"}));
    }

    void unknownKeysAndTypes() {
        QTemporaryDir tmp;
        Preferences p(tmp.filePath(QStringLiteral("p.json")));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.value(QStringLiteral("external_ghostscript")));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("nope"), 1));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("main_recentfiles"), 3));
        p.setValue(QStringLiteral("main_recentfiles"), QStringList{QStringLiteral("a")});
        p.reset(QStringLiteral("main_recentfiles"));
        QVERIFY(p.recentFiles().isEmpty());
    }

    // the data picker's: Veusz' defaults, significant figures 1 to 20
    void pickerPreferences() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("p.json"));
        Preferences p(file);
        QCOMPARE(p.value(QStringLiteral("picker_to_console")), QVariant(true));
        QCOMPARE(p.value(QStringLiteral("picker_to_clipboard")), QVariant(false));
        QCOMPARE(p.value(QStringLiteral("picker_sig_figs")), QVariant(5));
        p.setValue(QStringLiteral("picker_sig_figs"), 20);
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("picker_sig_figs"), 0));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("picker_sig_figs"), 21));
        QCOMPARE(Preferences(file).value(QStringLiteral("picker_sig_figs")), QVariant(20));
        write(file, R"({"format": "feusz-preferences", "version": 1,
                        "values": {"picker_sig_figs": 99, "picker_to_console": 1}})");
        QCOMPARE(Preferences(file).value(QStringLiteral("picker_sig_figs")), QVariant(5));
        QCOMPARE(Preferences(file).value(QStringLiteral("picker_to_console")), QVariant(true));
    }

    // the export dialog's: Veusz' defaults, DPI 10 to 10000, quality to 100
    void exportPreferences() {
        QTemporaryDir tmp;
        Preferences p(tmp.filePath(QStringLiteral("p.json")));
        QCOMPARE(p.value(QStringLiteral("export_format")).toString(), QStringLiteral("pdf"));
        QCOMPARE(p.value(QStringLiteral("export_template_multi")).toString(),
                 QStringLiteral("%DOCNAME%_%PAGE00%"));
        QCOMPARE(p.value(QStringLiteral("export_background")).toString(),
                 QStringLiteral("#ffffff00"));
        QCOMPARE(p.value(QStringLiteral("export_DPI")), QVariant(100));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("export_DPI"), 5));
        p.setValue(QStringLiteral("export_quality"), 0);
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("export_quality"), 101));
        QCOMPARE(p.value(QStringLiteral("dirname_export_location")).toString(),
                 QStringLiteral("doc"));
    }

    // every key back to its default, saved
    // Veusz' History* boxes: "<dialog>_<box>_History<kind>", typed by the
    // kind; kept when read again; set together or not at all
    void dialogHistories() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("preferences.json"));
        {
            Preferences p(file);
            const QString combo = QStringLiteral("ImportDialog_CsvTab.Delimiter_HistoryCombo");
            QVERIFY(!p.isSet(combo));
            QCOMPARE(p.value(combo).toStringList(), QStringList());
            QStringList many;
            for (int i = 0; i < 60; ++i)
                many << QString::number(i);
            p.setValues({{combo, many},
                         {QStringLiteral("ImportDialog_Linked_HistoryCheck"), false},
                         {QStringLiteral("ImportDialog_CsvTab.RowsIgnore_HistorySpinBox"), 3},
                         {QStringLiteral("ImportDialog_Encoding_HistoryValueCombo"),
                          QStringLiteral("cp1252")}});
            QVERIFY(p.isSet(combo));
            QCOMPARE(p.value(combo).toStringList().size(), 50);
            // (one wrong: none set)
            QVERIFY_THROWS_EXCEPTION(
                feusz::Error, p.setValues({{QStringLiteral("ImportDialog_Tags_HistoryCombo"),
                                     QStringList{QStringLiteral("t")}},
                                    {QStringLiteral("ImportDialog_Linked_HistoryCheck"), 7}}));
            QVERIFY(!p.isSet(QStringLiteral("ImportDialog_Tags_HistoryCombo")));
            // (names Veusz' pattern does not allow, or kinds it has not)
            for (const char* bad : {"Import Dialog_x_HistoryCombo", "ImportDialog_x_HistoryList",
                                    "_x_HistoryCheck", "ImportDialog__HistoryCheck"})
                QVERIFY_THROWS_EXCEPTION(feusz::Error, p.value(QLatin1String(bad)));
        }
        Preferences p(file);
        QCOMPARE(p.value(QStringLiteral("ImportDialog_Linked_HistoryCheck")).toBool(), false);
        QCOMPARE(p.value(QStringLiteral("ImportDialog_CsvTab.RowsIgnore_HistorySpinBox")).toInt(),
                 3);
        QCOMPARE(p.value(QStringLiteral("ImportDialog_Encoding_HistoryValueCombo")).toString(),
                 QStringLiteral("cp1252"));
        QCOMPARE(p.value(QStringLiteral("ImportDialog_CsvTab.Delimiter_HistoryCombo"))
                     .toStringList()
                     .front(),
                 QStringLiteral("0"));
    }

    void resetAll() {
        QTemporaryDir tmp;
        const QString file = tmp.filePath(QStringLiteral("p.json"));
        Preferences p(file);
        p.setValue(QStringLiteral("toolbar_size"), 16);
        p.setValue(QStringLiteral("plot_antialias"), false);
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(QStringLiteral("toolbar_size"), 100));
        p.resetAll();
        QCOMPARE(p.value(QStringLiteral("toolbar_size")), QVariant(24));
        QCOMPARE(Preferences(file).value(QStringLiteral("plot_antialias")), QVariant(true));
    }

    // numbers that are too large are not other numbers
    void largeNumbers() {
        QTemporaryDir tmp;
        const QString key = QStringLiteral("ImportDialog_CsvTab.RowsIgnore_HistorySpinBox");
        Preferences p(tmp.filePath(QStringLiteral("p.json")));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(key, qlonglong(4294967299)));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(key, 1e10));
        QVERIFY_THROWS_EXCEPTION(feusz::Error, p.setValue(key, 1.5));
        p.setValue(key, qlonglong(5));
        QCOMPARE(p.value(key).toInt(), 5);
    }
};

QTEST_GUILESS_MAIN(TestPreferences)
#include "test_preferences.moc"
