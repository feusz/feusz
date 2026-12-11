// SPDX-License-Identifier: GPL-3.0-or-later
#include "importdialog.h"

#include "core/commandinterface.h"
#include "core/dataset.h"
#include "core/document.h"
#include "core/error.h"
#include "core/importplugins.h"
#include "core/linkedfile.h"
#include "core/pyrepr.h"
#include "core/readcsv.h"
#include "core/readfits.h"
#include "core/readhdf5.h"
#include "icons.h"
#include "importtreemodel.h"
#include "render/data2d.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QFileDialog>
#include <QFileInfo>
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
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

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

// Veusz dialog_standard.ImportTabStandard
class StandardTab final : public ImportTab {
    Q_OBJECT

public:
    explicit StandardTab(QWidget* parent) : ImportTab(parent) {
        setObjectName(QStringLiteral("StandardTab"));
        m_descriptor = editableCombo({}, QStringLiteral("Descriptor"), this);
        m_descriptor->setToolTip(
            tr("How to read the columns: names and types, e.g. \"x,+- y\" (empty: one dataset "
               "a column)"));
        m_blocks = new QCheckBox(tr("Read data in bloc&ks"), this);
        m_blocks->setObjectName(QStringLiteral("Blocks"));
        m_ignoreText = new QCheckBox(tr("I&gnore text"), this);
        m_ignoreText->setObjectName(QStringLiteral("IgnoreText"));
        m_preview = new QPlainTextEdit(this);
        m_preview->setObjectName(QStringLiteral("Preview"));
        m_preview->setReadOnly(true);
        m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);

        auto* form = new QFormLayout;
        form->addRow(tr("&Descriptor"), m_descriptor);
        auto* checks = new QHBoxLayout;
        checks->addWidget(m_blocks);
        checks->addWidget(m_ignoreText);
        checks->addStretch();
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(form);
        layout->addLayout(checks);
        layout->addWidget(m_preview, 1);
        reset();
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".dat"), QStringLiteral(".txt")};
    }
    void reset() override {
        m_blocks->setChecked(false);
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
                          a.prefix, a.suffix, m_ignoreText->isChecked(), a.encoding);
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
        m_skipWhitespace = new QCheckBox(tr("&Skip whitespace after delimiter"), this);
        m_skipWhitespace->setObjectName(QStringLiteral("SkipWhitespace"));
        m_blanks = new QCheckBox(tr("&Blanks are data"), this);
        m_blanks->setObjectName(QStringLiteral("BlanksAreData"));
        m_locale = csvLocaleCombo(QStringLiteral("NumericLocale"), this);
        m_dateFormat = editableCombo({QStringLiteral("YYYY-MM-DD|T|hh:mm:ss"),
                                      QStringLiteral("DD/MM/YY| |hh:mm:ss"),
                                      QStringLiteral("M/D/YY| |hh:mm:ss")},
                                     QStringLiteral("DateFormat"), this);
        m_headerMode = choiceCombo({tr("Multiple"), tr("1st row"), tr("None")},
                                   QStringLiteral("HeaderMode"), this);
        m_preview = new QTableWidget(this);
        m_preview->setObjectName(QStringLiteral("CsvPreview"));
        m_preview->setEditTriggers(QAbstractItemView::NoEditTriggers);

        auto* grid = new QGridLayout;
        const auto row = [&](int r, int c, const QString& label, QWidget* w) {
            auto* l = new QLabel(label, this);
            l->setBuddy(w);
            grid->addWidget(l, r, c * 2);
            grid->addWidget(w, r, c * 2 + 1);
        };
        row(0, 0, tr("&Delimiter"), m_delimiter);
        row(0, 1, tr("&Text delimiter"), m_textDelimiter);
        row(1, 0, tr("Di&rection"), m_direction);
        row(1, 1, tr("&Header mode"), m_headerMode);
        row(2, 0, tr("Ignore lines after &header"), m_headerIgnore);
        row(2, 1, tr("Ignore lines at t&op"), m_rowsIgnore);
        row(3, 0, tr("&Numerical format"), m_locale);
        row(3, 1, tr("D&ate format"), m_dateFormat);
        grid->addWidget(m_skipWhitespace, 4, 0, 1, 2);
        grid->addWidget(m_blanks, 4, 2, 1, 2);
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(grid);
        layout->addWidget(m_preview, 1);

        connect(m_delimiter, &QComboBox::editTextChanged, this, &ImportTab::previewChanged);
        connect(m_textDelimiter, &QComboBox::editTextChanged, this, &ImportTab::previewChanged);
        connect(m_skipWhitespace, &QCheckBox::toggled, this, &ImportTab::previewChanged);
        reset();
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".csv"), QStringLiteral(".tsv")};
    }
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
    // a grid of options: label and widget pairs, two to a row
    void addOptions(QGridLayout* grid, int row) {
        const auto add = [&](int r, int c, const QString& label, QWidget* w) {
            auto* l = new QLabel(label, this);
            l->setBuddy(w);
            grid->addWidget(l, r, c * 2);
            grid->addWidget(w, r, c * 2 + 1);
        };
        add(row, 0, tr("&Mode"), m_mode);
        add(row, 1, tr("CSV &locale"), m_locale);
        add(row + 1, 0, tr("CSV &delimiter"), m_delimiter);
        add(row + 1, 1, tr("CSV te&xt delimiter"), m_textDelimiter);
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
        m_datasets = new QLineEdit(this);
        m_datasets->setObjectName(QStringLiteral("Datasets"));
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
            m_ranges[i] = new QLineEdit(this);
            m_ranges[i]->setObjectName(names[i]);
            m_ranges[i]->setToolTip(tips[i]);
            m_ranges[i]->setValidator(validator);
        }
        connect(m_gridAtEdge, &QCheckBox::toggled, this, [this](bool on) {
            // Veusz slotGridAtEdgeChanged()
            for (QLineEdit* e : m_ranges) {
                e->setEnabled(!on);
                if (on)
                    e->clear();
            }
        });

        auto* grid = new QGridLayout;
        auto* dsLabel = new QLabel(tr("D&atasets:"), this);
        dsLabel->setBuddy(m_datasets);
        grid->addWidget(dsLabel, 0, 0);
        grid->addWidget(m_datasets, 0, 1, 1, 3);
        addOptions(grid, 1);
        auto* checks = new QHBoxLayout;
        for (QCheckBox* c : {m_invertRows, m_invertCols, m_transpose, m_gridAtEdge})
            checks->addWidget(c);
        checks->addStretch();
        grid->addLayout(checks, 3, 0, 1, 4);
        auto* ranges = new QHBoxLayout;
        ranges->addWidget(new QLabel(tr("Range of X:"), this));
        ranges->addWidget(m_ranges[0]);
        ranges->addWidget(new QLabel(tr("to"), this));
        ranges->addWidget(m_ranges[1]);
        ranges->addWidget(new QLabel(tr("Range of Y:"), this));
        ranges->addWidget(m_ranges[2]);
        ranges->addWidget(new QLabel(tr("to"), this));
        ranges->addWidget(m_ranges[3]);
        grid->addLayout(ranges, 4, 0, 1, 4);
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(grid);
        layout->addWidget(m_preview, 1);
        reset();
    }

    void reset() override {
        for (QLineEdit* e : m_ranges)
            e->clear();
        m_datasets->clear();
        for (QCheckBox* c : {m_invertRows, m_invertCols, m_gridAtEdge})
            c->setChecked(false);
        resetMatrix();
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport()
        const QStringList names = m_datasets->text().split(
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
            r[i] = m_ranges[i]->text().toDouble(&ok[i]);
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
    QLineEdit* m_datasets;
    QCheckBox* m_invertRows;
    QCheckBox* m_invertCols;
    QCheckBox* m_gridAtEdge;
    std::array<QLineEdit*, 4> m_ranges{};
};

// Veusz dialog_nd.ImportTabND
class NDTab final : public MatrixTab {
    Q_OBJECT

public:
    explicit NDTab(QWidget* parent) : MatrixTab(parent) {
        setObjectName(QStringLiteral("NDTab"));
        m_dataset = new QLineEdit(this);
        m_dataset->setObjectName(QStringLiteral("Dataset"));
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

        auto* grid = new QGridLayout;
        const auto add = [&](int c, const QString& label, QWidget* w) {
            auto* l = new QLabel(label, this);
            l->setBuddy(w);
            grid->addWidget(l, 0, c * 2);
            grid->addWidget(w, 0, c * 2 + 1);
        };
        add(0, tr("D&ataset:"), m_dataset);
        add(1, tr("S&hape"), m_shape);
        addOptions(grid, 1);
        grid->addWidget(m_transpose, 3, 0, 1, 2);
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(grid);
        layout->addWidget(m_preview, 1);
        reset();
    }

    void reset() override {
        m_dataset->clear();
        m_shape->setEditText(tr("Auto"));
        resetMatrix();
    }
    QStringList import(CommandInterface& ci, const Args& a) override {
        // Veusz doImport(): problems with the options are shown as they are
        const QString dataset = m_dataset->text().trimmed();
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
    QLineEdit* m_dataset;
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

        auto* top = new QHBoxLayout;
        auto* label = new QLabel(tr("&Plugin"), this);
        label->setBuddy(m_plugin);
        top->addWidget(label);
        top->addWidget(m_plugin, 1);
        auto* layout = new QVBoxLayout(this);
        layout->addLayout(top);
        layout->addWidget(m_description);
        layout->addWidget(m_fields);
        layout->addWidget(m_preview, 1);
        connect(m_plugin, &QComboBox::currentIndexChanged, this, [this] { pluginChanged(); });
        pluginChanged();
    }

    QStringList fileTypes() const override {
        QStringList types;
        for (const ImportPluginInfo& p : importPlugins())
            types << p.extensions;
        return types;
    }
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

        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_status);
        layout->addWidget(m_tree, 1);
        layout->addWidget(m_textGroup);
        layout->addWidget(m_onedGroup);
        layout->addWidget(m_twod);
        setTree(std::make_unique<ImportTreeModel>(QString()));
    }

    QStringList fileTypes() const override {
        return {QStringLiteral(".hdf"), QStringLiteral(".hdf5"), QStringLiteral(".h5"),
                QStringLiteral(".he5")};
    }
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

    m_file = new QComboBox(this);
    m_file->setEditable(true);
    m_file->setObjectName(QStringLiteral("FileName"));
    m_file->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* browse = new QPushButton(tr("&Browse…"), this);
    // Veusz clipbutton: the clipboard's text read as the file
    auto* clip = new QToolButton(this);
    clip->setObjectName(QStringLiteral("ClipboardButton"));
    clip->setIcon(icon(QStringLiteral("kde-clipboard")));
    clip->setToolTip(tr("Read the data from the clipboard"));
    m_encoding = choiceCombo(encodings(), QStringLiteral("Encoding"), this);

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
    m_linked->setToolTip(tr("Linked datasets are read again from the file when the document "
                            "is opened or reloaded"));
    m_prefix = editableCombo({}, QStringLiteral("Prefix"), this);
    m_suffix = editableCombo({}, QStringLiteral("Suffix"), this);
    m_tags = editableCombo({}, QStringLiteral("Tags"), this);
    for (QComboBox* c : {m_prefix, m_suffix})
        c->setToolTip(tr("Added to the names of the datasets; $FILENAME is the file's name"));
    m_tags->setToolTip(tr("Tags the datasets get, separated by spaces"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    m_import = buttons->addButton(tr("&Import"), QDialogButtonBox::ApplyRole);
    m_import->setObjectName(QStringLiteral("ImportButton"));

    auto* top = new QHBoxLayout;
    auto* fileLabel = new QLabel(tr("&Filename"), this);
    fileLabel->setBuddy(m_file);
    top->addWidget(fileLabel);
    top->addWidget(m_file, 1);
    top->addWidget(browse);
    top->addWidget(clip);
    auto* encLabel = new QLabel(tr("&Encoding"), this);
    encLabel->setBuddy(m_encoding);
    top->addWidget(encLabel);
    top->addWidget(m_encoding);

    auto* shared = new QGridLayout;
    shared->addWidget(m_linked, 0, 0, 1, 2);
    const auto add = [&](int r, int c, const QString& text, QWidget* w) {
        auto* l = new QLabel(text, this);
        l->setBuddy(w);
        shared->addWidget(l, r, c * 2);
        shared->addWidget(w, r, c * 2 + 1);
    };
    add(1, 0, tr("&Prefix"), m_prefix);
    add(1, 1, tr("S&uffix"), m_suffix);
    add(2, 0, tr("&Tags"), m_tags);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_tabs, 1);
    layout->addLayout(shared);
    layout->addWidget(buttons);
    resize(720, 560);

    connect(browse, &QPushButton::clicked, this, &ImportDialog::browse);
    connect(clip, &QToolButton::clicked, this, &ImportDialog::useClipboard);
    // Veusz updateClipPreview()
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        if (readsClipboard())
            updatePreview();
    });
    connect(m_file, &QComboBox::editTextChanged, this, &ImportDialog::updatePreview);
    connect(m_encoding, &QComboBox::currentIndexChanged, this, &ImportDialog::updatePreview);
    connect(m_tabs, &QTabWidget::currentChanged, this, &ImportDialog::updatePreview);
    for (int i = 0; i < m_tabs->count(); ++i)
        connect(static_cast<ImportTab*>(m_tabs->widget(i)), &ImportTab::previewChanged, this,
                &ImportDialog::updatePreview);
    connect(m_import, &QPushButton::clicked, this, &ImportDialog::doImport);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this,
            &ImportDialog::reset);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    reset();
}

ImportDialog::~ImportDialog() = default;

QString ImportDialog::fileName() const {
    return m_file->currentText();
}

void ImportDialog::setFileName(const QString& name) {
    m_file->setEditText(name);
}

void ImportDialog::reset() {
    // Veusz slotReset()
    m_file->setEditText(QString());
    m_encoding->setCurrentIndex(int(encodings().indexOf(QStringLiteral("utf_8"))));
    m_linked->setChecked(true);
    m_prefix->setEditText(QString());
    m_suffix->setEditText(QString());
    m_tags->setEditText(QString());
    static_cast<ImportTab*>(m_tabs->currentWidget())->reset();
    updatePreview();
}

void ImportDialog::guessTab() {
    // (the last tab reading the extension; .gz and .bz2 ignored)
    QString name = fileName();
    QString ext = QFileInfo(name).suffix().toLower();
    while ((ext == QLatin1String("gz") || ext == QLatin1String("bz2")) &&
           name.contains(QLatin1Char('.'))) {
        name = name.left(name.lastIndexOf(QLatin1Char('.')));
        ext = QFileInfo(name).suffix().toLower();
    }
    ext.prepend(QLatin1Char('.'));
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
    // (filters for each tab's types)
    QStringList filters;
    for (int i = 0; i < m_tabs->count(); ++i) {
        QStringList globs;
        for (const QString& t : static_cast<ImportTab*>(m_tabs->widget(i))->fileTypes())
            globs << QLatin1Char('*') + t;
        filters << QStringLiteral("%1 (%2)").arg(m_tabs->tabText(i).remove(QLatin1Char('&')),
                                                 globs.join(QLatin1Char(' ')));
    }
    filters << tr("All files (*)");
    const QString name = QFileDialog::getOpenFileName(this, tr("Browse data file"), fileName(),
                                                      filters.join(QStringLiteral(";;")));
    if (name.isEmpty())
        return;
    setFileName(name);
    guessTab();
}

void ImportDialog::useClipboard() {
    setFileName(clipboardFileName());
}

bool ImportDialog::readsClipboard() const {
    return fileName() == clipboardFileName();
}

void ImportDialog::updatePreview() {
    auto* tab = static_cast<ImportTab*>(m_tabs->currentWidget());
    const QString name = fileName();
    // (data from the clipboard are not linked: Veusz slotImport())
    m_linked->setEnabled(!readsClipboard());
    std::optional<ClipboardText> clip;
    if (readsClipboard())
        clip.emplace(QGuiApplication::clipboard()->text());
    m_import->setEnabled(!name.isEmpty() && tab->preview(name, m_encoding->currentText()));
}

QString ImportDialog::substituted(const QString& text) const {
    // Veusz cleanDatasetName() of the file's name
    QString f = QFileInfo(fileName()).fileName();
    f = f.replace(QLatin1Char('`'), QLatin1Char('_')).trimmed();
    return QString(text).replace(QStringLiteral("$FILENAME"), f);
}

void ImportDialog::doImport() {
    // Veusz slotImport()
    auto* tab = static_cast<ImportTab*>(m_tabs->currentWidget());
    ImportTab::Args a;
    std::optional<ClipboardText> clip;
    if (readsClipboard()) {
        clip.emplace(QGuiApplication::clipboard()->text());
        a.filename = clipboardFileName();
        a.linked = false;
    } else {
        a.filename = QFileInfo(fileName()).absoluteFilePath();
        a.linked = m_linked->isChecked();
    }
    a.encoding = m_encoding->currentText();
    a.prefix = substituted(m_prefix->currentText());
    a.suffix = substituted(m_suffix->currentText());
    m_ci->setImportTags(m_tags->currentText().split(QLatin1Char(' '), Qt::SkipEmptyParts));
    QStringList lines;
    try {
        lines = tab->import(*m_ci, a);
    } catch (const Error& e) {
        m_ci->setImportTags({});
        tab->showError(e.message());
        return;
    }
    m_ci->setImportTags({});
    m_result = lines;
    tab->showResult(lines);
}

} // namespace feusz::app

#include "importdialog.moc"
