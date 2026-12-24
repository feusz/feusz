// SPDX-License-Identifier: GPL-3.0-or-later
#include "aboutdialog.h"

#include "icons.h"

#ifdef FEUSZ_WITH_PYTHON
#include "python/runtime.h"
#endif

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QVBoxLayout>

namespace feusz::app {

namespace {

// Veusz LicenseDialog and SoftwareVersionsDialog: text to read
void showText(QWidget* parent, const QString& title, const QString& text, const char* name) {
    QDialog d(parent);
    d.setWindowTitle(title);
    auto* edit = new QPlainTextEdit(text, &d);
    edit->setObjectName(QLatin1String(name));
    edit->setReadOnly(true);
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &d);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    auto* l = new QVBoxLayout(&d);
    l->addWidget(edit);
    l->addWidget(buttons);
    d.resize(640, 480);
    d.exec();
}

} // namespace

QString AboutDialog::softwareVersions() {
    QStringList lines{
        QStringLiteral("Feusz version: %1").arg(QApplication::applicationVersion()),
        QStringLiteral("Qt version: %1 (built with %2)")
            .arg(QString::fromLatin1(qVersion()), QStringLiteral(QT_VERSION_STR)),
        QStringLiteral("System: %1 (%2)")
            .arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture()),
    };
#ifdef FEUSZ_WITH_PYTHON
    // (version, location and numpy, as the console shows them)
    lines << python::diagnostics();
#else
    lines << QStringLiteral("Python: not built in");
#endif
    return lines.join(QLatin1Char('\n'));
}

QString AboutDialog::licenseText() {
    QFile f(QStringLiteral(":/LICENSE"));
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("GNU General Public License, version 3 or later");
    return QString::fromUtf8(f.readAll());
}

QString AboutDialog::thirdPartyText() {
    QStringList files{QStringLiteral(":/THIRD_PARTY_LICENSES.md"),
                      QStringLiteral(":/src/app/icons/LICENSE-icons")};
    for (const QString& name : QDir(QStringLiteral(":/LICENSES")).entryList(QDir::Files, QDir::Name))
        files << QStringLiteral(":/LICENSES/") + name;
    QString out;
    for (const QString& file : files) {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        if (!out.isEmpty())
            out += QStringLiteral("\n\n==== %1 ====\n\n").arg(QFileInfo(file).fileName());
        out += QString::fromUtf8(f.readAll());
    }
    return out;
}

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("AboutDialog"));
    setWindowTitle(tr("About Feusz"));
    // (Veusz' text, for Feusz: its authors and the code and resources it
    // contains that others wrote)
    auto* text = new QLabel(
        tr("<p><span style=\"font-size:14pt; font-weight:600;\">Feusz %1</span><br/>"
           "<a href=\"%2\">%2</a></p>"
           "<p>Copyright &copy; 2026 the Feusz contributors.</p>"
           "<p>Feusz is a rewrite of Veusz, Copyright &copy; 2003-2025 Jeremy Sanders and "
           "contributors.</p>"
           "<p>Veusz' main author:<br/>Jeremy Sanders<br/><br/>"
           "Other authors and contributors to Veusz:<br/>Graham Bell, James Graham, "
           "Takuro Hosomi, Bryan Harris, Dave Hughes, Sebastian Koenig, Valerio Mussi, "
           "Benjamin K. Stuhl</p>"
           "<p>Contains the following external resources: Danny Allen (icons), and "
           "Veusz' icons, settings, examples and dataset plugins.</p>"
           "<p>Feusz comes with ABSOLUTELY NO WARRANTY. Feusz is Free Software and you are "
           "entitled to distribute it under the terms of the GNU General Public License, "
           "version 3 or later. Click \"Show license\" for details.</p>")
            .arg(QApplication::applicationVersion(), QStringLiteral(FEUSZ_HOMEPAGE_URL)),
        this);
    text->setObjectName(QStringLiteral("AboutText"));
    text->setWordWrap(true);
    text->setOpenExternalLinks(true);
    text->setTextInteractionFlags(Qt::TextBrowserInteraction);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
    QPushButton* license = buttons->addButton(tr("Show license"), QDialogButtonBox::ActionRole);
    license->setObjectName(QStringLiteral("ShowLicense"));
    QPushButton* others =
        buttons->addButton(tr("Third-party licenses"), QDialogButtonBox::ActionRole);
    others->setObjectName(QStringLiteral("ShowThirdParty"));
    QPushButton* versions =
        buttons->addButton(tr("Software versions"), QDialogButtonBox::ActionRole);
    versions->setObjectName(QStringLiteral("SoftwareVersions"));
    connect(license, &QPushButton::clicked, this,
            [this] { showText(this, tr("License"), licenseText(), "LicenseText"); });
    connect(others, &QPushButton::clicked, this, [this] {
        showText(this, tr("Third-party licenses"), thirdPartyText(), "ThirdPartyText");
    });
    connect(versions, &QPushButton::clicked, this, [this] {
        showText(this, tr("Software versions"), softwareVersions(), "VersionsText");
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

    // (Veusz shows its logo here: Feusz' icon)
    auto* logo = new QLabel(this);
    logo->setObjectName(QStringLiteral("AboutLogo"));
    logo->setPixmap(appIcon().pixmap(64, 64));
    logo->setAlignment(Qt::AlignTop);
    auto* top = new QHBoxLayout;
    top->addWidget(logo);
    top->addWidget(text, 1);
    auto* l = new QVBoxLayout(this);
    l->addLayout(top);
    l->addWidget(buttons);
    resize(520, 0);
}

} // namespace feusz::app
