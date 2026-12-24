// SPDX-License-Identifier: GPL-3.0-or-later
#include "filterdialog.h"

#include "core/commandinterface.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "databrowser.h"
#include "datasetpicker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace feusz::app {

namespace {

QComboBox* editableCombo(const QString& objectName, QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->setObjectName(objectName);
    c->setEditable(true);
    c->setInsertPolicy(QComboBox::NoInsert);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

} // namespace

FilterDialog::FilterDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("FilterDialog"));
    setWindowTitle(tr("Filter data"));

    auto* filtering = new QGroupBox(tr("Filtering"), this);
    auto* expr = new DatasetPicker(doc, filtering);
    expr->setObjectName(QStringLiteral("FilterExpr"));
    expr->setForExpressions(true);
    expr->updateCompleter();
    connect(doc, &Document::changed, expr, &DatasetPicker::updateCompleter);
    m_expr = expr;
    m_expr->setToolTip(tr("Expression to filter datasets, e.g. ((x<3) | (x>10)) & (y>2)"));
    m_invert = new QCheckBox(filtering);
    m_invert->setObjectName(QStringLiteral("Invert"));
    m_invert->setToolTip(tr("Logical not of filter expression"));
    m_replaceBlanks = new QCheckBox(filtering);
    m_replaceBlanks->setObjectName(QStringLiteral("ReplaceBlanks"));
    m_replaceBlanks->setToolTip(
        tr("Do not remove filtered values, but replace with blanks or NaN (not a number) values"));
    m_prefix = editableCombo(QStringLiteral("Prefix"), filtering);
    m_prefix->setToolTip(tr("Prefix to prepend to each output dataset name"));
    m_suffix = editableCombo(QStringLiteral("Suffix"), filtering);
    m_suffix->setToolTip(tr("Suffix to add to each output dataset name"));
    auto* grid = new QGridLayout(filtering);
    const QString labels[] = {tr("Filter &expression"), tr("&Invert filter"),
                              tr("&Replace filtered"), tr("Output &prefix"), tr("Output &suffix")};
    QWidget* fields[] = {m_expr, m_invert, m_replaceBlanks, m_prefix, m_suffix};
    for (int i = 0; i < 5; ++i) {
        auto* l = new QLabel(labels[i], filtering);
        l->setBuddy(fields[i]);
        grid->addWidget(l, i, 0);
        grid->addWidget(fields[i], i, 1);
    }

    auto* group = new QGroupBox(tr("Datasets to filter"), this);
    m_datasets = new DataBrowser(m_doc, group, true);
    m_datasets->setObjectName(QStringLiteral("FilterDatasets"));
    auto* gl = new QVBoxLayout(group);
    gl->addWidget(m_datasets);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Apply | QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &FilterDialog::apply);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this,
            &FilterDialog::reset);
    QPushButton* operation = buttons->addButton(tr("As operation"), QDialogButtonBox::ActionRole);
    operation->setObjectName(QStringLiteral("AsOperation"));
    operation->setAutoDefault(false);
    operation->setToolTip(tr("Make an operation of the Analysis mode instead"));
    connect(operation, &QPushButton::clicked, this, &FilterDialog::makeOperation);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(filtering);
    layout->addWidget(group, 1);
    layout->addWidget(m_status);
    layout->addWidget(buttons);
}

FilterDialog::~FilterDialog() = default;

void FilterDialog::status(const QString& text) {
    // Veusz updateStatus()
    QTimer::singleShot(4000, m_status, &QLabel::clear);
    m_status->setText(text);
}

void FilterDialog::apply() {
    // Veusz applyClicked()
    const QString prefix = m_prefix->currentText().trimmed();
    const QString suffix = m_suffix->currentText().trimmed();
    if (prefix.isEmpty() && suffix.isEmpty()) {
        status(tr("Prefix and/or suffix must be entered"));
        return;
    }
    const QString expr = m_expr->currentText().trimmed();
    if (expr.isEmpty()) {
        status(tr("Enter a valid filter expression"));
        return;
    }
    const QStringList toFilter = m_datasets->checkedNames();
    if (toFilter.isEmpty()) {
        status(tr("Choose at least one dataset to filter"));
        return;
    }
    // Veusz OperationDatasetsFilter.check(): the filter evaluated on each
    // dataset first
    auto params = std::make_shared<FilterParams>();
    params->expr = expr;
    params->datasets = toFilter;
    params->prefix = prefix;
    params->suffix = suffix;
    params->invert = m_invert->isChecked();
    params->replaceblanks = m_replaceBlanks->isChecked();
    QStringList log;
    for (const QString& name : toFilter) {
        QStringList one;
        DatasetFiltered(params, name, m_doc->dataset(name)->dataType()).compute(*m_doc, one);
        for (const QString& line : one)
            if (!log.contains(line))
                log << line;
    }
    if (!log.isEmpty()) {
        status(log.join(QLatin1Char('\n')));
        return;
    }
    try {
        CommandInterface ci(*m_doc);
        ci.FilterDatasets(expr, toFilter, prefix, suffix, params->invert, params->replaceblanks);
    } catch (const Error& e) {
        status(e.message());
        return;
    }
    status(tr("Filtered %1 datasets").arg(toFilter.size()));
}

void FilterDialog::makeOperation() {
    QVariantList datasets;
    for (const QString& n : m_datasets->checkedNames())
        datasets << n;
    emit operationRequested(QStringLiteral("Filter"),
                            {{QStringLiteral("expr"), m_expr->currentText().trimmed()},
                             {QStringLiteral("datasets"), datasets},
                             {QStringLiteral("invert"), m_invert->isChecked()},
                             {QStringLiteral("replaceblanks"), m_replaceBlanks->isChecked()}});
    close();
}

void FilterDialog::reset() {
    // Veusz resetClicked()
    for (QComboBox* c : {m_expr, m_prefix, m_suffix})
        c->setEditText(QString());
    m_datasets->setCheckedNames({});
    m_invert->setChecked(false);
    m_replaceBlanks->setChecked(false);
    status(tr("Dialog reset"));
}

bool FilterDialog::canReEdit(const Document& doc, const QString& name) {
    return dynamic_cast<const DatasetFiltered*>(doc.dataset(name).get()) != nullptr;
}

bool FilterDialog::reEdit(const QString& name) {
    // Veusz reEditDialog()
    const auto* f = dynamic_cast<const DatasetFiltered*>(m_doc->dataset(name).get());
    if (!f)
        return false;
    const FilterParams& p = *f->params();
    m_expr->setEditText(p.expr);
    m_prefix->setEditText(p.prefix);
    m_suffix->setEditText(p.suffix);
    m_invert->setChecked(p.invert);
    m_replaceBlanks->setChecked(p.replaceblanks);
    QStringList existing;
    for (const QString& d : p.datasets)
        if (m_doc->dataset(d))
            existing << d;
    m_datasets->setCheckedNames(existing);
    return true;
}

} // namespace feusz::app
