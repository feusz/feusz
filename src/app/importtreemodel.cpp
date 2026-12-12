// SPDX-License-Identifier: GPL-3.0-or-later
#include "importtreemodel.h"

#include "core/pyrepr.h"

#include <QComboBox>

#include <algorithm>
#include <functional>

namespace feusz::app {

namespace {

const QString kSymmetric = QStringLiteral(" (+-)");
const QString kPositive = QStringLiteral(" (+)");
const QString kNegative = QStringLiteral(" (-)");

bool isIndex(const QVariant& v) {
    return v.metaType().id() == QMetaType::Int || v.metaType().id() == QMetaType::LongLong;
}

QString shapeText(const std::vector<qsizetype>& shape) {
    QStringList parts;
    for (qsizetype n : shape)
        parts << QString::number(n);
    return parts.join(QChar(0x00d7));
}

} // namespace

std::optional<QVariant> textToSlice(const QString& text, int dims) {
    if (text.trimmed().isEmpty())
        return QVariant();
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() != dims)
        return std::nullopt; // (slices need the data's dimensions)
    QVariantList out;
    bool allEmpty = true;
    for (const QString& part : parts) {
        const QStringList bits = part.trimmed().split(QLatin1Char(':'));
        if (bits.size() == 1) {
            // an index: a dimension less
            bool ok = false;
            const int i = bits[0].trimmed().toInt(&ok);
            if (!ok)
                return std::nullopt;
            out << i;
            allEmpty = false;
            continue;
        }
        if (bits.size() > 3)
            return std::nullopt;
        QVariantList range;
        for (const QString& b : bits) {
            const QString t = b.trimmed();
            if (t.isEmpty()) {
                range << QVariant();
                continue;
            }
            bool ok = false;
            const int v = t.toInt(&ok);
            if (!ok)
                return std::nullopt;
            range << v;
            allEmpty = false;
        }
        if (range.size() == 2)
            range << QVariant();
        out << QVariant::fromValue(PyTuple{range});
    }
    if (allEmpty)
        return QVariant();
    return QVariant::fromValue(PyTuple{out});
}

QString sliceToText(const QVariant& slice) {
    if (slice.metaType() != QMetaType::fromType<PyTuple>())
        return QString();
    QStringList out;
    for (const QVariant& part : slice.value<PyTuple>().items) {
        if (isIndex(part)) {
            out << QString::number(part.toInt());
            continue;
        }
        QStringList bits;
        for (const QVariant& b : part.value<PyTuple>().items)
            bits << (b.isValid() ? QString::number(b.toInt()) : QString());
        if (!bits.isEmpty() && bits.last().isEmpty())
            bits.removeLast();
        out << bits.join(QLatin1Char(':'));
    }
    return out.join(QStringLiteral(", "));
}

bool ImportTreeModel::Node::inGroupImport() const {
    for (const Node* p = parent; p; p = p->parent)
        if (p->groupImport)
            return true;
    return false;
}

int ImportTreeModel::Node::dims() const {
    QVariant s;
    if (const auto it = info.attrs.constFind(QStringLiteral("vsz_slice"));
        it != info.attrs.constEnd())
        if (const auto parsed = textToSlice(it->toString(), int(info.shape.size())))
            s = *parsed;
    if (slice.isValid())
        s = slice;
    int n = int(info.shape.size());
    if (s.isValid())
        for (const QVariant& part : s.value<PyTuple>().items)
            if (isIndex(part))
                --n;
    return n;
}

ImportTreeModel::ImportTreeModel(const ImportTreeNode& root, QObject* parent)
    : QAbstractItemModel(parent) {
    const std::function<std::unique_ptr<Node>(const ImportTreeNode&, Node*)> build =
        [&](const ImportTreeNode& info, Node* up) {
            auto n = std::make_unique<Node>();
            n->info = info;
            n->info.children.clear();
            n->parent = up;
            if (n->isData())
                m_data.push_back(n.get());
            for (const ImportTreeNode& c : info.children)
                n->children.push_back(build(c, n.get()));
            return n;
        };
    m_root = build(root, nullptr);
}

ImportTreeModel::ImportTreeModel(const QString& message, QObject* parent)
    : QAbstractItemModel(parent), m_message(message) {}

ImportTreeModel::~ImportTreeModel() = default;

ImportTreeModel::Node* ImportTreeModel::node(const QModelIndex& index) const {
    return index.isValid() ? static_cast<Node*>(index.internalPointer()) : nullptr;
}

QModelIndex ImportTreeModel::indexOf(const Node* n, int column) const {
    if (!n)
        return {};
    int row = 0;
    if (n->parent) {
        const auto& sibs = n->parent->children;
        row = int(
            std::find_if(sibs.begin(), sibs.end(), [n](const auto& c) { return c.get() == n; }) -
            sibs.begin());
    }
    return createIndex(row, column, const_cast<Node*>(n));
}

QStringList ImportTreeModel::items() const {
    QStringList out;
    const std::function<void(const Node*)> walk = [&](const Node* n) {
        if (n->isGroup()) {
            if (n->groupImport)
                out << n->info.fullName;
            else
                for (const auto& c : n->children)
                    walk(c.get());
        } else if (n->toImport) {
            out << n->info.fullName;
        }
    };
    if (m_root)
        walk(m_root.get());
    return out;
}

QModelIndex ImportTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!m_root) {
        // (the message)
        return row == 0 && column == 0 && !parent.isValid() ? createIndex(0, 0, nullptr)
                                                            : QModelIndex();
    }
    if (!parent.isValid())
        return row == 0 ? createIndex(0, column, m_root.get()) : QModelIndex();
    const Node* p = node(parent);
    if (!p || row < 0 || row >= int(p->children.size()))
        return {};
    return createIndex(row, column, p->children[size_t(row)].get());
}

QModelIndex ImportTreeModel::parent(const QModelIndex& index) const {
    const Node* n = node(index);
    if (!n || !n->parent)
        return {};
    return indexOf(n->parent);
}

int ImportTreeModel::rowCount(const QModelIndex& parent) const {
    if (!parent.isValid())
        return 1; // (the root, or the message)
    if (parent.column() != 0)
        return 0;
    const Node* n = node(parent);
    return n ? int(n->children.size()) : 0;
}

int ImportTreeModel::columnCount(const QModelIndex&) const {
    return m_root ? ColumnCount : 1;
}

QVariant ImportTreeModel::data(const QModelIndex& index, int role) const {
    if (!m_root)
        return index.isValid() && role == Qt::DisplayRole ? QVariant(m_message) : QVariant();
    const Node* n = node(index);
    if (!n)
        return {};
    const int column = index.column();
    const bool display = role == Qt::DisplayRole || role == Qt::EditRole;
    if (n->isGroup()) {
        // Veusz FileGroupNode and FileCompoundNode
        if (display && column == Name)
            return n->info.name;
        if (n->info.type == ImportTreeNode::Type::Table && role == Qt::DisplayRole) {
            if (column == DataType)
                return tr("Table");
            if (column == Shape)
                return shapeText(n->info.shape);
        }
        if (role == Qt::CheckStateRole && column == ToImport)
            return n->groupImport || n->inGroupImport() ? Qt::Checked : Qt::Unchecked;
        if (role == Qt::ToolTipRole) {
            if (column == ToImport)
                return tr("Check to import all datasets under this group");
            if (column == Name)
                return n->info.fullName;
        }
        return {};
    }
    if (n->info.type == ImportTreeNode::Type::Empty) {
        if (role == Qt::DisplayRole && column == Name)
            return n->info.name;
        if (role == Qt::DisplayRole && column == Shape)
            return tr("Empty");
        if (role == Qt::ToolTipRole && column == Name)
            return n->info.fullName;
        return {};
    }
    // Veusz FileDataNode
    if (display) {
        switch (column) {
        case Name:
            return n->info.name;
        case DataType:
            return n->numeric() ? tr("Numeric") : n->text() ? tr("Text") : tr("Unsupported");
        case Shape:
            return shapeText(n->info.shape);
        case ImportName:
            if (role == Qt::EditRole && n->importName.isEmpty())
                return n->info.name;
            if (!n->importName.isEmpty())
                return n->importName;
            return n->info.attrs.value(QStringLiteral("vsz_name"));
        case Slice:
            if (n->slice.isValid())
                return sliceToText(n->slice);
            return n->info.attrs.value(QStringLiteral("vsz_slice"));
        default:
            return {};
        }
    }
    if (role == Qt::ToolTipRole) {
        switch (column) {
        case Name:
            return n->info.fullName;
        case DataType:
            return n->info.rawType;
        case ToImport:
            return n->inGroupImport() ? QVariant() : QVariant(tr("Check to import this dataset"));
        case ImportName:
            return n->inGroupImport()
                       ? QVariant()
                       : QVariant(tr("Name to assign after import.\n"
                                     "Special suffixes (+), (-) and (+-) can be used to\n"
                                     "assign error bars to datasets with the same name."));
        case Slice:
            return tr("Slice data to create a subset to import.\n"
                      "This should be ranges for each dimension\n"
                      "separated by commas.\n"
                      "Ranges can be empty (:), half (:10),\n"
                      " full (4:10), with steps (1:10:2)\n"
                      " or negative steps (::-1).\n"
                      "Example syntax: 2:20\n"
                      "   :10,:,2:20\n"
                      "   1:10:5,::5");
        default:
            return {};
        }
    }
    if (role == Qt::CheckStateRole && column == ToImport)
        return (n->toImport || n->inGroupImport()) && n->dimsOk() ? Qt::Checked : Qt::Unchecked;
    return {};
}

bool ImportTreeModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    Node* n = node(index);
    if (!n)
        return false;
    const int column = index.column();
    if (n->isGroup()) {
        if (column != ToImport || role != Qt::CheckStateRole)
            return false;
        // Veusz FileGroupNode.setData(): the group imported, not its parts
        n->groupImport = value.toInt() != Qt::Unchecked;
        if (n->groupImport) {
            const std::function<void(Node*)> disable = [&](Node* c) {
                if (c->isData())
                    c->toImport = false;
                if (c != n)
                    c->groupImport = false;
                for (const auto& cc : c->children)
                    disable(cc.get());
            };
            disable(n);
        }
        updateAll();
        return true;
    }
    if (!n->isData())
        return false;
    if (column == ToImport && role == Qt::CheckStateRole) {
        n->toImport = value.toInt() != Qt::Unchecked;
        if (!n->toImport)
            n->importName.clear();
        // (the names others may import as change)
        updateAll();
        return true;
    }
    if (column == ImportName && role == Qt::EditRole && (n->toImport || n->inGroupImport())) {
        n->importName = value.toString();
        emit dataChanged(index, index);
        return true;
    }
    if (column == Slice && role == Qt::EditRole) {
        if (const auto s = textToSlice(value.toString(), int(n->info.shape.size()))) {
            n->slice = *s;
            emit dataChanged(indexOf(n, 0), indexOf(n, ColumnCount - 1));
            return true;
        }
    }
    return false;
}

Qt::ItemFlags ImportTreeModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags f = QAbstractItemModel::flags(index);
    const Node* n = node(index);
    if (!n)
        return f;
    const int column = index.column();
    if (n->isGroup()) {
        if (n->inGroupImport())
            return f & ~Qt::ItemIsEnabled;
        if (column == ToImport)
            f |= Qt::ItemIsUserCheckable;
        return f;
    }
    if (!n->isData())
        return f;
    if (column == ToImport && n->typeValid() && !n->inGroupImport() && n->dimsOk())
        f |= Qt::ItemIsUserCheckable;
    else if (column == ImportName && (n->toImport || n->inGroupImport()) && n->dimsOk())
        f |= Qt::ItemIsEditable;
    else if (column == Slice && n->typeValid())
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant ImportTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    if (!m_root)
        return QString();
    static const char* const heads[ColumnCount] = {QT_TR_NOOP("Name"),      QT_TR_NOOP("Type"),
                                                   QT_TR_NOOP("Size"),      QT_TR_NOOP("Import"),
                                                   QT_TR_NOOP("Import as"), QT_TR_NOOP("Slice")};
    return section >= 0 && section < ColumnCount ? tr(heads[section]) : QVariant();
}

void ImportTreeModel::updateAll() {
    // Veusz _recursiveUpdate(), from the root (keeping the view as it is)
    const std::function<void(const Node*)> update = [&](const Node* n) {
        emit dataChanged(indexOf(n, 0), indexOf(n, ColumnCount - 1));
        for (const auto& c : n->children)
            update(c.get());
    };
    if (m_root)
        update(m_root.get());
}

QWidget* ImportNameDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem&,
                                          const QModelIndex& index) const {
    // Veusz ImportNameDeligate.createEditor()
    auto* w = new QComboBox(parent);
    w->setEditable(true);
    const auto* model = qobject_cast<const ImportTreeModel*>(index.model());
    const ImportTreeModel::Node* self = model ? model->node(index) : nullptr;
    if (!self)
        return w;
    std::vector<std::pair<QString, QString>> out;
    for (const ImportTreeModel::Node* dn : model->dataNodes()) {
        if (!dn->toImport)
            continue;
        const QString name = dn->info.name;
        out.emplace_back(name, QString());
        if (dn->info.shape.size() == 1 && dn != self && dn->info.shape == self->info.shape &&
            self->numeric() && dn->numeric() && !name.endsWith(kPositive) &&
            !name.endsWith(kNegative) && !name.endsWith(kSymmetric)) {
            out.emplace_back(name + kSymmetric,
                             tr("Import as symmetric error bar for '%1'").arg(name));
            out.emplace_back(name + kPositive,
                             tr("Import as positive error bar for '%1'").arg(name));
            out.emplace_back(name + kNegative,
                             tr("Import as negative error bar for '%1'").arg(name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    for (int i = 0; i < int(out.size()); ++i) {
        w->addItem(out[size_t(i)].first);
        w->setItemData(i, out[size_t(i)].second, Qt::ToolTipRole);
    }
    return w;
}

void ImportNameDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const {
    auto* w = static_cast<QComboBox*>(editor);
    const QString text = index.data(Qt::EditRole).toString();
    const int i = w->findText(text);
    if (i != -1)
        w->setCurrentIndex(i);
    else
        w->setEditText(text);
}

void ImportNameDelegate::setModelData(QWidget* editor, QAbstractItemModel* model,
                                      const QModelIndex& index) const {
    model->setData(index, static_cast<QComboBox*>(editor)->currentText(), Qt::EditRole);
}

} // namespace feusz::app
