// SPDX-License-Identifier: GPL-3.0-or-later
#include "datacreatedialog.h"
#include "datasetpicker.h"

#include "core/datapath.h"
#include "core/dataset.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/simpleread.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace feusz::app {

namespace {

// Veusz HistoryCombo: editable, offering what was entered before (in
// this dialog: Feusz keeps no settings between sessions yet)
QComboBox* historyCombo(const QString& objectName, QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->setObjectName(objectName);
    c->setEditable(true);
    c->setInsertPolicy(QComboBox::NoInsert);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

void remember(QComboBox* c) {
    const QString text = c->currentText();
    if (text.isEmpty())
        return;
    const QSignalBlocker block(c);
    if (const int i = c->findText(text); i >= 0)
        c->removeItem(i);
    c->insertItem(0, text);
    c->setCurrentIndex(0);
}

bool acceptable(const QComboBox* c) {
    return c->lineEdit()->hasAcceptableInput();
}

// Python "%g"
QString pyG(double v) {
    return QString::asprintf("%g", v);
}

// a failure of creating the dataset, for the user
struct CreateError {
    QString message;
};

// Veusz validateDatasetName(), and (Feusz) the names of folders
bool validDatasetName(const QString& name) {
    return datapath::nameProblem(name).isEmpty();
}

} // namespace

DataCreateDialog::DataCreateDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("DataCreateDialog"));
    setWindowTitle(tr("Create dataset"));

    auto* namePicker = new DatasetPicker(doc, this);
    namePicker->setObjectName(QStringLiteral("NameEdit"));
    namePicker->setFilter([](const Dataset& ds) { return ds.dimensions() == 1; });
    namePicker->updateCompleter();
    connect(doc, &Document::changed, namePicker, &DatasetPicker::updateCompleter);
    m_name = namePicker;
    auto* nameLabel = new QLabel(tr("&Name"), this);
    nameLabel->setBuddy(m_name);
    auto* nameRow = new QHBoxLayout;
    nameRow->addWidget(nameLabel);
    nameRow->addWidget(m_name, 1);

    // the method of creating the dataset
    auto* methodGroup = new QGroupBox(tr("Method of creating dataset"), this);
    m_methods = {new QRadioButton(tr("&Value or range"), methodGroup),
                 new QRadioButton(tr("&Parametric (as an expression of t)"), methodGroup),
                 new QRadioButton(tr("&Expression using existing datasets"), methodGroup)};
    m_methods[Value]->setObjectName(QStringLiteral("ValueRadio"));
    m_methods[Parametric]->setObjectName(QStringLiteral("ParametricRadio"));
    m_methods[Expression]->setObjectName(QStringLiteral("ExpressionRadio"));
    m_numSteps = historyCombo(QStringLiteral("NumSteps"), methodGroup);
    m_tStart = historyCombo(QStringLiteral("TStart"), methodGroup);
    m_tEnd = historyCombo(QStringLiteral("TEnd"), methodGroup);
    m_tSteps = historyCombo(QStringLiteral("TSteps"), methodGroup);
    m_numSteps->setValidator(new QIntValidator(1, 99999999, this));
    m_tStart->setValidator(new QDoubleValidator(this));
    m_tEnd->setValidator(new QDoubleValidator(this));
    m_tSteps->setValidator(new QIntValidator(1, 99999999, this));
    auto* ml = new QVBoxLayout(methodGroup);
    ml->addWidget(m_methods[Value]);
    auto* stepsRow = new QHBoxLayout;
    stepsRow->addWidget(new QLabel(tr("Number of steps"), methodGroup));
    stepsRow->addWidget(m_numSteps, 1);
    ml->addLayout(stepsRow);
    ml->addWidget(m_methods[Parametric]);
    auto* tRow = new QHBoxLayout;
    tRow->addWidget(new QLabel(tr("t ="), methodGroup));
    tRow->addWidget(m_tStart, 1);
    tRow->addWidget(new QLabel(tr("to"), methodGroup));
    tRow->addWidget(m_tEnd, 1);
    tRow->addWidget(new QLabel(tr("in"), methodGroup));
    tRow->addWidget(m_tSteps, 1);
    tRow->addWidget(new QLabel(tr("steps (inclusive)"), methodGroup));
    ml->addLayout(tRow);
    ml->addWidget(m_methods[Expression]);

    // the values or expressions
    auto* valuesGroup = new QGroupBox(tr("Dataset values or expressions"), this);
    m_helpers = {
        new QLabel(tr("Enter constant values here, leave blank if appropriate, or enter an "
                      "inclusive range, e.g. 1:10"),
                   valuesGroup),
        new QLabel(tr("Enter expressions as a function of t, or leave blank"), valuesGroup),
        new QLabel(tr("Enter expressions as a function of other datasets. Append suffixes "
                      "_data, _serr, _nerr and _perr to access different parts of datasets. "
                      "If a dataset name contains punctuation or spaces, surround the name "
                      "with backticks (`)."),
                   valuesGroup)};
    for (QLabel* l : m_helpers)
        l->setWordWrap(true);
    const QString partNames[] = {QStringLiteral("Value"), QStringLiteral("SymError"),
                                 QStringLiteral("PosError"), QStringLiteral("NegError")};
    const QString partLabels[] = {tr("V&alue"), tr("&Symmetric error"), tr("P&ositive error"),
                                  tr("Ne&gative error")};
    auto* grid = new QGridLayout;
    for (int i = 0; i < 4; ++i) {
        auto* picker = new DatasetPicker(doc, valuesGroup);
        picker->setObjectName(partNames[i]);
        picker->setForExpressions(true);
        picker->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_parts[size_t(i)] = picker;
        auto* label = new QLabel(partLabels[i], valuesGroup);
        label->setBuddy(m_parts[size_t(i)]);
        grid->addWidget(label, i, 0);
        grid->addWidget(m_parts[size_t(i)], i, 1);
    }
    m_link = new QCheckBox(tr("&Link this dataset to these expressions"), valuesGroup);
    m_link->setObjectName(QStringLiteral("LinkCheck"));
    m_link->setChecked(true);
    auto* vl = new QVBoxLayout(valuesGroup);
    for (QLabel* l : m_helpers)
        vl->addWidget(l);
    vl->addLayout(grid);
    vl->addWidget(m_link);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close | QDialogButtonBox::Reset, this);
    m_create = buttons->addButton(tr("C&reate"), QDialogButtonBox::ApplyRole);
    m_create->setObjectName(QStringLiteral("CreateButton"));
    m_replace = buttons->addButton(tr("&Replace"), QDialogButtonBox::ApplyRole);
    m_replace->setObjectName(QStringLiteral("ReplaceButton"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(buttons->button(QDialogButtonBox::Reset), &QPushButton::clicked, this,
            &DataCreateDialog::reset);
    connect(m_create, &QPushButton::clicked, this, &DataCreateDialog::create);
    connect(m_replace, &QPushButton::clicked, this, &DataCreateDialog::create);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(nameRow);
    layout->addWidget(methodGroup);
    layout->addWidget(valuesGroup);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    for (QRadioButton* r : m_methods)
        connect(r, &QRadioButton::clicked, this, &DataCreateDialog::methodChanged);
    for (QComboBox* c : {m_numSteps, m_tStart, m_tEnd, m_tSteps, m_name, m_parts[0]})
        connect(c, &QComboBox::editTextChanged, this, &DataCreateDialog::updateButtons);
    // Veusz datasetSelected(): a name chosen from the list is re-edited
    connect(m_name, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0)
            reEdit(m_name->currentText());
    });
    connect(m_doc, &Document::changed, this, &DataCreateDialog::updateButtons);

    m_methods[Value]->setChecked(true);
    methodChanged();
}

DataCreateDialog::~DataCreateDialog() = default;

DataCreateDialog::Method DataCreateDialog::method() const {
    for (int i = 0; i < 3; ++i)
        if (m_methods[size_t(i)]->isChecked())
            return Method(i);
    return Value;
}

void DataCreateDialog::methodChanged() {
    // Veusz slotMethodChanged()
    const Method m = method();
    for (int i = 0; i < 3; ++i)
        m_helpers[size_t(i)]->setVisible(i == m);
    m_numSteps->setEnabled(m == Value);
    for (auto* part : m_parts)
        static_cast<DatasetPicker*>(part)->setTreeEnabled(m != Value);
    for (QComboBox* c : {m_tStart, m_tEnd, m_tSteps})
        c->setEnabled(m == Parametric);
    updateButtons();
}

void DataCreateDialog::updateButtons() {
    // Veusz editsEditSlot(): Create or Replace, enabled when the inputs
    // can be used
    const QString name = m_name->currentText();
    const bool exists = m_doc->datasets().count(name) > 0;
    bool ok = true;
    if (method() == Value)
        ok = acceptable(m_numSteps);
    else if (method() == Parametric)
        ok = acceptable(m_tStart) && acceptable(m_tEnd) && acceptable(m_tSteps);
    if (m_parts[0]->currentText().isEmpty())
        ok = false;
    m_create->setVisible(!exists);
    m_replace->setVisible(exists);
    const bool enabled = validDatasetName(name) && ok;
    m_create->setEnabled(enabled);
    m_replace->setEnabled(enabled);
}

void DataCreateDialog::reset() {
    // Veusz resetButtonClicked()
    for (QComboBox* c : {m_parts[0], m_parts[1], m_parts[2], m_parts[3], m_numSteps, m_tStart,
                         m_tEnd, m_tSteps, m_name})
        c->setEditText(QString());
    m_link->setChecked(true);
    m_methods[Value]->click();
}

bool DataCreateDialog::canReEdit(const Document& doc, const QString& name) {
    const auto ds = doc.dataset(name);
    return dynamic_cast<const DatasetExpression*>(ds.get()) ||
           dynamic_cast<const DatasetRange*>(ds.get());
}

bool DataCreateDialog::reEdit(const QString& name) {
    const auto ds = m_doc->dataset(name);
    if (const auto* x = dynamic_cast<const DatasetExpression*>(ds.get())) {
        QVariantList p;
        if (pySequence(x->parametric(), &p) && p.size() == 3) {
            m_methods[Parametric]->click();
            // (in the user's language, as they are typed and read)
            QLocale locale;
            locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
            for (const auto& [box, value] : {std::pair{m_tStart, p[0]}, std::pair{m_tEnd, p[1]}})
                box->setEditText(
                    locale.toString(value.toDouble(), 'g', QLocale::FloatingPointShortest));
            m_tSteps->setEditText(QString::number(p[2].toLongLong()));
        } else {
            m_methods[Expression]->click();
        }
        m_name->setEditText(name);
        const QString* parts[] = {&x->parts().data, &x->parts().serr, &x->parts().perr,
                                  &x->parts().nerr};
        for (int i = 0; i < 4; ++i)
            m_parts[size_t(i)]->setEditText(*parts[i]);
        return true;
    }
    if (const auto* r = dynamic_cast<const DatasetRange*>(ds.get())) {
        m_methods[Value]->click();
        m_name->setEditText(name);
        // (Veusz leaves the number of steps as it was)
        m_numSteps->setEditText(QString::number(r->numSteps()));
        const QVariant* parts[] = {&r->ranges().data, &r->ranges().serr, &r->ranges().perr,
                                   &r->ranges().nerr};
        for (int i = 0; i < 4; ++i) {
            QVariantList v;
            m_parts[size_t(i)]->setEditText(
                pySequence(*parts[i], &v) && v.size() == 2
                    ? QStringLiteral("%1:%2").arg(pyG(v[0].toDouble()), pyG(v[1].toDouble()))
                    : QString());
        }
        return true;
    }
    return false;
}

void DataCreateDialog::create() {
    // Veusz createButtonClicked()
    const QString name = m_name->currentText();
    const bool exists = m_doc->datasets().count(name) > 0;
    const bool linked = m_link->isChecked();
    QString parts[4]; // data, serr, perr, nerr
    for (int i = 0; i < 4; ++i)
        parts[i] = m_parts[size_t(i)]->currentText().trimmed();
    try {
        std::shared_ptr<const Dataset> ds;
        QString descr;
        if (method() == Value) {
            // Veusz createFromRange(): "a:b" ranges or constants
            QVariant ranges[4];
            for (int i = 0; i < 4; ++i) {
                if (parts[i].isEmpty())
                    continue;
                const QStringList r = parts[i].split(QLatin1Char(':'));
                if (r.size() > 2)
                    throw CreateError{tr("Incorrect range format, use form 1:10")};
                const auto lo = pyFloatFromString(r[0]);
                const auto hi = pyFloatFromString(r.last());
                if (!lo || !hi)
                    throw CreateError{r.size() == 2 ? tr("Invalid number in range")
                                                    : tr("Invalid number")};
                ranges[i] = QVariant::fromValue(PyTuple{{*lo, *hi}});
            }
            auto range = std::make_shared<DatasetRange>(
                m_numSteps->currentText().toInt(),
                DatasetRange::Ranges{ranges[0], ranges[1], ranges[3], ranges[2]});
            ds = range;
            if (!linked)
                ds = std::make_shared<Dataset1D>(range->data(), range->serr(), range->nerr(),
                                                 range->perr());
            descr = tr("create dataset from range");
        } else {
            // Veusz createParametric(), createFromExpression()
            QVariant parametric;
            if (method() == Parametric) {
                bool ok0 = false, ok1 = false;
                const double t0 = QLocale().toDouble(m_tStart->currentText(), &ok0);
                const double t1 = QLocale().toDouble(m_tEnd->currentText(), &ok1);
                if (!ok0 || !ok1)
                    throw CreateError{};
                parametric = QVariant::fromValue(
                    PyTuple{{t0, t1, qlonglong(m_tSteps->currentText().toLongLong())}});
            }
            auto expr = std::make_shared<DatasetExpression>(
                DatasetExpression::Parts{parts[0], parts[1], parts[3], parts[2]}, parametric);
            ds = expr;
            QStringList log;
            const auto values =
                std::dynamic_pointer_cast<const Dataset1D>(expr->compute(*m_doc, log));
            // (Veusz validateExpression(): expressions are checked first;
            // Feusz parametric ones too, instead of an empty dataset)
            if (!log.isEmpty())
                throw CreateError{log.first()};
            if (!linked) {
                if (!values)
                    throw CreateError{log.value(0)};
                ds = std::make_shared<Dataset1D>(values->data(), values->serr(), values->nerr(),
                                                 values->perr());
            }
            descr = method() == Parametric ? tr("create parametric dataset")
                                           : tr("create dataset from expression");
        }
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(
            OperationDatasetsSet::Datasets{{name, ds}}, descr));
        for (QComboBox* c : {m_name, m_parts[0], m_parts[1], m_parts[2], m_parts[3], m_numSteps,
                             m_tStart, m_tEnd, m_tSteps})
            remember(c);
        m_status->setText(exists ? tr("Replaced dataset '%1'").arg(name)
                                 : tr("Created dataset '%1'").arg(name));
    } catch (const CreateError& e) {
        QString status = exists ? tr("Replacement failed") : tr("Creation failed");
        if (!e.message.isEmpty())
            status += QStringLiteral(": ") + e.message;
        m_status->setText(status);
    } catch (const Error& e) {
        QString status = exists ? tr("Replacement failed") : tr("Creation failed");
        if (!e.message().isEmpty())
            status += QStringLiteral(": ") + e.message();
        m_status->setText(status);
    }
}

} // namespace feusz::app
