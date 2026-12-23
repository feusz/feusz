// SPDX-License-Identifier: GPL-3.0-or-later
#include "exportdialog.h"

#include "backgroundwork.h"

#include "core/document.h"
#include "core/preferences.h"
#include "core/vszwriter.h"
#include "core/widget.h"
#include "render/export.h"
#include "render/renderer.h"
#include "render/style.h"

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <atomic>
#include <memory>

namespace feusz::app {

namespace {

// Veusz formatradio, of the formats Feusz writes: extension, button text,
// tool tip
struct Format {
    const char* ext;
    const char* text;
    const char* tip;
    bool bitmap;
};
const Format kFormats[] = {
    {"pdf", QT_TRANSLATE_NOOP("ExportDialog", "PDF"),
     QT_TRANSLATE_NOOP("ExportDialog", "Single or multi-page PDF"), false},
    {"svg", QT_TRANSLATE_NOOP("ExportDialog", "SV&G"),
     QT_TRANSLATE_NOOP("ExportDialog", "Single page scalable vector graphics"), false},
    {"emf", QT_TRANSLATE_NOOP("ExportDialog", "E&MF"),
     QT_TRANSLATE_NOOP("ExportDialog", "Windows embedded metafile"), false},
    {"png", QT_TRANSLATE_NOOP("ExportDialog", "P&NG"), "", true},
    {"bmp", QT_TRANSLATE_NOOP("ExportDialog", "BMP"), "", true},
    {"jpg", QT_TRANSLATE_NOOP("ExportDialog", "&JPG"), "", true},
    {"tiff", QT_TRANSLATE_NOOP("ExportDialog", "&TIFF"), "", true},
    {"webp", QT_TRANSLATE_NOOP("ExportDialog", "WebP"), "", true},
    {"avif", QT_TRANSLATE_NOOP("ExportDialog", "AVIF"), "", true},
};

const Format* findFormat(const QString& ext) {
    for (const Format& f : kFormats)
        if (ext == QLatin1String(f.ext))
            return &f;
    return nullptr;
}

// Veusz utils.extendedColorFromQColor()
QString colorName(const QColor& c) {
    QString name = c.name(QColor::HexRgb);
    if (c.alpha() != 255)
        name += QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0'));
    return name;
}

Preferences& prefs() {
    return Preferences::instance();
}
QString pref(const char* key) {
    return prefs().value(QLatin1String(key)).toString();
}

// Veusz getVisiblePages(): the pages not hidden (counted from 0)
std::vector<int> visiblePages(const std::vector<const Widget*>& pages) {
    std::vector<int> out;
    for (size_t i = 0; i < pages.size(); ++i)
        if (!render::settingBool(pages[i]->settings(), QStringLiteral("hide")))
            out.push_back(int(i));
    return out;
}

} // namespace

ExportDialog::ExportDialog(Document* doc, const QString& docFilename, int currentPage,
                           QWidget* parent)
    : QDialog(parent), m_doc(doc), m_currentPage(currentPage) {
    setObjectName(QStringLiteral("ExportDialog"));
    setWindowTitle(tr("Export"));

    // Veusz: where the file goes, and the document's name
    const QString location = pref("dirname_export_location");
    if (location == QLatin1String("cwd"))
        m_dirname = QDir::currentPath();
    else if (location == QLatin1String("prev"))
        m_dirname = pref("dirname_export").isEmpty() ? QDir::homePath() : pref("dirname_export");
    else
        m_dirname = QFileInfo(docFilename.isEmpty() ? QDir::currentPath() + QStringLiteral("/x")
                                                    : docFilename)
                        .absolutePath();
    m_docname = docFilename.isEmpty() ? QStringLiteral("export")
                                      : QFileInfo(docFilename).completeBaseName();

    m_filename = new QLineEdit(this);
    m_filename->setObjectName(QStringLiteral("FileName"));
    m_filename->setToolTip(
        tr("Name of file to export. When exporting multiple pages to multiple files %PAGE% is the "
           "number of the page and %PAGENAME% is the name of the page. %PAGE00% and %PAGE000% "
           "are the page numbers prefixed with zeros to make two or three characters."));
    auto* browseButton = new QPushButton(tr("Browse…"), this);
    connect(browseButton, &QPushButton::clicked, this, &ExportDialog::browse);
    auto* fileRow = new QHBoxLayout;
    fileRow->addWidget(new QLabel(tr("Filename"), this));
    fileRow->addWidget(m_filename, 1);
    fileRow->addWidget(browseButton);

    // pages
    auto* pagesBox = new QGroupBox(tr("Pages"), this);
    m_pageGroup = new QButtonGroup(this);
    const struct {
        const char* id;
        QString text, tip;
        const char* name;
    } pageModes[] = {{"single", tr("S&ingle"), tr("Export the current page"), "PageSingle"},
                     {"all", tr("A&ll"), tr("Export all pages"), "PageAll"},
                     {"pages", tr("P&ages"), tr("Export given pages"), "PagePages"}};
    auto* pl = new QGridLayout(pagesBox);
    int column = 0;
    for (const auto& m : pageModes) {
        auto* r = new QRadioButton(m.text, pagesBox);
        r->setObjectName(QLatin1String(m.name));
        r->setToolTip(m.tip);
        r->setProperty("pages", QLatin1String(m.id));
        m_pageGroup->addButton(r);
        pl->addWidget(r, 0, column++);
    }
    m_pageList = new QLineEdit(pagesBox);
    m_pageList->setObjectName(QStringLiteral("PageList"));
    m_pageList->setToolTip(
        tr("Enter a comma-separated list of pages or page ranges (e.g. 1-2,4,5)"));
    m_pageList->setValidator(new QRegularExpressionValidator(
        QRegularExpression(
            QStringLiteral(R"(^[0-9]+(\s*-\s*[0-9]+)?(\s*,\s*[0-9]+(\s*-\s*[0-9]+)?)*$)")),
        this));
    pl->addWidget(m_pageList, 0, column);
    m_multiPage = new QCheckBox(tr("Multiple pages per file"), pagesBox);
    m_multiPage->setObjectName(QStringLiteral("MultiPage"));
    m_multiPage->setToolTip(
        tr("Write multiple pages to the output file, if supported by the file format"));
    m_multiPage->setChecked(prefs().value(QStringLiteral("export_multipage")).toBool());
    pl->addWidget(m_multiPage, 1, 0, 1, column + 1);
    connect(m_multiPage, &QCheckBox::clicked, this, [this] {
        prefs().setValue(QStringLiteral("export_multipage"), m_multiPage->isChecked());
        updateSingleMulti();
    });

    // formats
    auto* formatBox = new QGroupBox(tr("Format"), this);
    m_formatGroup = new QButtonGroup(this);
    auto* fl = new QGridLayout(formatBox);
    fl->addWidget(new QLabel(tr("Vector"), formatBox), 0, 0);
    fl->addWidget(new QLabel(tr("Bitmap"), formatBox), 1, 0);
    const QStringList writable = render::exportFormats();
    int vcol = 1, bcol = 1;
    for (const Format& f : kFormats) {
        // (Qt itself has no AVIF, so it is shown only where a plugin adds it)
        if (qstrcmp(f.ext, "avif") == 0 && !writable.contains(QLatin1String(f.ext)))
            continue;
        auto* r = new QRadioButton(tr(f.text), formatBox);
        r->setObjectName(QStringLiteral("Format") + QString::fromLatin1(f.ext).toUpper());
        if (*f.tip)
            r->setToolTip(tr(f.tip));
        r->setProperty("format", QLatin1String(f.ext));
        // (Veusz: formats without a helper are disabled)
        r->setEnabled(writable.contains(QLatin1String(f.ext)));
        m_formatGroup->addButton(r);
        if (f.bitmap)
            fl->addWidget(r, 1, bcol++);
        else
            fl->addWidget(r, 0, vcol++);
    }
    // (Feusz, Veusz #113) other formats written at the same time, the
    // file names differing only in their extensions
    m_also = new QToolButton(formatBox);
    m_also->setObjectName(QStringLiteral("AlsoFormats"));
    m_also->setPopupMode(QToolButton::InstantPopup);
    m_also->setToolTip(tr("Formats also exported, to files of the same names with their "
                          "extensions"));
    auto* alsoMenu = new QMenu(m_also);
    const QStringList also = pref("export_also").split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const Format& f : kFormats) {
        if (!writable.contains(QLatin1String(f.ext)))
            continue;
        QAction* a = alsoMenu->addAction(QString(tr(f.text)).remove(QLatin1Char('&')));
        a->setCheckable(true);
        a->setData(QLatin1String(f.ext));
        a->setChecked(also.contains(QLatin1String(f.ext)));
        connect(a, &QAction::toggled, this, [this] {
            prefs().setValue(QStringLiteral("export_also"), alsoFormats().join(QLatin1Char(',')));
            updateAlso();
        });
    }
    m_also->setMenu(alsoMenu);
    fl->addWidget(new QLabel(tr("Also"), formatBox), 2, 0);
    fl->addWidget(m_also, 2, 1, 1, std::max(vcol, bcol) - 1, Qt::AlignLeft);

    // options
    auto* optionsBox = new QGroupBox(tr("Options"), this);
    auto* ol = new QFormLayout(optionsBox);
    m_overwrite = new QCheckBox(optionsBox);
    m_overwrite->setObjectName(QStringLiteral("Overwrite"));
    m_overwrite->setToolTip(tr("Overwrite any files with the same name without confirmation"));
    m_overwrite->setChecked(prefs().value(QStringLiteral("export_overwrite")).toBool());
    ol->addRow(tr("Overwrite without confirmation"), m_overwrite);
    m_dpi = new QComboBox(optionsBox);
    m_dpi->setObjectName(QStringLiteral("DPI"));
    m_dpi->setEditable(true);
    m_dpi->addItems({QStringLiteral("72"), QStringLiteral("75"), QStringLiteral("90"),
                     QStringLiteral("96"), QStringLiteral("100"), QStringLiteral("150"),
                     QStringLiteral("200"), QStringLiteral("300"), QStringLiteral("600")});
    m_dpi->setValidator(new QIntValidator(10, 10000, this));
    m_dpi->setEditText(pref("export_DPI"));
    m_dpi->setToolTip(tr("Dots Per Inch is used to convert from the physical size of the plot to "
                         "the number of pixels in output bitmaps. Increase this to make output "
                         "bitmap files have more pixels."));
    m_antialias = new QCheckBox(tr("Antialias"), optionsBox);
    m_antialias->setObjectName(QStringLiteral("Antialias"));
    m_antialias->setChecked(prefs().value(QStringLiteral("export_antialias")).toBool());
    auto* dpiRow = new QHBoxLayout;
    dpiRow->addWidget(m_dpi);
    dpiRow->addWidget(m_antialias);
    m_dpiLabel = new QLabel(tr("Bitmap DPI"), optionsBox);
    ol->addRow(m_dpiLabel, dpiRow);
    // (Feusz, plan §7.4) PNG only
    m_embed = new QCheckBox(tr("Embed the document, to open it again from the image"), optionsBox);
    m_embed->setObjectName(QStringLiteral("EmbedDocument"));
    m_embed->setChecked(prefs().value(QStringLiteral("export_embed_document")).toBool());
    m_embed->setToolTip(tr("The document (with its data) is put in the PNG file; Feusz opens "
                           "such an image as the document. Anyone with the image can read it."));
    ol->addRow(QString(), m_embed);
    m_background = new QPushButton(optionsBox);
    m_background->setObjectName(QStringLiteral("Background"));
    m_background->setToolTip(
        tr("The background color for bitmap files. Use alpha channel values of 0 for "
           "transparency"));
    connect(m_background, &QPushButton::clicked, this, [this] {
        // Veusz slotExportBackgroundClicked()
        const QColor c =
            QColorDialog::getColor(render::DocColors(*m_doc).get(m_backgroundName), this,
                                   tr("Choose color"), QColorDialog::ShowAlphaChannel);
        if (c.isValid())
            setBackground(colorName(c));
    });
    m_backgroundLabel = new QLabel(tr("Bitmap background"), optionsBox);
    ol->addRow(m_backgroundLabel, m_background);
    setBackground(pref("export_background"));
    m_quality = new QSpinBox(optionsBox);
    m_quality->setObjectName(QStringLiteral("Quality"));
    m_quality->setRange(0, 100);
    m_quality->setValue(prefs().value(QStringLiteral("export_quality")).toInt());
    m_quality->setToolTip(tr("Quality of output for lossy formats. Lower values give poorer "
                             "quality results and are more compressed, but have smaller file "
                             "sizes."));
    m_qualityLabel = new QLabel(tr("Quality"), optionsBox);
    ol->addRow(m_qualityLabel, m_quality);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Save)->setText(tr("Export"));
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { exportPages(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* l = new QVBoxLayout(this);
    l->addLayout(fileRow);
    l->addWidget(pagesBox);
    l->addWidget(formatBox);
    l->addWidget(optionsBox);
    l->addWidget(m_status);
    l->addWidget(buttons);

    // Veusz updatePagePages(): all the pages, as the document changes
    auto updatePageList = [this] {
        const auto n = render::pages(*m_doc).size();
        // (a list typed in is kept)
        if (n > 0 && m_pageList->text() == m_allPages) {
            m_allPages = QStringLiteral("1-%1").arg(n);
            m_pageList->setText(m_allPages);
        }
    };
    updatePageList();
    connect(m_doc, &Document::changed, this, updatePageList);

    // the format and pages last used (as Veusz, in this order)
    QString format = pref("export_format");
    if (!findFormat(format) || !writable.contains(format))
        format = QStringLiteral("pdf");
    m_format = format;
    m_pages = pref("export_page");
    if (m_pages != QLatin1String("all") && m_pages != QLatin1String("pages"))
        m_pages = QStringLiteral("single");
    updateSingleMulti(true);
    connect(m_formatGroup, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* b) { formatChosen(b->property("format").toString()); });
    connect(m_pageGroup, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* b) { pagesChosen(b->property("pages").toString()); });
    for (QAbstractButton* b : m_formatGroup->buttons())
        if (b->property("format").toString() == format)
            b->click();
    for (QAbstractButton* b : m_pageGroup->buttons())
        if (b->property("pages").toString() == m_pages)
            b->click();
}

QString ExportDialog::status() const {
    return m_status->text();
}

void ExportDialog::setBackground(const QString& name) {
    // Veusz updateExportBackground(): the colour on the button
    m_backgroundName = name;
    QPixmap pixmap(16, 16);
    pixmap.fill(render::DocColors(*m_doc).get(name));
    m_background->setIcon(QIcon(pixmap));
    m_background->setText(name);
}

void ExportDialog::formatChosen(const QString& format) {
    prefs().setValue(QStringLiteral("export_format"), format);
    m_format = format;
    m_multiPage->setEnabled(format == QLatin1String("pdf"));
    updateAlso();
    updateSingleMulti();
    // the extension follows the format
    m_filename->setText(nameForFormat(m_filename->text(), format));
}

QString ExportDialog::nameForFormat(const QString& name, const QString& format) {
    const QString suffix = QFileInfo(name).suffix();
    QString ext = suffix.toLower();
    if (ext == QLatin1String("jpeg"))
        ext = QStringLiteral("jpg");
    else if (ext == QLatin1String("tif"))
        ext = QStringLiteral("tiff");
    if (ext == format)
        return name;
    // ("t_0.5": not an extension)
    const bool known = std::any_of(std::begin(kFormats), std::end(kFormats),
                                   [&](const Format& f) { return ext == QLatin1String(f.ext); });
    return (known ? name.chopped(suffix.size() + 1) : name) + QLatin1Char('.') + format;
}

QStringList ExportDialog::alsoFormats() const {
    QStringList out;
    for (const QAction* a : m_also->menu()->actions())
        if (a->isChecked() && a->isEnabled())
            out << a->data().toString();
    return out;
}

void ExportDialog::updateAlso() {
    // (the format chosen is not also written)
    for (QAction* a : m_also->menu()->actions())
        a->setEnabled(a->data().toString() != m_format);
    QStringList names;
    for (const QAction* a : m_also->menu()->actions())
        if (a->isChecked() && a->isEnabled())
            names << a->text();
    m_also->setText(names.isEmpty() ? tr("None") : names.join(QStringLiteral(", ")));
    // the options of the formats written, these too
    const QStringList written = QStringList{m_format} + alsoFormats();
    const auto any = [&](auto&& wanted) {
        return std::any_of(written.begin(), written.end(), wanted);
    };
    const bool bitmap = any([](const QString& ext) {
        const Format* f = findFormat(ext);
        return f && f->bitmap;
    });
    for (QWidget* w : std::initializer_list<QWidget*>{m_dpi, m_dpiLabel, m_antialias, m_background,
                                                      m_backgroundLabel})
        w->setVisible(bitmap);
    const bool quality = any([](const QString& ext) {
        return ext == QLatin1String("jpg") || ext == QLatin1String("webp") ||
               ext == QLatin1String("avif");
    });
    for (QWidget* w : std::initializer_list<QWidget*>{m_quality, m_qualityLabel})
        w->setVisible(quality);
    m_embed->setVisible(written.contains(QLatin1String("png")));
}

void ExportDialog::pagesChosen(const QString& pages) {
    prefs().setValue(QStringLiteral("export_page"), pages);
    m_pages = pages;
    updateSingleMulti();
    m_pageList->setEnabled(pages == QLatin1String("pages"));
}

bool ExportDialog::isMultiFile() const {
    bool multi = m_pages != QLatin1String("single");
    if (m_format == QLatin1String("pdf") && m_multiPage->isChecked())
        multi = false;
    return multi;
}

void ExportDialog::updateSingleMulti(bool force) {
    // Veusz updateSingleMulti(): the file name from the template, when
    // one file a page becomes one file or back
    const int multi = isMultiFile() ? 1 : 0;
    if (!force && multi == m_multiFile)
        return;
    m_multiFile = multi;
    const QString templ = pref(multi ? "export_template_multi" : "export_template_single");
    QString name = templ;
    name.replace(QLatin1String("%DOCNAME%"), m_docname);
    m_filename->setText(QDir(m_dirname).filePath(name + QLatin1Char('.') + m_format));
}

void ExportDialog::browse() {
    // Veusz browseClicked(): the format follows the filter chosen
    QStringList filters;
    QString selected;
    for (const Format& f : kFormats) {
        if (!render::exportFormats().contains(QLatin1String(f.ext)))
            continue;
        QString exts = QStringLiteral("*.") + QLatin1String(f.ext);
        if (f.ext == QLatin1String("jpg"))
            exts += QStringLiteral(" *.jpeg");
        else if (f.ext == QLatin1String("tiff"))
            exts += QStringLiteral(" *.tif");
        const QString filter =
            QStringLiteral("%1 (%2)").arg(QString(tr(f.text)).remove(QLatin1Char('&')), exts);
        filters << filter;
        if (m_format == QLatin1String(f.ext))
            selected = filter;
    }
    QString chosenFilter = selected;
    const QString filename = QFileDialog::getSaveFileName(
        this, tr("Export page"), m_filename->text(), filters.join(QStringLiteral(";;")),
        &chosenFilter, QFileDialog::DontConfirmOverwrite);
    if (filename.isEmpty())
        return;
    const int index = int(filters.indexOf(chosenFilter));
    QString ext = m_format;
    int k = 0;
    for (const Format& f : kFormats) {
        if (!render::exportFormats().contains(QLatin1String(f.ext)))
            continue;
        if (k++ == index)
            ext = QLatin1String(f.ext);
    }
    m_filename->setText(nameForFormat(filename, ext));
    for (QAbstractButton* b : m_formatGroup->buttons())
        if (b->property("format").toString() == ext)
            b->click();
}

bool ExportDialog::mayWrite(const QString& filename) {
    if (!QFileInfo::exists(filename) || m_overwrite->isChecked())
        return true;
    return QMessageBox::question(
               this, tr("Overwrite file?"),
               tr("The file %1 already exists").arg(QFileInfo(filename).fileName()),
               QMessageBox::Save | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Save;
}

bool ExportDialog::exportPages() {
    auto showMessage = [this](const QString& text) {
        // Veusz showMessage(): cleared after a while
        m_status->setText(text);
        QTimer::singleShot(3000, m_status, [label = m_status, text] {
            if (label->text() == text)
                label->clear();
        });
    };
    const std::vector<const Widget*> pages = render::pages(*m_doc);
    const std::vector<int> visible = visiblePages(pages);
    if (visible.empty()) {
        showMessage(tr("Error: no visible pages in document"));
        return false;
    }
    QString filename = m_filename->text();
    if (isMultiFile() && !render::hasPagePlaceholder(filename)) {
        showMessage(tr("Error: page name or number must be in filename"));
        return false;
    }
    if (QFileInfo(filename).suffix().isEmpty())
        filename += QLatin1Char('.') + m_format;

    std::vector<int> chosen;
    if (m_pages == QLatin1String("all")) {
        chosen = visible;
    } else if (m_pages == QLatin1String("pages")) {
        QString error;
        const auto list =
            render::parsePageList(m_pageList->text(), int(pages.size()), visible, error);
        if (!list) {
            showMessage(tr("Error: invalid list of pages"));
            return false;
        }
        chosen = *list;
    } else if (m_currentPage >= 0 && size_t(m_currentPage) < pages.size()) {
        chosen = {m_currentPage};
    }
    if (chosen.empty()) {
        showMessage(tr("Error: no pages to export"));
        return false;
    }

    // the options kept for next time
    Preferences& p = prefs();
    p.setValue(QStringLiteral("export_overwrite"), m_overwrite->isChecked());
    p.setValue(QStringLiteral("export_antialias"), m_antialias->isChecked());
    p.setValue(QStringLiteral("export_embed_document"), m_embed->isChecked());
    p.setValue(QStringLiteral("export_quality"), m_quality->value());
    p.setValue(QStringLiteral("export_background"), m_backgroundName);
    bool dpiOk = false;
    const int dpi = m_dpi->currentText().toInt(&dpiOk);
    if (dpiOk && dpi >= 10 && dpi <= 10000)
        p.setValue(QStringLiteral("export_DPI"), dpi);

    // (Veusz #113) the other formats wanted; one file of several pages
    // is a PDF only
    const QStringList also = alsoFormats();
    const bool severalInOne = !isMultiFile() && chosen.size() > 1;
    if (severalInOne)
        for (const QString& f : also)
            if (f != QLatin1String("pdf")) {
                showMessage(tr("Error: only PDF files have several pages; %1 cannot also be "
                               "exported")
                                .arg(f.toUpper()));
                return false;
            }

    render::ExportOptions options;
    options.dpi = p.value(QStringLiteral("export_DPI")).toInt();
    options.quality = m_quality->value();
    options.antialias = m_antialias->isChecked();
    options.background = render::DocColors(*m_doc).get(m_backgroundName);
    options.title = m_docname;
    // (PNG files only, in whichever role)
    QString embedded;
    if (m_embed->isChecked() && (m_format == QLatin1String("png") || also.contains(QLatin1String("png"))))
        embedded = documentSaveText(*m_doc, QFileInfo(filename).absolutePath());

    const auto naming = isMultiFile() || chosen.size() == 1
                            ? render::ExportNaming::PerPage : render::ExportNaming::Combined;
    auto plan = render::planExport(filename, chosen, pages, naming, also, tr("none"));
    if (!plan.error.isEmpty()) {
        showMessage(plan.error);
        return false;
    }
    std::vector<render::ExportTarget> todo;
    for (auto& target : plan.targets) {
        QStringList files;
        for (const QString& file : target.files)
            if (mayWrite(file))
                files << file;
        if (!files.isEmpty())
            todo.push_back({files, std::move(target.pages)});
    }

    // Review 9eb892f #12: the pages are drawn and written on a worker,
    // from a copy of the document, so the window stays responsive and
    // the export can be cancelled.
    struct Outcome {
        QString renderError, exportError, failedFile;
        QStringList warnings, dataWarnings;
        int count = 0;
        int written = 0;
        bool complete = false;
    };
    Outcome outcome;
    std::shared_ptr<const Document> copy = m_doc->snapshot();
    QStringList pagePaths;
    for (const Widget* page : pages)
        pagePaths << page->path();
    int total = 0;
    for (const auto& output : todo)
        total += int(output.pages.size());

    runInBackground(
        this, tr("Exporting…"), total,
        [&](const std::atomic<bool>& cancel, std::atomic<int>& drawn) {
            render::RenderOptions renderOptions;
            renderOptions.cancel = &cancel;
            for (const auto& [files, which] : todo) {
                if (cancel)
                    return;
                std::vector<render::DisplayList> lists;
                lists.reserve(which.size());
                for (int pg : which) {
                    const Widget* page = copy->resolveWidget(nullptr, pagePaths[pg]);
                    auto result = render::renderPage(*copy, *page, renderOptions);
                    if (result.cancelled)
                        return;
                    if (!result.error.isEmpty()) {
                        outcome.renderError = result.error;
                        return;
                    }
                    outcome.warnings << result.skippedTypes;
                    outcome.dataWarnings << result.warnings;
                    lists.push_back(std::move(result.list));
                    // Keep the progress dialog open until the final file is committed.
                    if (lists.size() < which.size())
                        ++drawn;
                }
                if (cancel)
                    return;
                std::vector<const render::DisplayList*> pointers;
                for (const render::DisplayList& list : lists)
                    pointers.push_back(&list);
                for (const QString& name : files) {
                    if (cancel)
                        return;
                    render::ExportOptions o = options;
                    if (QFileInfo(name).suffix().toLower() == QLatin1String("png"))
                        o.document = embedded;
                    if (QString error = render::exportLists(pointers, name, o);
                        !error.isEmpty()) {
                        outcome.exportError = std::move(error);
                        outcome.failedFile = name;
                        return;
                    }
                    ++outcome.written;
                }
                outcome.count += int(which.size());
                ++drawn;
            }
            outcome.complete = true;
        });
    QStringList& warnings = outcome.warnings;
    QStringList& dataWarnings = outcome.dataWarnings;
    const int count = outcome.count;
    if (!outcome.renderError.isEmpty()) {
        showMessage(outcome.renderError);
        return false;
    }
    if (!outcome.exportError.isEmpty()) {
        QMessageBox::critical(this, tr("Error - Feusz"),
                              tr("Error exporting to file '%1'\n\n%2")
                                  .arg(outcome.failedFile, outcome.exportError));
        return false;
    }
    // A cancellation during the final write cannot undo a committed file.
    if (!outcome.complete) {
        showMessage(outcome.written ? tr("Export stopped after writing %n file(s)", nullptr,
                                         outcome.written)
                                    : tr("Export cancelled"));
        return false;
    }
    if (const QString dir = QFileInfo(filename).path(); !dir.isEmpty())
        p.setValue(QStringLiteral("dirname_export"), QFileInfo(filename).absolutePath());
    if (!warnings.isEmpty()) {
        warnings.removeDuplicates();
        showMessage(tr("Incomplete export — %1").arg(warnings.join(QStringLiteral("; "))));
    } else if (!dataWarnings.isEmpty()) {
        dataWarnings.removeDuplicates();
        showMessage(tr("Exported with warnings — %1").arg(dataWarnings.join(QStringLiteral("; "))));
    } else if (count > 0)
        showMessage(tr("Exported %n page(s)", nullptr, count));
    return count > 0;
}

} // namespace feusz::app
