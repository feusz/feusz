// SPDX-License-Identifier: GPL-3.0-or-later
#include "plotdatadialog.h"

#include "core/dataset.h"
#include "core/document.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QListWidget>
#include <QPushButton>

namespace feusz::app {

PlotDataDialog::PlotDataDialog(Document* doc, const QStringList& chosen, const QStringList& graphs,
                               const QString& graph, QWidget* parent)
    : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("PlotDataDialog"));
    setWindowTitle(tr("Plot Datasets"));
    auto* form = new QFormLayout(this);
    m_x = new QComboBox(this);
    m_x->setObjectName(QStringLiteral("PlotX"));
    m_x->addItem(tr("(number of the row)"), QString());
    m_y = new QListWidget(this);
    m_y->setObjectName(QStringLiteral("PlotY"));
    QStringList lines; // (those of the chosen that can be x)
    for (const auto& [name, entry] : doc->datasets()) {
        const auto ds = doc->evaluated(name);
        if (!ds || ds->dimensions() > 2)
            continue;
        const bool line = ds->dimensions() == 1;
        if (line)
            m_x->addItem(name, name);
        if (line && ds->dataType() == QLatin1String("text"))
            continue; // (names of points: x only)
        auto* item = new QListWidgetItem(line ? name : tr("%1 (an image)").arg(name), m_y);
        item->setData(Qt::UserRole, name);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
    }
    for (const QString& name : chosen)
        if (m_x->findData(name) > 0)
            lines << name;
    const QString first = lines.size() > 1 ? lines.first() : QString();
    m_x->setCurrentIndex(std::max(m_x->findData(first), 0));
    for (int i = 0; i < m_y->count(); ++i)
        if (const QString n = m_y->item(i)->data(Qt::UserRole).toString();
            chosen.contains(n) && n != first) {
            m_y->item(i)->setCheckState(Qt::Checked);
            m_y->scrollToItem(m_y->item(i));
        }
    m_graph = new QComboBox(this);
    m_graph->setObjectName(QStringLiteral("PlotInto"));
    for (const QString& g : graphs)
        m_graph->addItem(g.mid(1).replace(QLatin1Char('/'), QStringLiteral(" / ")), g);
    m_graph->addItem(tr("A new page"), QString());
    m_graph->setCurrentIndex(graph.isEmpty() ? m_graph->count() - 1 : m_graph->findData(graph));
    form->addRow(tr("X data"), m_x);
    form->addRow(tr("Y data"), m_y);
    form->addRow(tr("Into"), m_graph);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_ok = buttons->addButton(tr("Plot"), QDialogButtonBox::AcceptRole);
    m_ok->setObjectName(QStringLiteral("PlotOk"));
    m_ok->setDefault(true);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_y, &QListWidget::itemChanged, this, &PlotDataDialog::update);
    update();
}

QString PlotDataDialog::x() const { return m_x->currentData().toString(); }

QStringList PlotDataDialog::y() const {
    QStringList out;
    for (int i = 0; i < m_y->count(); ++i)
        if (m_y->item(i)->checkState() == Qt::Checked)
            out << m_y->item(i)->data(Qt::UserRole).toString();
    return out;
}

QString PlotDataDialog::graph() const { return m_graph->currentData().toString(); }

void PlotDataDialog::update() { m_ok->setEnabled(!y().isEmpty()); }

} // namespace feusz::app
