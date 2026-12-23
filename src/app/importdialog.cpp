// SPDX-License-Identifier: GPL-3.0-or-later
#include "importdialog.h"

#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/dataset.h"
#include "core/document.h"
#include "core/error.h"
#include "core/importplugins.h"
#include "core/linkedfile.h"
#include "core/preferences.h"
#include "core/pyrepr.h"
#include "core/readcsv.h"
#include "core/readfits.h"
#include "core/readhdf5.h"
#include "dialoghistory.h"
#include "icons.h"
#include "importtreemodel.h"
#include "render/data2d.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleValidator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileSystemModel>
#include <QFileInfo>
#include <QSet>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <optional>

namespace feusz::app {

namespace {

// how much of a file previews read
constexpr qint64 kPreviewBytes = 65536;

// Veusz utils.encodings: Python's standard codecs
const QStringList& encodings() {
    static const QStringList list =
        QStringLiteral(
            "ascii big5hkscs big5 charmap cp037 cp424 cp437 cp500 cp737 cp775 cp850 cp852 cp855 "
            "cp856 cp857 cp860 cp861 cp862 cp863 cp864 cp865 cp866 cp869 cp874 cp875 cp932 cp949 "
            "cp950 cp1006 cp1026 cp1140 cp1250 cp1251 cp1252 cp1253 cp1254 cp1255 cp1256 cp1257 "
            "cp1258 euc_jis_2004 euc_jisx0213 euc_jp euc_kr gb18030 gb2312 gbk hp_roman8 hz "
            "iso2022_jp_1 iso2022_jp_2004 iso2022_jp_2 iso2022_jp_3 iso2022_jp_ext iso2022_jp "
            "iso2022_kr iso8859_10 iso8859_11 iso8859_13 iso8859_14 iso8859_15 iso8859_16 "
            "iso8859_1 "
            "iso8859_2 iso8859_3 iso8859_4 iso8859_5 iso8859_6 iso8859_7 iso8859_8 iso8859_9 johab "
            "koi8_r koi8_u latin_1 mac_arabic mac_centeuro mac_croatian mac_cyrillic mac_farsi "
            "mac_greek mac_iceland mac_latin2 mac_romanian mac_roman mac_turkish ptcp154 "
            "shift_jis_2004 shift_jis shift_jisx0213 tis_620 utf_16_be utf_16_le utf_16 utf_32_be "
            "utf_32_le utf_32 utf_7 utf_8 utf_8_sig")
            .split(QLatin1Char(' '));
    return list;
}

QComboBox* editableCombo(const QStringList& items, const QString& name, QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->setEditable(true);
    c->addItems(items);
    c->setObjectName(name);
    return c;
}

QComboBox* choiceCombo(const QStringList& items, const QString& name, QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->addItems(items);
    c->setObjectName(name);
    return c;
}

// Veusz dialog_csv csv_delimiters, csv_text_delimiters and csv_locales
QComboBox* csvDelimiterCombo(const QString& name, QWidget* parent) {
    return editableCombo({QStringLiteral(","), QStringLiteral("{tab}"), QStringLiteral("{space}"),
                          QStringLiteral("|"), QStringLiteral(":"), QStringLiteral(";")},
                         name, parent);
}
QComboBox* csvTextDelimiterCombo(const QString& name, QWidget* parent) {
    return editableCombo({QStringLiteral("\""), QStringLiteral("'")}, name, parent);
}
QComboBox* csvLocaleCombo(const QString& name, QWidget* parent) {
    return choiceCombo({QObject::tr("System"), QObject::tr("English"), QObject::tr("European")},
                       name, parent);
}

// Veusz csv_delimiter_map: the friendly names of delimiters
QString csvDelimiter(const QString& d) {
    if (d == QLatin1String("{tab}"))
        return QStringLiteral("\t");
    if (d == QLatin1String("{space}"))
        return QStringLiteral(" ");
    return d;
}

// Veusz csvLocaleIndexToLocale()
QString csvLocale(int index) {
    if (index == 1)
        return QStringLiteral("en_US");
    if (index == 2)
        return QStringLiteral("de_DE");
    return QLocale().name();
}

// Veusz' tooltip of its numeric locale boxes
QString localeTip() {
    return QObject::tr("Numerical format of numbers in file:\n"
                       " System - what this computer is set to use\n"
                       " English - format 123,456.78\n"
                       " European - format 123.456,78");
}

enum class ImportHelp { Standard, Csv };

// Veusz importhelp.ui and importhelpcsv.ui: how files should be written,
// beside the import dialog (one of each at a time)
void showImportHelp(QWidget* from, ImportHelp which) {
    QWidget* dialog = from->window();
    const QString name = which == ImportHelp::Standard ? QStringLiteral("ImportHelp")
                                                       : QStringLiteral("CsvImportHelp");
    if (auto* open = dialog->findChild<QDialog*>(name)) {
        open->raise();
        open->activateWindow();
        return;
    }
    auto* help = new QDialog(dialog);
    help->setObjectName(name);
    help->setAttribute(Qt::WA_DeleteOnClose);
    auto* text = new QTextBrowser(help);
    if (which == ImportHelp::Standard) {
        help->setWindowTitle(QObject::tr("Import data help"));
        text->setHtml(QObject::tr(
            "<p>Feusz assumes that data are stored as columns in a text file separated by tabs "
            "or spaces. Names should be entered for the datasets read from each column, "
            "separated by spaces or commas (in the dataset names or descriptor box). If you "
            "leave the descriptor blank, automatic dataset names will be used (prefix + column "
            "+ suffix, or \"colX\" if the prefix and suffix are blank).</p>"
            "<p>If you want to supply errors or uncertainties on the data, these can be given "
            "in the columns following the dataset column (one column for symmetric errors or "
            "two for asymmetric errors). To tell Feusz that a dataset has errors, add "
            "\"<b>+-</b>\" or \"<b>+,-</b>\" to the dataset name to specify symmetric or "
            "asymmetric errors, respectively.</p>"
            "<p>Commas or spaces separate the dataset name and the error bars. They are "
            "interchangeable, except multiple commas will skip an input column.</p>"
            "<p><b>Examples</b></p><table>"
            "<tr><td><tt>x y</tt></td><td>x and y with no errors (2 columns for 2 "
            "datasets)</td></tr>"
            "<tr><td><tt>x,+-</tt></td><td>x with symmetric errors (2 columns for a single "
            "dataset)</td></tr>"
            "<tr><td><tt>y + -</tt></td><td>y with asymmetric errors (3 columns for the "
            "dataset)</td></tr>"
            "<tr><td><tt>x[1:5]+,-</tt></td><td>x_1 to x_5, each with asymmetric errors (15 "
            "columns in total)</td></tr>"
            "<tr><td><tt>x y +-</tt></td><td>x with no errors, y with symmetric errors (3 "
            "columns in total)</td></tr>"
            "<tr><td><tt>,x,y,-,+</tt></td><td>skip the first column, x with no errors, y "
            "followed by negative then positive error bars</td></tr></table>"
            "<p><b>Data types</b></p>"
            "<p>A file can contain different types of data. This type is specified immediately "
            "after the dataset name in round brackets, e.g. \"x(float)\", \"labels(text)\" "
            "or \"y(float),+-\".</p>"
            "<p>Only numerical (use float, number or numeric) and text (using text or string) "
            "data are supported. If a text column has spaces it should be surrounded by "
            "quotation marks.</p>"
            "<p><b>Comments</b></p>"
            "<p>If any of the \"<b>#</b>\", \"<b>!</b>\", \"<b>;</b>\" or \"<b>%</b>\" "
            "characters are found without being inside quotation marks, the rest of a line is "
            "ignored. Use these characters to add comments to a file.</p>"
            "<p><b>Further notes</b></p><ol>"
            "<li>Extra tabs or spaces between columns are ignored.</li>"
            "<li>Extra data at the end of a line are ignored.</li>"
            "<li>The text <b>nan</b> or <b>inf</b> translates to the usual numerical values. "
            "These values aren't plotted in a plot, giving a break in the line.</li>"
            "<li>You can encode the descriptor describing the data in the file itself with a "
            "line <b>descriptor XXX</b> before the data. Leave the descriptor blank in the "
            "import dialog if you do this. Multiple descriptors can be placed in the file to "
            "store multiple sets of data.</li></ol>"));
    } else {
        help->setWindowTitle(QObject::tr("CSV import help"));
        text->setHtml(QObject::tr(
            "<p><b>CSV (Comma Separated Value)</b></p>"
            "<p>CSV files are often used to export data from applications such as Excel and "
            "LibreOffice.</p>"
            "<p><b>Headers</b></p>"
            "<p>Place a dataset name at the top of each column. To import error bars, columns "
            "with the names \"+\", \"-\" or \"+-\" should be given in columns immediately to "
            "the right of the dataset, for positive, negative or symmetric errors, "
            "respectively.</p>"
            "<p>In the standard Multiple header mode, multiple datasets can be placed below "
            "each other if new names are given. If your data only consist of a single header, "
            "you can choose the 1st row header mode, which will prevent Feusz from starting new "
            "datasets if it sees text. If your data have no header, choose None and your "
            "columns will be named automatically.</p>"
            "<p>Feusz can also read data organised in rows rather than columns (choose Rows as "
            "the direction). Feusz can also ignore the specified number of lines in columns "
            "which follow header items.</p>"
            "<p><b>Data types</b></p>"
            "<p>Feusz will try to guess the data type (numeric, text or date) depending on what "
            "values it sees. You can override this by putting the datatype name in brackets in "
            "the column header. If you want to read in text use (text) after the name of the "
            "dataset in the top column, e.g. \"name (text)\". Date-times can have \" (date)\" "
            "after the column name. Feusz uses ISO dates by default YYYY-MM-DDThh:mm:ss, but "
            "this can be changed.</p>"
            "<p>Values written None or null are missing values: NaN in numeric and date "
            "columns.</p>"
            "<p><b>Options</b></p>"
            "<p>There are several variants of CSV files used. You may wish to change the "
            "delimiter to be a tab (TSV) or space. Your file may also use European or English "
            "numerical values e.g. (1,23 or 1.23), so you may wish to override your computer's "
            "default format.</p>"
            "<p>There are many different date and time formats. You can enter your own format "
            "in the box given [a combination of YYYY (or YY), MM (or M), DD (or D), hh (or h), "
            "mm (or m) and ss (or s), with parts separated by |].</p>"
            "<p>The \"Treat blanks as data values\" option will insert NaN values or empty "
            "strings into datasets, if blank data values are encountered.</p>"
            "<p>If you are using non-ASCII characters in your text you need to encode the text "
            "in your file with a Unicode encoding (e.g. UTF-8) and choose the correct encoding "
            "in the encoding drop down box.</p>"));
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, help);
    QObject::connect(buttons, &QDialogButtonBox::rejected, help, &QDialog::close);
    auto* layout = new QVBoxLayout(help);
    layout->addWidget(text);
    layout->addWidget(buttons);
    help->resize(560, 520);
    help->show();
}

// Veusz dialog_standard.ImportTabStandard
class StandardTab final : public ImportTab {
    Q_OBJECT

public:
    explicit StandardTab(QWidget* parent) : ImportTab(parent) {
        setObjectName(QStringLiteral("StandardTab"));
        // (Veusz import_standard.ui: the preview, then the options)
        m_descriptor = editableCombo({}, QStringLiteral("Descriptor"), this);
        m_descriptor->setToolTip(
            tr("The import descriptor, consisting of the dataset names used during import, "
               "e.g. \"x y\" or \"a[:]\""));
        m_blocks = new QCheckBox(tr("Read data in bloc&ks"), this);
        m_blocks->setObjectName(QStringLiteral("Blocks"));
        m_blocks->setToolTip(tr("If this is selected, blank lines or the word \"no\" are used to "
                                "separate the file into blocks. An underscore followed by the "
                                "block number is added to the dataset names"));
        // (Feusz, dataset hierarchy H2)
        m_blockFolders = new QCheckBox(tr("Blocks into &subfolders"), this);
        m_blockFolders->setObjectName(QStringLiteral("BlockFolders"));
        m_blockFolders->setToolTip(tr("Each block's datasets go to a folder of its own, "
                                      "\"block1/x\", \"block2/x\"..., not named \"x_1\", "
                                      "\"x_2\"..."));
        connect(m_blocks, &QCheckBox::toggled, m_blockFolders, &QWidget::setEnabled);
        m_ignoreText = new QCheckBox(tr("I&gnore text lines"), this);
        m_ignoreText->setObjectName(QStringLiteral("IgnoreText"));
        m_ignoreText->setToolTip(tr("Ignores lines consisting of text when importing the data. "
                                    "This option only works if a list of datasets is given."));
        m_preview = new QPlainTextEdit(this);
        m_preview->setObjectName(QStringLiteral("Preview"));
        m_preview->setReadOnly(true);
        m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
        auto* help = new QPushButton(tr("Help"), this);
        help->setObjectName(QStringLiteral("HelpButton"));
        connect(help, &QPushButton::clicked, this,
                [this] { showImportHelp(this, ImportHelp::Standard); });

        auto* layout = new QVBoxLayout(this);
        auto* previewLabel = new QLabel(tr("File preview:"), this);
        previewLabel->setBuddy(m_preview);
        layout->addWidget(previewLabel);
        layout->addWidget(m_preview, 1);
        auto* names = new QHBoxLayout;
        auto* namesLabel = new QLabel(tr("Dataset &names"), this);
        namesLabel->setBuddy(m_descriptor);
        names->addWidget(namesLabel);
        names->addWidget(m_descriptor, 1);
        names->addWidget(help);
        layout->addLayout(names);
        auto* checks = new QHBoxLayout;
        checks->addWidget(m_ignoreText);
        checks->addWidget(m_blocks);
        checks->addWidget(m_blockFolders);
        checks->addStretch();
        layout->addLayout(checks);
        reset();
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".dat"), QStringLiteral(".txt")};
    }
    QString fileFilter() const override { return tr("Text data"); }
    void reset() override {
        m_blocks->setChecked(false);
        m_blockFolders->setChecked(true);
        m_blockFolders->setEnabled(false);
        m_ignoreText->setChecked(true);
        m_descriptor->setEditText(QString());
    }
    bool preview(const QString& filename, const QString& encoding) override {
        // Veusz doPreview(): the start of the text
        try {
            QString text = readTextFile(filename, encoding, kPreviewBytes);
            const bool more = QFileInfo(filename).size() > kPreviewBytes || text.size() > 4096;
            text = text.left(4096) + QLatin1Char('\n');
            if (more)
                text += QStringLiteral("…\n");
            m_preview->setPlainText(text);
            return true;
        } catch (const Error&) {
            m_preview->setPlainText(QString());
            return false;
        }
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        const QStringList names =
            ci.ImportFile(a.filename, m_descriptor->currentText(), m_blocks->isChecked(), a.linked,
                          a.prefix, a.suffix, m_ignoreText->isChecked(), a.encoding, {},
                          m_blocks->isChecked() && m_blockFolders->isChecked());
        // failures in conversion
        QStringList lines;
        const QHash<QString, int>& invalid = ci.lastInvalidConversions();
        QStringList vars = invalid.keys();
        vars.sort();
        for (const QString& var : vars)
            if (invalid.value(var) != 0)
                lines << tr("%1 conversions failed for dataset \"%2\"")
                             .arg(invalid.value(var))
                             .arg(var);
        if (!lines.isEmpty())
            lines << QString();
        return lines + datasetInfo(ci.document(), names, a);
    }
    void showResult(const QStringList& lines) override {
        m_preview->setPlainText(lines.join(QLatin1Char('\n')));
    }

private:
    QComboBox* m_descriptor;
    QCheckBox* m_blocks;
    QCheckBox* m_blockFolders;
    QCheckBox* m_ignoreText;
    QPlainTextEdit* m_preview;
};

// Veusz dialog_csv.ImportTabCSV
class CsvTab final : public ImportTab {
    Q_OBJECT

public:
    explicit CsvTab(QWidget* parent) : ImportTab(parent) {
        setObjectName(QStringLiteral("CsvTab"));
        m_delimiter = csvDelimiterCombo(QStringLiteral("Delimiter"), this);
        m_textDelimiter = csvTextDelimiterCombo(QStringLiteral("TextDelimiter"), this);
        m_direction = choiceCombo({tr("Columns"), tr("Rows")}, QStringLiteral("Direction"), this);
        m_headerIgnore = new QSpinBox(this);
        m_headerIgnore->setObjectName(QStringLiteral("HeaderIgnore"));
        m_rowsIgnore = new QSpinBox(this);
        m_rowsIgnore->setObjectName(QStringLiteral("RowsIgnore"));
        for (QSpinBox* s : {m_headerIgnore, m_rowsIgnore})
            s->setRange(0, 1000000);
        m_skipWhitespace = new QCheckBox(tr("&Skip initial white space"), this);
        m_skipWhitespace->setObjectName(QStringLiteral("SkipWhitespace"));
        m_blanks = new QCheckBox(tr("Treat &blanks as data values"), this);
        m_blanks->setObjectName(QStringLiteral("BlanksAreData"));
        m_locale = csvLocaleCombo(QStringLiteral("NumericLocale"), this);
        m_dateFormat = editableCombo({QStringLiteral("YYYY-MM-DD|T|hh:mm:ss"),
                                      QStringLiteral("DD/MM/YY| |hh:mm:ss"),
                                      QStringLiteral("M/D/YY| |hh:mm:ss")},
                                     QStringLiteral("DateFormat"), this);
        m_headerMode = choiceCombo({tr("Multiple"), tr("1st row"), tr("None")},
                                   QStringLiteral("HeaderMode"), this);
        // ((Feusz, dataset hierarchy H5) a folder for each value of a
        // column)
        m_split = new QComboBox(this);
        m_split->setObjectName(QStringLiteral("SplitColumn"));
        m_split->setEditable(true);
        m_split->setInsertPolicy(QComboBox::NoInsert);
        m_split->setToolTip(tr("The rows are split into folders by the values of this "
                               "column: \"x\" read into \"<value>/x\" (empty: not "
                               "split)"));
        m_preview = new QTableWidget(this);
        m_preview->setObjectName(QStringLiteral("CsvPreview"));
        m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);

        // (Veusz import_csv.ui: the preview, then the options in groups)
        m_headerMode->setToolTip(tr("'Multiple': allow multiple headers in file\n"
                                    "'1st row': 1st non-blank row is header\n"
                                    "'None': no headers, guess data types"));
        m_direction->setToolTip(tr("Are the data arranged in columns or rows?"));
        m_rowsIgnore->setToolTip(tr("Ignore N row at the top of the file.\n"
                                    "If data are arranged in rows, ignores columns instead."));
        m_headerIgnore->setToolTip(tr("After reading a header, ignore N rows in that column.\n"
                                      "If Direction is set to Rows, ignore N columns instead."));
        m_blanks->setToolTip(tr("Blank values are read as NaN, or empty text, instead of "
                                "being left out"));
        m_locale->setToolTip(localeTip());
        m_dateFormat->setToolTip(tr("Format for dates and times in file.\n"
                                    "This will be combination of\n"
                                    "YYYY, YY, MM, M, DD, D, hh, h, mm, m, ss and s\n"
                                    "separated by |"));
        m_delimiter->setToolTip(tr("Delimiter between fields. This is usually a comma."));
        m_skipWhitespace->setToolTip(tr("Spaces after a delimiter are not part of a value"));
        m_textDelimiter->setToolTip(tr("Character to delimit text, usually a quote (\")."));
        auto* help = new QPushButton(tr("Help"), this);
        help->setObjectName(QStringLiteral("HelpButton"));
        help->setToolTip(tr("Help on how CSV files should be formatted"));
        connect(help, &QPushButton::clicked, this,
                [this] { showImportHelp(this, ImportHelp::Csv); });

        const auto row = [this](QGridLayout* g, int r, const QString& label, QWidget* w) {
            auto* l = new QLabel(label, this);
            l->setBuddy(w);
            g->addWidget(l, r, 0);
            g->addWidget(w, r, 1);
        };
        auto* behaviour = new QGroupBox(tr("Behaviour"), this);
        auto* bg = new QGridLayout(behaviour);
        row(bg, 0, tr("&Header mode"), m_headerMode);
        row(bg, 1, tr("Di&rection"), m_direction);
        row(bg, 2, tr("Ignore rows at t&op"), m_rowsIgnore);
        row(bg, 3, tr("Ignore rows after h&eaders"), m_headerIgnore);
        bg->addWidget(m_blanks, 4, 0);
        bg->addWidget(help, 4, 1);
        row(bg, 5, tr("S&plit by column"), m_split);
        auto* locale = new QGroupBox(tr("Locale"), this);
        auto* lg = new QGridLayout(locale);
        row(lg, 0, tr("&Numerics"), m_locale);
        row(lg, 1, tr("D&ates"), m_dateFormat);
        auto* delimiters = new QGroupBox(tr("Delimiters"), this);
        auto* dg = new QGridLayout(delimiters);
        row(dg, 0, tr("&Column"), m_delimiter);
        dg->addWidget(m_skipWhitespace, 1, 1);
        row(dg, 2, tr("&Text"), m_textDelimiter);
        auto* groups = new QGridLayout;
        groups->addWidget(behaviour, 0, 0, 2, 1);
        groups->addWidget(locale, 0, 1);
        groups->addWidget(delimiters, 1, 1);
        auto* layout = new QVBoxLayout(this);
        auto* previewLabel = new QLabel(tr("File preview:"), this);
        previewLabel->setBuddy(m_preview);
        layout->addWidget(previewLabel);
        layout->addWidget(m_preview, 1);
        layout->addLayout(groups);

        connect(m_delimiter, &QComboBox::editTextChanged, this, &ImportTab::previewChanged);
        connect(m_textDelimiter, &QComboBox::editTextChanged, this, &ImportTab::previewChanged);
        connect(m_skipWhitespace, &QCheckBox::toggled, this, &ImportTab::previewChanged);
        reset();
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".csv"), QStringLiteral(".tsv")};
    }
    QString fileFilter() const override { return tr("CSV files"); }
    void reset() override {
        m_delimiter->setEditText(QStringLiteral(","));
        m_skipWhitespace->setChecked(false);
        m_textDelimiter->setEditText(QStringLiteral("\""));
        m_direction->setCurrentIndex(0);
        m_headerIgnore->setValue(0);
        m_rowsIgnore->setValue(0);
        m_blanks->setChecked(false);
        m_locale->setCurrentIndex(0);
        m_dateFormat->setEditText(QStringLiteral("YYYY-MM-DD|T|hh:mm:ss"));
        m_headerMode->setCurrentIndex(0);
        m_split->setEditText(QString());
    }
    // Veusz getCSVDelimiter(): with friendly names
    QString delimiter() const { return csvDelimiter(m_delimiter->currentText()); }
    bool preview(const QString& filename, const QString& encoding) override {
        // Veusz doPreview(): the first ten rows, as read
        QTableWidget* t = m_preview;
        t->verticalHeader()->show(); // (after a result)
        t->horizontalHeader()->show();
        t->horizontalHeader()->setStretchLastSection(false);
        t->clear();
        t->setColumnCount(0);
        t->setRowCount(0);
        const QString delim = delimiter(), quote = m_textDelimiter->currentText();
        if (delim.size() != 1 || quote.size() != 1)
            return false;
        std::vector<QStringList> rows;
        try {
            QString text = readTextFile(filename, encoding, kPreviewBytes);
            const bool more = QFileInfo(filename).size() > kPreviewBytes;
            // (whole lines only, if cut)
            if (more)
                text.truncate(text.lastIndexOf(QLatin1Char('\n')) + 1);
            rows = parsePythonCsv(text, delim[0], quote[0], m_skipWhitespace->isChecked());
            if (rows.size() > 10 || more) {
                rows.resize(std::min<size_t>(rows.size(), 10));
                rows.push_back({QStringLiteral("…")});
            }
        } catch (const Error&) {
            return false;
        }
        int columns = 0;
        for (const QStringList& r : rows)
            columns = std::max(columns, int(r.size()));
        t->setColumnCount(columns);
        t->setRowCount(int(rows.size()));
        for (int r = 0; r < int(rows.size()); ++r)
            for (int c = 0; c < int(rows[size_t(r)].size()); ++c)
                t->setItem(r, c, new QTableWidgetItem(rows[size_t(r)][c]));
        // (the columns to split by: the first row's names)
        const QString split = m_split->currentText();
        m_split->clear();
        m_split->addItem(QString());
        if (!rows.empty())
            for (const QString& h : rows.front())
                if (!h.trimmed().isEmpty())
                    m_split->addItem(h.trimmed());
        m_split->setEditText(split);
        return true;
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        CommandInterface::CsvImport args;
        CsvOptions& o = args.csv;
        o.readRows = m_direction->currentIndex() == 1;
        o.delimiter = delimiter();
        o.skipWhitespace = m_skipWhitespace->isChecked();
        o.textDelimiter = m_textDelimiter->currentText();
        o.headerIgnore = m_headerIgnore->value();
        o.rowsIgnore = m_rowsIgnore->value();
        o.blanksAreData = m_blanks->isChecked();
        o.numericLocale = csvLocale(m_locale->currentIndex());
        o.dateFormat = m_dateFormat->currentText();
        const char* modes[3] = {"multi", "1st", "none"};
        o.headerMode = QLatin1String(modes[m_headerMode->currentIndex()]);
        o.prefix = a.prefix;
        o.suffix = a.suffix;
        o.splitColumn = m_split->currentText().trimmed();
        args.encoding = a.encoding;
        args.linked = a.linked;
        return datasetInfo(ci.document(), ci.ImportFileCSV(a.filename, args), a);
    }
    void showResult(const QStringList& lines) override {
        QTableWidget* t = m_preview;
        t->verticalHeader()->hide();
        t->horizontalHeader()->hide();
        t->horizontalHeader()->setStretchLastSection(true);
        t->clear();
        t->setColumnCount(1);
        t->setRowCount(int(lines.size()));
        for (int i = 0; i < int(lines.size()); ++i)
            t->setItem(i, 0, new QTableWidgetItem(lines[i]));
    }

private:
    QComboBox* m_delimiter;
    QComboBox* m_textDelimiter;
    QComboBox* m_direction;
    QSpinBox* m_headerIgnore;
    QSpinBox* m_rowsIgnore;
    QCheckBox* m_skipWhitespace;
    QCheckBox* m_blanks;
    QComboBox* m_locale;
    QComboBox* m_dateFormat;
    QComboBox* m_headerMode;
    QComboBox* m_split;
    QTableWidget* m_preview;
};

// What the 2D and ND tabs share: a text preview, the mode (text or CSV)
// and CSV options (Veusz import_2d.ui and import_nd.ui); results and
// errors are shown in the preview
class MatrixTab : public ImportTab {
    Q_OBJECT

public:
    explicit MatrixTab(QWidget* parent) : ImportTab(parent) {
        m_mode = choiceCombo({tr("Text"), tr("CSV")}, QStringLiteral("Mode"), this);
        m_mode->setToolTip(tr("Use text mode, with space-separated values or CSV mode. When "
                              "using CSV mode, the delimiters and numeric locale are given "
                              "below."));
        m_delimiter = csvDelimiterCombo(QStringLiteral("CsvDelimiter"), this);
        m_textDelimiter = csvTextDelimiterCombo(QStringLiteral("CsvTextDelimiter"), this);
        m_locale = csvLocaleCombo(QStringLiteral("CsvLocale"), this);
        m_locale->setToolTip(localeTip());
        m_transpose = new QCheckBox(tr("Trans&pose"), this);
        m_transpose->setObjectName(QStringLiteral("Transpose"));
        m_preview = new QPlainTextEdit(this);
        m_preview->setObjectName(QStringLiteral("Preview"));
        m_preview->setReadOnly(true);
        m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
        connect(m_mode, &QComboBox::currentIndexChanged, this, &MatrixTab::modeChanged);
    }

    QStringList fileTypes() const override { return {}; }
    bool preview(const QString& filename, const QString& encoding) override {
        // Veusz doPreview(): the start of the text
        try {
            QString text = readTextFile(filename, encoding, kPreviewBytes);
            const bool more = QFileInfo(filename).size() > kPreviewBytes || text.size() > 4096;
            text = text.left(4096) + QLatin1Char('\n');
            if (more)
                text += QStringLiteral("…\n");
            m_preview->setPlainText(text);
            return true;
        } catch (const Error&) {
            m_preview->setPlainText(QString());
            return false;
        }
    }
    void showResult(const QStringList& lines) override {
        m_preview->setPlainText(lines.join(QLatin1Char('\n')));
    }
    void showError(const QString& message) override {
        m_preview->setPlainText(tr("Error importing datasets:\n %1").arg(message));
    }

protected:
    void resetMatrix() {
        m_transpose->setChecked(false);
        m_mode->setCurrentIndex(0);
        m_delimiter->setEditText(QStringLiteral(","));
        m_textDelimiter->setEditText(QStringLiteral("\""));
        m_locale->setCurrentIndex(0);
        modeChanged(0);
    }
    // Veusz slotNewMode(): CSV options only for CSV
    void modeChanged(int index) {
        for (QComboBox* w : {m_delimiter, m_textDelimiter, m_locale})
            w->setEnabled(index == 1);
    }
    // the options for `a`, or an empty string with the problem
    QString matrixOptions(const Args& a, CommandInterface::FileMatrixImport& m) const {
        m.transpose = m_transpose->isChecked();
        m.mode = m_mode->currentIndex() == 1 ? QStringLiteral("csv") : QStringLiteral("text");
        m.csvdelimiter = csvDelimiter(m_delimiter->currentText());
        m.csvtextdelimiter = m_textDelimiter->currentText();
        m.csvlocale = csvLocale(m_locale->currentIndex());
        m.prefix = a.prefix;
        m.suffix = a.suffix;
        m.encoding = a.encoding;
        m.linked = a.linked;
        if (m.csvdelimiter.size() != 1 || m.csvtextdelimiter.size() != 1)
            return tr("Delimiters must be single characters");
        return {};
    }
    // Veusz' Options group: the mode and CSV options in rows 0 to 3 of
    // `grid`, a label and a box to a row
    void addOptions(QGridLayout* grid) {
        const auto add = [&](int r, const QString& label, QWidget* w) {
            auto* l = new QLabel(label, this);
            l->setBuddy(w);
            grid->addWidget(l, r, 0);
            grid->addWidget(w, r, 1);
        };
        add(0, tr("&Mode"), m_mode);
        add(1, tr("CSV &delimiter"), m_delimiter);
        add(2, tr("CSV te&xt delimiter"), m_textDelimiter);
        add(3, tr("CSV &locale"), m_locale);
    }
    // Veusz import_2d.ui and import_nd.ui: the preview beside the
    // options, the name boxes below
    void layOut(QWidget* options, const QString& namesLabel, QWidget* names) {
        auto* layout = new QVBoxLayout(this);
        auto* previewLabel = new QLabel(tr("File preview:"), this);
        previewLabel->setBuddy(m_preview);
        layout->addWidget(previewLabel);
        auto* middle = new QHBoxLayout;
        middle->addWidget(m_preview, 1);
        middle->addWidget(options);
        layout->addLayout(middle, 1);
        auto* bottom = new QHBoxLayout;
        auto* l = new QLabel(namesLabel, this);
        l->setBuddy(names);
        bottom->addWidget(l);
        bottom->addWidget(names, 1);
        layout->addLayout(bottom);
    }

    QComboBox* m_mode;
    QComboBox* m_delimiter;
    QComboBox* m_textDelimiter;
    QComboBox* m_locale;
    QCheckBox* m_transpose;
    QPlainTextEdit* m_preview;
};

// Veusz dialog_twod.ImportTab2D
class TwoDTab final : public MatrixTab {
    Q_OBJECT

public:
    explicit TwoDTab(QWidget* parent) : MatrixTab(parent) {
        setObjectName(QStringLiteral("TwoDTab"));
        m_datasets = editableCombo({}, QStringLiteral("Datasets"), this);
        m_datasets->setToolTip(
            tr("A space separated list of dataset names to import from the file"));
        m_invertRows = new QCheckBox(tr("Invert &rows"), this);
        m_invertRows->setObjectName(QStringLiteral("InvertRows"));
        m_invertCols = new QCheckBox(tr("Invert &columns"), this);
        m_invertCols->setObjectName(QStringLiteral("InvertColumns"));
        m_transpose->setToolTip(tr("Transpose rows and columns"));
        m_gridAtEdge = new QCheckBox(tr("&Grid points at edges"), this);
        m_gridAtEdge->setObjectName(QStringLiteral("GridAtEdge"));
        m_gridAtEdge->setToolTip(
            tr("The centres of the pixels are given in the top row and the left column"));
        const QStringList names = {QStringLiteral("XMin"), QStringLiteral("XMax"),
                                   QStringLiteral("YMin"), QStringLiteral("YMax")};
        const QStringList tips = {
            tr("Enter a number for the minimum coordinate of the X axis (default 0)"),
            tr("Enter a value for a maximum coordinate of the X axis (default is number of "
               "columns in file)"),
            tr("Enter a number for the minimum coordinate of the Y axis (default 0)"),
            tr("Enter a number for the maximum coordinate of the Y axis (default number of rows "
               "in file)")};
        auto* validator = new QDoubleValidator(this);
        for (int i = 0; i < 4; ++i) {
            m_ranges[i] = editableCombo({}, names[i], this);
            m_ranges[i]->setToolTip(tips[i]);
            m_ranges[i]->setValidator(validator);
        }
        connect(m_gridAtEdge, &QCheckBox::toggled, this, [this](bool on) {
            // Veusz slotGridAtEdgeChanged()
            for (QComboBox* e : m_ranges) {
                e->setEnabled(!on);
                if (on)
                    e->setEditText(QString());
            }
        });

        auto* options = new QWidget(this);
        auto* column = new QVBoxLayout(options);
        column->setContentsMargins(0, 0, 0, 0);
        auto* optionsGroup = new QGroupBox(tr("Options"), options);
        auto* og = new QGridLayout(optionsGroup);
        addOptions(og);
        og->addWidget(m_invertRows, 4, 0);
        og->addWidget(m_transpose, 4, 1);
        og->addWidget(m_invertCols, 5, 0);
        auto* rangeGroup = new QGroupBox(tr("X, Y Ranges"), options);
        auto* rg = new QVBoxLayout(rangeGroup);
        rg->addWidget(m_gridAtEdge);
        for (int axis = 0; axis < 2; ++axis) {
            auto* r = new QHBoxLayout;
            r->addWidget(new QLabel(axis == 0 ? tr("Range of X:") : tr("Range of Y:"), this));
            r->addWidget(m_ranges[size_t(axis * 2)], 1);
            r->addWidget(new QLabel(tr("to"), this));
            r->addWidget(m_ranges[size_t(axis * 2 + 1)], 1);
            rg->addLayout(r);
        }
        column->addWidget(optionsGroup);
        column->addWidget(rangeGroup);
        column->addStretch();
        layOut(options, tr("D&atasets:"), m_datasets);
        reset();
    }

    void reset() override {
        for (QComboBox* e : m_ranges)
            e->setEditText(QString());
        m_datasets->setEditText(QString());
        for (QCheckBox* c : {m_invertRows, m_invertCols, m_gridAtEdge})
            c->setChecked(false);
        resetMatrix();
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport()
        const QStringList names = m_datasets->currentText().split(
            QRegularExpression(QStringLiteral("[, ]+")), Qt::SkipEmptyParts);
        if (names.isEmpty())
            return {tr("At least one dataset needs to be given")};
        CommandInterface::File2DImport m;
        if (const QString problem = matrixOptions(a, m); !problem.isEmpty())
            return {problem};
        // (ranges only with both ends, which must be numbers)
        double r[4];
        bool ok[4];
        for (int i = 0; i < 4; ++i)
            r[i] = m_ranges[i]->currentText().toDouble(&ok[i]);
        if (ok[0] && ok[1])
            m.xrange = QVariantList{r[0], r[1]};
        if (ok[2] && ok[3])
            m.yrange = QVariantList{r[2], r[3]};
        m.invertrows = m_invertRows->isChecked();
        m.invertcols = m_invertCols->isChecked();
        m.gridatedge = m_gridAtEdge->isChecked();
        QVariantList nameList;
        for (const QString& n : names)
            nameList << n;
        const QStringList read = ci.ImportFile2D(a.filename, nameList, m);
        return QStringList{tr("Successfully read datasets:")} + descriptions(ci.document(), read);
    }

private:
    QComboBox* m_datasets;
    QCheckBox* m_invertRows;
    QCheckBox* m_invertCols;
    QCheckBox* m_gridAtEdge;
    std::array<QComboBox*, 4> m_ranges{};
};

// Veusz dialog_nd.ImportTabND
class NDTab final : public MatrixTab {
    Q_OBJECT

public:
    explicit NDTab(QWidget* parent) : MatrixTab(parent) {
        setObjectName(QStringLiteral("NDTab"));
        m_dataset = editableCombo({}, QStringLiteral("Dataset"), this);
        m_dataset->setToolTip(tr("Dataset name to import"));
        m_shape = editableCombo({tr("Auto")}, QStringLiteral("Shape"), this);
        m_shape->setToolTip(
            tr("List of numerical entries (separated by space or comma), giving the dimensions "
               "of each axis. Use -1 to automatically detect axis length (only one axis can be "
               "-1). Auto means autodetect shape, based on number of blank lines."));
        m_transpose->setToolTip(
            tr("Transpose dimensions. Normally data are in 'C' order, with last axis changing "
               "fastest. Setting this will change to 'Fortran' order, with 1st axis changing "
               "fastest."));

        auto* options = new QWidget(this);
        auto* column = new QVBoxLayout(options);
        column->setContentsMargins(0, 0, 0, 0);
        auto* optionsGroup = new QGroupBox(tr("Options"), options);
        auto* og = new QGridLayout(optionsGroup);
        addOptions(og);
        auto* shapeLabel = new QLabel(tr("S&hape"), this);
        shapeLabel->setBuddy(m_shape);
        og->addWidget(shapeLabel, 4, 0);
        og->addWidget(m_shape, 4, 1);
        og->addWidget(m_transpose, 5, 1);
        // (Veusz' note on the file's form)
        auto* note = new QTextBrowser(options);
        note->setObjectName(QStringLiteral("FormatNote"));
        note->setHtml(tr(
            "<p>File should consist of either:</p>"
            "<p>1. A set of numbers, in free-form style, and the shape specified above or using "
            "the command \"shape A B C…\" in the file. Shapes should be positive integers, "
            "though one dimension can be -1 to automatically detect the length.</p>"
            "<p>2. A set of numbers arranged in rows and columns. 1D datasets are on a single "
            "row, 2D datasets are a set of 1D rows, 3D as a set of 2D datasets separated by "
            "blank rows, 4D as a set of 3D datasets separated by two blank rows, etc.</p>"
            "<p>Data are ordered in C format, with the rightmost index increasing most "
            "rapidly. The transpose option can be used to change the option. This can also be "
            "included in the file with a single row containing \"transpose\".</p>"));
        column->addWidget(optionsGroup);
        column->addWidget(note, 1);
        layOut(options, tr("D&ataset:"), m_dataset);
        reset();
    }

    void reset() override {
        m_dataset->setEditText(QString());
        m_shape->setEditText(tr("Auto"));
        resetMatrix();
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport(): problems with the options are shown as they are
        const QString dataset = m_dataset->currentText().trimmed();
        if (dataset.isEmpty())
            return {tr("A dataset name should be given")};
        CommandInterface::FileNDImport m;
        if (const QString problem = matrixOptions(a, m); !problem.isEmpty())
            return {problem};
        m.useShape = true;
        const QString shape = m_shape->currentText().trimmed();
        if (shape != tr("Auto")) {
            const QStringList parts =
                shape.split(QRegularExpression(QStringLiteral("[,;x* ]+")), Qt::SkipEmptyParts);
            if (parts.isEmpty())
                return {tr("No shape entries given")};
            QVariantList sizes;
            for (const QString& p : parts) {
                bool ok = false;
                const int n = p.toInt(&ok);
                if (!ok)
                    return {tr("Shape entries should be integers")};
                sizes << n;
            }
            m.shape = QVariant::fromValue(PyTuple{sizes});
        }
        const QStringList read = ci.ImportFileND(a.filename, dataset, m);
        return QStringList{tr("Successfully read:")} + descriptions(ci.document(), read);
    }

private:
    QComboBox* m_dataset;
    QComboBox* m_shape;
};

// Veusz dialog_plugin.ImportTabPlugins: a plugin chosen, with controls
// for its fields (Veusz Field.makeControl()); results and problems are
// shown in the preview
class PluginTab final : public ImportTab {
    Q_OBJECT

public:
    explicit PluginTab(QWidget* parent) : ImportTab(parent) {
        setObjectName(QStringLiteral("PluginTab"));
        m_plugin = new QComboBox(this);
        m_plugin->setObjectName(QStringLiteral("Plugin"));
        QStringList names;
        for (const ImportPluginInfo& p : importPlugins())
            names << p.name;
        names.sort();
        m_plugin->addItems(names);
        m_description = new QLabel(this);
        m_description->setObjectName(QStringLiteral("PluginDescription"));
        m_description->setWordWrap(true);
        m_fields = new QWidget(this);
        m_fieldsLayout = new QGridLayout(m_fields);
        m_fieldsLayout->setContentsMargins(0, 0, 0, 0);
        m_preview = new QPlainTextEdit(this);
        m_preview->setObjectName(QStringLiteral("Preview"));
        m_preview->setReadOnly(true);
        m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);

        // (Veusz import_plugins.ui)
        auto* top = new QHBoxLayout;
        auto* label = new QLabel(tr("&Plugin:"), this);
        label->setBuddy(m_plugin);
        top->addWidget(label);
        top->addWidget(m_plugin, 1);
        auto* previewGroup = new QGroupBox(tr("Preview"), this);
        auto* pl = new QVBoxLayout(previewGroup);
        pl->addWidget(m_preview);
        auto* params = new QGroupBox(tr("Parameters"), this);
        params->setObjectName(QStringLiteral("PluginParameters"));
        auto* fl = new QVBoxLayout(params);
        fl->addWidget(m_fields);
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(top);
        layout->addWidget(m_description);
        layout->addWidget(previewGroup, 1);
        layout->addWidget(params);
        // Veusz import_plugin: the plugin chosen last
        if (const int last = m_plugin->findText(
                Preferences::instance().value(QStringLiteral("import_plugin")).toString());
            last >= 0)
            m_plugin->setCurrentIndex(last);
        connect(m_plugin, &QComboBox::currentIndexChanged, this, [this] {
            Preferences::instance().setValue(QStringLiteral("import_plugin"),
                                             m_plugin->currentText());
            pluginChanged();
        });
        pluginChanged();
    }

    QStringList fileTypes() const override {
        QStringList types;
        for (const ImportPluginInfo& p : importPlugins())
            types << p.extensions;
        return types;
    }
    // (Feusz: Veusz does not list them)
    QString fileFilter() const override { return tr("Files read by plugins"); }
    void useFileType(const QString& ext) override {
        // (the last plugin reading it)
        for (const ImportPluginInfo& p : importPlugins())
            if (p.extensions.contains(ext))
                m_plugin->setCurrentText(p.name);
    }
    void reset() override {
        // (Veusz keeps the plugin and its fields)
    }
    bool preview(const QString& filename, const QString& encoding) override {
        // Veusz doPreview()
        const QFileInfo info(filename);
        const ImportPluginInfo* p = plugin();
        if (!info.isFile() || !info.isReadable() || !p) {
            m_preview->setPlainText(QString());
            return false;
        }
        const ImportPluginPreview r = importPluginPreview(p->name, filename, encoding, values());
        m_preview->setPlainText(r.text);
        return r.ok;
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport()
        CommandInterface::FilePluginImport args;
        args.prefix = a.prefix;
        args.suffix = a.suffix;
        args.encoding = a.encoding;
        args.linked = a.linked;
        args.fields = values();
        const QStringList names = ci.ImportFilePlugin(m_plugin->currentText(), a.filename, args);
        return QStringList{tr("Imported data for datasets:")} + descriptions(ci.document(), names);
    }
    void showResult(const QStringList& lines) override {
        m_preview->setPlainText(lines.join(QLatin1Char('\n')));
    }
    void showError(const QString& message) override { m_preview->setPlainText(message); }

    // the fields' values, as passed to the plugin
    QVariantMap values() const {
        QVariantMap v;
        const ImportPluginInfo* p = plugin();
        if (!p)
            return v;
        for (size_t i = 0; i < p->fields.size() && i < m_controls.size(); ++i) {
            const ImportPluginField& f = p->fields[i];
            QWidget* c = m_controls[i];
            QVariant value;
            switch (f.kind) {
            case ImportPluginField::Kind::Text:
                value = static_cast<QLineEdit*>(c)->text();
                break;
            case ImportPluginField::Kind::TextMulti: {
                // (one a line)
                QVariantList items;
                for (const QString& line :
                     static_cast<QPlainTextEdit*>(c)->toPlainText().split(QLatin1Char('\n')))
                    items << line;
                value = QVariant::fromValue(PyTuple{items});
                break;
            }
            case ImportPluginField::Kind::Bool:
                value = static_cast<QCheckBox*>(c)->isChecked();
                break;
            case ImportPluginField::Kind::Int:
                value = static_cast<QSpinBox*>(c)->value();
                break;
            case ImportPluginField::Kind::Float: {
                bool ok = false;
                const double d = QLocale::c().toDouble(static_cast<QLineEdit*>(c)->text(), &ok);
                value = ok ? d : f.defaultValue.toDouble();
                break;
            }
            case ImportPluginField::Kind::Combo:
                value = static_cast<QComboBox*>(c)->currentText();
                break;
            }
            v.insert(f.name, value);
        }
        return v;
    }

private:
    const ImportPluginInfo* plugin() const {
        for (const ImportPluginInfo& p : importPlugins())
            if (p.name == m_plugin->currentText())
                return &p;
        return nullptr;
    }

    // Veusz pluginChanged(): controls for the plugin's fields
    void pluginChanged() {
        for (QWidget* w : m_fields->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            delete w;
        m_controls.clear();
        const ImportPluginInfo* p = plugin();
        if (!p)
            return;
        int row = 0;
        for (const ImportPluginField& f : p->fields) {
            QWidget* c = nullptr;
            switch (f.kind) {
            case ImportPluginField::Kind::Text:
                c = new QLineEdit(f.defaultValue.toString(), m_fields);
                break;
            case ImportPluginField::Kind::TextMulti: {
                auto* e = new QPlainTextEdit(m_fields);
                QStringList lines;
                for (const QVariant& item : f.defaultValue.value<PyTuple>().items)
                    lines << item.toString();
                e->setPlainText(lines.join(QLatin1Char('\n')));
                e->setToolTip(tr("One item a line"));
                e->setMaximumHeight(e->fontMetrics().lineSpacing() * 4 + 12);
                c = e;
                break;
            }
            case ImportPluginField::Kind::Bool: {
                auto* b = new QCheckBox(m_fields);
                b->setChecked(f.defaultValue.toBool());
                c = b;
                break;
            }
            case ImportPluginField::Kind::Int: {
                auto* s = new QSpinBox(m_fields);
                s->setRange(f.minimum, f.maximum);
                s->setValue(f.defaultValue.toInt());
                c = s;
                break;
            }
            case ImportPluginField::Kind::Float: {
                auto* e = new QLineEdit(QString::number(f.defaultValue.toDouble()), m_fields);
                auto* v = new QDoubleValidator(e);
                v->setLocale(QLocale::c());
                e->setValidator(v);
                c = e;
                break;
            }
            case ImportPluginField::Kind::Combo: {
                auto* b = new QComboBox(m_fields);
                b->addItems(f.items);
                b->setCurrentText(f.defaultValue.toString());
                c = b;
                break;
            }
            }
            c->setObjectName(f.name);
            auto* label = new QLabel(f.descr, m_fields);
            label->setBuddy(c);
            m_fieldsLayout->addWidget(label, row, 0);
            m_fieldsLayout->addWidget(c, row, 1);
            m_controls.push_back(c);
            ++row;
        }
        m_description->setText(
            QStringLiteral("%1 (%2)\n%3").arg(p->name, p->author, p->description));
        Q_EMIT previewChanged();
    }

    QComboBox* m_plugin;
    QLabel* m_description;
    QWidget* m_fields;
    QGridLayout* m_fieldsLayout;
    std::vector<QWidget*> m_controls;
    QPlainTextEdit* m_preview;
};

// What the HDF5 and FITS tabs share: the file's contents as a tree
// (Veusz fits_hdf5_tree.setupTreeView()), options for the dataset
// selected, and a status line for results and problems
class TreeTab : public ImportTab {
    Q_OBJECT

public:
    explicit TreeTab(QWidget* parent) : ImportTab(parent) {
        m_status = new QLabel(this);
        m_status->setObjectName(QStringLiteral("ImportStatus"));
        m_tree = new QTreeView(this);
        m_tree->setObjectName(QStringLiteral("ImportTree"));
        m_tree->setItemDelegateForColumn(ImportTreeModel::ImportName,
                                         new ImportNameDelegate(m_tree));
        m_tree->setEditTriggers(QAbstractItemView::AllEditTriggers);
        m_statusTimer = new QTimer(this);
        m_statusTimer->setSingleShot(true);
        m_statusTimer->setInterval(4000);
        connect(m_statusTimer, &QTimer::timeout, m_status, &QLabel::clear);
    }

    ImportTreeModel* model() const { return m_model; }
    QTreeView* tree() const { return m_tree; }

    void reset() override {}
    void showResult(const QStringList& lines) override { showStatus(lines.join(QLatin1Char(' '))); }
    void showError(const QString& message) override { showStatus(tr("Error: %1").arg(message)); }

protected:
    void showStatus(const QString& text) {
        // (cleared after a while, as by Veusz)
        m_status->setText(text);
        m_statusTimer->start();
    }
    // the tree of `root`, or of a message (Veusz showError())
    void setTree(std::unique_ptr<ImportTreeModel> model) {
        saveOptions();
        m_selected = nullptr;
        m_tree->setModel(model.get());
        delete m_model;
        m_model = model.release();
        m_model->setParent(this);
        m_tree->expandAll();
        for (int c : {ImportTreeModel::Name, ImportTreeModel::DataType, ImportTreeModel::Shape})
            m_tree->resizeColumnToContents(c);
        connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
                [this](const QModelIndex& current) { selected(m_model->node(current)); });
        selected(nullptr);
    }
    // Veusz newCurrentSel(): the options of the node selected are shown
    void selected(ImportTreeModel::Node* node) {
        saveOptions();
        m_selected = node && node->isData() ? node : nullptr;
        showOptions(m_selected);
    }
    // Veusz updateOptions(): the options shown are kept with their node
    void saveOptions() {
        if (m_selected)
            readOptions(*m_selected);
    }
    // (for the tab's option widgets: those for `node`, if any, shown)
    virtual void showOptions(const ImportTreeModel::Node* node) = 0;
    virtual void readOptions(ImportTreeModel::Node& node) = 0;

    // the options' maps, as the imports take them (None if empty)
    struct Maps {
        QVariantList items;
        QVariantMap namemap, slices, twodranges;
        QVariant twodAsOned; // (a set, or None)
    };
    Maps maps() const {
        Maps m;
        for (const QString& i : m_model->items())
            m.items << i;
        QVariantList asOned;
        for (const ImportTreeModel::Node* n : m_model->dataNodes()) {
            const QString name = n->info.fullName;
            if (const QString as = n->importName.trimmed(); !as.isEmpty())
                m.namemap.insert(name, as);
            if (n->slice.isValid())
                m.slices.insert(name, n->slice);
            if (n->options.contains(QStringLiteral("twodranges")))
                m.twodranges.insert(name, n->options.value(QStringLiteral("twodranges")));
            if (n->options.contains(QStringLiteral("twod_as_oned")))
                asOned << name;
        }
        if (!asOned.isEmpty())
            m.twodAsOned = QVariant::fromValue(PySet{asOned});
        return m;
    }
    static QVariant noneIfEmpty(const QVariantMap& m) { return m.isEmpty() ? QVariant() : m; }

    QLabel* m_status;
    QTreeView* m_tree;
    QTimer* m_statusTimer;
    ImportTreeModel* m_model = nullptr;
    ImportTreeModel::Node* m_selected = nullptr;
};

// The 2D options of the HDF5 and FITS tabs (Veusz import_hdf5.ui and
// import_fits.ui hdftwodgrp, fitstwodgrp): reading as 1D, ranges and,
// for FITS images, the WCS mode
class TwoDOptions final : public QGroupBox {
    Q_OBJECT

public:
    TwoDOptions(bool wcs, QWidget* parent) : QGroupBox(tr("2D options"), parent) {
        m_asOned = new QCheckBox(tr("Import as 1D dataset with error bars"), this);
        m_asOned->setObjectName(QStringLiteral("TwoDAsOneD"));
        auto* validator = new QDoubleValidator(this);
        validator->setNotation(QDoubleValidator::ScientificNotation);
        const QStringList names = {QStringLiteral("MinX"), QStringLiteral("MinY"),
                                   QStringLiteral("MaxX"), QStringLiteral("MaxY")};
        for (int i = 0; i < 4; ++i) {
            m_ranges[i] = new QLineEdit(this);
            m_ranges[i]->setObjectName(names[i]);
            m_ranges[i]->setValidator(validator);
        }
        auto* grid = new QGridLayout(this);
        grid->addWidget(m_asOned, 0, 0, 1, 5);
        int row = 1;
        if (wcs) {
            m_wcs = new QComboBox(this);
            m_wcs->setObjectName(QStringLiteral("WcsMode"));
            m_wcs->addItems(
                {tr("Linear (WCS)"), tr("Pixel (simple)"), tr("Pixel (WCS)"), tr("Fractional")});
            m_wcs->setItemData(0, tr("Use WCS keywords assuming linear coordinates"),
                               Qt::ToolTipRole);
            m_wcs->setItemData(1, tr("Pixels numbered from 0"), Qt::ToolTipRole);
            m_wcs->setItemData(2, tr("Pixels numbered from reference pixel"), Qt::ToolTipRole);
            m_wcs->setItemData(3, tr("Fraction from 0 to 1"), Qt::ToolTipRole);
            auto* label = new QLabel(tr("Image WCS mode"), this);
            label->setBuddy(m_wcs);
            grid->addWidget(label, row, 0);
            grid->addWidget(m_wcs, row, 1, 1, 4);
            ++row;
        }
        const QString arrow(QChar(0x2192));
        grid->addWidget(new QLabel(tr("Range:"), this), row, 0);
        grid->addWidget(new QLabel(tr("x ="), this), row, 1);
        grid->addWidget(m_ranges[0], row, 2);
        grid->addWidget(new QLabel(arrow, this), row, 3);
        grid->addWidget(m_ranges[2], row, 4);
        grid->addWidget(new QLabel(tr("y ="), this), row + 1, 1);
        grid->addWidget(m_ranges[1], row + 1, 2);
        grid->addWidget(new QLabel(arrow, this), row + 1, 3);
        grid->addWidget(m_ranges[3], row + 1, 4);
    }

    // Veusz showOptionsTwoD()
    void show(const ImportTreeModel::Node& n) {
        const QVariantList ranges =
            n.options.value(QStringLiteral("twodranges")).value<PyTuple>().items;
        for (int i = 0; i < 4; ++i)
            m_ranges[i]->setText(i < ranges.size() && ranges[i].isValid()
                                     ? QLocale().toString(ranges[i].toDouble())
                                     : QString());
        m_asOned->setChecked(n.options.value(QStringLiteral("twod_as_oned")).toBool());
        if (m_wcs)
            m_wcs->setCurrentIndex(std::max<int>(
                0, int(wcsModes().indexOf(
                       n.options.value(QStringLiteral("wcsmode"), QStringLiteral("linear_wcs"))
                           .toString()))));
    }
    // Veusz updateOptionsTwoD(): all four ends of the range, or none
    void read(ImportTreeModel::Node& n) const {
        QVariantList ranges;
        int given = 0;
        for (QLineEdit* e : m_ranges) {
            bool ok = false;
            const double v = QLocale().toDouble(e->text(), &ok);
            ranges << (ok ? QVariant(v) : QVariant());
            given += ok ? 1 : 0;
        }
        if (given == 0)
            n.options.remove(QStringLiteral("twodranges"));
        else if (given == 4)
            n.options.insert(QStringLiteral("twodranges"), QVariant::fromValue(PyTuple{ranges}));
        if (m_asOned->isChecked())
            n.options.insert(QStringLiteral("twod_as_oned"), true);
        else
            n.options.remove(QStringLiteral("twod_as_oned"));
        if (m_wcs)
            n.options.insert(QStringLiteral("wcsmode"), wcsModes()[m_wcs->currentIndex()]);
    }
    static const QStringList& wcsModes() {
        static const QStringList modes = {QStringLiteral("linear_wcs"), QStringLiteral("pixel"),
                                          QStringLiteral("pixel_wcs"), QStringLiteral("fraction")};
        return modes;
    }

private:
    QCheckBox* m_asOned;
    QComboBox* m_wcs = nullptr;
    std::array<QLineEdit*, 4> m_ranges{}; // min x, min y, max x, max y
};

// Veusz dialog_hdf5.ImportTabHDF5
class Hdf5Tab final : public TreeTab {
    Q_OBJECT

public:
    explicit Hdf5Tab(QWidget* parent) : TreeTab(parent) {
        setObjectName(QStringLiteral("Hdf5Tab"));
        // options for text datasets
        m_textGroup = new QGroupBox(tr("Text options"), this);
        m_textDate = new QComboBox(m_textGroup);
        m_textDate->setObjectName(QStringLiteral("TextDate"));
        m_textDate->setEditable(true);
        m_textDate->addItems({tr("No"), QStringLiteral("YYYY-MM-DD|T|hh:mm:ss"),
                              QStringLiteral("DD/MM/YY| |hh:mm:ss"),
                              QStringLiteral("M/D/YY| |hh:mm:ss")});
        m_textDate->setToolTip(tr("If you want to treat this dataset as date/times, choose a "
                                  "text format for this."));
        auto* tl = new QFormLayout(m_textGroup);
        tl->addRow(tr("Import as date/time"), m_textDate);
        // ... 1D numbers
        m_onedGroup = new QGroupBox(tr("1D options"), this);
        m_onedDate = new QComboBox(m_onedGroup);
        m_onedDate->setObjectName(QStringLiteral("OneDDate"));
        m_onedDate->addItems({tr("No"), tr("Veusz format (seconds since start of 2009)"),
                              tr("Unix format (seconds since start of 1970)")});
        auto* ol = new QFormLayout(m_onedGroup);
        ol->addRow(tr("Import as date/time"), m_onedDate);
        // ... 2D numbers
        m_twod = new TwoDOptions(false, this);
        // (Feusz, dataset hierarchy H2)
        m_groupFolders = new QCheckBox(tr("Keep &groups as folders"), this);
        m_groupFolders->setObjectName(QStringLiteral("GroupFolders"));
        m_groupFolders->setToolTip(tr("Datasets in groups go to folders of the groups' names, "
                                      "\"grp/x\", not named \"x\""));
        m_groupFolders->setChecked(true);

        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_status);
        layout->addWidget(m_tree, 1);
        layout->addWidget(m_groupFolders);
        layout->addWidget(m_textGroup);
        layout->addWidget(m_onedGroup);
        layout->addWidget(m_twod);
        setTree(std::make_unique<ImportTreeModel>(QString()));
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".hdf"), QStringLiteral(".hdf5"), QStringLiteral(".h5"),
                QStringLiteral(".he5")};
    }
    QString fileFilter() const override { return tr("HDF5 files"); }
    bool preview(const QString& filename, const QString&) override {
        // Veusz doPreview(): the file as a tree
        if (!hdf5Supported()) {
            setTree(std::make_unique<ImportTreeModel>(tr("Feusz was built without HDF5")));
            return false;
        }
        try {
            if (filename.isEmpty() || !QFileInfo(filename).isReadable())
                throw Error(QString());
            setTree(std::make_unique<ImportTreeModel>(hdf5Tree(filename)));
            return true;
        } catch (const Error&) {
            setTree(std::make_unique<ImportTreeModel>(tr("Cannot open file")));
            return false;
        }
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport()
        saveOptions();
        const Maps m = maps();
        QVariantMap dates;
        for (const ImportTreeModel::Node* n : m_model->dataNodes())
            if (n->options.contains(QStringLiteral("convert_datetime")))
                dates.insert(n->info.fullName,
                             n->options.value(QStringLiteral("convert_datetime")));
        CommandInterface::Hdf5Import args;
        args.items = m.items;
        args.namemap = noneIfEmpty(m.namemap);
        args.slices = noneIfEmpty(m.slices);
        args.twodranges = noneIfEmpty(m.twodranges);
        args.twodAsOned = m.twodAsOned;
        args.convertDatetime = noneIfEmpty(dates);
        args.prefix = a.prefix;
        args.suffix = a.suffix;
        args.linked = a.linked;
        args.groupFolders = m_groupFolders->isChecked();
        const QStringList names = ci.ImportFileHDF5(a.filename, args);
        return {tr("Import complete (%1 datasets)").arg(names.size())};
    }

private:
    void showOptions(const ImportTreeModel::Node* n) override {
        const QString which = !n                               ? QString()
                              : n->dims() == 2 && n->numeric() ? QStringLiteral("twod")
                              : n->dims() == 1 && n->numeric() ? QStringLiteral("oned")
                              : n->text()                      ? QStringLiteral("text")
                                                               : QString();
        m_which = which;
        m_textGroup->setVisible(which == QLatin1String("text"));
        m_onedGroup->setVisible(which == QLatin1String("oned"));
        m_twod->setVisible(which == QLatin1String("twod"));
        if (!n)
            return;
        const QVariant date = n->options.value(QStringLiteral("convert_datetime"));
        if (which == QLatin1String("oned")) {
            // Veusz showOptionsOneD()
            m_onedDate->setCurrentIndex(date == QStringLiteral("veusz")  ? 1
                                        : date == QStringLiteral("unix") ? 2
                                                                         : 0);
        } else if (which == QLatin1String("twod")) {
            m_twod->show(*n);
        } else if (which == QLatin1String("text")) {
            // Veusz showOptionsText()
            if (!date.isValid()) {
                m_textDate->setCurrentIndex(0);
            } else {
                if (m_textDate->findText(date.toString()) == -1)
                    m_textDate->addItem(date.toString());
                m_textDate->setEditText(date.toString());
            }
        }
    }
    void readOptions(ImportTreeModel::Node& n) override {
        const QString dateKey = QStringLiteral("convert_datetime");
        if (m_which == QLatin1String("oned")) {
            // Veusz updateOptionsOneD()
            const int i = m_onedDate->currentIndex();
            if (i == 0)
                n.options.remove(dateKey);
            else
                n.options.insert(dateKey,
                                 i == 1 ? QStringLiteral("veusz") : QStringLiteral("unix"));
        } else if (m_which == QLatin1String("twod")) {
            m_twod->read(n);
        } else if (m_which == QLatin1String("text")) {
            // Veusz updateOptionsText() (by the text: typing into the box
            // leaves its index as it was)
            const QString text = m_textDate->currentText().trimmed();
            if (text.isEmpty() || text == m_textDate->itemText(0))
                n.options.remove(dateKey);
            else
                n.options.insert(dateKey, text);
        }
    }

    QString m_which; // the options shown: "oned", "twod", "text" or none
    QGroupBox* m_textGroup;
    QComboBox* m_textDate;
    QGroupBox* m_onedGroup;
    QComboBox* m_onedDate;
    TwoDOptions* m_twod;
    QCheckBox* m_groupFolders;
};

// Veusz dialog_fits.ImportTabFITS
class FitsTab final : public TreeTab {
    Q_OBJECT

public:
    explicit FitsTab(QWidget* parent) : TreeTab(parent) {
        setObjectName(QStringLiteral("FitsTab"));
        m_twod = new TwoDOptions(true, this);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_status);
        layout->addWidget(m_tree, 1);
        layout->addWidget(m_twod);
        setTree(std::make_unique<ImportTreeModel>(QString()));
    }

    QStringList fileTypes() const override {
        // (Veusz also lists .FITS and .FIT; extensions are compared in
        // lower case)
        return {QStringLiteral(".fits"), QStringLiteral(".fit")};
    }
    QString fileFilter() const override { return tr("FITS files"); }
    bool preview(const QString& filename, const QString&) override {
        // Veusz doPreview(): the file as a tree
        try {
            if (filename.isEmpty() || !QFileInfo(filename).isReadable())
                throw Error(QString());
            setTree(std::make_unique<ImportTreeModel>(fitsTree(filename)));
            return true;
        } catch (const Error&) {
            setTree(std::make_unique<ImportTreeModel>(tr("Cannot open file")));
            return false;
        }
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport(): WCS modes other than the default
        saveOptions();
        const Maps m = maps();
        QVariantMap wcsmodes;
        for (const ImportTreeModel::Node* n : m_model->dataNodes()) {
            const QString mode = n->options.value(QStringLiteral("wcsmode")).toString();
            if (!mode.isEmpty() && mode != QLatin1String("linear_wcs"))
                wcsmodes.insert(n->info.fullName, mode);
        }
        CommandInterface::FitsImport args;
        args.items = m.items;
        args.namemap = noneIfEmpty(m.namemap);
        args.slices = noneIfEmpty(m.slices);
        args.twodranges = noneIfEmpty(m.twodranges);
        args.twodAsOned = m.twodAsOned;
        args.wcsmodes = noneIfEmpty(wcsmodes);
        args.prefix = a.prefix;
        args.suffix = a.suffix;
        args.linked = a.linked;
        const QStringList names = ci.ImportFileFITS(a.filename, args);
        return {tr("Import complete (%1 datasets)").arg(names.size())};
    }

private:
    void showOptions(const ImportTreeModel::Node* n) override {
        // Veusz newCurrentSel(): only 2D numbers have options
        m_shown = n && n->dims() == 2 && n->numeric();
        m_twod->setVisible(m_shown);
        if (m_shown)
            m_twod->show(*n);
    }
    void readOptions(ImportTreeModel::Node& n) override {
        if (m_shown)
            m_twod->read(n);
    }

    bool m_shown = false;
    TwoDOptions* m_twod;
};

} // namespace

void ImportTab::showError(const QString& message) {
    QMessageBox::warning(this, tr("Feusz"), message);
}

QStringList ImportTab::descriptions(const Document& doc, const QStringList& names) {
    QStringList lines;
    for (const QString& n : names)
        if (const auto ds = doc.evaluated(n))
            lines << tr("%1: %2").arg(n, datasetDescription(*ds));
    return lines;
}

QStringList ImportTab::datasetInfo(const Document& doc, QStringList names, const Args& args) {
    names.sort();
    QStringList lines = QStringList{tr("Imported data for datasets:")} + descriptions(doc, names);
    if (args.linked) {
        lines << QString();
        lines << tr("Datasets were linked to file \"%1\"").arg(args.filename);
    }
    return lines;
}

QString datasetDescription(const Dataset& ds) {
    if (const auto* d = dynamic_cast<const Dataset1D*>(&ds)) {
        if (d->serr())
            return QObject::tr("1D (length %1, symmetric errors)").arg(ds.size());
        if (d->perr() || d->nerr())
            return QObject::tr("1D (length %1, asymmetric errors)").arg(ds.size());
        return QObject::tr("1D (length %1)").arg(ds.size());
    }
    if (dynamic_cast<const DatasetText*>(&ds))
        return QObject::tr("Text (length %1)").arg(ds.size());
    if (dynamic_cast<const DatasetDateTime*>(&ds))
        return QObject::tr("Date/time (length %1)").arg(ds.size());
    if (const auto* d = dynamic_cast<const Dataset2D*>(&ds)) {
        // (Python "%.4g")
        const auto [x0, x1] = render::edgeRange(d->xAxis(), d->columnCount());
        const auto [y0, y1] = render::edgeRange(d->yAxis(), d->rowCount());
        const auto g = [](double v) { return QString::number(v, 'g', 4); };
        return QObject::tr("2D (%1×%2), numeric, x=%3->%4, y=%5->%6")
            .arg(d->rowCount())
            .arg(d->columnCount())
            .arg(g(x0), g(x1), g(y0), g(y1));
    }
    if (const auto* d = dynamic_cast<const DatasetND*>(&ds)) {
        QStringList dims;
        for (qsizetype n : d->shape())
            dims << QString::number(n);
        return QObject::tr("ND (%1), numeric").arg(dims.join(QChar(0x00d7)));
    }
    return {};
}

ImportDialog::ImportDialog(Document* doc, QWidget* parent)
    : QDialog(parent), m_ci(std::make_unique<CommandInterface>(*doc)) {
    setWindowTitle(tr("Import data"));
    setObjectName(QStringLiteral("ImportDialog"));

    // (Veusz import.ui)
    m_file = editableCombo({}, QStringLiteral("FileName"), this);
    m_file->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_file->setMaxCount(50);
    m_file->setInsertPolicy(QComboBox::NoInsert);
    m_file->setToolTip(tr("Enter the filename to be imported here"));
    // (completed with files of the tab's kinds: updateCompleter())
    m_file->setCompleter(new QCompleter(m_file));
    auto* browse = new QPushButton(tr("&Browse…"), this);
    // Veusz clipbutton: the clipboard's text read as the file
    auto* clip = new QToolButton(this);
    clip->setObjectName(QStringLiteral("ClipboardButton"));
    clip->setIcon(icon(QStringLiteral("kde-clipboard")));
    clip->setToolTip(tr("Read in data from clipboard rather than file"));
    m_encoding = choiceCombo(encodings(), QStringLiteral("Encoding"), this);
    m_encoding->setToolTip(tr("Character encoding of input file"));

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(new StandardTab(m_tabs), tr("&Standard"));
    m_tabs->addTab(new CsvTab(m_tabs), tr("CS&V"));
    m_tabs->addTab(new TwoDTab(m_tabs), tr("&2D"));
    m_tabs->addTab(new NDTab(m_tabs), tr("&ND"));
    m_tabs->addTab(new Hdf5Tab(m_tabs), tr("HDF&5"));
    m_tabs->addTab(new FitsTab(m_tabs), tr("FI&TS"));
    m_tabs->addTab(new PluginTab(m_tabs), tr("Plugins"));

    m_linked = new QCheckBox(tr("&Link datasets to file"), this);
    m_linked->setObjectName(QStringLiteral("Linked"));
    m_linked->setToolTip(tr("Data imported are not stored in the saved document, but are "
                            "reloaded each time it is opened, or Data → Reload is selected on "
                            "the menu"));
    m_prefix = editableCombo({QString(), QStringLiteral("$FILENAME")}, QStringLiteral("Prefix"),
                             this);
    m_suffix = editableCombo({QString(), QStringLiteral("$FILENAME")}, QStringLiteral("Suffix"),
                             this);
    m_tags = editableCombo({}, QStringLiteral("Tags"), this);
    m_prefix->setToolTip(tr("Prefix to prepend to each dataset name imported,\n"
                            "or enter $FILENAME to have filename prepended"));
    m_suffix->setToolTip(tr("Suffix to append to each dataset name imported,\n"
                            "or enter $FILENAME to have filename appended"));
    m_tags->setToolTip(tr("Enter a list of tags to apply to the imported datasets"));
    // (Feusz, dataset hierarchy H2) the folder the datasets go to
    m_folder = editableCombo({QStringLiteral("$BASENAME"), QString(), QStringLiteral("$FILENAME"),
                              QStringLiteral("$DIRNAME"), QStringLiteral("$DIRNAME/$BASENAME")},
                             QStringLiteral("Folder"), this);
    m_folder->setToolTip(tr("The folder the datasets go to (empty for the top level, \"/\" "
                            "between folders in folders):\n$BASENAME is the file's name without "
                            "its extension, $FILENAME with it,\n$DIRNAME the name of the folder "
                            "the file is in"));
    m_fileCount = new QLabel(this);
    m_fileCount->setObjectName(QStringLiteral("FileCount"));
    m_fileCount->hide();
    m_target = new QLabel(this);
    m_target->setObjectName(QStringLiteral("ImportTarget"));
    m_target->setWordWrap(true);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    m_import = buttons->addButton(tr("&Import"), QDialogButtonBox::ApplyRole);
    m_import->setObjectName(QStringLiteral("ImportButton"));

    auto* top = new QHBoxLayout;
    auto* fileLabel = new QLabel(tr("&Filename"), this);
    fileLabel->setBuddy(m_file);
    top->addWidget(fileLabel);
    top->addWidget(m_file, 1);
    top->addWidget(m_fileCount);
    top->addWidget(browse);
    top->addWidget(clip);

    auto* general = new QGroupBox(tr("General options"), this);
    auto* shared = new QGridLayout(general);
    const auto add = [&](int r, int c, const QString& text, QWidget* w) {
        auto* l = new QLabel(text, this);
        l->setBuddy(w);
        shared->addWidget(l, r, c);
        shared->addWidget(w, r, c + 1);
    };
    add(0, 0, tr("F&older"), m_folder);
    add(0, 2, tr("&Prefix"), m_prefix);
    add(0, 4, tr("&Tag"), m_tags);
    shared->addWidget(m_linked, 1, 0, 1, 2);
    add(1, 2, tr("Suffi&x"), m_suffix);
    add(1, 4, tr("Character &encoding"), m_encoding);
    shared->addWidget(m_target, 2, 0, 1, 6);
    shared->setColumnStretch(1, 1);
    shared->setColumnStretch(3, 1);
    shared->setColumnStretch(5, 1);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(general);
    layout->addWidget(buttons);
    resize(760, 600);
    setAcceptDrops(true);

    // Veusz' History* boxes: what they held last time (not the HDF5 and
    // FITS options, which are a dataset's, nor the plugins' fields)
    m_history = new DialogHistory(this);
    for (QComboBox* c : {m_file, m_prefix, m_suffix, m_tags, m_encoding})
        m_history->add(c);
    m_history->add(m_linked);
    // (its text only: its entries come from the document)
    m_history->addText(m_folder);
    for (int i = 0; i < 4; ++i)
        m_history->addAll(m_tabs->widget(i), m_tabs->widget(i)->objectName());
    // Veusz import_lasttab
    m_tabs->setCurrentIndex(std::clamp(
        Preferences::instance().value(QStringLiteral("import_lasttab")).toInt(), 0,
        m_tabs->count() - 1));

    connect(browse, &QPushButton::clicked, this, &ImportDialog::browse);
    connect(clip, &QToolButton::clicked, this, &ImportDialog::useClipboard);
    // Veusz updateClipPreview()
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        if (readsClipboard())
            updatePreview();
    });
    connect(m_file, &QComboBox::editTextChanged, this, &ImportDialog::updatePreview);
    connect(m_folder, &QComboBox::editTextChanged, this, &ImportDialog::updatePreview);
    connect(doc, &Document::changed, this, [this] {
        // (the file is not read again: that would lose what is chosen of it)
        updateFolders();
        updateTarget();
    });
    connect(m_encoding, &QComboBox::currentIndexChanged, this, &ImportDialog::updatePreview);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        Preferences::instance().setValue(QStringLiteral("import_lasttab"), index);
        updateCompleter();
        updatePreview();
    });
    for (int i = 0; i < m_tabs->count(); ++i)
        connect(static_cast<ImportTab*>(m_tabs->widget(i)), &ImportTab::previewChanged, this,
                &ImportDialog::updatePreview);
    connect(m_import, &QPushButton::clicked, this, &ImportDialog::doImport);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this,
            &ImportDialog::reset);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    updateFolders();
    reset();
    updateCompleter();
}

ImportDialog::~ImportDialog() = default;

QString ImportDialog::fileName() const {
    const QStringList names = fileNames();
    return names.isEmpty() ? QString() : names.front();
}

void ImportDialog::setFileName(const QString& name) {
    m_file->setEditText(name);
}

QStringList ImportDialog::fileNames() const {
    const QString text = m_file->currentText().trimmed();
    if (!text.startsWith(QLatin1Char('"')))
        return text.isEmpty() ? QStringList() : QStringList{m_file->currentText()};
    // (as Qt's file dialog writes several: "a.csv" "b.csv")
    static const QRegularExpression quoted(QStringLiteral("\"([^\"]*)\""));
    QStringList out;
    for (auto it = quoted.globalMatch(text); it.hasNext();)
        if (const QString n = it.next().captured(1); !n.isEmpty())
            out << n;
    return out;
}

void ImportDialog::setFileNames(const QStringList& names) {
    if (names.size() == 1) {
        setFileName(names.front());
        return;
    }
    QStringList quoted;
    for (const QString& n : names)
        quoted << QLatin1Char('"') + n + QLatin1Char('"');
    setFileName(quoted.join(QLatin1Char(' ')));
}

QString ImportDialog::folder() const {
    return m_folder->currentText();
}

void ImportDialog::setFolder(const QString& folder) {
    m_folder->setEditText(folder);
}

QString ImportDialog::folderFor(const QString& file, QString* problem) const {
    QString text = substituted(folder(), file).trimmed();
    // (a folder may be written "runs/")
    while (text.endsWith(datapath::kSeparator))
        text.chop(1);
    if (text.trimmed().isEmpty())
        return {};
    if (const QString why = datapath::nameProblem(text); !why.isEmpty()) {
        if (problem)
            *problem = why;
        return {};
    }
    return datapath::canonical(text);
}

void ImportDialog::updateFolders() {
    // the variables, then the document's folders
    QStringList names;
    for (const auto& kv : m_ci->document().datasets())
        names << kv.first;
    QStringList items{QStringLiteral("$BASENAME"), QString(), QStringLiteral("$FILENAME"),
                      QStringLiteral("$DIRNAME"), QStringLiteral("$DIRNAME/$BASENAME")};
    items << datapath::folders(names);
    QStringList now;
    for (int i = 0; i < m_folder->count(); ++i)
        now << m_folder->itemText(i);
    if (now == items)
        return;
    const QString text = m_folder->currentText();
    const QSignalBlocker block(m_folder);
    m_folder->clear();
    m_folder->addItems(items);
    m_folder->setEditText(text);
}

void ImportDialog::reset() {
    // Veusz slotReset()
    m_file->setEditText(QString());
    m_encoding->setCurrentIndex(int(encodings().indexOf(QStringLiteral("utf_8"))));
    m_linked->setChecked(true);
    m_prefix->setEditText(QString());
    m_suffix->setEditText(QString());
    m_tags->setEditText(QString());
    m_folder->setEditText(QStringLiteral("$BASENAME"));
    static_cast<ImportTab*>(m_tabs->currentWidget())->reset();
    updatePreview();
}

static QString importExtension(QString name) {
    QString ext = QFileInfo(name).suffix().toLower();
    while ((ext == QLatin1String("gz") || ext == QLatin1String("bz2")) &&
           name.contains(QLatin1Char('.'))) {
        name = name.left(name.lastIndexOf(QLatin1Char('.')));
        ext = QFileInfo(name).suffix().toLower();
    }
    return QLatin1Char('.') + ext;
}

void ImportDialog::guessTab() {
    // (the last tab reading the extension; .gz and .bz2 ignored)
    const QString ext = importExtension(fileName());
    int found = -1;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (static_cast<ImportTab*>(m_tabs->widget(i))->fileTypes().contains(ext))
            found = i;
    if (found >= 0) {
        m_tabs->setCurrentIndex(found);
        static_cast<ImportTab*>(m_tabs->widget(found))->useFileType(ext);
    }
}

void ImportDialog::browse() {
    // Veusz slotBrowseClicked(): all files, then each tab's; the filter
    // and folder used last
    QStringList filters{tr("All files (*)")};
    for (int i = 0; i < m_tabs->count(); ++i) {
        const auto* tab = static_cast<ImportTab*>(m_tabs->widget(i));
        if (tab->fileFilter().isEmpty() || tab->fileTypes().isEmpty())
            continue;
        QStringList globs;
        for (const QString& t : tab->fileTypes())
            globs << QLatin1Char('*') + t;
        filters << QStringLiteral("%1 (%2)").arg(tab->fileFilter(), globs.join(QLatin1Char(' ')));
    }
    Preferences& prefs = Preferences::instance();
    QString dir = prefs.value(QStringLiteral("dirname_import")).toString();
    const QFileInfo current(fileName());
    if (!fileName().isEmpty() && !readsClipboard()) {
        if (current.isDir())
            dir = current.absoluteFilePath();
        else if (current.absoluteDir().exists())
            dir = current.absolutePath();
    }
    QFileDialog fd(this, tr("Browse data file"), dir);
    // (Feusz, dataset hierarchy H2: several, each read the same way)
    fd.setFileMode(QFileDialog::ExistingFiles);
    fd.setNameFilters(filters);
    if (const QString last = prefs.value(QStringLiteral("import_filterbrowse")).toString();
        filters.contains(last))
        fd.selectNameFilter(last);
    if (fd.exec() != QDialog::Accepted || fd.selectedFiles().isEmpty())
        return;
    prefs.setValue(QStringLiteral("dirname_import"), fd.directory().absolutePath());
    prefs.setValue(QStringLiteral("import_filterbrowse"), fd.selectedNameFilter());
    QStringList files;
    for (const QString& f : fd.selectedFiles())
        files << QDir::toNativeSeparators(f);
    setFileNames(files);
    DialogHistory::addToHistory(m_file, m_file->currentText());
    guessTab();
}

void ImportDialog::updateCompleter() {
    // Veusz slotTabChanged(): the folder's files of the tab's types
    const auto* tab = static_cast<ImportTab*>(m_tabs->currentWidget());
    QStringList globs;
    for (const QString& t : tab->fileTypes())
        globs << QLatin1Char('*') + t;
    QCompleter* completer = m_file->completer();
    if (!completer)
        return;
    // (QCompleter::setModel() deletes the model before, being its parent)
    auto* model = new QFileSystemModel(completer);
    model->setRootPath(Preferences::instance().value(QStringLiteral("dirname_import")).toString());
    model->setNameFilters(globs.isEmpty() ? QStringList{QStringLiteral("*")} : globs);
    model->setNameFilterDisables(false);
    completer->setModel(model);
    completer->setCaseSensitivity(Qt::CaseSensitive);
}

namespace {

// the local files dropped (none if any is not one)
QStringList droppedFiles(const QMimeData* mime) {
    QStringList out;
    for (const QUrl& u : mime->urls()) {
        if (!u.isLocalFile())
            return {};
        out << QDir::toNativeSeparators(u.toLocalFile());
    }
    return out;
}

} // namespace

void ImportDialog::dragEnterEvent(QDragEnterEvent* event) {
    if (!droppedFiles(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void ImportDialog::dropEvent(QDropEvent* event) {
    const QStringList files = droppedFiles(event->mimeData());
    if (files.isEmpty())
        return;
    setFileNames(files);
    DialogHistory::addToHistory(m_file, m_file->currentText());
    guessTab();
    event->acceptProposedAction();
}

void ImportDialog::useClipboard() {
    setFileName(clipboardFileName());
}

bool ImportDialog::readsClipboard() const {
    return fileName() == clipboardFileName();
}

QString ImportDialog::batchFolderProblem(const QStringList& files) const {
    if (files.size() < 2)
        return {};
    if (!folder().contains(QLatin1Char('$')))
        return tr("Several files need a folder for each, such as $BASENAME, or each would "
                  "replace the datasets of the one before");
    QSet<QString> targets;
    for (const auto& file : files) {
        QString problem;
        const QString path = folderFor(file, &problem);
        if (!problem.isEmpty())
            return tr("The folder cannot be used: %1").arg(problem);
        if (targets.contains(path))
            return tr("Several files would write to '%1'. Choose a unique folder for each file.")
                .arg(path);
        targets.insert(path);
    }
    return {};
}

void ImportDialog::updatePreview() {
    auto* tab = static_cast<ImportTab*>(m_tabs->currentWidget());
    const QString name = fileName();
    // (data from the clipboard are not linked: Veusz slotImport())
    m_linked->setEnabled(!readsClipboard());
    std::optional<ClipboardText> clip;
    if (readsClipboard())
        clip.emplace(QGuiApplication::clipboard()->text());
    m_previewed = !name.isEmpty() && tab->preview(name, m_encoding->currentText());
    updateTarget();
}

void ImportDialog::updateTarget() {
    const QString name = fileName();
    // (Feusz, dataset hierarchy H2) how many files, and where they go
    const QStringList files = readsClipboard() ? QStringList{name} : fileNames();
    m_fileCount->setText(tr("%n file(s)", nullptr, int(files.size())));
    m_fileCount->setVisible(files.size() > 1);
    bool ok = true;
    QString target;
    QString problem;
    const QString first = files.isEmpty() ? QString() : files.front();
    const QString to = folderFor(first, &problem);
    if (!problem.isEmpty()) {
        ok = false;
        target = tr("The folder cannot be used: %1").arg(problem);
    } else if (const auto issue = batchFolderProblem(files); !issue.isEmpty()) {
        ok = false;
        target = issue;
    } else if (files.size() > 1) {
        target = tr("The datasets of each file go to a folder of its own, such as '%1'").arg(to);
        const QString firstType = importExtension(first);
        for (const QString& file : files) {
            const QString ext = importExtension(file);
            if (ext != firstType) {
                target += tr("\nWarning: '%1' has a different extension. "
                             "All files will use the same import settings.")
                              .arg(QFileInfo(file).fileName());
                break;
            }
        }
    } else if (to.isEmpty()) {
        target = tr("The datasets go to the top level");
    } else {
        int there = 0;
        for (const auto& kv : m_ci->document().datasets())
            there += datapath::isWithin(kv.first, to) ? 1 : 0;
        target = there ? tr("The datasets go to the folder '%1', which has %n dataset(s): "
                            "those of the same names are replaced",
                            nullptr, there)
                             .arg(to)
                       : tr("The datasets go to the folder '%1'").arg(to);
    }
    m_target->setText(target);
    m_import->setEnabled(m_previewed && ok);
}

QString ImportDialog::substituted(const QString& text, const QString& file) const {
    // Veusz cleanDatasetName() of the file's name
    const auto clean = [](QString n) { return n.replace(QLatin1Char('`'), QLatin1Char('_')).trimmed(); };
    // ((Feusz) the clipboard: "clipboard")
    const bool clip = file == clipboardFileName();
    const QFileInfo info(file);
    const QString name = clip ? QStringLiteral("clipboard") : clean(info.fileName());
    const QString base = clip ? name : clean(info.completeBaseName());
    const QString dir = clip ? name : clean(info.absoluteDir().dirName());
    return QString(text)
        .replace(QStringLiteral("$FILENAME"), name)
        .replace(QStringLiteral("$BASENAME"), base)
        .replace(QStringLiteral("$DIRNAME"), dir);
}

void ImportDialog::doImport() {
    // Veusz slotImport(); (Feusz, dataset hierarchy H2) each file, into its
    // folder (put before the prefix: the import commands and their links
    // are Veusz'), several in one undo step
    auto* tab = static_cast<ImportTab*>(m_tabs->currentWidget());
    std::optional<ClipboardText> clip;
    const bool fromClipboard = readsClipboard();
    if (fromClipboard)
        clip.emplace(QGuiApplication::clipboard()->text());
    const QStringList files = fromClipboard ? QStringList{clipboardFileName()} : fileNames();
    if (const auto issue = batchFolderProblem(files); !issue.isEmpty()) {
        m_target->setText(issue);
        return;
    }
    m_ci->setImportTags(m_tags->currentText().split(QLatin1Char(' '), Qt::SkipEmptyParts));
    Document& doc = m_ci->document();
    QStringList lines;
    // (one: its command's own undo step, "import CSV data"...)
    const bool batch = files.size() > 1;
    if (batch)
        doc.beginBatch(tr("import %n file(s)", nullptr, int(files.size())));
    try {
        for (const QString& file : files) {
            ImportTab::Args a;
            a.filename = fromClipboard ? file : QFileInfo(file).absoluteFilePath();
            a.linked = !fromClipboard && m_linked->isChecked();
            a.encoding = m_encoding->currentText();
            QString problem;
            const QString to = folderFor(file, &problem);
            if (!problem.isEmpty())
                throw Error(tr("The folder cannot be used: %1").arg(problem));
            a.prefix = (to.isEmpty() ? QString() : to + datapath::kSeparator) +
                       substituted(m_prefix->currentText(), file);
            a.suffix = substituted(m_suffix->currentText(), file);
            const QStringList read = tab->import(*m_ci, a);
            if (files.size() > 1)
                lines << QFileInfo(file).fileName() + QLatin1Char(':');
            lines << read;
        }
    } catch (const Error& e) {
        if (batch)
            doc.abortBatch();
        m_ci->setImportTags({});
        tab->showError(e.message());
        return;
    }
    if (batch)
        doc.endBatch();
    m_ci->setImportTags({});
    m_result = lines;
    tab->showResult(lines);
}

} // namespace feusz::app

#include "importdialog.moc"
