// SPDX-License-Identifier: GPL-3.0-or-later
// Feusz' interface in other languages (plan §8.1): the translations built
// in, loading one, and choosing it in the preferences.
#include "core/preferences.h"
#include "mainwindow.h"
#include "preferencesdialog.h"
#include "translation.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QLineEdit>
#include <QMenuBar>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace feusz::app;

class TestTranslation : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        feusz::Preferences::instance().resetAll();
        if (builtInLanguages().isEmpty())
            QSKIP("built without Qt's Linguist tools: no translations");
    }

    void languages() {
        const QStringList all = builtInLanguages();
        for (const char* code : {"de_DE", "fr_FR", "it_IT", "ja", "pt_BR", "ru_RU", "zh_CN"})
            QVERIFY2(all.contains(QLatin1String(code)), code);
        QCOMPARE(languageName(QStringLiteral("ja")), QStringLiteral("日本語"));
        QCOMPARE(languageName(QStringLiteral("de_DE")), QStringLiteral("Deutsch (Deutschland)"));
    }

    // the preference: a built-in language, or a .qm file
    void preferences() {
        auto& prefs = feusz::Preferences::instance();
        prefs.setValue(QStringLiteral("translation_file"), QStringLiteral("ja"));
        {
            PreferencesDialog d;
            auto* language = d.findChild<QComboBox*>(QStringLiteral("Language"));
            auto* file = d.findChild<QLineEdit*>(QStringLiteral("TranslationFile"));
            QVERIFY(language && file);
            QCOMPARE(language->currentData().toString(), QStringLiteral("ja"));
            QVERIFY(!file->parentWidget()->isEnabled());
            language->setCurrentIndex(language->findData(QStringLiteral("file")));
            QVERIFY(file->parentWidget()->isEnabled());
            file->setText(QStringLiteral("other.qm"));
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("translation_file")).toString(),
                 QStringLiteral("other.qm"));
        {
            PreferencesDialog d;
            auto* language = d.findChild<QComboBox*>(QStringLiteral("Language"));
            QCOMPARE(language->currentData().toString(), QStringLiteral("file"));
            QCOMPARE(d.findChild<QLineEdit*>(QStringLiteral("TranslationFile"))->text(),
                     QStringLiteral("other.qm"));
            language->setCurrentIndex(0);
            d.accept();
        }
        QCOMPARE(prefs.value(QStringLiteral("translation_file")).toString(), QString());
    }

    // (last: a translation once installed stays)
    void install() {
        QCOMPARE(installTranslation(QString()), QString());
        QTemporaryDir dir;
        QVERIFY(installTranslation(dir.filePath(QStringLiteral("none.qm")))
                    .contains(QStringLiteral("Error loading translation")));
        QCOMPARE(installTranslation(QStringLiteral("ja")), QString());
        // Veusz' translations, in Feusz' classes
        QCOMPARE(QCoreApplication::translate("feusz::app::MainWindow", "&File"),
                 QStringLiteral("ファイル(&F)"));
        MainWindow w;
        QStringList menus;
        for (QAction* a : w.menuBar()->actions())
            menus << a->text();
        QVERIFY2(menus.contains(QStringLiteral("ファイル(&F)")), qPrintable(menus.join(", ")));
        // the texts of the widget specs (spectexts.cpp)
        QCOMPARE(specText(QStringLiteral("3D axis")), QStringLiteral("3D軸"));
        QCOMPARE(specText(QStringLiteral("No such text")), QStringLiteral("No such text"));
        QCOMPARE(specText(QString()), QString());
        // only the first is used
        QCOMPARE(installTranslation(QStringLiteral("de_DE")), QString());
        QCOMPARE(QCoreApplication::translate("feusz::app::MainWindow", "&File"),
                 QStringLiteral("ファイル(&F)"));
    }
};

QTEST_MAIN(TestTranslation)
#include "test_translation.moc"
