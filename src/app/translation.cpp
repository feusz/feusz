// SPDX-License-Identifier: GPL-3.0-or-later
#include "translation.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QTextDocumentFragment>
#include <QTranslator>

namespace feusz::app {

namespace {

constexpr char kPrefix[] = "feusz_";
const QString kFolder = QStringLiteral(":/i18n");

QString builtInFile(const QString& code) {
    return kFolder + QLatin1Char('/') + QLatin1String(kPrefix) + code + QStringLiteral(".qm");
}

} // namespace

QStringList builtInLanguages() {
    QStringList out;
    const QStringList files =
        QDir(kFolder).entryList({QLatin1String(kPrefix) + QStringLiteral("*.qm")}, QDir::Files);
    for (const QString& f : files)
        out << QFileInfo(f).completeBaseName().mid(int(qstrlen(kPrefix)));
    out.sort();
    return out;
}

QString languageName(const QString& code) {
    const QLocale locale(code);
    QString name = locale.nativeLanguageName();
    // (Portuguese and Chinese: which one)
    if (code.contains(QLatin1Char('_')))
        name += QStringLiteral(" (%1)").arg(locale.nativeTerritoryName());
    if (name.isEmpty())
        return code;
    return name.left(1).toUpper() + name.mid(1);
}

QString installTranslation(const QString& which) {
    if (which.isEmpty())
        return {};
    // (only the first: the one given on the command line comes before the
    // preference)
    static bool installed = false;
    if (installed)
        return {};
    const bool builtIn = builtInLanguages().contains(which);
    const QString file = builtIn ? builtInFile(which) : which;
    auto* feusz = new QTranslator(QCoreApplication::instance());
    if (!feusz->load(file)) {
        delete feusz;
        return QStringLiteral("Error loading translation \"%1\"").arg(which);
    }
    QCoreApplication::installTranslator(feusz);
    installed = true;
    // Qt's standard dialogs and buttons in the same language
    const QString language = feusz->language().isEmpty() ? which : feusz->language();
    auto* qt = new QTranslator(QCoreApplication::instance());
    if (qt->load(QLocale(language), QStringLiteral("qtbase"), QStringLiteral("_"),
                 QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QCoreApplication::installTranslator(qt);
    else
        delete qt;
    return {};
}

QString specText(const QString& text) {
    if (text.isEmpty())
        return text;
    QString t = QCoreApplication::translate("VeuszSpec", text.toUtf8().constData());
    // (a few are Veusz' rich text, for its labels: "Fit &chi;<sup>2</sup>";
    // Feusz shows them as plain text, superscript digits kept: "Fit χ²")
    if (t.contains(QLatin1Char('<')) || t.contains(QLatin1Char('&'))) {
        static const QRegularExpression sup(QStringLiteral("<sup>([0-9]+)</sup>"));
        static const QString digits = QStringLiteral("⁰¹²³⁴⁵⁶⁷⁸⁹");
        QRegularExpressionMatch m;
        while ((m = sup.match(t)).hasMatch()) {
            QString s;
            for (QChar c : m.captured(1))
                s += digits[c.digitValue()];
            t.replace(m.capturedStart(), m.capturedLength(), s);
        }
        t = QTextDocumentFragment::fromHtml(t).toPlainText();
    }
    return t;
}

} // namespace feusz::app
