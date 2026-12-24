// SPDX-License-Identifier: GPL-3.0-or-later
#include "databrowser.h"

#include "core/clipboard.h"
#include "core/datapath.h"
#include "core/dataset.h"
#include "core/datasetedit.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/linkedfile.h"
#include "core/operations.h"
#include "core/preferences.h"
#include "core/readhdf5.h"
#include "core/setting.h"
#include "core/spec.h"
#include "core/widget.h"
#include "dataeditor.h"
#include "icons.h"
#include "namecolumnfit.h"

#include <QCoreApplication>
#include <QAction>
#include <QActionGroup>
#include <QClipboard>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStyle>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace feusz::app {

namespace {

enum Column { Name, Dims, Type, Size, Tags, ColumnCount };

// the dataset a row is (empty for a group), and a group's file
constexpr int kNameRole = Qt::UserRole;
constexpr int kFileRole = Qt::UserRole + 1;
// (Feusz, dataset hierarchy H2) the folder a row is, by its path
constexpr int kFolderRole = Qt::UserRole + 2;

// (Feusz, dataset hierarchy H2) the list, where datasets and folders
// dragged onto a folder (a dataset's, or the top level below the rows)
// are moved into it
class DatasetTree : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    // (datasets, folders, the folder they go to)
    std::function<void(const QStringList&, const QStringList&, const QString&)> moved;

protected:
    void dragEnterEvent(QDragEnterEvent* e) override {
        if (e->source() == this && moved)
            e->acceptProposedAction();
        else
            e->ignore();
    }
    void dragMoveEvent(QDragMoveEvent* e) override {
        if (e->source() == this && moved)
            e->acceptProposedAction();
        else
            e->ignore();
    }
    void dropEvent(QDropEvent* e) override {
        if (e->source() != this || !moved) {
            e->ignore();
            return;
        }
        // (the rows stay: the document changes, and the list is rebuilt)
        e->setDropAction(Qt::CopyAction);
        e->accept();
        QString to;
        if (const QTreeWidgetItem* target = itemAt(e->position().toPoint())) {
            to = target->data(0, kFolderRole).toString();
            if (to.isEmpty())
                to = datapath::folderOf(target->data(0, kNameRole).toString());
        }
        QStringList names, folders;
        for (const QTreeWidgetItem* i : selectedItems()) {
            if (const QString f = i->data(0, kFolderRole).toString(); !f.isEmpty())
                folders << f;
            else if (const QString n = i->data(0, kNameRole).toString(); !n.isEmpty())
                names << n;
        }
        const auto f = moved;
        QMetaObject::invokeMethod(
            this, [f, names, folders, to] { f(names, folders, to); }, Qt::QueuedConnection);
    }
};

// Veusz datasetLinkFile(): "/" if not linked to a file
QString linkFile(const DatasetEntry& e) {
    return e.link ? e.link->filename() : QStringLiteral("/");
}

QString sizeText(const Dataset& ds) {
    if (const auto* d2 = dynamic_cast<const Dataset2D*>(&ds))
        return QStringLiteral("%1×%2").arg(d2->rowCount()).arg(d2->columnCount());
    if (const auto* nd = dynamic_cast<const DatasetND*>(&ds)) {
        QStringList dims;
        for (qsizetype d : nd->shape())
            dims << QString::number(d);
        return dims.join(QStringLiteral("×"));
    }
    return QString::number(ds.size());
}

// Feusz (dataset_editor.md §5, E4): a dataset's icon, its kind drawn in
// `ink`, with one mark at the bottom right (the first of: cannot be
// computed, linked to a file, derived, has errors)
void paintDatasetIcon(QPainter& p, const DatasetAppearance& a, const QColor& ink) {
    using Kind = DatasetAppearance::Kind;
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(ink, 1.2);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto text = [&](const QRectF& r, const QString& t, qreal px, bool bold = false) {
        QFont f = QGuiApplication::font();
        f.setPixelSize(int(px));
        f.setBold(bold);
        p.setFont(f);
        p.drawText(r, Qt::AlignCenter, t);
    };
    switch (a.kind) {
    case Kind::Numeric:
        text(QRectF(0, 0, 16, 12), QStringLiteral("123"), 8, true);
        break;
    case Kind::Text:
        text(QRectF(0, 0, 16, 12), QStringLiteral("Aa"), 10, true);
        break;
    case Kind::Date:
        p.drawRect(QRectF(1.5, 2.5, 11, 10));
        p.drawLine(QPointF(1.5, 5.5), QPointF(12.5, 5.5));
        p.drawLine(QPointF(4.5, 1), QPointF(4.5, 3.5));
        p.drawLine(QPointF(9.5, 1), QPointF(9.5, 3.5));
        break;
    case Kind::Grid:
        p.drawRect(QRectF(1.5, 1.5, 11, 11));
        for (qreal v : {5.17, 8.83}) {
            p.drawLine(QPointF(v, 1.5), QPointF(v, 12.5));
            p.drawLine(QPointF(1.5, v), QPointF(12.5, v));
        }
        break;
    case Kind::ND: {
        // a cube
        const QPointF f0(1.5, 5), f1(9, 5), f2(9, 12.5), f3(1.5, 12.5);
        const QPointF d(3.5, -3.5);
        p.drawPolygon(QPolygonF({f0, f1, f2, f3}));
        p.drawPolyline(QPolygonF({f0, f0 + d, f1 + d, f2 + d, f2}));
        p.drawLine(f1, f1 + d);
        break;
    }
    }
    // the mark, on a disc of the background so it reads over the kind
    const QRectF mark(8, 8, 8, 8);
    if (!(a.broken || a.linked || a.derived || a.errors))
        return;
    p.setPen(Qt::NoPen);
    p.setBrush(QGuiApplication::palette().color(QPalette::Base));
    p.drawEllipse(mark);
    p.setBrush(Qt::NoBrush);
    if (a.broken) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xe0, 0x9b, 0x00));
        p.drawPolygon(QPolygonF({QPointF(12, 8.5), QPointF(15.8, 15.5), QPointF(8.2, 15.5)}));
        p.setPen(QPen(Qt::black, 1.2));
        p.drawLine(QPointF(12, 10.8), QPointF(12, 13.2));
        p.drawPoint(QPointF(12, 14.6));
    } else if (a.linked) {
        p.setPen(QPen(ink, 1.1));
        p.drawRoundedRect(QRectF(8.5, 11, 4.2, 2.6), 1.3, 1.3);
        p.drawRoundedRect(QRectF(11.3, 11, 4.2, 2.6), 1.3, 1.3);
    } else {
        p.setPen(ink);
        text(mark, a.derived ? QStringLiteral("ƒ") : QStringLiteral("±"), 9, true);
    }
}

QIcon datasetIcon(const DatasetAppearance& a, const QColor& ink) {
    static QHash<QString, QIcon> cache;
    // (pictures must not outlive the application)
    static const bool cleared = (qAddPostRoutine([] { cache.clear(); }), true);
    Q_UNUSED(cleared);
    const QString key = QStringLiteral("%1 %2%3%4%5 %6")
                            .arg(int(a.kind))
                            .arg(a.broken)
                            .arg(a.linked)
                            .arg(a.derived)
                            .arg(a.errors)
                            .arg(ink.rgba());
    if (const auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    QIcon icon;
    for (int scale : {1, 2}) {
        QPixmap pm(16 * scale, 16 * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paintDatasetIcon(p, a, ink);
        p.end();
        icon.addPixmap(pm);
    }
    cache.insert(key, icon);
    return icon;
}

// the tip of a dataset's name: what its icon shows
QString appearanceTip(const Document& doc, const QString& name, const DatasetAppearance& a) {
    using Kind = DatasetAppearance::Kind;
    static const char* const kinds[] = {
        QT_TRANSLATE_NOOP("feusz::app::DataBrowser", "Numbers"),
        QT_TRANSLATE_NOOP("feusz::app::DataBrowser", "Text"),
        QT_TRANSLATE_NOOP("feusz::app::DataBrowser", "Dates and times"),
        QT_TRANSLATE_NOOP("feusz::app::DataBrowser", "2D grid"),
        QT_TRANSLATE_NOOP("feusz::app::DataBrowser", "n-dimensional")};
    QStringList lines{name, DataBrowser::tr(kinds[int(a.kind)])};
    if (a.kind == Kind::Numeric && a.errors)
        lines.last() += DataBrowser::tr(", with errors");
    if (a.linked)
        lines << datasetLinkedInformation(doc, name);
    else if (a.derived)
        lines << DataBrowser::tr("Derived (read only)");
    if (a.broken)
        lines << doc.evaluationLog(name);
    if (!a.used)
        lines << DataBrowser::tr("Not used");
    return lines.join(QLatin1Char('\n'));
}

} // namespace

QString DataBrowser::typeName(const Dataset& ds) {
    // Veusz dstype
    static const QHash<QString, QString> names{
        {QStringLiteral("DatasetRange"), QStringLiteral("Range")},
        {QStringLiteral("DatasetText"), QStringLiteral("Text")},
        {QStringLiteral("DatasetDateTime"), QStringLiteral("Date")},
        {QStringLiteral("DatasetND"), QStringLiteral("nD")},
        {QStringLiteral("DatasetHistoBins"), QStringLiteral("Histogram")},
        {QStringLiteral("DatasetHistoValues"), QStringLiteral("Histogram")},
        {QStringLiteral("DatasetFiltered"), QStringLiteral("Filtered")},
        {QStringLiteral("DatasetExpression"), QStringLiteral("Expression")},
        {QStringLiteral("Dataset2DXYFunc"), QStringLiteral("2D f(x,y)")},
        {QStringLiteral("Dataset2DExpression"), QStringLiteral("2D Expr")},
        {QStringLiteral("Dataset2DXYZExpression"), QStringLiteral("2D XYZ")},
    };
    if (const auto it = names.constFind(ds.veuszClass()); it != names.constEnd())
        return *it;
    // (plain data and plugins' by their kind)
    if (ds.dataType() == QLatin1String("text"))
        return QStringLiteral("Text");
    if (ds.dataType() == QLatin1String("date"))
        return QStringLiteral("Date");
    if (ds.dimensions() == 2)
        return QStringLiteral("2D");
    return ds.dimensions() < 0 ? QStringLiteral("nD") : QStringLiteral("1D");
}

DataBrowser::DataBrowser(Document* doc, QWidget* parent, bool checkable)
    : QWidget(parent), m_doc(doc), m_view(new DatasetTree), m_checkable(checkable) {
    m_view->setObjectName(QStringLiteral("DatasetList"));
    m_grouping = Preferences::instance().value(QStringLiteral("navtree_grouping")).toString();

    // Veusz DatasetBrowser: a Group button and the filter
    m_groupButton = new QPushButton(tr("Group"), this);
    m_groupButton->setObjectName(QStringLiteral("GroupButton"));
    m_groupButton->setToolTip(tr("Group datasets with property given"));
    auto* groupMenu = new QMenu(m_groupButton);
    auto* groups = new QActionGroup(groupMenu);
    // (Feusz, dataset hierarchy H2: Folder)
    const std::pair<const char*, QString> kinds[] = {{"none", tr("None")},
                                                     {"folder", tr("Folder")},
                                                     {"filename", tr("Filename")},
                                                     {"type", tr("Type")},
                                                     {"size", tr("Size")},
                                                     {"tags", tr("Tags")}};
    for (const auto& [kind, text] : kinds) {
        QAction* a = groupMenu->addAction(text);
        a->setCheckable(true);
        a->setData(QLatin1String(kind));
        a->setChecked(m_grouping == QLatin1String(kind));
        groups->addAction(a);
    }
    connect(groups, &QActionGroup::triggered, this, [this](QAction* a) {
        setGrouping(a->data().toString());
        Preferences::instance().setValue(QStringLiteral("navtree_grouping"), m_grouping);
    });
    m_groupButton->setMenu(groupMenu);
    m_filter = new QLineEdit(this);
    m_filter->setObjectName(QStringLiteral("DatasetFilter"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setToolTip(tr("Search for dataset names"));
    connect(m_filter, &QLineEdit::textChanged, this, &DataBrowser::setFilterText);
    auto* options = new QHBoxLayout;
    options->addWidget(m_groupButton);
    auto* search = new QLabel(this);
    search->setPixmap(icon(QStringLiteral("kde-search-jss")).pixmap(18, 18));
    options->addWidget(search);
    options->addWidget(m_filter, 1);
    m_view->setColumnCount(ColumnCount);
    m_view->setHeaderLabels({tr("Name"), tr("Dims"), tr("Type"), tr("Size"), tr("Tags")});
    m_view->setRootIsDecorated(false);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setSortingEnabled(false);
    // (Feusz, Veusz #430) the names as wide as the user drags them, else
    // as they need, the view scrolling sideways for long names; the tags
    // have what is left
    m_nameFit = new NameColumnFit(m_view);
    m_view->header()->setStretchLastSection(true);
    for (int c = Dims; c < Tags; ++c)
        m_view->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);

    auto* del = new QAction(tr("&Delete"), m_view);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetShortcut);
    connect(del, &QAction::triggered, this, &DataBrowser::deleteSelected);
    if (!checkable) { // (a list to choose in deletes nothing)
        m_view->addAction(del);
        // (Feusz, dataset hierarchy H2) datasets and folders dragged into
        // folders
        m_view->setDragEnabled(true);
        m_view->setAcceptDrops(true);
        m_view->setDropIndicatorShown(true);
        m_view->setDragDropMode(QAbstractItemView::DragDrop);
        static_cast<DatasetTree*>(m_view)->moved =
            [this](const QStringList& names, const QStringList& folders, const QString& to) {
                moveToFolder(names, folders, to);
            };
        // Feusz (dataset_editor.md E9): F2 renames, in the row
        m_view->setEditTriggers(QAbstractItemView::EditKeyPressed);
        auto* rename = new QAction(tr("&Rename"), m_view);
        rename->setShortcut(QKeySequence(Qt::Key_F2));
        rename->setShortcutContext(Qt::WidgetShortcut);
        connect(rename, &QAction::triggered, this, &DataBrowser::editName);
        m_view->addAction(rename);
        // (dataset_editor.md §8.3) Ctrl+V here: datasets, or a table
        auto* pasteKey = new QAction(tr("&Paste"), m_view);
        pasteKey->setShortcut(QKeySequence::Paste);
        pasteKey->setShortcutContext(Qt::WidgetShortcut);
        connect(pasteKey, &QAction::triggered, this, &DataBrowser::paste);
        m_view->addAction(pasteKey);
        // (dataset_editor.md §4) its values shown in the Data mode
        connect(m_view, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
            if (const QString n = item->data(Name, kNameRole).toString(); !n.isEmpty())
                emit editDataRequested({n});
        });
    } else {
        m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    }
    if (checkable) {
        m_view->setContextMenuPolicy(Qt::ActionsContextMenu);
    } else {
        // Veusz showContextMenu()
        m_view->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_view, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
            if (QMenu* menu = createContextMenu()) {
                menu->exec(m_view->viewport()->mapToGlobal(pos));
                delete menu;
            }
        });
    }

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(options);
    layout->addWidget(m_view);

    connect(m_doc, &Document::changed, this, &DataBrowser::rebuild);
    connect(m_view, &QTreeWidget::itemSelectionChanged, this, &DataBrowser::emitSelected);
    // (the folders closed stay closed as the list is rebuilt)
    connect(m_view, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (const QString f = item->data(Name, kFolderRole).toString(); !f.isEmpty())
            m_collapsed.insert(f);
    });
    connect(m_view, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        m_collapsed.remove(item->data(Name, kFolderRole).toString());
    });
    connect(m_view, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        const QString was = item->data(Name, kNameRole).toString();
        const QString folder = item->data(Name, kFolderRole).toString();
        // (Feusz, dataset hierarchy H2) in the Folder grouping, rows show
        // the names in their folders: what is typed is taken from there
        // ("x", "sub/x", "../x" or "/x")
        const QString shown = m_grouping == QLatin1String("folder")
                                  ? datapath::leafOf(was.isEmpty() ? folder : was)
                                  : was;
        if (!m_checkable && column == Name && (!was.isEmpty() || !folder.isEmpty()) &&
            item->text(Name) != shown) {
            const QString from = was.isEmpty() ? folder : was;
            const QString base =
                m_grouping == QLatin1String("folder") ? datapath::folderOf(from) : QString();
            const QString typed = item->text(Name);
            // (after the editor is done: renaming rebuilds the list)
            QMetaObject::invokeMethod(
                this,
                [this, from, base, typed, dataset = !was.isEmpty()] {
                    // (the new name is checked as it is used)
                    const std::optional<QString> to = datapath::resolve(typed, base);
                    bool done = false;
                    if (!to || typed.contains(QLatin1Char('`')))
                        emit errorMessage(tr("'%1' is not a valid name").arg(typed));
                    else
                        done = dataset ? renameDataset(from, *to) : renameFolder(from, *to);
                    if (!done)
                        rebuild(); // (the old name back)
                },
                Qt::QueuedConnection);
            return;
        }
        if (!m_checkable || column != Name || was.isEmpty())
            return;
        const QString name = was;
        m_checked.removeAll(name);
        if (item->checkState(Name) == Qt::Checked)
            m_checked << name;
    });
    rebuild();
}

QList<QTreeWidgetItem*> DataBrowser::datasetItems() const {
    QList<QTreeWidgetItem*> out;
    for (QTreeWidgetItemIterator it(m_view); *it; ++it)
        if (!(*it)->data(Name, kNameRole).toString().isEmpty())
            out << *it;
    return out;
}

void DataBrowser::setGrouping(const QString& grouping) {
    if (grouping == m_grouping)
        return;
    m_grouping = grouping;
    for (QAction* a : m_groupButton->menu()->actions())
        a->setChecked(a->data().toString() == grouping);
    rebuild();
}

void DataBrowser::setFilterText(const QString& text) {
    if (m_filter->text() != text)
        m_filter->setText(text); // (comes back here)
    else
        rebuild();
}

QStringList DataBrowser::selectedNames() const {
    QStringList names;
    for (const QTreeWidgetItem* i : m_view->selectedItems()) {
        const QString n = i->data(Name, kNameRole).toString();
        if (!n.isEmpty() && !names.contains(n))
            names << n;
    }
    names.sort();
    return names;
}

QStringList DataBrowser::selectedFolders() const {
    QStringList out;
    for (const QTreeWidgetItem* i : m_view->selectedItems())
        if (const QString f = i->data(Name, kFolderRole).toString(); !f.isEmpty())
            out << f;
    out.sort();
    return out;
}

QString DataBrowser::askFolder(const QString& title, bool* ok) {
    QStringList folders{QStringLiteral("/")};
    QStringList names;
    for (const auto& kv : m_doc->datasets())
        names << kv.first;
    folders << datapath::folders(names);
    return QInputDialog::getItem(this, title, tr("Folder (/ for the top level):"), folders, 0,
                                 true, ok);
}

bool DataBrowser::moveToFolder(const QStringList& names, const QStringList& folders,
                               const QString& folder) {
    try {
        const QString to = datapath::canonical(folder);
        // (a dataset in a folder moved too goes with its folder; a folder
        // already there or moved into itself stays)
        DatasetRenames renames, foldersMoved;
        QStringList moving;
        for (const QString& f : folders) {
            const QString dest = datapath::joined(to, datapath::leafOf(f));
            if (dest == f || datapath::isWithin(to, f) || to == f)
                continue;
            const DatasetRenames r = folderRenames(*m_doc, f, dest);
            renames.insert(renames.end(), r.begin(), r.end());
            foldersMoved.emplace_back(f, dest);
            moving << f;
        }
        QStringList loose;
        for (const QString& n : names)
            if (std::none_of(moving.begin(), moving.end(),
                             [&](const QString& f) { return datapath::isWithin(n, f); }))
                loose << n;
        const DatasetRenames r = moveRenames(*m_doc, loose, to);
        renames.insert(renames.end(), r.begin(), r.end());
        if (renames.empty())
            return false;
        applyRenames(*m_doc, renames, true, tr("move datasets"), foldersMoved);
        emit message(tr("%n dataset(s) moved to %1", nullptr, int(renames.size()))
                         .arg(to.isEmpty() ? tr("the top level") : to));
        return true;
    } catch (const Error& e) {
        emit errorMessage(e.message());
        return false;
    }
}

bool DataBrowser::renameFolder(const QString& from, const QString& to) {
    if (datapath::canonical(to) == from)
        return false;
    try {
        applyRenames(*m_doc, folderRenames(*m_doc, from, to), true, tr("rename folder"),
                     {{from, datapath::canonical(to)}});
        return true;
    } catch (const Error& e) {
        emit errorMessage(e.message());
        return false;
    }
}

void DataBrowser::select(const QStringList& names) {
    {
        const QSignalBlocker block(m_view);
        m_view->clearSelection();
        QTreeWidgetItem* first = nullptr;
        for (QTreeWidgetItem* item : datasetItems()) {
            if (names.contains(item->data(Name, kNameRole).toString())) {
                item->setSelected(true);
                if (!first)
                    first = item;
            }
        }
        if (first)
            m_view->setCurrentItem(first, 0, QItemSelectionModel::NoUpdate);
    }
    emitSelected();
}

QStringList DataBrowser::checkedNames() const {
    QStringList names;
    for (const QString& n : m_checked)
        if (m_doc->dataset(n))
            names << n;
    names.sort();
    return names;
}

void DataBrowser::setCheckedNames(const QStringList& names) {
    m_checked = names;
    const QSignalBlocker block(m_view);
    for (QTreeWidgetItem* item : datasetItems()) {
        if (m_checkable)
            item->setCheckState(Name, names.contains(item->data(Name, kNameRole).toString())
                                          ? Qt::Checked
                                          : Qt::Unchecked);
    }
}

void DataBrowser::emitSelected() {
    const QStringList names = selectedNames();
    if (names == m_selected)
        return;
    m_selected = names;
    emit selectedChanged(names);
}

void DataBrowser::setSelectedWidgets(const QStringList& paths) {
    m_widgets = paths;
    markScope();
}

void DataBrowser::markScope() {
    // (Feusz, dataset hierarchy H4) the selected widget's scope: bold
    m_scope.clear();
    try {
        if (const Widget* w =
                m_widgets.isEmpty() ? nullptr : m_doc->resolveWidget(nullptr, m_widgets.front()))
            m_scope = effectiveDataScope(*w);
    } catch (const Error&) {
    }
    for (QTreeWidgetItemIterator it(m_view); *it; ++it) {
        const QString f = (*it)->data(Name, kFolderRole).toString();
        if (f.isEmpty())
            continue;
        QFont font = (*it)->font(Name);
        const bool here = f == m_scope;
        font.setBold(here);
        (*it)->setFont(Name, font);
        (*it)->setToolTip(Name, here ? tr("%1\n(the data scope of the selected widget)").arg(f)
                                     : f);
    }
}

bool DataBrowser::useAsDataScope(const QString& folder) {
    auto op = std::make_unique<OperationMultiple>(tr("set data scope"));
    for (const QString& path : m_widgets) {
        try {
            const Widget* w = m_doc->resolveWidget(nullptr, path);
            if (!w || !w->settings().setting(QStringLiteral("dataScope")))
                continue;
            // relative to the parent's scope if in it, else from the top
            const QString parent = w->parent() ? effectiveDataScope(*w->parent()) : QString();
            const QString value =
                parent != kNoDataScope && datapath::isWithin(folder, parent)
                    ? datapath::reference(folder, parent)
                : folder.isEmpty() ? QString(datapath::kSeparator)
                                   : QString(datapath::kSeparator) + folder;
            op->add(OperationSettingSet::value(
                (w->isRoot() ? QString() : w->path()) + QStringLiteral("/dataScope"), value));
        } catch (const Error&) {
        }
    }
    if (op->isEmpty())
        return false;
    try {
        m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit errorMessage(e.message());
        return false;
    }
    setSelectedWidgets(m_widgets);
    return true;
}

bool DataBrowser::exportHdf5(const QStringList& names, const QString& filename) {
    std::map<QString, std::shared_ptr<const Dataset>> datasets;
    for (const QString& n : names)
        if (const auto ds = m_doc->dataset(n))
            datasets[n] = ds;
    QSaveFile f(filename);
    try {
        if (!f.open(QIODevice::WriteOnly))
            throw Error(f.errorString());
        writeDatasetsHdf5(datasets, f);
        if (!f.commit())
            throw Error(f.errorString());
    } catch (const Error& e) {
        f.cancelWriting();
        emit errorMessage(tr("Could not write %1: %2").arg(filename, e.message()));
        return false;
    }
    emit message(tr("%n dataset(s) written to %1", nullptr, int(datasets.size()))
                     .arg(QFileInfo(filename).fileName()));
    return true;
}

void DataBrowser::askExportHdf5(const QStringList& names, const QString& base) {
    const QString fn = QFileDialog::getSaveFileName(
        this, tr("Export datasets"), base + QStringLiteral(".h5"),
        tr("HDF5 files (*.h5 *.hdf5 *.hdf);;All files (*)"));
    if (!fn.isEmpty())
        exportHdf5(names, fn);
}

void DataBrowser::rebuild() {
    const QSignalBlocker block(m_view);
    const QStringList selected = selectedNames();
    m_view->clear();
    // Veusz makeGrpTree(): the groups, sorted, each with its datasets
    std::map<QString, QTreeWidgetItem*> groups;
    auto groupItem = [&](const QString& key, const QString& file) {
        auto& g = groups[key];
        if (!g) {
            g = new QTreeWidgetItem;
            // (Veusz FilenameNode: the file's name, the path as tip)
            g->setText(Name, file.isEmpty() || file == QLatin1String("/")
                                 ? key
                                 : QFileInfo(file).fileName());
            g->setToolTip(Name, file.isEmpty() ? QString() : file);
            g->setData(Name, kFileRole, file);
            QFont f = g->font(Name);
            f.setBold(true);
            g->setFont(Name, f);
            g->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            g->setFirstColumnSpanned(true);
        }
        return g;
    };
    const QString filter = m_filter->text();
    const QBrush dim(m_view->palette().color(QPalette::Disabled, QPalette::Text));
    const std::set<QString> used = referencedDatasets(*m_doc);
    // Veusz datasetFilterOut(): the text in its name, size, type, file or
    // tags
    QStringList kept;
    for (const auto& [name, entry] : m_doc->datasets()) {
        if (!filter.isEmpty()) {
            const Dataset& ds = *entry.dataset;
            bool keep = name.contains(filter) || sizeText(*m_doc->evaluated(name)).contains(filter) ||
                        typeName(ds).contains(filter) || linkFile(entry).contains(filter);
            for (const QString& t : entry.tags)
                keep = keep || t.contains(filter);
            if (!keep)
                continue;
        }
        kept << name;
    }
    // (Feusz, dataset hierarchy H2) the Folder grouping: the folders of
    // the names as a tree, before the datasets in each, open unless
    // closed before
    const bool byFolder = m_grouping == QLatin1String("folder");
    // (rows are dragged into folders only where these show)
    if (!m_checkable)
        m_view->setDragEnabled(byFolder);
    std::map<QString, QTreeWidgetItem*> folderItems;
    if (byFolder) {
        std::map<QString, int> counts;
        for (const QString& n : kept)
            for (QString f = datapath::folderOf(n); !f.isEmpty(); f = datapath::folderOf(f))
                ++counts[f];
        const QIcon folderIcon = style()->standardIcon(QStyle::SP_DirIcon);
        // (sorted: each folder after the one it is in)
        for (const QString& f : datapath::folders(kept)) {
            QTreeWidgetItem* parent = folderItems[datapath::folderOf(f)];
            auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_view);
            item->setText(Name, datapath::leafOf(f));
            item->setIcon(Name, folderIcon);
            item->setData(Name, kFolderRole, f);
            item->setToolTip(Name, f);
            item->setText(Size, tr("%n dataset(s)", nullptr, counts[f]));
            item->setForeground(Size, dim);
            Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
            if (!m_checkable)
                flags |= Qt::ItemIsEditable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
            item->setFlags(flags);
            folderItems[f] = item;
        }
        folderItems.erase(QString());
    }
    for (const QString& name : kept) {
        const DatasetEntry& entry = m_doc->datasets().at(name);
        const Dataset& ds = *entry.dataset;
        const QString size = sizeText(*m_doc->evaluated(name));
        const QString file = linkFile(entry);
        const DatasetAppearance look = datasetAppearance(*m_doc, name, &used);
        QList<QTreeWidgetItem*> parents;
        if (byFolder)
            parents << (folderItems.count(datapath::folderOf(name))
                            ? folderItems.at(datapath::folderOf(name))
                            : nullptr);
        else if (m_grouping == QLatin1String("filename"))
            parents << groupItem(file, file);
        else if (m_grouping == QLatin1String("type"))
            parents << groupItem(typeName(ds), QString());
        else if (m_grouping == QLatin1String("size"))
            parents << groupItem(size, QString());
        else if (m_grouping == QLatin1String("tags")) {
            if (entry.tags.isEmpty())
                parents << groupItem(tr("None"), QString());
            for (const QString& t : entry.tags)
                parents << groupItem(t, QString());
        } else
            parents << nullptr;
        for (QTreeWidgetItem* parent : parents) {
            auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_view);
            item->setData(Name, kNameRole, name);
            item->setText(Name, byFolder ? datapath::leafOf(name) : name);
            item->setText(Dims, ds.dimensions() < 0 ? tr("nD") : QString::number(ds.dimensions()));
            item->setText(Type, ds.dataType());
            item->setText(Size, size);
            // (dataset_editor.md §5: the size quiet, datasets not used dimmed)
            item->setIcon(Name, datasetIcon(look, m_view->palette().color(QPalette::Text)));
            item->setToolTip(Name, appearanceTip(*m_doc, name, look));
            item->setForeground(Size, dim);
            if (!look.used)
                item->setForeground(Name, dim);
            item->setText(Tags, entry.tags.join(QLatin1Char(' ')));
            if (!m_checkable)
                item->setFlags(item->flags() | Qt::ItemIsEditable);
            if (m_checkable)
                item->setCheckState(Name, m_checked.contains(name) ? Qt::Checked : Qt::Unchecked);
        }
    }
    for (const auto& [key, g] : groups) {
        m_view->addTopLevelItem(g);
        g->setExpanded(true);
    }
    for (const auto& [f, item] : folderItems)
        item->setExpanded(!m_collapsed.contains(f));
    m_view->setRootIsDecorated(!groups.empty() || !folderItems.empty());
    // the selection again, once the items are in the view (an item in a
    // group not yet added cannot be selected)
    QTreeWidgetItem* current = nullptr;
    for (QTreeWidgetItem* item : datasetItems())
        if (selected.contains(item->data(Name, kNameRole).toString())) {
            item->setSelected(true);
            if (!current)
                current = item;
        }
    if (current)
        m_view->setCurrentItem(current, 0, QItemSelectionModel::NoUpdate);
    markScope();
    m_nameFit->fit();
    // (after the blocker: datasets deleted while selected)
    QMetaObject::invokeMethod(this, &DataBrowser::emitSelected, Qt::QueuedConnection);
}

QStringList DataBrowser::useAsPaths(const QString& name) const {
    // Veusz getMenuUseAs(): Dataset settings taking its dimensions and type
    QStringList out;
    const auto ds = m_doc->dataset(name);
    if (!ds)
        return out;
    std::function<void(const SettingsGroup&)> group = [&](const SettingsGroup& g) {
        for (const auto& node : g.children()) {
            if (node->isGroup()) {
                group(*static_cast<const SettingsGroup*>(node.get()));
                continue;
            }
            const auto* s = static_cast<const Setting*>(node.get());
            const SettingSpec& sp = s->spec();
            // (Veusz: Dataset and its subclasses)
            const bool dataset = sp.cls == QLatin1String("Dataset") ||
                                 sp.cls == QLatin1String("DatasetExtended") ||
                                 sp.cls == QLatin1String("DatasetOrStr");
            if (dataset && sp.dimensions == ds->dimensions() &&
                (sp.datatype == ds->dataType() || sp.datatype == QLatin1String("all")) &&
                !s->path().startsWith(QLatin1String("/StyleSheet/")))
                out << s->path();
        }
    };
    std::function<void(const Widget&)> widget = [&](const Widget& w) {
        group(w.settings());
        for (const auto& c : w.children())
            widget(*c);
    };
    widget(*m_doc->root());
    return out;
}

QMenu* DataBrowser::createContextMenu() {
    // Veusz datasetContextMenu()
    const QStringList names = selectedNames();
    QStringList files;
    for (const QTreeWidgetItem* i : m_view->selectedItems())
        if (const QString f = i->data(Name, kFileRole).toString();
            !f.isEmpty() && f != QLatin1String("/"))
            files << f;
    // (Veusz: Paste whenever the clipboard has datasets)
    const QMimeData* clip = QGuiApplication::clipboard()->mimeData();
    const bool canPaste = clip && clip->hasFormat(QLatin1String(kDataMimeType));
    // (Feusz, dataset_editor.md §8.3: a table as text)
    const bool canPasteText = !canPaste && !m_checkable && clip && clip->hasText();
    const QStringList folders = m_checkable ? QStringList() : selectedFolders();
    if (names.isEmpty() && files.isEmpty() && folders.isEmpty() && !canPaste && !canPasteText)
        return nullptr;
    auto* menu = new QMenu(this);
    if (names.isEmpty() && !folders.isEmpty()) {
        // (Feusz, dataset hierarchy H2) the folders: their datasets
        QStringList inside, linked;
        for (const auto& [n, entry] : m_doc->datasets())
            if (std::any_of(folders.begin(), folders.end(),
                            [&](const QString& f) { return datapath::isWithin(n, f); })) {
                inside << n;
                if (entry.link && !linked.contains(entry.link->filename()))
                    linked << entry.link->filename();
            }
        if (folders.size() == 1)
            menu->addAction(tr("Rename"), QKeySequence(Qt::Key_F2), this, [this] {
                    if (QTreeWidgetItem* item = m_view->currentItem())
                        m_view->editItem(item, Name);
                })->setObjectName(QStringLiteral("FolderRename"));
        menu->addAction(tr("Move to…"), this, [this, folders] {
                bool ok = false;
                const QString to = askFolder(tr("Move folders"), &ok);
                if (ok)
                    moveToFolder({}, folders, to);
            })->setObjectName(QStringLiteral("FolderMove"));
        menu->addAction(tr("Delete"), this, &DataBrowser::deleteSelected)
            ->setObjectName(QStringLiteral("FolderDelete"));
        menu->addAction(tr("Select datasets"), this, [this, inside] { select(inside); })
            ->setObjectName(QStringLiteral("FolderSelect"));
        // ((Feusz, dataset hierarchy H5) as groups)
        if (hdf5Supported())
            menu->addAction(tr("Export as HDF5…"), this, [this, inside, folders] {
                    askExportHdf5(inside, datapath::leafOf(folders.front()));
                })->setObjectName(QStringLiteral("FolderExportHdf5"));
        // (Feusz, dataset hierarchy H4)
        if (folders.size() == 1) {
            QAction* use = menu->addAction(tr("Use as data scope of selected widgets"), this,
                                           [this, f = folders.front()] { useAsDataScope(f); });
            use->setObjectName(QStringLiteral("FolderUseAsScope"));
            use->setEnabled(!m_widgets.isEmpty());
        }
        if (!linked.isEmpty()) {
            menu->addSeparator();
            menu->addAction(tr("Reload linked files"), this,
                            [this, linked] { emit reloadRequested(linked); })
                ->setObjectName(QStringLiteral("FolderReload"));
        }
        if (canPaste)
            menu->addAction(tr("Paste"), this, &DataBrowser::paste);
        return menu;
    }
    if (names.isEmpty()) {
        if (!files.isEmpty())
            fileMenu(menu, files);
        if (canPaste)
            menu->addAction(tr("Paste"), this, &DataBrowser::paste);
        if (canPasteText)
            menu->addAction(tr("Paste as new datasets…"), this, &DataBrowser::pasteTextRequested);
        return menu;
    }
    auto apply = [this](std::unique_ptr<Operation> op) {
        try {
            m_doc->applyOperation(std::move(op));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    };

    // editing: again in the dialog that made it, or the values
    QStringList recreate, plain;
    for (const QString& n : names)
        (DataEditor::canRecreate(*m_doc, n) ? recreate : plain) << n;
    if (!recreate.isEmpty())
        menu->addAction(tr("Edit"), this, [this, recreate] {
            for (const QString& n : recreate)
                emit editRequested(n);
        });
    if (!plain.isEmpty())
        menu->addAction(tr("Edit data"), this, [this, plain] { emit editDataRequested(plain); });
    if (names.size() == 1)
        menu->addAction(tr("Rename"), QKeySequence(Qt::Key_F2), this, &DataBrowser::editName);
    menu->addAction(tr("Delete"), this, &DataBrowser::deleteSelected);
    // (Feusz, dataset hierarchy H2)
    if (!m_checkable)
        menu->addAction(tr("Move to folder…"), this, [this, names] {
                bool ok = false;
                const QString to = askFolder(tr("Move datasets"), &ok);
                if (ok)
                    moveToFolder(names, {}, to);
            })->setObjectName(QStringLiteral("DataMoveToFolder"));

    // linking
    QStringList unlinkFile, unlinkRelation;
    for (const QString& n : names) {
        const auto it = m_doc->datasets().find(n);
        if (it == m_doc->datasets().end() || !datasetCanUnlink(it->second))
            continue;
        (it->second.link ? unlinkFile : unlinkRelation) << n;
    }
    auto unlink = [apply](const QStringList& which) {
        auto op = std::make_unique<OperationMultiple>(tr("unlink datasets"));
        for (const QString& n : which)
            op->add(std::make_unique<OperationDatasetUnlink>(n));
        apply(std::move(op));
    };
    if (!unlinkFile.isEmpty())
        menu->addAction(tr("Unlink file"), this, [unlink, unlinkFile] { unlink(unlinkFile); });
    if (!unlinkRelation.isEmpty())
        menu->addAction(tr("Unlink relation"), this,
                        [unlink, unlinkRelation] { unlink(unlinkRelation); });

    // tags: those of the document, checked if all have it
    QMenu* tags = menu->addMenu(tr("Tags"));
    QStringList allTags;
    for (const auto& [n, entry] : m_doc->datasets())
        for (const QString& t : entry.tags)
            if (!allTags.contains(t))
                allTags << t;
    allTags.sort();
    for (const QString& tag : allTags) {
        bool all = true;
        for (const QString& n : names)
            all = all && m_doc->datasets().at(n).tags.contains(tag);
        QAction* a = tags->addAction(tag, this, [apply, tag, names, all] {
            if (all)
                apply(std::make_unique<OperationDataUntag>(tag, names));
            else
                apply(std::make_unique<OperationDataTag>(tag, names));
        });
        a->setCheckable(true);
        a->setChecked(all);
    }
    tags->addAction(tr("Add…"), this, [this, apply, names] {
        bool ok = false;
        QString tag = QInputDialog::getText(this, tr("New tag"), tr("Enter new tag"),
                                            QLineEdit::Normal, QString(), &ok);
        tag = tag.trimmed().remove(QLatin1Char(' '));
        if (ok && !tag.isEmpty())
            apply(std::make_unique<OperationDataTag>(tag, names));
    });
    menu->addAction(tr("Copy"), this, &DataBrowser::copySelected);
    // (Feusz, colour design §2) a text dataset of their names, for a
    // binding to give dataset settings
    menu->addAction(tr("Create text dataset of names"), this, [this, names] {
        QString name = QStringLiteral("names");
        for (int i = 2; m_doc->dataset(name); ++i)
            name = QStringLiteral("names%1").arg(i);
        try {
            m_doc->applyOperation(OperationDatasetsSet::one(
                name, std::make_shared<const DatasetText>(names)));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    })->setObjectName(QStringLiteral("DataNamesDataset"));
    // (Feusz) the datasets written to a CSV file (Veusz #622)
    menu->addAction(tr("Export as CSV…"), this, [this, names] {
        const QString csv = datasetsCsv(*m_doc, names);
        if (csv.isEmpty()) {
            emit errorMessage(tr("Only 1D, text and date datasets can be exported as CSV"));
            return;
        }
        const QString fn = QFileDialog::getSaveFileName(
            this, tr("Export datasets"), names.size() == 1 ? datapath::leafOf(names.front()) + QStringLiteral(".csv")
                                                           : QStringLiteral("datasets.csv"),
            tr("CSV files (*.csv);;All files (*)"));
        if (fn.isEmpty())
            return;
        QSaveFile f(fn);
        if (!f.open(QIODevice::WriteOnly) || f.write(csv.toUtf8()) < 0 || !f.commit())
            emit errorMessage(tr("Could not write %1: %2").arg(fn, f.errorString()));
    })->setObjectName(QStringLiteral("DataExportCsv"));
    // ((Feusz, dataset hierarchy H5) all kinds, the folders as groups)
    if (hdf5Supported())
        menu->addAction(tr("Export as HDF5…"), this, [this, names] {
                askExportHdf5(names, names.size() == 1 ? datapath::leafOf(names.front())
                                                       : QStringLiteral("datasets"));
            })->setObjectName(QStringLiteral("DataExportHdf5"));

    // the settings it could be used in
    if (names.size() == 1) {
        QMenu* useAs = menu->addMenu(tr("Use as"));
        for (const QString& path : useAsPaths(names.front())) {
            // ((Feusz, dataset hierarchy H3) named in the widget's scope)
            QString value = names.front();
            if (const Setting* s = m_doc->resolveSetting(nullptr, path); s && s->widget())
                value = scopedReference(*s->widget(), value);
            useAs->addAction(path, this, [apply, path, value] {
                apply(OperationSettingSet::value(path, value));
            });
        }
    }
    if (canPaste)
        menu->addAction(tr("Paste"), this, &DataBrowser::paste);
    if (canPasteText)
        menu->addAction(tr("Paste as new datasets…"), this, &DataBrowser::pasteTextRequested);
    return menu;
}

void DataBrowser::copySelected() {
    // Veusz _copy(): generateDatasetsMime()
    const QStringList names = selectedNames();
    if (names.isEmpty())
        return;
    auto* mime = new QMimeData;
    mime->setText(datasetsPlainText(*m_doc, names));
    mime->setData(QLatin1String(kDataMimeType), datasetsMimeText(*m_doc, names).toUtf8());
    QGuiApplication::clipboard()->setMimeData(mime);
}

void DataBrowser::paste() {
    // Veusz _paste(): OperationDataPaste
    const QMimeData* clip = QGuiApplication::clipboard()->mimeData();
    if (clip && !clip->hasFormat(QLatin1String(kDataMimeType)) && clip->hasText() && !m_checkable) {
        // Feusz (dataset_editor.md §8.3): a table from elsewhere, to make
        // new datasets of
        emit pasteTextRequested();
        return;
    }
    if (!clip || !clip->hasFormat(QLatin1String(kDataMimeType)))
        return;
    try {
        pasteDatasets(*m_doc, QString::fromUtf8(clip->data(QLatin1String(kDataMimeType))));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

void DataBrowser::fileMenu(QMenu* menu, const QStringList& files) {
    // Veusz filenameContextMenu(): the datasets linked to the files
    auto linkedTo = [this, files] {
        QStringList out;
        for (const auto& [n, entry] : m_doc->datasets())
            if (entry.link && files.contains(entry.link->filename()))
                out << n;
        return out;
    };
    menu->addAction(tr("Reload"), this, [this, files] { emit reloadRequested(files); });
    menu->addAction(tr("Unlink all"), this, [this, linkedTo] {
        auto op = std::make_unique<OperationMultiple>(tr("unlink by file"));
        for (const QString& n : linkedTo())
            op->add(std::make_unique<OperationDatasetUnlink>(n));
        try {
            m_doc->applyOperation(std::move(op));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    });
    menu->addAction(tr("Delete all"), this, [this, linkedTo] {
        OperationDatasetsSet::Datasets sets;
        for (const QString& n : linkedTo())
            sets[n] = nullptr;
        try {
            m_doc->applyOperation(
                std::make_unique<OperationDatasetsSet>(std::move(sets), tr("delete by file")));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    });
}

void DataBrowser::editName() {
    QTreeWidgetItem* item = m_view->currentItem();
    if (!item || !item->isSelected() ||
        (item->data(Name, kNameRole).toString().isEmpty() &&
         item->data(Name, kFolderRole).toString().isEmpty()))
        return;
    m_view->editItem(item, Name);
}

namespace {

// The references, one per line, for the user
QString referenceList(const std::vector<DatasetReference>& refs) {
    QStringList lines;
    for (const DatasetReference& r : refs) {
        QString line = r.where;
        if (!r.what.isEmpty() && !r.where.endsWith(QLatin1Char('/') + r.what))
            line += QStringLiteral(" (%1)").arg(r.what);
        if (!r.changeable)
            line += QStringLiteral(" - ") + DataBrowser::tr("not changed: %1").arg(r.why);
        lines << line;
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

bool DataBrowser::renameDataset(const QString& from, const QString& to) {
    if (from == to)
        return false;
    try {
        // (a name that cannot be used: said before asking anything)
        datasetRenameOperation(*m_doc, from, to, false);
        const std::vector<DatasetReference> refs = datasetReferences(*m_doc, from, to);
        const QString caveat = datasetRenameCaveat(*m_doc, from);
        // (references to a name that is not a dataset: they find it now)
        const size_t joined = m_doc->dataset(to) ? 0 : datasetReferences(*m_doc, to).size();
        bool references = false;
        if (!refs.empty() || !caveat.isEmpty()) {
            QMessageBox box(QMessageBox::Question, tr("Rename dataset"), QString(),
                            QMessageBox::NoButton, this);
            box.setObjectName(QStringLiteral("RenameDatasetBox"));
            QPushButton* update = nullptr;
            QPushButton* only = nullptr;
            if (!refs.empty()) {
                box.setText(tr("Dataset '%1' is used in %n place(s). Change them to use '%2'?",
                               nullptr, int(refs.size()))
                                .arg(from, to));
                box.setDetailedText(referenceList(refs));
                update = box.addButton(tr("Rename and change them"), QMessageBox::AcceptRole);
                update->setObjectName(QStringLiteral("RenameUpdate"));
                only = box.addButton(tr("Rename only"), QMessageBox::AcceptRole);
                only->setObjectName(QStringLiteral("RenameOnly"));
                box.setDefaultButton(update);
            } else {
                box.setText(tr("Rename dataset '%1' to '%2'?").arg(from, to));
                only = box.addButton(tr("Rename"), QMessageBox::AcceptRole);
                only->setObjectName(QStringLiteral("RenameOnly"));
                box.setDefaultButton(only);
            }
            box.setInformativeText(caveat);
            box.addButton(QMessageBox::Cancel);
            box.exec();
            if (box.clickedButton() != update && box.clickedButton() != only)
                return false;
            references = box.clickedButton() == update;
        }
        m_doc->applyOperation(datasetRenameOperation(*m_doc, from, to, references));
        if (joined)
            emit message(
                tr("%n place(s) that referred to '%1' now use the dataset.", nullptr, int(joined))
                    .arg(to));
        select({to});
        return true;
    } catch (const Error& e) {
        emit errorMessage(e.message());
        return false;
    }
}

void DataBrowser::deleteSelected() {
    OperationDatasetsSet::Datasets sets;
    for (const QString& n : selectedNames())
        sets[n] = nullptr;
    // (Feusz, dataset hierarchy H2) a folder: the datasets in it
    const QStringList folders = selectedFolders();
    for (const auto& kv : m_doc->datasets())
        if (std::any_of(folders.begin(), folders.end(),
                        [&](const QString& f) { return datapath::isWithin(kv.first, f); }))
            sets[kv.first] = nullptr;
    if (sets.empty())
        return;
    // Feusz (dataset_editor.md §7.4): told what uses them first
    std::vector<DatasetReference> refs;
    for (const auto& [n, ds] : sets)
        for (DatasetReference& r : datasetReferences(*m_doc, n))
            refs.push_back(std::move(r));
    if (!refs.empty()) {
        QMessageBox box(
            QMessageBox::Question, tr("Delete datasets"),
            tr("The datasets are used in %n place(s). Delete them?", nullptr, int(refs.size())),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setObjectName(QStringLiteral("DeleteDatasetBox"));
        box.setDetailedText(referenceList(refs));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    const QString descr = sets.size() == 1 ? tr("delete dataset") : tr("delete datasets");
    try {
        m_doc->applyOperation(std::make_unique<OperationDatasetsSet>(std::move(sets), descr));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

} // namespace feusz::app
