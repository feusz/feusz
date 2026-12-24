// SPDX-License-Identifier: GPL-3.0-or-later
#include "preferencesdialog.h"

#include "core/preferences.h"
#include "core/spec.h"
#include "mainwindow.h"
#include "pageview.h"
#include "translation.h"
#include "uicolors.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

namespace {

// a file name and a button to browse for one
QWidget* fileRow(QLineEdit* edit, const QString& title, const QString& filter, QWidget* parent) {
    auto* row = new QWidget(parent);
    auto* browse = new QPushButton(QObject::tr("Browse…"), row);
    QObject::connect(browse, &QPushButton::clicked, row, [edit, title, filter, row] {
        const QString f = QFileDialog::getOpenFileName(row, title, edit->text(), filter);
        if (!f.isEmpty())
            edit->setText(f);
    });
    auto* l = new QHBoxLayout(row);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(edit, 1);
    l->addWidget(browse);
    return row;
}

} // namespace

PreferencesDialog::PreferencesDialog(QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("PreferencesDialog"));
    setWindowTitle(tr("Preferences - Feusz"));
    const Preferences& prefs = Preferences::instance();
    auto* tabs = new QTabWidget(this);

    // Veusz "View" tab (of its settings, those Feusz has)
    auto* view = new QWidget(tabs);
    m_antialias = new QCheckBox(tr("Antialias"), view);
    m_antialias->setObjectName(QStringLiteral("ViewAntialias"));
    m_antialias->setToolTip(tr("Smooth the edges of lines and text on the page shown"));
    m_antialias->setChecked(prefs.value(QStringLiteral("plot_antialias")).toBool());
    // Veusz intervalCombo: how often the plot is drawn again
    m_interval = new QComboBox(view);
    m_interval->setObjectName(QStringLiteral("UpdateInterval"));
    for (const PageView::UpdateInterval& u : PageView::updateIntervals())
        m_interval->addItem(PageView::tr(u.text), u.ms);
    m_interval->setCurrentIndex(
        std::max(0, m_interval->findData(prefs.value(QStringLiteral("plot_updatepolicy")))));
    auto* intervalRow = new QHBoxLayout;
    intervalRow->addWidget(new QLabel(tr("Plot update interval"), view));
    intervalRow->addWidget(m_interval);
    intervalRow->addStretch();
    // (Veusz' sizes)
    m_iconSize = new QComboBox(view);
    m_iconSize->setObjectName(QStringLiteral("ToolbarIconSize"));
    for (int size : {8, 16, 24, 32, 48, 64})
        m_iconSize->addItem(QString::number(size), size);
    m_iconSize->setCurrentIndex(
        m_iconSize->findData(prefs.value(QStringLiteral("toolbar_size")).toInt()));
    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(new QLabel(tr("Toolbar icon size"), view));
    sizeRow->addWidget(m_iconSize);
    sizeRow->addStretch();
    // (Feusz) the undo history's limits
    auto* undo = new QGroupBox(tr("Undo history"), view);
    m_undoSteps = new QSpinBox(undo);
    m_undoSteps->setObjectName(QStringLiteral("UndoSteps"));
    m_undoSteps->setRange(10, 100000);
    m_undoSteps->setValue(prefs.value(QStringLiteral("undo_steps")).toInt());
    m_undoSteps->setToolTip(tr("How many steps can be undone"));
    m_undoMemory = new QSpinBox(undo);
    m_undoMemory->setObjectName(QStringLiteral("UndoMemory"));
    m_undoMemory->setRange(16, 65536);
    m_undoMemory->setSuffix(tr(" MiB"));
    m_undoMemory->setValue(prefs.value(QStringLiteral("undo_memory_mb")).toInt());
    m_undoMemory->setToolTip(tr("The memory the data kept for undoing may take; the oldest "
                                "steps are forgotten beyond it"));
    auto* ul = new QFormLayout(undo);
    ul->addRow(tr("Steps kept"), m_undoSteps);
    ul->addRow(tr("Memory for undone data"), m_undoMemory);
    // (Feusz) the grid widgets snap to, with View > Snap to Grid
    m_gridSize = new QSpinBox(view);
    m_gridSize->setObjectName(QStringLiteral("GridSize"));
    m_gridSize->setRange(1, 100);
    m_gridSize->setSuffix(tr(" mm"));
    m_gridSize->setValue(prefs.value(QStringLiteral("snap_grid_mm")).toInt());
    m_gridSize->setToolTip(tr("The spacing of the grid widgets snap to (View > Snap to Grid)"));
    auto* gridRow = new QHBoxLayout;
    gridRow->addWidget(new QLabel(tr("Grid spacing"), view));
    gridRow->addWidget(m_gridSize);
    gridRow->addStretch();
    // Veusz translationEdit (translation_file): a .qm file; Feusz also
    // offers the languages built into it
    m_language = new QComboBox(view);
    m_language->setObjectName(QStringLiteral("Language"));
    m_language->addItem(tr("English (none)"), QString());
    for (const QString& code : builtInLanguages())
        m_language->addItem(languageName(code), code);
    m_language->addItem(tr("Translation file"), QStringLiteral("file"));
    m_translationFile = new QLineEdit(view);
    m_translationFile->setObjectName(QStringLiteral("TranslationFile"));
    m_translationFile->setToolTip(tr("Load an externally-provided translation file on startup"));
    QWidget* fileWidget = fileRow(m_translationFile, tr("Choose translation file"),
                                  tr("Translation file (*.qm)"), view);
    const QString current = prefs.value(QStringLiteral("translation_file")).toString();
    int index = m_language->findData(current);
    if (index < 0) {
        index = m_language->count() - 1;
        m_translationFile->setText(current);
    }
    m_language->setCurrentIndex(index);
    const auto showFile = [this, fileWidget] {
        fileWidget->setEnabled(m_language->currentData().toString() == QLatin1String("file"));
    };
    showFile();
    connect(m_language, &QComboBox::currentIndexChanged, this, showFile);
    auto* languageBox = new QGroupBox(tr("Translation"), view);
    auto* ll = new QVBoxLayout(languageBox);
    ll->addWidget(m_language);
    ll->addWidget(fileWidget);
    ll->addWidget(new QLabel(tr("Used when Feusz is started again."), languageBox));
    auto* vl = new QVBoxLayout(view);
    vl->addWidget(m_antialias);
    vl->addLayout(intervalRow);
    vl->addLayout(sizeRow);
    vl->addLayout(gridRow);
    vl->addWidget(languageBox);
    vl->addWidget(undo);
    vl->addStretch();
    tabs->addTab(view, tr("View"));

    // Veusz "Colors" tab: the interface's colour scheme and colours
    auto* colors = new QWidget(tabs);
    m_colorScheme = new QComboBox(colors);
    m_colorScheme->setObjectName(QStringLiteral("ColorScheme"));
    const QString scheme = prefs.value(QStringLiteral("color_scheme")).toString();
    for (const auto& [name, text] : colorSchemes()) {
        m_colorScheme->addItem(text, name);
        if (name == scheme)
            m_colorScheme->setCurrentIndex(m_colorScheme->count() - 1);
    }
    auto* schemeRow = new QHBoxLayout;
    schemeRow->addWidget(new QLabel(tr("Color scheme"), colors));
    schemeRow->addWidget(m_colorScheme);
    schemeRow->addStretch();
    auto* uiColors = new QGroupBox(tr("User interface colors"), colors);
    auto* grid = new QGridLayout(uiColors);
    // Veusz color_names
    const std::map<QString, std::pair<QString, QString>> texts = {
        {QStringLiteral("page"), {tr("Page"), tr("Page background color")}},
        {QStringLiteral("error"), {tr("Error"), tr("Color for errors")}},
        {QStringLiteral("command"),
         {tr("Console command"), tr("Commands in the console window color")}},
        {QStringLiteral("cntrlline"),
         {tr("Control line"), tr("Color of lines controlling widgets")}},
        {QStringLiteral("cntrlcorner"),
         {tr("Control corner"), tr("Color of corners controlling widgets")}}};
    int row = 0;
    for (const QString& name : uiColorNames()) {
        const QString chosen = prefs.value(QStringLiteral("color_") + name).toString();
        m_colors[name] = chosen.isEmpty() ? defaultUiColor(name) : QColor(chosen);
        auto* label = new QLabel(texts.at(name).first, uiColors);
        label->setToolTip(texts.at(name).second);
        auto* isDefault = new QCheckBox(tr("Default"), uiColors);
        isDefault->setObjectName(QStringLiteral("ColorDefault.") + name);
        isDefault->setToolTip(tr("Use the default color instead of the one chosen here"));
        isDefault->setChecked(chosen.isEmpty());
        m_colorDefault[name] = isDefault;
        auto* button = new QPushButton(uiColors);
        button->setObjectName(QStringLiteral("Color.") + name);
        const auto showColor = [this, button, name] {
            QPixmap swatch(24, 12);
            swatch.fill(m_colors[name]);
            button->setIcon(QIcon(swatch));
            button->setText(m_colors[name].name());
        };
        showColor();
        connect(button, &QPushButton::clicked, this, [this, name, isDefault, showColor] {
            // (Veusz colorButtonClicked(): a colour chosen is not the default)
            const QColor c = QColorDialog::getColor(m_colors[name], this);
            if (!c.isValid())
                return;
            m_colors[name] = c;
            isDefault->setChecked(false);
            showColor();
        });
        grid->addWidget(label, row, 0);
        grid->addWidget(isDefault, row, 1);
        grid->addWidget(button, row, 2);
        ++row;
    }
    auto* cl = new QVBoxLayout(colors);
    cl->addLayout(schemeRow);
    cl->addWidget(uiColors);
    cl->addStretch();
    tabs->addTab(colors, tr("Colors"));

    // Veusz "External" tab (of its settings, those Feusz has)
    auto* external = new QWidget(tabs);
    m_noVersionCheck = new QCheckBox(tr("Disable new version checks"), external);
    m_noVersionCheck->setObjectName(QStringLiteral("NoVersionCheck"));
    m_noVersionCheck->setToolTip(
        tr("Do not look online for a newer Feusz release when the program starts"));
    m_noVersionCheck->setChecked(prefs.value(QStringLiteral("vercheck_disabled")).toBool());
#ifdef FEUSZ_DISABLE_VERSION_CHECK
    m_noVersionCheck->setChecked(true);
    m_noVersionCheck->setEnabled(false);
#endif
    auto* xl = new QVBoxLayout(external);
    xl->addWidget(m_noVersionCheck);
    xl->addStretch();

    // Veusz "File" tab: where the open and save dialogs start, how exports
    // are named, and where they go
    auto* file = new QWidget(tabs);
    auto* docDir = new QGroupBox(tr("Document default directory"), file);
    m_docDir = new QButtonGroup(this);
    auto* prev = new QRadioButton(tr("Previous session"), docDir);
    prev->setObjectName(QStringLiteral("DocDirPrev"));
    prev->setToolTip(tr("The folder of the document last opened or saved"));
    auto* cwd = new QRadioButton(tr("Current working directory"), docDir);
    cwd->setObjectName(QStringLiteral("DocDirCwd"));
    m_docDir->addButton(prev, 0);
    m_docDir->addButton(cwd, 1);
    (prefs.value(QStringLiteral("dirname_usecwd")).toBool() ? cwd : prev)->setChecked(true);
    auto* dl = new QVBoxLayout(docDir);
    dl->addWidget(prev);
    dl->addWidget(cwd);
    auto* templates = new QGroupBox(tr("Export filename templates"), file);
    m_templateSingle =
        new QLineEdit(prefs.value(QStringLiteral("export_template_single")).toString(), templates);
    m_templateSingle->setObjectName(QStringLiteral("ExportTemplateSingle"));
    m_templateSingle->setToolTip(
        tr("Template filename when written to a single file. This can include %DOCNAME% for "
           "the document name. A filename extension is automatically added."));
    m_templateMulti =
        new QLineEdit(prefs.value(QStringLiteral("export_template_multi")).toString(), templates);
    m_templateMulti->setObjectName(QStringLiteral("ExportTemplateMulti"));
    m_templateMulti->setToolTip(
        tr("Template filename when exporting to multiple files. This can include %DOCNAME% for "
           "the document name, %PAGENAME% for the page name and %PAGE% for the page number. "
           "%PAGE00% and %PAGE000% force two and three-character page numbers. An extension is "
           "automatically added."));
    auto* tl = new QFormLayout(templates);
    tl->addRow(tr("Single file"), m_templateSingle);
    tl->addRow(tr("Multiple files"), m_templateMulti);
    auto* exportDir = new QGroupBox(tr("Export default directory"), file);
    m_exportDir = new QButtonGroup(this);
    auto* el = new QVBoxLayout(exportDir);
    const QString location = prefs.value(QStringLiteral("dirname_export_location")).toString();
    const struct {
        const char* value;
        QString text;
        const char* name;
    } dirs[] = {{"doc", tr("Document director&y"), "ExportDirDoc"},
                {"prev", tr("Previous session"), "ExportDirPrev"},
                {"cwd", tr("Curren&t working directory"), "ExportDirCwd"}};
    for (const auto& d : dirs) {
        auto* r = new QRadioButton(d.text, exportDir);
        r->setObjectName(QLatin1String(d.name));
        r->setProperty("value", QLatin1String(d.value));
        r->setChecked(location == QLatin1String(d.value));
        m_exportDir->addButton(r);
        el->addWidget(r);
    }
    auto* fl = new QVBoxLayout(file);
    fl->addWidget(docDir);
    fl->addWidget(templates);
    fl->addWidget(exportDir);
    fl->addStretch();
    tabs->addTab(file, tr("File"));

    // Veusz "New documents" tab
    auto* newDocs = new QWidget(tabs);
    auto* files = new QGroupBox(
        tr("Default stylesheet and custom definition files to load in new documents"), newDocs);
    m_stylesheet = new QLineEdit(prefs.value(QStringLiteral("stylesheet_default")).toString());
    m_stylesheet->setObjectName(QStringLiteral("StylesheetDefault"));
    m_stylesheet->setToolTip(tr("A stylesheet file name specified here will be automatically "
                                "loaded when creating a new document."));
    m_custom = new QLineEdit(prefs.value(QStringLiteral("custom_default")).toString());
    m_custom->setObjectName(QStringLiteral("CustomDefault"));
    m_custom->setToolTip(tr("A custom definition file name specified here will be "
                            "automatically loaded when creating a new document."));
    auto* form = new QFormLayout(files);
    form->addRow(tr("Stylesheet"), fileRow(m_stylesheet, tr("Choose stylesheet"),
                                           tr("Veusz stylesheet (*.vst)"), files));
    form->addRow(tr("Custom definitions"), fileRow(m_custom, tr("Choose custom definitions"),
                                                   tr("Veusz document (*.vsz)"), files));

    // Veusz colorThemeDefCombo: the themes, sorted
    m_theme = new QComboBox(newDocs);
    m_theme->setObjectName(QStringLiteral("ColorThemeDefault"));
    QStringList themes;
    for (const auto& node : Spec::veusz()->rootSettings().children)
        if (!node.isGroup && node.name() == QLatin1String("colorTheme"))
            for (const QVariant& v : node.setting.choices)
                themes << v.toString();
    themes.sort();
    m_theme->addItems(themes);
    m_theme->setCurrentText(prefs.value(QStringLiteral("colortheme_default")).toString());
    auto* themeBox = new QGroupBox(tr("Document color theme"), newDocs);
    (new QFormLayout(themeBox))->addRow(tr("Default theme"), m_theme);

    auto* l = new QVBoxLayout(newDocs);
    l->addWidget(files);
    l->addWidget(themeBox);
    l->addStretch();
    tabs->addTab(newDocs, tr("New documents"));

    // Veusz "Picker" tab
    auto* picker = new QWidget(tabs);
    m_pickerConsole = new QCheckBox(tr("Print picked points to internal console"), picker);
    m_pickerConsole->setObjectName(QStringLiteral("PickerToConsole"));
    m_pickerConsole->setChecked(prefs.value(QStringLiteral("picker_to_console")).toBool());
#ifndef FEUSZ_WITH_PYTHON
    m_pickerConsole->setEnabled(false); // (no console in this build)
#endif
    m_pickerClipboard = new QCheckBox(tr("Copy picked points to clipboard"), picker);
    m_pickerClipboard->setObjectName(QStringLiteral("PickerToClipboard"));
    m_pickerClipboard->setChecked(prefs.value(QStringLiteral("picker_to_clipboard")).toBool());
    m_pickerSigFigs = new QSpinBox(picker);
    m_pickerSigFigs->setObjectName(QStringLiteral("PickerSigFigs"));
    m_pickerSigFigs->setRange(1, 20);
    m_pickerSigFigs->setValue(prefs.value(QStringLiteral("picker_sig_figs")).toInt());
    auto* figs = new QHBoxLayout;
    figs->addWidget(new QLabel(tr("Number of significant figures to show"), picker));
    figs->addWidget(m_pickerSigFigs);
    auto* pl = new QVBoxLayout(picker);
    pl->addWidget(m_pickerConsole);
    pl->addWidget(m_pickerClipboard);
    pl->addLayout(figs);
    pl->addStretch();
    tabs->addTab(picker, tr("Picker"));

    // Veusz "Security" tab: the trusted folders
    auto* security = new QWidget(tabs);
    auto* securityText =
        new QLabel(tr("Trust contents of documents in these directories or folders. Documents "
                      "stored here or in subdirectories will be able to contain arbitrary "
                      "Python code without warnings."),
                   security);
    securityText->setWordWrap(true);
    m_secureDirs = new QListWidget(security);
    m_secureDirs->setObjectName(QStringLiteral("SecurityDirList"));
    m_secureDirs->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_secureDirs->addItems(prefs.value(QStringLiteral("secure_dirs")).toStringList());
    auto* addDir = new QPushButton(tr("Add…"), security);
    addDir->setObjectName(QStringLiteral("SecurityDirAdd"));
    connect(addDir, &QPushButton::clicked, this, [this] {
        const QString dir =
            QFileDialog::getExistingDirectory(this, tr("Choose secure directory to add"));
        addSecureDirectory(dir);
    });
    auto* removeDir = new QPushButton(tr("Remove"), security);
    removeDir->setObjectName(QStringLiteral("SecurityDirRemove"));
    removeDir->setEnabled(false);
    connect(m_secureDirs, &QListWidget::itemSelectionChanged, this,
            [this, removeDir] { removeDir->setEnabled(!m_secureDirs->selectedItems().isEmpty()); });
    connect(removeDir, &QPushButton::clicked, this,
            [this] { qDeleteAll(m_secureDirs->selectedItems()); });
    auto* dirButtons = new QVBoxLayout;
    dirButtons->addWidget(addDir);
    dirButtons->addWidget(removeDir);
    dirButtons->addStretch();
    auto* dirRow = new QHBoxLayout;
    dirRow->addWidget(m_secureDirs, 1);
    dirRow->addLayout(dirButtons);
    auto* sl = new QVBoxLayout(security);
    sl->addWidget(securityText);
    sl->addLayout(dirRow, 1);
    tabs->addTab(external, tr("External"));
    tabs->addTab(security, tr("Security"));
    // (wide enough for every tab, without the scroll arrows)
    tabs->setMinimumWidth(tabs->tabBar()->sizeHint().width() + 4);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);
}

bool PreferencesDialog::addSecureDirectory(const QString& dir) {
    if (dir.isEmpty())
        return false;
    // (the folders Feusz does not offer when it asks about a document)
    if (MainWindow::isUnsuitableTrustLocation(dir) &&
        QMessageBox::warning(
            this, tr("Are you sure?"),
            tr("'%1' holds, or may hold, files from elsewhere, such as downloads and "
               "attachments. Any document in it, or in a folder in it, will be able to run "
               "programs without a question. Are you really sure that you want to trust it?")
                .arg(QDir::toNativeSeparators(dir)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return false;
    m_secureDirs->addItem(dir);
    return true;
}

void PreferencesDialog::accept() {
    Preferences& prefs = Preferences::instance();
    prefs.setValue(QStringLiteral("plot_antialias"), m_antialias->isChecked());
    prefs.setValue(QStringLiteral("plot_updatepolicy"), m_interval->currentData().toInt());
    const QString language = m_language->currentData().toString();
    prefs.setValue(QStringLiteral("translation_file"), language == QLatin1String("file")
                                                           ? m_translationFile->text().trimmed()
                                                           : language);
    if (m_noVersionCheck->isEnabled())
        prefs.setValue(QStringLiteral("vercheck_disabled"), m_noVersionCheck->isChecked());
    if (m_iconSize->currentIndex() >= 0)
        prefs.setValue(QStringLiteral("toolbar_size"), m_iconSize->currentData().toInt());
    prefs.setValue(QStringLiteral("color_scheme"), m_colorScheme->currentData().toString());
    for (const auto& [name, color] : m_colors)
        prefs.setValue(QStringLiteral("color_") + name,
                       m_colorDefault[name]->isChecked() ? QString() : color.name());
    prefs.setValue(QStringLiteral("undo_steps"), m_undoSteps->value());
    prefs.setValue(QStringLiteral("undo_memory_mb"), m_undoMemory->value());
    prefs.setValue(QStringLiteral("snap_grid_mm"), m_gridSize->value());
    prefs.setValue(QStringLiteral("dirname_usecwd"), m_docDir->checkedId() == 1);
    // (Veusz strips the templates)
    prefs.setValue(QStringLiteral("export_template_single"), m_templateSingle->text().trimmed());
    prefs.setValue(QStringLiteral("export_template_multi"), m_templateMulti->text().trimmed());
    if (QAbstractButton* b = m_exportDir->checkedButton())
        prefs.setValue(QStringLiteral("dirname_export_location"), b->property("value").toString());
    prefs.setValue(QStringLiteral("stylesheet_default"), m_stylesheet->text().trimmed());
    prefs.setValue(QStringLiteral("custom_default"), m_custom->text().trimmed());
    prefs.setValue(QStringLiteral("colortheme_default"), m_theme->currentText());
    prefs.setValue(QStringLiteral("picker_to_console"), m_pickerConsole->isChecked());
    prefs.setValue(QStringLiteral("picker_to_clipboard"), m_pickerClipboard->isChecked());
    prefs.setValue(QStringLiteral("picker_sig_figs"), m_pickerSigFigs->value());
    QStringList dirs;
    for (int i = 0; i < m_secureDirs->count(); ++i)
        dirs << m_secureDirs->item(i)->text();
    prefs.setValue(QStringLiteral("secure_dirs"), dirs);
    QDialog::accept();
}

} // namespace feusz::app
