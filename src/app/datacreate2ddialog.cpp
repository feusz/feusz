// SPDX-License-Identifier: GPL-3.0-or-later
#include "datacreate2ddialog.h"
#include "datasetpicker.h"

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
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QTimer>
#include <QVBoxLayout>

#include <optional>

namespace feusz::app {

namespace {

// Veusz checkGetStep(): "min:max:step"
std::optional<PyTuple> step(const QString& text) {
    const QStringList parts = text.split(QLatin1Char(':'));
    if (parts.size() != 3)
        return std::nullopt;
    QVariantList v;
    for (const QString& p : parts) {
        const auto d = pyFloatFromString(p);
        if (!d)
            return std::nullopt;
        v << *d;
    }
    return PyTuple{v};
}

// Veusz utils.populateCombo(): the items, keeping the text entered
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

DatasetPicker* editableCombo(Document* doc, const QString& objectName, QWidget* parent) {
    auto* c = new DatasetPicker(doc, parent);
    c->setObjectName(objectName);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

QString pyG(double v) {
    return QString::asprintf("%g", v);
}

} // namespace

DataCreate2DDialog::DataCreate2DDialog(Document* doc, QWidget* parent)
    : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("DataCreate2DDialog"));
    setWindowTitle(tr("Create 2D dataset"));

    m_name = editableCombo(doc, QStringLiteral("NameEdit"), this);
    auto* nameLabel = new QLabel(tr("&Name"), this);
    nameLabel->setBuddy(m_name);
    auto* nameRow = new QHBoxLayout;
    nameRow->addWidget(nameLabel);
    nameRow->addWidget(m_name, 1);

    auto* methods = new QGroupBox(tr("Method of creating dataset"), this);
    m_modes = {new QRadioButton(tr("From x, y and z values based on &1D datasets or expressions"),
                                methods),
               new QRadioButton(tr("From expression based on existing &2D datasets"), methods),
               new QRadioButton(tr("From &function of x and y"), methods)};
    m_modes[XYZExpr]->setObjectName(QStringLiteral("FromXYZExpr"));
    m_modes[TwoDExpr]->setObjectName(QStringLiteral("From2DExpr"));
    m_modes[XYFunc]->setObjectName(QStringLiteral("FromXYFunc"));
    auto* ml = new QVBoxLayout(methods);
    for (QRadioButton* r : m_modes)
        ml->addWidget(r);

    auto* values = new QGroupBox(tr("Values"), this);
    auto* help = new QLabel(tr("Enter range of values in form min:max:step or expression"), values);
    help->setWordWrap(true);
    m_x = editableCombo(doc, QStringLiteral("XExpr"), values);
    m_y = editableCombo(doc, QStringLiteral("YExpr"), values);
    m_z = editableCombo(doc, QStringLiteral("ZExpr"), values);
    auto* grid = new QGridLayout;
    const QString labels[] = {tr("&X expression or range"), tr("&Y expression or range"),
                              tr("&Z expression")};
    QComboBox* combos[] = {m_x, m_y, m_z};
    for (int i = 0; i < 3; ++i) {
        auto* l = new QLabel(labels[i], values);
        l->setBuddy(combos[i]);
        grid->addWidget(l, i, 0);
        grid->addWidget(combos[i], i, 1);
    }
    m_link = new QCheckBox(tr("&Link this dataset to these expressions"), values);
    m_link->setObjectName(QStringLiteral("LinkCheck"));
    m_link->setChecked(true);
    auto* vl = new QVBoxLayout(values);
    vl->addWidget(help);
    vl->addLayout(grid);
    vl->addWidget(m_link);

    m_notify = new QLabel(this);
    m_notify->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    m_create = buttons->addButton(tr("C&reate"), QDialogButtonBox::ApplyRole);
    m_create->setObjectName(QStringLiteral("CreateButton"));
    connect(m_create, &QPushButton::clicked, this, &DataCreate2DDialog::create);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(nameRow);
    layout->addWidget(methods);
    layout->addWidget(values);
    layout->addWidget(m_notify);
    layout->addWidget(buttons);

    for (QRadioButton* r : m_modes)
        connect(r, &QRadioButton::toggled, this, [this](bool checked) {
            if (checked) {
                updateDatasetLists();
                updateButtons();
            }
        });
    connect(m_doc, &Document::changed, this, &DataCreate2DDialog::updateDatasetLists);
    for (QComboBox* c : {m_name, m_x, m_y, m_z})
        connect(c, &QComboBox::editTextChanged, this, &DataCreate2DDialog::updateButtons);
    m_modes[XYZExpr]->setChecked(true);
    updateButtons();
}

DataCreate2DDialog::~DataCreate2DDialog() = default;

DataCreate2DDialog::Mode DataCreate2DDialog::mode() const {
    for (int i = 0; i < 3; ++i)
        if (m_modes[size_t(i)]->isChecked())
            return Mode(i);
    return XYZExpr;
}

void DataCreate2DDialog::updateDatasetLists() {
    // Veusz updateDatasetLists(): the numeric 1D and 2D datasets, as
    // they would be written in expressions
    QStringList oned, twod, names;
    for (const auto& [name, entry] : m_doc->datasets()) {
        if (entry.dataset->dataType() != QLatin1String("numeric"))
            continue;
        const QString escaped =
            isIdentifier(name) ? name : QLatin1Char('`') + name + QLatin1Char('`');
        if (entry.dataset->dimensions() == 1)
            oned << escaped;
        else if (entry.dataset->dimensions() == 2) {
            twod << escaped;
            names << name;
        }
    }
    populate(m_name, names);
    const Mode m = mode();
    for (auto* picker : {m_name, m_x, m_y, m_z}) {
        const int dims = picker == m_name || m == TwoDExpr ? 2 : 1;
        picker->setFilter([dims](const Dataset& ds) {
            return ds.dimensions() == dims && ds.dataType() == QLatin1String("numeric");
        });
        picker->setForExpressions(picker != m_name);
        picker->setTreeEnabled(picker == m_name || m != XYFunc);
    }
    m_x->setEnabled(m != TwoDExpr);
    m_y->setEnabled(m != TwoDExpr);
    if (m == XYZExpr) {
        for (QComboBox* c : {m_x, m_y, m_z})
            populate(c, oned);
    } else if (m == TwoDExpr) {
        populate(m_z, twod);
    } else {
        // examples
        populate(m_x, {QStringLiteral("0:10:0.1")});
        populate(m_y, {QStringLiteral("0:10:0.1")});
        populate(m_z, {QStringLiteral("x+y")});
    }
}

void DataCreate2DDialog::updateButtons() {
    // Veusz enableDisableCreate()
    const QString x = m_x->currentText().trimmed(), y = m_y->currentText().trimmed();
    bool disable =
        m_name->currentText().trimmed().isEmpty() || m_z->currentText().trimmed().isEmpty();
    if (mode() == XYZExpr)
        disable = disable || x.isEmpty() || y.isEmpty();
    else if (mode() == XYFunc)
        disable = disable || !step(x) || !step(y);
    m_create->setDisabled(disable);
}

bool DataCreate2DDialog::canReEdit(const Document& doc, const QString& name) {
    const Dataset* ds = doc.dataset(name).get();
    return dynamic_cast<const Dataset2DXYZExpression*>(ds) ||
           dynamic_cast<const Dataset2DExpression*>(ds) || dynamic_cast<const Dataset2DXYFunc*>(ds);
}

bool DataCreate2DDialog::reEdit(const QString& name) {
    const auto ds = m_doc->dataset(name);
    if (!canReEdit(*m_doc, name))
        return false;
    m_name->setEditText(name);
    m_link->setChecked(true);
    if (const auto* d = dynamic_cast<const Dataset2DXYZExpression*>(ds.get())) {
        m_modes[XYZExpr]->click();
        m_x->setEditText(d->exprX());
        m_y->setEditText(d->exprY());
        m_z->setEditText(d->exprZ());
    } else if (const auto* e = dynamic_cast<const Dataset2DExpression*>(ds.get())) {
        m_modes[TwoDExpr]->click();
        m_x->clearEditText();
        m_y->clearEditText();
        m_z->setEditText(e->expr());
    } else if (const auto* f = dynamic_cast<const Dataset2DXYFunc*>(ds.get())) {
        m_modes[XYFunc]->click();
        for (auto [combo, steps] : {std::pair(m_x, &f->xstep()), std::pair(m_y, &f->ystep())}) {
            QVariantList v;
            pySequence(*steps, &v);
            QStringList t;
            for (const QVariant& s : v)
                t << pyG(s.toDouble());
            combo->setEditText(t.join(QLatin1Char(':')));
        }
        m_z->setEditText(f->expr());
    }
    return true;
}

void DataCreate2DDialog::create() {
    // Veusz createButtonClickedSlot()
    const QString name = m_name->currentText().trimmed();
    const QString x = m_x->currentText().trimmed(), y = m_y->currentText().trimmed();
    const QString z = m_z->currentText().trimmed();
    QString message;
    try {
        std::shared_ptr<const DerivedDataset> ds;
        QString descr;
        if (mode() == XYZExpr) {
            ds = std::make_shared<Dataset2DXYZExpression>(x, y, z);
            descr = tr("create 2D dataset from x, y and z expressions");
        } else if (mode() == TwoDExpr) {
            ds = std::make_shared<Dataset2DExpression>(z);
            descr = tr("create 2D dataset from expression");
        } else {
            const auto xs = step(x), ys = step(y);
            if (!xs || !ys)
                throw Error(QString());
            ds = std::make_shared<Dataset2DXYFunc>(QVariant::fromValue(*xs),
                                                   QVariant::fromValue(*ys), z);
            descr = tr("create 2D dataset from function of x and y");
        }
        // Veusz validateExpression(): evaluated, and not empty
        QStringList log;
        const auto values = std::dynamic_pointer_cast<const Dataset2D>(ds->compute(*m_doc, log));
        if (!values || values->rowCount() == 0 || values->columnCount() == 0)
            throw Error(log.value(0));
        std::shared_ptr<const Dataset> stored = ds;
        if (!m_link->isChecked())
            stored = values;
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(
            OperationDatasetsSet::Datasets{{name, stored}}, descr));
        message = tr("Created dataset '%1'").arg(name);
    } catch (const Error& e) {
        message = tr("Failed to create dataset '%1'").arg(name);
        if (!e.message().isEmpty())
            message += QStringLiteral(" (%1)").arg(e.message());
    }
    m_notify->setText(message);
    QTimer::singleShot(4000, m_notify, &QLabel::clear);
}

} // namespace feusz::app
