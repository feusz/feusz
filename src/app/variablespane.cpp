// SPDX-License-Identifier: GPL-3.0-or-later
#include "variablespane.h"

#include "core/commandinterface.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/parts.h"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

namespace {

// The old constant `name` of the document as a variable; nullopt if it is
// not one value
std::optional<Variable> oldConstant(const Document& doc, const QString& name) {
    if (!isIdentifier(name))
        return std::nullopt;
    for (const auto& [n, value] : doc.customs(CustomKind::Definition))
        if (n == name) {
            Variable v;
            v.value = value.toString();
            if (computeVariable(doc, v).ok)
                return v;
        }
    return std::nullopt;
}

std::optional<Variable> variableNamed(const Document& doc, const QString& name) {
    if (const Variable* v = doc.variable(name))
        return *v;
    return oldConstant(doc, name);
}

} // namespace

VariablesPane::VariablesPane(Document* doc, QWidget* parent) : PartsPane(doc, parent) {
    setObjectName(QStringLiteral("VariablesPane"));
    setEmptyText(tr("A variable is one value with a name, such as a constant, a sample's name or "
                    "mean(y). Expressions, labels and settings that use it follow it.\n\n“New” "
                    "makes one."));
    m_kind = new QComboBox(this);
    m_kind->setObjectName(QStringLiteral("VariableKind"));
    m_kind->addItem(tr("Number"), QStringLiteral("number"));
    m_kind->addItem(tr("Text"), QStringLiteral("text"));
    m_kind->addItem(tr("Date and time"), QStringLiteral("date"));
    editorForm()->addRow(tr("Kind"), m_kind);
    m_value = new QLineEdit(this);
    m_value->setObjectName(QStringLiteral("VariableValue"));
    editorForm()->addRow(tr("Value"), m_value);
    m_error = new QLineEdit(this);
    m_error->setObjectName(QStringLiteral("VariableError"));
    m_error->setPlaceholderText(tr("carried from what the value uses"));
    editorForm()->addRow(tr("Error (±)"), m_error);
    m_format = new QComboBox(this);
    m_format->setObjectName(QStringLiteral("VariableFormat"));
    m_format->setEditable(true);
    m_format->setInsertPolicy(QComboBox::NoInsert);
    m_format->setToolTip(tr("How it is shown in labels, as the number format of an axis"));
    editorForm()->addRow(tr("Format"), m_format);
    addInsertButton(m_value);
    addInsertButton(m_error);
    m_other = new QLabel(this);
    m_other->setWordWrap(true);
    m_other->setText(tr("This definition is not a single value. It is edited as it is in "
                        "Custom definitions."));
    editorLayout()->addWidget(m_other);
    m_custom = new QPushButton(tr("Custom definitions…"), this);
    editorLayout()->addWidget(m_custom, 0, Qt::AlignLeft);
    connect(m_custom, &QPushButton::clicked, this, &VariablesPane::customDefinitionsRequested);

    m_shown = new QLabel(this);
    m_shown->setObjectName(QStringLiteral("VariableShown"));
    m_shown->setWordWrap(true);
    m_shown->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont f = m_shown->font();
    f.setPointSizeF(f.pointSizeF() * 1.6);
    m_shown->setFont(f);
    previewLayout()->addWidget(m_shown);
    previewLayout()->addStretch(1);

    connect(m_kind, &QComboBox::activated, this, &VariablesPane::commit);
    connect(m_value, &QLineEdit::editingFinished, this, &VariablesPane::commit);
    connect(m_error, &QLineEdit::editingFinished, this, &VariablesPane::commit);
    connect(m_format->lineEdit(), &QLineEdit::editingFinished, this, &VariablesPane::commit);
    connect(m_format, &QComboBox::activated, this, &VariablesPane::commit);
    refresh();
}

bool VariablesPane::hasValue() const {
    return !current().isEmpty() && variableNamed(*document(), current());
}

QList<PartsPane::Row> VariablesPane::rows() const {
    const Document& doc = *document();
    QList<Row> out;
    for (const auto& [name, part] : doc.parts())
        if (const auto* v = std::get_if<Variable>(&part)) {
            const auto value = doc.variableValue(name);
            Row r{name, value->ok ? variableText(*value, v->kind, v->format) : QString()};
            if (!value->ok)
                r.problem = value->problem();
            out << r;
        }
    for (const auto& [name, value] : doc.customs(CustomKind::Definition)) {
        if (name.contains(QLatin1Char('(')))
            continue; // (a function)
        if (const auto v = oldConstant(doc, name)) {
            Row r{name, variableText(computeVariable(doc, *v), v->kind, {})};
            r.note = tr("%1 (a constant in Custom definitions)").arg(name);
            out << r;
        } else {
            Row r{name, value.toString()};
            r.group = tr("Other definitions");
            r.editable = false;
            out << r;
        }
    }
    return out;
}

void VariablesPane::load(const QString& name) {
    const Document& doc = *document();
    const std::optional<Variable> v = variableNamed(doc, name);
    const bool other = !name.isEmpty() && !v;
    for (QWidget* w : {static_cast<QWidget*>(m_kind), static_cast<QWidget*>(m_value),
                       static_cast<QWidget*>(m_error), static_cast<QWidget*>(m_format)})
        editorForm()->setRowVisible(w, v.has_value());
    m_other->setVisible(other);
    m_custom->setVisible(other);
    nameEdit()->setEnabled(!other);
    m_shown->clear();
    if (!v)
        return;
    // (an operation gives it: only its format is the user's)
    const bool made = !v->from.isEmpty();
    using Kind = Variable::Kind;
    m_kind->setCurrentIndex(m_kind->findData(variableKindName(v->kind)));
    editorForm()->setRowVisible(m_kind, !made);
    editorForm()->setRowVisible(m_value, !made);
    editorForm()->setRowVisible(m_error, !made && v->kind == Kind::Number);
    editorForm()->setRowVisible(m_format, v->kind != Kind::Text);
    // (not under the user's hands: another change may come while typing)
    const auto put = [](QLineEdit* e, const QString& text) {
        if (!e->hasFocus() || !e->isModified())
            e->setText(text);
    };
    put(m_value, v->value);
    put(m_error, v->error);
    m_value->setPlaceholderText(v->kind == Kind::Date ? tr("2026-12-25T09:30, or an expression")
                                : v->kind == Kind::Text
                                    ? tr("a text; %{{ a }}% shows variable a")
                                    : tr("a number, or an expression such as mean(y)"));
    const QStringList formats =
        v->kind == Kind::Date
            ? QStringList{QString(), QStringLiteral("%VDY-%VDm-%VDd"),
                          QStringLiteral("%VDH:%VDM:%VDS"), QStringLiteral("%VDY-%VDm-%VDd %VDH:%VDM")}
            : QStringList{QString(), QStringLiteral("%.3g"), QStringLiteral("%.2f"),
                          QStringLiteral("%.2e"), QStringLiteral("%.3Vg"), QStringLiteral("%VE")};
    if (!m_format->lineEdit()->hasFocus() || !m_format->lineEdit()->isModified()) {
        m_format->clear();
        m_format->addItems(formats);
        m_format->lineEdit()->setPlaceholderText(v->kind == Kind::Date ? tr("ISO date")
                                                                       : tr("as its error allows"));
        m_format->setEditText(v->format);
        m_format->lineEdit()->setModified(false);
    }
    const auto kept = doc.variableValue(name);
    const VariableValue value = kept ? *kept : computeVariable(doc, *v);
    if (value.ok)
        m_shown->setText(variableText(value, v->kind, v->format));
    else
        showProblem(value.problem());
}

void VariablesPane::commit() {
    Document& doc = *document();
    const QString name = current();
    const std::optional<Variable> old = variableNamed(doc, name);
    if (!old)
        return;
    Variable v = *old;
    v.kind = variableKind(m_kind->currentData().toString());
    v.value = m_value->text();
    v.error = v.kind == Variable::Kind::Number ? m_error->text() : QString();
    v.format = m_format->currentText().trimmed();
    if (v.kind != old->kind)
        v.format.clear();
    for (QLineEdit* e : {m_value, m_error, m_format->lineEdit()})
        e->setModified(false);
    if (v == *old)
        return;
    attempt([&] {
        if (const Analysis* op = doc.analysis(v.from)) {
            Analysis a = *op;
            a.formats[name.mid(v.from.size() + 1)] = v.format;
            doc.applyOperation(OperationPartsSet::one(v.from, a));
            return;
        }
        if (!doc.variable(name)) {
            // an old constant stays one while it can be written as one
            Variable plain;
            plain.value = v.value;
            CustomList list = doc.customs(CustomKind::Definition);
            for (auto& d : list)
                if (d.first == name)
                    d.second = v.value;
            // (it cannot use datasets and variables, only definitions)
            const QStringList inputs = expressionInputs(doc, v.value);
            const bool datasets = std::any_of(inputs.begin(), inputs.end(), [&](const QString& n) {
                return doc.nameTaken(n);
            });
            if (v == plain && !datasets && !v.value.trimmed().isEmpty()) {
                doc.applyOperation(
                    std::make_unique<OperationCustomsSet>(CustomKind::Definition, std::move(list)));
                return;
            }
        }
        doc.applyOperation(std::make_unique<OperationPartsSet>(definitionsToParts(doc, name, v)));
    });
}

QString VariablesPane::create() {
    const QString name = uniquePartName(*document(), QStringLiteral("a"));
    Variable v;
    v.value = QStringLiteral("0");
    document()->applyOperation(OperationPartsSet::one(name, v));
    return name;
}

void VariablesPane::copy(const QString& name, const QString& copy) {
    if (auto v = variableNamed(*document(), name)) {
        if (!v->from.isEmpty()) {
            // (a variable of its own, worth the same)
            v->value = partReference(name);
            v->from.clear();
        }
        document()->applyOperation(OperationPartsSet::one(copy, *v));
    }
}

void VariablesPane::remove(const QString& name) {
    CommandInterface ci(*document());
    if (document()->part(name))
        ci.RemovePart(name);
    else
        ci.RemoveCustom(name);
}

void VariablesPane::rename(const QString& from, const QString& to) {
    renamePart(*document(), from, to);
}

} // namespace feusz::app
