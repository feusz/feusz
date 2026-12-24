// SPDX-License-Identifier: GPL-3.0-or-later
#include "histodatadialog.h"

#include "datasetpicker.h"

#include "core/commandinterface.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/pyrepr.h"
#include "core/simpleread.h"

#include <QAbstractListModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

// Veusz ManualBinModel: the bin edges given by hand, edited as text
class ManualBinModel final : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;

    const Column& values() const { return m_values; }
    void setValues(Column values) {
        beginResetModel();
        m_values = std::move(values);
        endResetModel();
    }
    void insertZero() {
        beginInsertRows({}, 0, 0);
        m_values.insert(m_values.begin(), 0.0);
        endInsertRows();
    }
    void remove(int row) {
        if (row < 0 || row >= rowCount())
            return;
        beginRemoveRows({}, row, row);
        m_values.erase(m_values.begin() + row);
        endRemoveRows();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(m_values.size());
    }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() >= rowCount())
            return {};
        const double v = m_values[size_t(index.row())];
        if (role == Qt::DisplayRole)
            return v;
        if (role == Qt::EditRole)
            return uiFloatToString(v);
        return {};
    }
    Qt::ItemFlags flags(const QModelIndex&) const override {
        return Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable;
    }
    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        // (Python float())
        const auto v = pyFloatFromString(value.toString());
        if (role != Qt::EditRole || !index.isValid() || !v)
            return false;
        m_values[size_t(index.row())] = *v;
        emit dataChanged(index, index);
        return true;
    }

private:
    Column m_values;
};

namespace {

QComboBox* editableCombo(const QString& objectName, QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->setObjectName(objectName);
    c->setEditable(true);
    c->setInsertPolicy(QComboBox::NoInsert);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

// Veusz utils.populateCombo()
void populate(QComboBox* combo, QStringList items) {
    const QString current = combo->currentText();
    if (!items.contains(current))
        items << current;
    for (qsizetype i = 0; i < items.size(); ++i) {
        if (i >= combo->count())
            combo->addItem(items[i]);
        else if (combo->itemText(int(i)) != items[i])
            combo->insertItem(int(i), items[i]);
    }
    while (combo->count() > items.size())
        combo->removeItem(combo->count() - 1);
    combo->setEditText(current);
}

const char* const kMethods[] = {"counts", "density", "fractions"};
const char* const kCumulative[] = {"none", "smalltolarge", "largetosmall"};

} // namespace

struct HistoDataDialog::Params {
    QString expr, out, outBins;
    QVariant binparams, binmanual;
    QString method, cumulative;
    bool errors = false;
};

HistoDataDialog::HistoDataDialog(Document* doc, QWidget* parent)
    : QDialog(parent), m_doc(doc), m_bins(new ManualBinModel(this)) {
    setObjectName(QStringLiteral("HistoDataDialog"));
    setWindowTitle(tr("Histogram data"));

    auto* intro = new QLabel(tr("Count data values in bins to calculate a histogram"), this);

    auto* datasets = new QGroupBox(tr("Datasets"), this);
    // ((Feusz, dataset hierarchy H4) the datasets as a tree, as written in
    // expressions)
    auto* in = new DatasetPicker(m_doc, datasets);
    in->setObjectName(QStringLiteral("InDataset"));
    in->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    in->setForExpressions(true);
    in->setFilter([](const Dataset& ds) {
        return ds.dataType() == QLatin1String("numeric") && ds.dimensions() == 1;
    });
    m_in = in;
    m_out = editableCombo(QStringLiteral("OutDataset"), datasets);
    m_outBins = editableCombo(QStringLiteral("OutBins"), datasets);
    auto* dl = new QGridLayout(datasets);
    const QString dsLabels[] = {tr("&Input dataset expression"),
                                tr("&Output bin height dataset name"),
                                tr("Output &bin position dataset name")};
    QComboBox* dsCombos[] = {m_in, m_out, m_outBins};
    for (int i = 0; i < 3; ++i) {
        auto* l = new QLabel(dsLabels[i], datasets);
        l->setBuddy(dsCombos[i]);
        dl->addWidget(l, i, 0);
        dl->addWidget(dsCombos[i], i, 1);
    }

    // automatic bins
    auto* autoBins = new QGroupBox(tr("Automatic bin parameters"), this);
    m_numBins = new QSpinBox(autoBins);
    m_numBins->setObjectName(QStringLiteral("NumBins"));
    m_numBins->setRange(1, 999999);
    m_numBins->setValue(10);
    m_min = editableCombo(QStringLiteral("MinVal"), autoBins);
    m_max = editableCombo(QStringLiteral("MaxVal"), autoBins);
    m_min->setToolTip(tr("Minimum value of lowest value bin or \"Auto\" to get from dataset"));
    m_max->setToolTip(tr("Maximum value of highest value bin or \"Auto\" to get from dataset"));
    auto* validator = new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^(?:[-+]?[0-9]*\\.?[0-9]+([eE][-+]?[0-9]+)?|Auto)$")),
        this);
    for (QComboBox* c : {m_min, m_max}) {
        c->addItem(QStringLiteral("Auto"));
        c->setValidator(validator);
    }
    m_log = new QCheckBox(tr("&Logarithmic"), autoBins);
    m_log->setObjectName(QStringLiteral("Logarithmic"));
    auto* al = new QGridLayout(autoBins);
    const QString autoLabels[] = {tr("&Number of bins"), tr("&Minimum value"),
                                  tr("Ma&ximum value")};
    QWidget* autoFields[] = {m_numBins, m_min, m_max};
    for (int i = 0; i < 3; ++i) {
        auto* l = new QLabel(autoLabels[i], autoBins);
        l->setBuddy(autoFields[i]);
        al->addWidget(l, i, 0);
        al->addWidget(autoFields[i], i, 1);
    }
    al->addWidget(m_log, 3, 0, 1, 2);

    // bins by hand
    auto* manual = new QGroupBox(tr("Manual bin boundaries"), this);
    m_binView = new QListView(manual);
    m_binView->setObjectName(QStringLiteral("ManualBins"));
    m_binView->setModel(m_bins);
    auto* add = new QPushButton(tr("Add"), manual);
    add->setObjectName(QStringLiteral("BinAdd"));
    auto* remove = new QPushButton(tr("Remove"), manual);
    remove->setObjectName(QStringLiteral("BinRemove"));
    auto* generate = new QPushButton(tr("Generate"), manual);
    generate->setObjectName(QStringLiteral("BinGenerate"));
    generate->setToolTip(tr("Generate bin boundaries from parameters"));
    auto* bl = new QGridLayout(manual);
    bl->addWidget(m_binView, 0, 0, 4, 1);
    bl->addWidget(add, 0, 1);
    bl->addWidget(remove, 1, 1);
    bl->addWidget(generate, 2, 1);
    connect(add, &QPushButton::clicked, this, [this] { m_bins->insertZero(); });
    connect(remove, &QPushButton::clicked, this, [this] {
        const QModelIndexList sel = m_binView->selectionModel()->selectedIndexes();
        if (!sel.isEmpty())
            m_bins->remove(sel.first().row());
    });
    connect(generate, &QPushButton::clicked, this, &HistoDataDialog::generateBins);
    auto* binsRow = new QHBoxLayout;
    binsRow->addWidget(autoBins);
    binsRow->addWidget(manual);

    // what to calculate
    auto* methods = new QGroupBox(tr("Calculate"), this);
    m_methods = {new QRadioButton(tr("&Counts"), methods),
                 new QRadioButton(tr("&Density"), methods),
                 new QRadioButton(tr("&Fractions"), methods)};
    const QString methodTips[] = {tr("Count number of items in bin"),
                                  tr("Compute probability density in bins"),
                                  tr("Compute fraction of items in bin")};
    auto* mlay = new QHBoxLayout(methods);
    for (int i = 0; i < 3; ++i) {
        m_methods[size_t(i)]->setObjectName(QLatin1String(kMethods[i]));
        m_methods[size_t(i)]->setToolTip(methodTips[i]);
        mlay->addWidget(m_methods[size_t(i)]);
    }
    auto* cumulative = new QGroupBox(tr("Cumulative"), this);
    m_cumulative = {new QRadioButton(tr("Not cumulative"), cumulative),
                    new QRadioButton(tr("Small to large"), cumulative),
                    new QRadioButton(tr("Large to small"), cumulative)};
    auto* clay = new QHBoxLayout(cumulative);
    for (int i = 0; i < 3; ++i) {
        m_cumulative[size_t(i)]->setObjectName(QLatin1String(kCumulative[i]));
        clay->addWidget(m_cumulative[size_t(i)]);
    }
    m_errors = new QCheckBox(tr("Compute error bars (Gehrels Poisson approximation)"), this);
    m_errors->setObjectName(QStringLiteral("ErrorBars"));

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Apply | QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &HistoDataDialog::apply);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this,
            &HistoDataDialog::reset);
    QPushButton* operation = buttons->addButton(tr("As operation"), QDialogButtonBox::ActionRole);
    operation->setObjectName(QStringLiteral("AsOperation"));
    operation->setAutoDefault(false);
    operation->setToolTip(tr("Make an operation of the Analysis mode instead"));
    connect(operation, &QPushButton::clicked, this, &HistoDataDialog::makeOperation);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(datasets);
    layout->addLayout(binsRow);
    layout->addWidget(methods);
    layout->addWidget(cumulative);
    layout->addWidget(m_errors);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    m_methods[0]->setChecked(true);
    m_cumulative[0]->setChecked(true);
    connect(m_doc, &Document::changed, this, &HistoDataDialog::updateDatasetLists);
    updateDatasetLists();
    m_in->setEditText(QString());
}

HistoDataDialog::~HistoDataDialog() = default;

void HistoDataDialog::updateDatasetLists() {
    // Veusz updateDatasetLists(): numeric 1D datasets, as written in
    // expressions
    QStringList names;
    for (const auto& [name, entry] : m_doc->datasets())
        if (entry.dataset->dataType() == QLatin1String("numeric") &&
            entry.dataset->dimensions() == 1)
            names << (isIdentifier(name) ? name : QLatin1Char('`') + name + QLatin1Char('`'));
    populate(m_in, names);
    static_cast<DatasetPicker*>(m_in)->updateCompleter();
}

HistoDataDialog::Params HistoDataDialog::params() const {
    Params p;
    const auto limit = [](const QComboBox* c, const QString& problem) -> QVariant {
        if (!c->lineEdit()->hasAcceptableInput())
            throw Error(problem);
        const QString text = c->currentText();
        if (text == QLatin1String("Auto"))
            return text;
        return pyFloatFromString(text).value_or(0.0);
    };
    const QVariant minval = limit(m_min, tr("Invalid minimum value"));
    const QVariant maxval = limit(m_max, tr("Invalid maximum value"));
    p.binparams = QVariant::fromValue(
        PyTuple{{qlonglong(m_numBins->value()), minval, maxval, m_log->isChecked()}});
    p.expr = m_in->currentText().trimmed();
    p.out = m_out->currentText().trimmed();
    p.outBins = m_outBins->currentText().trimmed();
    if (p.expr == p.out || p.expr == p.outBins)
        throw Error(tr("Output datasets cannot be the same as input datasets"));
    for (int i = 0; i < 3; ++i) {
        if (m_methods[size_t(i)]->isChecked())
            p.method = QLatin1String(kMethods[i]);
        if (m_cumulative[size_t(i)]->isChecked())
            p.cumulative = QLatin1String(kCumulative[i]);
    }
    Column manual = m_bins->values();
    std::sort(manual.begin(), manual.end());
    if (!manual.empty()) {
        QVariantList l;
        for (double v : manual)
            l << v;
        p.binmanual = l;
    }
    p.errors = m_errors->isChecked();
    return p;
}

void HistoDataDialog::generateBins() {
    // Veusz generateManualBins(): the edges the parameters give (Veusz
    // passes an empty list of manual bins here, so gets none)
    Params p;
    try {
        p = params();
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Invalid parameters"), e.message());
        return;
    }
    m_bins->setValues({});
    if (p.expr.isEmpty())
        return;
    HistogramParams hp;
    hp.expr = p.expr;
    hp.binparams = p.binparams;
    QStringList log;
    try {
        m_bins->setValues(histogramBinLocations(*m_doc, hp, log));
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Invalid parameters"), e.message());
    }
}

void HistoDataDialog::reset() {
    // Veusz resetClicked()
    for (QComboBox* c : {m_in, m_out, m_outBins})
        c->setEditText(QString());
    m_numBins->setValue(10);
    m_min->setEditText(QStringLiteral("Auto"));
    m_max->setEditText(QStringLiteral("Auto"));
    m_log->setChecked(false);
    m_bins->setValues({});
    m_errors->setChecked(false);
    m_methods[0]->click();
    m_cumulative[0]->click();
}

bool HistoDataDialog::canReEdit(const Document& doc, const QString& name) {
    const Dataset* ds = doc.dataset(name).get();
    return dynamic_cast<const DatasetHistoValues*>(ds) || dynamic_cast<const DatasetHistoBins*>(ds);
}

bool HistoDataDialog::reEdit(const QString& name) {
    // Veusz reEditDataset()
    const Dataset* ds = m_doc->dataset(name).get();
    std::shared_ptr<const HistogramParams> hp;
    if (const auto* v = dynamic_cast<const DatasetHistoValues*>(ds))
        hp = v->params();
    else if (const auto* b = dynamic_cast<const DatasetHistoBins*>(ds))
        hp = b->params();
    if (!hp)
        return false;
    m_in->setEditText(hp->expr);
    // the datasets made by the same histogram
    QString out, outBins;
    for (const auto& [n, entry] : m_doc->datasets()) {
        if (const auto* v = dynamic_cast<const DatasetHistoValues*>(entry.dataset.get());
            v && v->params() == hp)
            out = n;
        if (const auto* b = dynamic_cast<const DatasetHistoBins*>(entry.dataset.get());
            b && b->params() == hp)
            outBins = n;
    }
    m_out->setEditText(out);
    m_outBins->setEditText(outBins);
    QVariantList bp;
    if (pySequence(hp->binparams, &bp) && bp.size() == 4) {
        // (Python str())
        const auto str = [](const QVariant& v) {
            return v.metaType().id() == QMetaType::QString ? v.toString() : pyRepr(v);
        };
        m_numBins->setValue(int(bp[0].toLongLong()));
        m_min->setEditText(str(bp[1]));
        m_max->setEditText(str(bp[2]));
        m_log->setChecked(bp[3].toBool());
    } else {
        m_numBins->setValue(10);
        m_min->setEditText(QStringLiteral("Auto"));
        m_max->setEditText(QStringLiteral("Auto"));
        m_log->setChecked(false);
    }
    QVariantList manual;
    m_bins->setValues({}); // (those of another histogram)
    if (hp->binmanual.isValid() && !hp->binmanual.isNull() && pySequence(hp->binmanual, &manual)) {
        Column values;
        for (const QVariant& v : manual)
            values.push_back(v.toDouble());
        m_bins->setValues(values);
    }
    for (int i = 0; i < 3; ++i) {
        if (hp->method == QLatin1String(kMethods[i]))
            m_methods[size_t(i)]->click();
        if (hp->cumulative == QLatin1String(kCumulative[i]))
            m_cumulative[size_t(i)]->click();
    }
    m_errors->setChecked(hp->errors);
    return true;
}

void HistoDataDialog::makeOperation() {
    Params p;
    try {
        p = params();
    } catch (const Error& e) {
        m_status->setText(tr("Invalid parameters: %1").arg(e.message()));
        return;
    }
    QVariantMap settings{{QStringLiteral("expr"), p.expr},
                         {QStringLiteral("method"), p.method},
                         {QStringLiteral("cumulative"), p.cumulative},
                         {QStringLiteral("errors"), p.errors}};
    QVariantList bins, edges;
    if (pySequence(p.binparams, &bins) && bins.size() == 4) {
        settings[QStringLiteral("bins")] = bins[0];
        settings[QStringLiteral("min")] = bins[1];
        settings[QStringLiteral("max")] = bins[2];
        settings[QStringLiteral("log")] = bins[3];
    }
    if (pySequence(p.binmanual, &edges) && !edges.isEmpty()) {
        QVariantList texts;
        for (const QVariant& e : std::as_const(edges))
            texts << pyRepr(e);
        settings[QStringLiteral("edges")] = texts;
    }
    emit operationRequested(QStringLiteral("Histogram"), settings);
    close();
}

void HistoDataDialog::apply() {
    // Veusz applyClicked()
    QTimer::singleShot(4000, m_status, &QLabel::clear);
    Params p;
    try {
        p = params();
    } catch (const Error& e) {
        m_status->setText(tr("Invalid parameters: %1").arg(e.message()));
        return;
    }
    QStringList log;
    if (!evaluateExpression1D(*m_doc, p.expr, log)) {
        m_status->setText(log.isEmpty() ? tr("Invalid expression")
                                        : tr("Invalid expression") + QStringLiteral(": ") +
                                              log.join(QLatin1Char('\n')));
        return;
    }
    // (Feusz) refused rather than made empty
    const auto hp = std::make_shared<HistogramParams>();
    hp->expr = p.expr;
    hp->binparams = p.binparams;
    hp->binmanual = p.binmanual;
    hp->method = p.method;
    hp->cumulative = p.cumulative;
    hp->errors = p.errors;
    log.clear();
    DatasetHistoValues(hp).compute(*m_doc, log);
    if (!log.isEmpty()) {
        m_status->setText(tr("Invalid parameters: %1").arg(log.join(QLatin1Char('\n'))));
        return;
    }
    try {
        CommandInterface ci(*m_doc);
        ci.CreateHistogram(p.expr, p.outBins, p.out, p.binparams, p.binmanual, p.method,
                           p.cumulative, p.errors);
    } catch (const Error& e) {
        m_status->setText(tr("Invalid parameters: %1").arg(e.message()));
        return;
    }
    m_status->setText(tr("Created datasets \"%1\" and \"%2\"").arg(p.outBins, p.out));
}

} // namespace feusz::app
