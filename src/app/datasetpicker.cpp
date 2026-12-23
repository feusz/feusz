// SPDX-License-Identifier: GPL-3.0-or-later
#include "datasetpicker.h"

#include "core/datapath.h"
#include "core/dataset.h"
#include "core/document.h"
#include "core/expression.h"
#include "core/linkedfile.h"

#include <QApplication>
#include <QCheckBox>
#include <QCompleter>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QHBoxLayout>
#include <QScreen>
#include <QStringListModel>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <map>

namespace feusz::app {

namespace {

constexpr int kValueRole = Qt::UserRole;
constexpr int kPickableRole = Qt::UserRole + 1;

} // namespace

DatasetPicker::DatasetPicker(const Document* doc, QWidget* parent)
    : QComboBox(parent), m_doc(doc) {
    setEditable(true);
    setInsertPolicy(QComboBox::NoInsert);
}

DatasetPicker::~DatasetPicker() = default;

void DatasetPicker::setScope(const QString& scope) {
    m_scope = scope;
}

bool DatasetPicker::offered(const QString& key) const {
    if (!m_filter)
        return true;
    const auto ds = m_doc->dataset(key);
    return ds && m_filter(*ds);
}

QStringList DatasetPicker::names() const {
    QStringList out;
    if (!m_doc)
        return out;
    if (m_mode == Mode::Datasets) {
        for (const auto& kv : m_doc->datasets())
            if (datapath::isWithin(kv.first, m_scope) && offered(kv.first))
                out << datapath::reference(kv.first, m_scope);
        out.sort();
        return out;
    }
    // folders: inherited, up, the top level, then the folders (in the
    // scope relative to it, the others from the top level)
    out << QString();
    if (!m_scope.isEmpty() && m_scope != kNoDataScope)
        out << QStringLiteral("..") << QString(datapath::kSeparator);
    QStringList keys;
    for (const auto& kv : m_doc->datasets())
        keys << kv.first;
    for (const QString& f : datapath::folders(keys))
        out << (datapath::isWithin(f, m_scope) ? datapath::reference(f, m_scope)
                                               : QString(datapath::kSeparator) + f);
    return out;
}

void DatasetPicker::updateCompleter() {
    QStringList words = names();
    if (m_doc) {
        QStringList keys;
        for (const auto& kv : m_doc->datasets())
            keys << kv.first;
        // the folders on the way, then (datasets) those outside the scope
        for (const QString& f : datapath::folders(keys)) {
            const QString ref = datapath::isWithin(f, m_scope)
                                    ? datapath::reference(f, m_scope)
                                    : QString(datapath::kSeparator) + f;
            if (m_mode == Mode::Datasets)
                words << ref + datapath::kSeparator;
            else if (!words.contains(ref))
                words << ref;
        }
        if (m_mode == Mode::Datasets)
            for (const QString& k : keys)
                if (!datapath::isWithin(k, m_scope) && offered(k))
                    words << datapath::kSeparator + k;
    }
    words.removeAll(QString());
    words.removeDuplicates();
    auto* completer = new QCompleter(words, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    if (QCompleter* old = lineEdit()->completer(); old && old->parent() == this)
        old->deleteLater();
    setCompleter(completer);
}

QString DatasetPicker::itemValue(const QTreeWidgetItem* item) {
    return item && item->data(0, kPickableRole).toBool() ? item->data(0, kValueRole).toString()
                                                         : QString();
}

namespace {
QString written(const QString& picked, bool expressions) {
    return expressions && !picked.isEmpty() && !isIdentifier(picked)
               ? QLatin1Char('`') + picked + QLatin1Char('`')
               : picked;
}
} // namespace

void DatasetPicker::applySelected() {
    QStringList values;
    // (in the tree's order)
    for (QTreeWidgetItemIterator it(m_tree, QTreeWidgetItemIterator::Selected); *it; ++it)
        if ((*it)->data(0, kPickableRole).toBool())
            values << itemValue(*it);
    if (values.isEmpty())
        return;
    hidePopup();
    if (values.size() == 1) {
        pick(values.front());
        return;
    }
    for (QString& v : values)
        v = written(v, m_expressions);
    emit pickedSeveral(values);
}

void DatasetPicker::pick(const QString& picked) {
    const QString value = written(picked, m_expressions);
    int i = findText(value);
    if (i < 0) {
        addItem(value);
        i = count() - 1;
    }
    setCurrentIndex(i);
    setEditText(value);
    emit activated(i);
    emit textActivated(value);
}

void DatasetPicker::fillTree() {
    m_tree->clear();
    if (!m_doc)
        return;
    const bool whole = m_scope.isEmpty() || m_whole->isChecked();
    const QString root = whole ? QString() : m_scope;
    m_heading->setText(whole ? (m_scope.isEmpty() ? tr("Top level") : tr("Whole document"))
                       : m_scope == kNoDataScope ? tr("No data scope (above the top level)")
                                                 : m_scope + datapath::kSeparator);
    m_whole->setVisible(!m_scope.isEmpty());
    const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
    const bool folders = m_mode == Mode::Folders;
    // a dataset or folder as written in the scope
    auto written = [&](const QString& path) {
        if (m_scope != kNoDataScope && datapath::isWithin(path, m_scope))
            return datapath::reference(path, m_scope);
        return QString(datapath::kSeparator) + path;
    };
    auto pickable = [](QTreeWidgetItem* item, const QString& value) {
        item->setData(0, kValueRole, value);
        item->setData(0, kPickableRole, true);
    };
    if (folders) {
        // (folders: keep the parent's, go up, the top level)
        auto* inherit = new QTreeWidgetItem(m_tree, {tr("(inherited)")});
        pickable(inherit, QString());
        if (!m_scope.isEmpty() && m_scope != kNoDataScope) {
            pickable(new QTreeWidgetItem(m_tree, {QStringLiteral("..")}),
                     QStringLiteral(".."));
            pickable(new QTreeWidgetItem(m_tree, {tr("(top level)")}),
                     QString(datapath::kSeparator));
        }
    }
    QStringList keys;
    for (const auto& kv : m_doc->datasets())
        if (datapath::isWithin(kv.first, root) && (folders || offered(kv.first)))
            keys << kv.first;
    std::map<QString, QTreeWidgetItem*> made;
    std::function<QTreeWidgetItem*(const QString&)> folderItem =
        [&](const QString& f) -> QTreeWidgetItem* {
        if (f.isEmpty() || f == root)
            return nullptr;
        if (auto it = made.find(f); it != made.end())
            return it->second;
        QTreeWidgetItem* parent = folderItem(datapath::folderOf(f));
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
        item->setText(0, datapath::leafOf(f));
        item->setIcon(0, folderIcon);
        item->setToolTip(0, f);
        if (folders)
            pickable(item, written(f));
        made[f] = item;
        return item;
    };
    for (const QString& f : datapath::folders(keys))
        if (datapath::isWithin(f, root))
            folderItem(f);
    if (!folders)
        for (const QString& k : keys) {
            QTreeWidgetItem* parent = folderItem(datapath::folderOf(k));
            auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
            item->setText(0, datapath::leafOf(k));
            QString tip = k;
            if (const auto& e = m_doc->datasets().at(k); e.link)
                tip += QLatin1Char('\n') + QFileInfo(e.link->filename()).fileName();
            item->setToolTip(0, tip);
            pickable(item, written(k));
        }
    // the current one shown
    const QString text = currentText().trimmed();
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if (itemValue(*it) == text && (*it)->data(0, kPickableRole).toBool()) {
            for (QTreeWidgetItem* p = (*it)->parent(); p; p = p->parent())
                p->setExpanded(true);
            m_tree->setCurrentItem(*it);
            break;
        }
    // (few folders: open)
    if (made.size() <= 3)
        m_tree->expandAll();
}

void DatasetPicker::showPopup() {
    if (!m_treeEnabled)
        return QComboBox::showPopup();
    if (!m_popup) {
        m_popup = new QFrame(this, Qt::Popup);
        m_popup->setObjectName(QStringLiteral("DatasetPickerPopup"));
        m_popup->setFrameShape(QFrame::StyledPanel);
        auto* layout = new QVBoxLayout(m_popup);
        layout->setContentsMargins(4, 4, 4, 4);
        m_heading = new QLabel(m_popup);
        m_heading->setObjectName(QStringLiteral("PickerScope"));
        QFont bold = m_heading->font();
        bold.setBold(true);
        m_heading->setFont(bold);
        m_tree = new QTreeWidget(m_popup);
        m_tree->setObjectName(QStringLiteral("PickerTree"));
        m_tree->setHeaderHidden(true);
        m_tree->setColumnCount(1);
        m_whole = new QCheckBox(tr("&Whole document"), m_popup);
        m_whole->setObjectName(QStringLiteral("PickerWhole"));
        m_whole->setToolTip(tr("Show the datasets outside the data scope too (named from the "
                               "top level, \"/a/x\")"));
        // ((Veusz #758) several, applied to the widgets in turn)
        m_apply = new QPushButton(tr("&Apply"), m_popup);
        m_apply->setObjectName(QStringLiteral("PickerApply"));
        m_apply->setToolTip(tr("Use the datasets selected (Ctrl or Shift-click to select "
                               "several): with several widgets selected, the first dataset "
                               "for the first widget, the second for the second, ..."));
        connect(m_apply, &QPushButton::clicked, this, &DatasetPicker::applySelected);
        auto* foot = new QHBoxLayout;
        foot->addWidget(m_whole);
        foot->addStretch();
        foot->addWidget(m_apply);
        layout->addWidget(m_heading);
        layout->addWidget(m_tree, 1);
        layout->addLayout(foot);
        auto choose = [this](QTreeWidgetItem* item) {
            if (!item)
                return;
            if (!item->data(0, kPickableRole).toBool()) {
                item->setExpanded(!item->isExpanded());
                return;
            }
            // (selecting several)
            if (m_multiple && (QApplication::keyboardModifiers() &
                               (Qt::ControlModifier | Qt::ShiftModifier)))
                return;
            const QString v = itemValue(item);
            hidePopup();
            pick(v);
        };
        connect(m_tree, &QTreeWidget::itemClicked, this, choose);
        connect(m_tree, &QTreeWidget::itemActivated, this, choose);
        connect(m_whole, &QCheckBox::toggled, this, &DatasetPicker::fillTree);
    }
    m_tree->setSelectionMode(m_multiple ? QAbstractItemView::ExtendedSelection
                                        : QAbstractItemView::SingleSelection);
    m_apply->setVisible(m_multiple);
    fillTree();
    // below the box (above if there is no room), on its screen
    const QSize size(std::max(width(), 280), 320);
    QPoint at = mapToGlobal(rect().bottomLeft());
    if (const QScreen* s = screen()) {
        const QRect avail = s->availableGeometry();
        if (at.y() + size.height() > avail.bottom())
            at.setY(mapToGlobal(rect().topLeft()).y() - size.height());
        at.setX(std::clamp(at.x(), avail.left(), std::max(avail.left(), avail.right() - size.width())));
    }
    m_popup->resize(size);
    m_popup->move(at);
    m_popup->show();
    m_tree->setFocus();
}

void DatasetPicker::hidePopup() {
    if (!m_treeEnabled)
        return QComboBox::hidePopup();
    if (m_popup)
        m_popup->hide();
}

} // namespace feusz::app
