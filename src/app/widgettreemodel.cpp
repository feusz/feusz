// SPDX-License-Identifier: GPL-3.0-or-later
#include "widgettreemodel.h"

#include "icons.h"

#include "core/clipboard.h"
#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/widget.h"

#include <QCoreApplication>
#include <QMimeData>
#include <QSet>

#include <functional>

namespace feusz::app {

namespace {

// Feusz' own format beside Veusz' widget mime: which document (in which
// process) the widgets were dragged from, and their paths, so a drop in
// the same document moves them
constexpr char kTreePathsMime[] = "application/x-feusz-widget-paths";

QString documentId(const Document* doc) {
    return QStringLiteral("%1:%2")
        .arg(QCoreApplication::applicationPid())
        .arg(quintptr(doc), 0, 16);
}

} // namespace

WidgetTreeModel::WidgetTreeModel(Document* doc, QObject* parent)
    : QAbstractItemModel(parent), m_doc(doc) {
    connect(doc, &Document::aboutToChange, this, [this] { beginResetModel(); });
    connect(doc, &Document::changed, this, [this] { endResetModel(); });
    connect(doc, &Document::changeAborted, this, [this] { endResetModel(); });
}

Widget* WidgetTreeModel::widgetAt(const QModelIndex& index) const {
    return index.isValid() ? static_cast<Widget*>(index.internalPointer()) : nullptr;
}

QModelIndex WidgetTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!parent.isValid()) {
        // single top-level item: the document root
        return (row == 0 && column >= 0 && column < 2) ? createIndex(0, column, m_doc->root())
                                                       : QModelIndex();
    }
    const Widget* p = widgetAt(parent);
    if (row < 0 || row >= static_cast<int>(p->children().size()) || column < 0 || column >= 2)
        return {};
    return createIndex(row, column, p->children()[static_cast<size_t>(row)].get());
}

QModelIndex WidgetTreeModel::parent(const QModelIndex& child) const {
    const Widget* w = widgetAt(child);
    if (!w || !w->parent())
        return {};
    const Widget* p = w->parent();
    const int row = p->parent() ? p->parent()->childIndex(p) : 0;
    return createIndex(row, 0, const_cast<Widget*>(p));
}

int WidgetTreeModel::rowCount(const QModelIndex& parent) const {
    if (!parent.isValid())
        return 1;
    if (parent.column() != 0)
        return 0;
    return static_cast<int>(widgetAt(parent)->children().size());
}

int WidgetTreeModel::columnCount(const QModelIndex&) const {
    return 2;
}

QVariant WidgetTreeModel::data(const QModelIndex& index, int role) const {
    const Widget* w = widgetAt(index);
    if (!w)
        return {};
    // Veusz WidgetTreeModel.data(): the widget type's icon by its name
    if (role == Qt::DecorationRole && index.column() == 0)
        return icon(QStringLiteral("button_") + w->typeName());
    // (Feusz) a check box showing or hiding the widget (Veusz #401)
    if (role == Qt::CheckStateRole && index.column() == 0 && !w->isRoot())
        if (const Setting* hide = w->settings().setting(QStringLiteral("hide")))
            return hide->value().toBool() ? Qt::Unchecked : Qt::Checked;
    if (role != Qt::DisplayRole)
        return {};
    if (index.column() == 0)
        return w->isRoot() ? tr("Document") : w->name();
    return w->typeName();
}

QVariant WidgetTreeModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    return section == 0 ? tr("Name") : tr("Type");
}

QModelIndex WidgetTreeModel::indexForPath(const QString& path) const {
    QModelIndex idx = index(0, 0);
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& p : parts) {
        const Widget* w = widgetAt(idx);
        const Widget* c = w ? w->child(p) : nullptr;
        if (!c)
            return {};
        idx = index(w->childIndex(c), 0, idx);
    }
    return idx;
}

Qt::ItemFlags WidgetTreeModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractItemModel::flags(index);
    if (const Widget* w = widgetAt(index)) {
        f |= Qt::ItemIsDropEnabled;
        if (!w->isRoot())
            f |= Qt::ItemIsDragEnabled;
        if (index.column() == 0 && !w->isRoot() &&
            w->settings().setting(QStringLiteral("hide")))
            f |= Qt::ItemIsUserCheckable;
    }
    return f;
}

bool WidgetTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    const Widget* w = widgetAt(index);
    if (role != Qt::CheckStateRole || index.column() != 0 || !w || w->isRoot() ||
        !w->settings().setting(QStringLiteral("hide")))
        return false;
    const bool hide = value.value<Qt::CheckState>() == Qt::Unchecked;
    try {
        m_doc->applyOperation(OperationSettingSet::value(w->path() + QStringLiteral("/hide"), hide));
    } catch (const Error&) {
        return false;
    }
    return true;
}

QStringList WidgetTreeModel::mimeTypes() const {
    return {QLatin1String(kWidgetMimeType), QLatin1String(kTreePathsMime)};
}

QMimeData* WidgetTreeModel::mimeData(const QModelIndexList& indexes) const {
    // Veusz mimeData(): generateWidgetsMime(), in the tree's order
    QSet<const Widget*> chosen;
    for (const QModelIndex& i : indexes)
        if (const Widget* w = widgetAt(i); w && !w->isRoot())
            chosen.insert(w);
    if (chosen.isEmpty())
        return nullptr;
    std::vector<const Widget*> widgets;
    QStringList paths{documentId(m_doc)};
    std::function<void(const Widget*)> walk = [&](const Widget* w) {
        if (chosen.contains(w)) {
            widgets.push_back(w);
            paths << w->path();
        }
        for (const auto& c : w->children())
            walk(c.get());
    };
    walk(m_doc->root());
    auto* mime = new QMimeData;
    mime->setData(QLatin1String(kWidgetMimeType), widgetsMimeText(widgets).toUtf8());
    mime->setData(QLatin1String(kTreePathsMime), paths.join(QLatin1Char('\n')).toUtf8());
    return mime;
}

Qt::DropActions WidgetTreeModel::supportedDragActions() const {
    return Qt::MoveAction | Qt::CopyAction;
}

Qt::DropActions WidgetTreeModel::supportedDropActions() const {
    return Qt::MoveAction | Qt::CopyAction;
}

namespace {

// the paths dragged from `doc`, if they were
QStringList movedPaths(const QMimeData* data, const Document* doc) {
    if (!data->hasFormat(QLatin1String(kTreePathsMime)))
        return {};
    QStringList lines =
        QString::fromUtf8(data->data(QLatin1String(kTreePathsMime))).split(QLatin1Char('\n'));
    if (lines.size() < 2 || lines.front() != documentId(doc))
        return {};
    lines.removeFirst();
    return lines;
}

} // namespace

bool WidgetTreeModel::canDropMimeData(const QMimeData* data, Qt::DropAction action, int row,
                                      int column, const QModelIndex& parent) const {
    Q_UNUSED(row);
    Q_UNUSED(column);
    if (!data || !data->hasFormat(QLatin1String(kWidgetMimeType)))
        return false;
    const Widget* target = parent.isValid() ? widgetAt(parent) : m_doc->root();
    if (action == Qt::MoveAction) {
        const QStringList paths = movedPaths(data, m_doc);
        if (!paths.isEmpty()) {
            try {
                return bool(dropMoveOperation(*m_doc, paths, target->path(), -1));
            } catch (const Error&) {
                return false;
            }
        }
    }
    return isWidgetMimeDropable(*m_doc, target,
                                QString::fromUtf8(data->data(QLatin1String(kWidgetMimeType))));
}

bool WidgetTreeModel::dropMimeData(const QMimeData* data, Qt::DropAction action, int row,
                                   int column, const QModelIndex& parent) {
    // Veusz dropMimeData() and handleInternalMove()
    if (action == Qt::IgnoreAction)
        return true;
    if (!canDropMimeData(data, action, row, column, parent))
        return false;
    const QString parentPath = parent.isValid() ? widgetAt(parent)->path() : QStringLiteral("/");
    if (!parent.isValid())
        row = -1;
    const QStringList paths = action == Qt::MoveAction ? movedPaths(data, m_doc) : QStringList();
    const QString text = QString::fromUtf8(data->data(QLatin1String(kWidgetMimeType)));
    // (later: the view is still handling the drop)
    QMetaObject::invokeMethod(
        this,
        [this, paths, parentPath, row, text] {
            try {
                if (!paths.isEmpty()) {
                    // ((Feusz) the links to their settings following)
                    if (auto op = dropMoveOperation(*m_doc, paths, parentPath, row))
                        m_doc->applyOperation(
                            std::make_unique<OperationFollowLinks>(std::move(op)));
                } else {
                    pasteWidgets(*m_doc, parentPath, text, row);
                }
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        },
        Qt::QueuedConnection);
    // (nothing for the view to remove afterwards: the move did it)
    return true;
}

} // namespace feusz::app
