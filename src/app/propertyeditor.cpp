// SPDX-License-Identifier: GPL-3.0-or-later
#include "propertyeditor.h"

#include "backgroundwork.h"
#include "datasetpicker.h"

#include "core/binding.h"
#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/dataset.h"
#include "core/linkedfile.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/parts.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/spec.h"
#include "core/widget.h"
#include "icons.h"
#include "render/colormap.h"
#include "render/palette.h"
#include "render/style.h"
#include "settingicons.h"
#include "textformat.h"
#include "valuemenu.h"
#include "translation.h"
#include "uicolors.h"

#include <QAbstractTextDocumentLayout>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QFileInfo>
#include <QCompleter>
#include <QCursor>
#include <QMouseEvent>
#include <QPointer>
#include <QFileDialog>
#include <QFileSystemModel>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QKeyEvent>
#include <QInputDialog>
#include <QLabel>
#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QStyle>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTextDocument>
#include <QTextEdit>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>

namespace feusz::app {

void MultiLineEdit::focusOutEvent(QFocusEvent* event) {
    QTextEdit::focusOutEvent(event);
    emit focusLost();
}

namespace {

constexpr int kPathRole = Qt::UserRole + 1;  // absolute setting path
constexpr int kGroupRole = Qt::UserRole + 2; // relative group path
constexpr int kLinkRole = Qt::UserRole + 3;  // linked to another setting (not by default)

// Veusz SettingLabel.updateHighlight(): beside a setting's name, a
// drop-down mark while the mouse is on it or it has the focus (a click
// shows its menu), else a link mark if it is linked to another setting
class LabelDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        if (index.data(kPathRole).toString().isEmpty())
            return;
        const bool active =
            (option.state & QStyle::State_MouseOver) ||
            ((option.state & QStyle::State_Selected) && (option.state & QStyle::State_HasFocus));
        const char* name = active                           ? "veusz-dropdown"
                           : index.data(kLinkRole).toBool() ? "veusz-dropdown-link"
                                                            : nullptr;
        if (!name)
            return;
        const int side = std::min(option.rect.height(), 16);
        const QRect mark(option.rect.right() - side, option.rect.center().y() - side / 2, side,
                         side);
        icon(QLatin1String(name)).paint(painter, mark);
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        // (room for the mark)
        return QStyledItemDelegate::sizeHint(option, index) + QSize(18, 0);
    }
};

// Veusz Setting.isReference() and getReference().getPaths(): what the
// setting is linked to, set or by default (its stylesheet setting
// included); empty if it has a value of its own
QStringList referencePaths(const Setting& s) {
    if (s.state().reference)
        return {*s.state().reference};
    if (s.state().value || s.state().expression)
        return {};
    if (const DefaultSpec d = s.effectiveDefault(); !d.ref.isEmpty())
        return {d.ref};
    if (s.stylesheetSetting())
        return {s.stylesheetPath()};
    return {};
}

// Veusz OperationSettingPropagate._recursiveGet(): the widgets under
// `root`, `levels` deep (-1: all), of type `type` and called `name` if
// it is not empty
void widgetsUnder(const Widget& root, const QString& type, const QString& name, int levels,
                  std::vector<const Widget*>& out) {
    if (levels == 0)
        return;
    for (const auto& c : root.children()) {
        if (c->typeName() == type && (name.isEmpty() || c->name() == name))
            out.push_back(c.get());
        widgetsUnder(*c, type, name, levels - 1, out);
    }
}

// the setting's widget, and its path under the widget ("/Line/color")
std::pair<const Widget*, QString> settingWidget(const Document& doc, const QString& settingPath) {
    QString w = settingPath;
    while (w.lastIndexOf(QLatin1Char('/')) > 0) {
        w.truncate(w.lastIndexOf(QLatin1Char('/')));
        try {
            if (const Widget* widget = doc.resolveWidget(nullptr, w))
                return {widget, settingPath.mid(w.size())};
        } catch (const Error&) {
        }
    }
    try {
        return {doc.root(), settingPath}; // (the root's settings)
    } catch (const Error&) {
        return {nullptr, {}};
    }
}

bool isChoiceLike(const SettingSpec& sp) {
    return !sp.choices.isEmpty();
}

bool isEditableChoice(const SettingSpec& sp) {
    // ChoiceOrMore-style settings accept values outside the list
    static const QStringList open = {QStringLiteral("ChoiceOrMore"), QStringLiteral("Color"),
                                     QStringLiteral("FloatChoice")};
    return open.contains(sp.cls);
}

} // namespace

bool isGroupedSettings(const SettingsGroup& group) {
    // Veusz DataColor (setting/collections.py): setnsmode='groupedsetting'
    return group.spec().groupClass == QLatin1String("DataColor");
}

namespace {

// (Feusz) A fill's settings as LabPlot has them: first of which kind it is, a
// colour, a gradient or a pattern, then what belongs to it. In the document it
// is Veusz' style, solid or a pattern, and Feusz' gradient of solid fills.

// The style of a fill; nullptr if the group is none
Setting* fillStyle(const SettingsGroup& g) {
    Setting* s = g.setting(QStringLiteral("style"));
    return s && s->spec().cls == QLatin1String("FillStyleExtended") &&
                   g.setting(QStringLiteral("backcolor"))
               ? s
               : nullptr;
}

QString fillValue(const SettingsGroup& g, const char* name) {
    const Setting* s = g.setting(QLatin1String(name));
    return s ? s->value().toString() : QString();
}

int fillKindOf(const SettingsGroup& g) { // (PropertyEditor::FillKind)
    if (fillValue(g, "style") != QLatin1String("solid"))
        return 2;
    const QString gradient = fillValue(g, "gradient");
    return gradient.isEmpty() || gradient == QLatin1String("none") ? 0 : 1;
}

const QStringList& fillOrder() {
    static const QStringList names = {
        QStringLiteral("gradient"),       QStringLiteral("style"),
        QStringLiteral("color"),          QStringLiteral("gradientColor"),
        QStringLiteral("transparency"),   QStringLiteral("patternspacing"),
        QStringLiteral("linewidth"),      QStringLiteral("linestyle"),
        QStringLiteral("backhide"),       QStringLiteral("backcolor"),
        QStringLiteral("backtransparency")};
    return names;
}

// The settings of a group in the order to show them
std::vector<SettingNode*> inOrder(const SettingsGroup& g) {
    std::vector<SettingNode*> out;
    for (const auto& node : g.children())
        out.push_back(node.get());
    if (!fillStyle(g))
        return out;
    // (a fill's own in the places they have among the others)
    std::vector<SettingNode*> own;
    for (const QString& n : fillOrder())
        if (Setting* s = g.setting(n))
            own.push_back(s);
    size_t next = 0;
    for (SettingNode*& node : out)
        if (!node->isGroup() && fillOrder().contains(node->name()))
            node = own[next++];
    return out;
}

const Setting* firstFillSetting(const SettingsGroup& g) {
    if (fillStyle(g))
        for (const QString& n : fillOrder())
            if (const Setting* s = g.setting(n))
                return s;
    return nullptr;
}

// Whether a fill's setting does nothing for the kind it is of
bool hiddenByFillKind(const Setting& s) {
    const SettingsGroup* g = s.parentGroup();
    // (what follows an expression can be seen and changed)
    if (!g || s.state().expression || !fillStyle(*g) || !fillOrder().contains(s.name()))
        return false;
    const int kind = fillKindOf(*g);
    const QString n = s.name();
    if (n == QLatin1String("color") || n == QLatin1String("transparency"))
        return false;
    if (n == QLatin1String("gradient") || n == QLatin1String("gradientColor"))
        return kind != 1;
    if (n == QLatin1String("backcolor") || n == QLatin1String("backtransparency")) {
        const Setting* off = g->setting(QStringLiteral("backhide"));
        return kind != 2 || (off && off->value().toBool());
    }
    // (Veusz FillStyleExtended: the "dense" ones have no lines)
    return kind != 2 || (n != QLatin1String("style") &&
                         fillValue(*g, "style").contains(QLatin1String("dense")));
}

// Names that say more once the kind is chosen; empty for the usual one
QString fillLabel(const Setting& s) {
    const SettingsGroup* g = s.parentGroup();
    if (!g || !fillStyle(*g))
        return {};
    if (s.name() == QLatin1String("gradient"))
        return PropertyEditor::tr("Direction");
    if (s.name() == QLatin1String("style"))
        return PropertyEditor::tr("Pattern");
    if (s.name() == QLatin1String("color") && fillKindOf(*g) == 1)
        return PropertyEditor::tr("First color");
    return {};
}

} // namespace

PropertyEditor::PropertyEditor(Document* doc, Mode mode, QWidget* parent)
    : QTreeWidget(parent), m_doc(doc), m_mode(mode) {
    setColumnCount(2);
    setHeaderLabels({tr("Setting"), tr("Value")});
    // (Veusz PropertyList: names and controls with no column titles)
    setHeaderHidden(true);
    // Veusz SettingLabel: a mark beside the name, and its menu on a click
    setItemDelegateForColumn(0, new LabelDelegate(this));
    viewport()->setAttribute(Qt::WA_Hover);
    connect(this, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
        const QString path = item->data(0, kPathRole).toString();
        if (column != 0 || path.isEmpty())
            return;
        std::unique_ptr<QMenu> menu(settingMenu(path));
        if (menu)
            menu->exec(QCursor::pos());
    });
    header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    header()->setStretchLastSection(true);
    setRootIsDecorated(mode == Mode::Formatting);
    // (rows as high as their editors: multi-line text and lists are
    // taller than the rest, so the heights are not uniform)
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, &PropertyEditor::showContextMenu);
    connect(this, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* it) {
        const QString g = it->data(0, kGroupRole).toString();
        if (!g.isEmpty() && !m_expanded.contains(g))
            m_expanded << g;
    });
    connect(this, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* it) {
        m_expanded.removeAll(it->data(0, kGroupRole).toString());
    });
    connect(doc, &Document::changed, this, &PropertyEditor::rebuild);
}

PropertyEditor::~PropertyEditor() = default;

void PropertyEditor::setWidgetPath(const QString& path) {
    setWidgetPaths(path.isEmpty() ? QStringList() : QStringList{path});
}

void PropertyEditor::setWidgetPaths(const QStringList& paths) {
    const QStringList others = paths.mid(1);
    if (others == m_others && paths.value(0) == m_widgetPath && m_group.isEmpty())
        return;
    m_others = others;
    m_widgetPath = paths.value(0);
    m_group.clear();
    m_tabbed = false;
    rebuild();
}

void PropertyEditor::setTab(const QStringList& paths, const QString& group) {
    m_others = paths.mid(1);
    m_widgetPath = paths.value(0);
    m_group = group;
    m_tabbed = true;
    rebuild();
}

namespace {

// (Feusz) the settings that take an expression or a function of the document
bool takesFunction(const QString& type, const QString& setting) {
    if (type == QLatin1String("function3d"))
        return setting == QLatin1String("fnx") || setting == QLatin1String("fny") ||
               setting == QLatin1String("fnz");
    return setting == QLatin1String("function") &&
           (type == QLatin1String("function") || type == QLatin1String("implicit") ||
            type == QLatin1String("nonorthfunc") || type == QLatin1String("axis-function"));
}

// where a widget's settings start ("/" for the root's)
QString settingPrefix(const QString& widgetPath) {
    return widgetPath == QLatin1String("/") ? widgetPath : widgetPath + QLatin1Char('/');
}
} // namespace

bool PropertyEditor::othersHave(const QString& relPath, const QString* cls) const {
    for (const QString& other : m_others) {
        try {
            const ResolvedNode n = m_doc->resolve(nullptr, settingPrefix(other) + relPath);
            if (cls ? !n.setting || n.setting->spec().cls != *cls : !n.group)
                return false;
        } catch (const Error&) {
            return false;
        }
    }
    return true;
}

void PropertyEditor::bindSetting(const QString& settingPath) {
    std::vector<const Setting*> settings;
    try {
        settings.push_back(m_doc->resolveSetting(nullptr, settingPath));
        for (const QString& p : otherSettingPaths(settingPath))
            settings.push_back(m_doc->resolveSetting(nullptr, p));
    } catch (const Error& e) {
        emit errorMessage(e.message());
        return;
    }
    Widget* place = binding::placeFor(*m_doc, settings);
    if (!place) {
        emit errorMessage(tr("No page, graph or grid holds these widgets for a binding"));
        return;
    }
    QVariantList targets;
    for (const Setting* s : settings)
        targets << binding::pathFrom(*place, *s);
    KwArgs kw{{QStringLiteral("targets"), QVariant::fromValue(PyTuple{targets})}};
    const QString parentPath = place->path();
    try {
        const QString name = m_doc
                                 ->applyOperation(std::make_unique<OperationWidgetAdd>(
                                     parentPath, binding::kType, QString(), true, -1, kw))
                                 .toString();
        emit widgetRequested(parentPath == QLatin1String("/") ? parentPath + name
                                                              : parentPath + QLatin1Char('/') + name);
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

void PropertyEditor::unbindSetting(const QString& settingPath) {
    const Setting* s = nullptr;
    try {
        s = m_doc->resolveSetting(nullptr, settingPath);
    } catch (const Error&) {
        return;
    }
    const Widget* b = s ? binding::bindingOf(*m_doc, *s) : nullptr;
    if (!b)
        return;
    // (the value it has stays: the binding last gave it)
    QVariantList kept;
    const QStringList paths = binding::targetPaths(*b);
    const std::vector<Setting*> resolved = binding::targets(*m_doc, *b);
    for (qsizetype i = 0; i < paths.size(); ++i)
        if (size_t(i) >= resolved.size() || resolved[size_t(i)] != s)
            kept << paths[i];
    try {
        auto op = OperationSettingSet::value(
            b->settings().setting(QStringLiteral("targets"))->path(),
            QVariant::fromValue(PyTuple{kept}));
        m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

QStringList PropertyEditor::otherSettingPaths(const QString& settingPath) const {
    QStringList out;
    const QString prefix = settingPrefix(m_widgetPath);
    if (!settingPath.startsWith(prefix))
        return out;
    const QString rel = settingPath.mid(prefix.size());
    for (const QString& other : m_others)
        out << settingPrefix(other) + rel;
    return out;
}

void PropertyEditor::setGroup(const QString& path, const QString& group) {
    if (path == m_widgetPath && group == m_group && m_others.isEmpty())
        return;
    m_others.clear();
    m_widgetPath = path;
    m_group = group;
    m_tabbed = false;
    rebuild();
}

void PropertyEditor::rebuild() {
    const int scroll = verticalScrollBar() ? verticalScrollBar()->value() : 0;
    clear();
    m_colors = std::make_unique<render::DocColors>(*m_doc);
    if (m_widgetPath.isEmpty())
        return;
    Widget* w = nullptr;
    try {
        w = m_doc->resolveWidget(nullptr, m_widgetPath);
    } catch (const Error&) {
        m_widgetPath.clear();
        return;
    }

    const SettingsGroup* top = &w->settings();
    for (const QString& name : m_group.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        const SettingsGroup* next = nullptr;
        for (const auto& node : top->children())
            if (node->isGroup() && node->name() == name)
                next = static_cast<const SettingsGroup*>(node.get());
        if (!next)
            return;
        top = next;
    }
    if (m_mode == Mode::Properties && m_group.isEmpty())
        addActions(*w);
    if (m_tabbed)
        addTitle(*w, *top);
    Setting* hide = nullptr;
    const Setting* const kindBefore = m_tabbed && !m_group.isEmpty() ? firstFillSetting(*top) : nullptr;
    for (SettingNode* node : inOrder(*top)) {
        if (node == kindBefore)
            addFillKind(nullptr, *top);
        if (node->isGroup()) {
            const auto& g = *static_cast<SettingsGroup*>(node);
            if (!othersHave(g.relativePath(), nullptr))
                continue;
            if (isGroupedSettings(g)) {
                // (Veusz: among the properties, its first setting a row to
                // open; Feusz, colour design §2: a heading, Color mapping,
                // to open, with all its fields whatever the parts' modes)
                if (m_mode == Mode::Properties)
                    addGroup(nullptr, g);
            } else if (m_tabbed) {
                // (a group in a tab's group; Main has none, they have tabs)
                if (!m_group.isEmpty())
                    addGroup(nullptr, g);
            } else if (m_mode == Mode::Formatting &&
                       // StyleSheet is edited through its own dialog in Veusz
                       !(w->isRoot() && m_group.isEmpty() &&
                         g.name() == QLatin1String("StyleSheet"))) {
                addGroup(nullptr, g);
            }
        } else {
            auto* s = static_cast<Setting*>(node);
            if (s->spec().hidden || hiddenByColorMode(*s) || hiddenByFillKind(*s) ||
                hiddenBySwitch(*s))
                continue;
            // (a tab of a group: all its settings; Veusz PropertyList with
            // showformatting)
            const bool shown = m_tabbed && !m_group.isEmpty()
                                   ? true
                                   : s->spec().formatting == (m_mode == Mode::Formatting);
            if (!shown || !othersHave(s->relativePath(), &s->spec().cls))
                continue;
            // (Veusz updateProperties(): hide last in a tab)
            if (m_tabbed && s->name() == QLatin1String("hide"))
                hide = s;
            else
                addSetting(nullptr, s);
        }
    }
    if (hide)
        addSetting(nullptr, hide);
    // (room for the arrows only if a row opens: else a blank strip at
    // the left, as in a group's tab with no groups inside)
    bool opens = false;
    for (int i = 0; i < topLevelItemCount() && !opens; ++i) {
        const QTreeWidgetItem* item = topLevelItem(i);
        opens = item->childCount() > 0 ||
                item->childIndicatorPolicy() == QTreeWidgetItem::ShowIndicator;
    }
    setRootIsDecorated(opens);
    // (Feusz) Color mapping's fields a little in, not a full step
    if (m_mode == Mode::Properties)
        setIndentation(12);
    if (verticalScrollBar())
        verticalScrollBar()->setValue(scroll);
}

void PropertyEditor::addActions(const Widget& w) {
    // Veusz widget actions (Widget.addAction() in widgets/fit.py and
    // grid.py), shown first by its PropertyList._addActions(); run on each
    // widget edited (Veusz SettingsProxyMulti.onAction())
    struct WidgetActionInfo {
        const char* type;
        const char* name;
        const char* usertext;
        const char* descr;
    };
    static const WidgetActionInfo actions[] = {
        {"fit", "fit", QT_TR_NOOP("Fit function"), QT_TR_NOOP("Fit function")},
        {"fit", "convert", QT_TR_NOOP("Convert to analysis"),
         QT_TR_NOOP("Make it an operation of the Analysis mode, and a plot of the function that "
                    "gives. Its results stay as they are")},
        {"grid", "zeroMargins", QT_TR_NOOP("Zero margins"),
         QT_TR_NOOP("Zero margins of graphs in grid")},
    };
    for (const WidgetActionInfo& a : actions) {
        if (w.typeName() != QLatin1String(a.type))
            continue;
        const QStringList paths = QStringList{m_widgetPath} + m_others;
        bool all = true;
        for (const QString& p : m_others) {
            try {
                all = all && m_doc->resolveWidget(nullptr, p)->typeName() == w.typeName();
            } catch (const Error&) {
                all = false;
            }
        }
        if (!all)
            continue;
        auto* item = new QTreeWidgetItem(this);
        item->setText(0, tr(a.usertext));
        auto* button = new QPushButton(tr(a.usertext));
        button->setToolTip(tr(a.descr));
        const QString name = QString::fromLatin1(a.name);
        connect(button, &QPushButton::clicked, this, [this, paths, name] {
            // (after the click: the action rebuilds this editor)
            QTimer::singleShot(0, this, [this, paths, name] {
                if (runActionInBackground(name, paths))
                    return;
                CommandInterface ci(*m_doc);
                for (const QString& p : paths) {
                    try {
                        ci.Action(name, p);
                    } catch (const Error& e) {
                        emit errorMessage(e.message());
                    }
                }
            });
        });
        setItemWidget(item, 1, button);
    }
}

bool PropertyEditor::runActionInBackground(const QString& name, const QStringList& paths) {
    // (review 9eb892f #12) an action that only computes (a fit) runs on a
    // worker, from a copy of the document, with Cancel; its results are
    // then set, each widget's as one step
    std::vector<WidgetActionOperation> fns;
    for (const QString& p : paths) {
        const WidgetActionOperation* fn = nullptr;
        try {
            fn = widgetActionOperation(m_doc->resolveWidget(nullptr, p)->typeName(), name);
        } catch (const Error&) {
        }
        if (!fn)
            return false;
        fns.push_back(*fn);
    }
    const std::shared_ptr<const Document> copy = m_doc->snapshot();
    std::vector<std::unique_ptr<Operation>> ops(size_t(paths.size()));
    QStringList errors(paths.size());
    const bool finished = runInBackground(
        this, tr("Fitting…"), int(paths.size()),
        [&](const std::atomic<bool>& cancel, std::atomic<int>& done) {
            for (qsizetype i = 0; i < paths.size() && !cancel; ++i) {
                QStringList log;
                try {
                    ops[size_t(i)] = fns[size_t(i)](*copy, paths[i], log);
                } catch (const Error& e) {
                    errors[i] = e.message();
                }
                ++done;
            }
        });
    if (!finished) {
        emit errorMessage(tr("Cancelled: nothing changed"));
        return true;
    }
    for (qsizetype i = 0; i < paths.size(); ++i) {
        if (!errors[i].isEmpty()) {
            emit errorMessage(errors[i]);
            continue;
        }
        try {
            m_doc->applyOperation(std::move(ops[size_t(i)]));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    }
    return true;
}

void PropertyEditor::addGroup(QTreeWidgetItem* parentItem, const SettingsGroup& group) {
    auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(this);
    item->setText(0, isGroupedSettings(group)       ? tr("Color mapping")
                     : group.usertext().isEmpty() ? group.name()
                                                  : specText(group.usertext()));
    item->setData(0, kGroupRole, group.relativePath());
    QFont f = item->font(0);
    f.setBold(true);
    item->setFont(0, f);
    item->setFirstColumnSpanned(true);
    const Setting* const kindBefore = firstFillSetting(group);
    for (SettingNode* node : inOrder(group)) {
        if (node == kindBefore)
            addFillKind(item, group);
        if (node->isGroup()) {
            if (othersHave(static_cast<SettingsGroup*>(node)->relativePath(), nullptr))
                addGroup(item, *static_cast<SettingsGroup*>(node));
        } else if (auto* s = static_cast<Setting*>(node);
                   !s->spec().hidden && !hiddenByColorMode(*s) && !hiddenByFillKind(*s) &&
                   !hiddenBySwitch(*s) &&
                   othersHave(s->relativePath(), &s->spec().cls)) {
            addSetting(item, s);
        }
    }
    item->setExpanded(m_expanded.contains(group.relativePath()));
}

QTreeWidgetItem* PropertyEditor::addSetting(QTreeWidgetItem* parentItem, Setting* s) {
    auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(this);
    const SettingSpec& sp = s->spec();
    item->setText(0, fillLabel(*s).isEmpty()
                         ? (sp.usertext.isEmpty() ? sp.name : specText(sp.usertext))
                         : fillLabel(*s));
    // Veusz SettingLabel.slotDocModified(): the description, what it is
    // linked to; bold if not at its default, bold italic if the widgets
    // edited differ
    QString tip = QStringLiteral("%1\n(%2: %3)").arg(specText(sp.descr), sp.name, sp.cls);
    const QStringList links = referencePaths(*s);
    if (!links.isEmpty())
        tip += QLatin1Char('\n') + tr("Linked to: %1").arg(links.join(QStringLiteral(", ")));
    // (Feusz, plan §7.6, D33) what it follows, and is worth now
    QString problem;
    if (s->state().expression) {
        problem = s->expressionProblem();
        tip += QLatin1Char('\n') + tr("Follows: %1").arg(*s->state().expression) + QLatin1Char('\n') +
               (problem.isEmpty() ? tr("Now: %1").arg(s->toUIText()) : problem);
    }
    // (Feusz, colour design §2) set by a binding: not edited here
    const Widget* bound = binding::bindingOf(*m_doc, *s);
    if (bound)
        tip += QLatin1Char('\n') + tr("Set by the binding %1").arg(bound->path());
    item->setToolTip(0, tip);
    item->setData(0, kPathRole, s->path());
    item->setData(0, kLinkRole,
                  ((s->state().reference || s->state().expression) && !s->isDefault()) ||
                      bound != nullptr);
    const bool multi = multivalued(*s);
    QFont f = item->font(0);
    f.setBold(!s->isDefault() || multi);
    f.setItalic(multi);
    item->setFont(0, f);
    QWidget* editor = makeEditor(s);
    if (!problem.isEmpty())
        item->setForeground(0, errorTextColor());
    if (s->state().expression)
        editor->setToolTip(tip);
    if (bound) {
        editor->setEnabled(false);
        editor->setToolTip(tr("Set by the binding %1").arg(bound->path()));
    }
    setItemWidget(item, 1, editor);
    return item;
}

void PropertyEditor::addGroupedSetting(QTreeWidgetItem* parentItem, const SettingsGroup& group) {
    QTreeWidgetItem* first = nullptr;
    for (const auto& node : group.children()) {
        if (node->isGroup())
            continue;
        auto* s = static_cast<Setting*>(node.get());
        if (s->spec().hidden || hiddenByColorMode(*s) ||
            !othersHave(s->relativePath(), &s->spec().cls))
            continue;
        if (!first) {
            first = addSetting(parentItem, s);
            first->setData(0, kGroupRole, group.relativePath());
        } else {
            addSetting(first, s);
        }
    }
    if (first)
        first->setExpanded(m_expanded.contains(group.relativePath()));
}

void PropertyEditor::addTitle(const Widget& w, const SettingsGroup& group) {
    // Veusz updateProperties(title=...): what the tab is, with an eye
    // (VisibilityButton) for its hide setting
    const bool main = m_group.isEmpty();
    auto* item = new QTreeWidgetItem(this);
    item->setFirstColumnSpanned(true);
    item->setFlags(Qt::ItemIsEnabled);
    auto* cell = new QFrame;
    cell->setObjectName(QStringLiteral("TabTitle"));
    cell->setFrameShape(QFrame::StyledPanel);
    cell->setFrameShadow(QFrame::Sunken);
    auto* layout = new QHBoxLayout(cell);
    layout->setContentsMargins(2, 0, 2, 0);
    layout->setSpacing(4);
    if (Setting* hide = group.setting(QStringLiteral("hide"));
        hide && !hide->spec().hidden && othersHave(hide->relativePath(), &hide->spec().cls)) {
        auto* eye = new QToolButton;
        eye->setObjectName(QStringLiteral("VisibilityButton"));
        eye->setAutoRaise(true);
        eye->setFocusPolicy(Qt::NoFocus);
        eye->setIconSize(QSize(24, 12));
        const bool hidden = hide->value().toBool();
        eye->setIcon(icon(hidden ? QStringLiteral("veusz-eye-grey") : QStringLiteral("veusz-eye")));
        eye->setToolTip(hidden ? tr("Hidden (click to show; set hide to False)")
                               : tr("Visible (click to hide; set hide to True)"));
        const QString path = hide->path();
        connect(eye, &QToolButton::clicked, this,
                [this, path, hidden] { commitValue(path, !hidden); });
        layout->addWidget(eye);
    }
    const QString text = main                         ? tr("Main")
                         : group.usertext().isEmpty() ? group.name()
                                                      : specText(group.usertext());
    auto* label = new QLabel(text);
    label->setToolTip(main ? tr("Main formatting") : text);
    layout->addWidget(label, 1);
    cell->setToolTip(QStringLiteral("%1 (%2)").arg(w.name(), w.typeName()));
    setItemWidget(item, 0, cell);
}

bool PropertyEditor::hiddenBySwitch(const Setting& s) const {
    const SettingsGroup* g = s.parentGroup();
    if (!g || s.state().expression)
        return false;
    // (the switch, and the values of it for which `s` is used)
    struct Use {
        const char* cls;
        const char* by;
        QStringList values;
    };
    const auto use = [](const char* cls, const char* by, const QString& values) {
        return Use{cls, by, values.split(QLatin1Char('|'))};
    };
    static const QHash<QString, QList<Use>> uses = [use] {
        QHash<QString, QList<Use>> out;
        const auto add = [&out](const char* names, const Use& u) {
            for (const QString& n : QString::fromLatin1(names).split(QLatin1Char(' ')))
                out[n] << u;
        };
        const QString on = QStringLiteral("True"), off = QStringLiteral("False");
        // axisfunction.py: an axis linked to another has its range
        add("linkedaxis", use("BoolSwitch", "linked", on));
        add("min max", use("BoolSwitch", "linked", off));
        // boxplot.py: from data, or given
        add("whiskermode values", use("BoolSwitch", "calculate", on));
        add("boxmin whiskermin boxmax whiskermax mean median",
            use("BoolSwitch", "calculate", off));
        // function3d.py
        add("fnx", use("ChoiceSwitch", "mode",
                       QStringLiteral("x=fn(y,z)|x,y,z=fns(t)|x,y=fns(z)|x,z=fns(y)")));
        add("fny", use("ChoiceSwitch", "mode",
                       QStringLiteral("y=fn(x,z)|x,y,z=fns(t)|x,y=fns(z)|y,z=fns(x)")));
        add("fnz", use("ChoiceSwitch", "mode",
                       QStringLiteral("z=fn(x,y)|x,y,z=fns(t)|y,z=fns(x)|x,z=fns(y)")));
        return out;
    }();
    for (const Use& u : uses.value(s.name())) {
        const Setting* by = g->setting(QLatin1String(u.by));
        if (!by || by->spec().cls != QLatin1String(u.cls))
            continue;
        // (used by any of the parts edited together)
        if (u.values.contains(by->toUIText()))
            return false;
        for (const QString& p : otherSettingPaths(by->path())) {
            try {
                if (const Setting* o = m_doc->resolveSetting(nullptr, p);
                    o && u.values.contains(o->toUIText()))
                    return false;
            } catch (const Error&) {
            }
        }
        return true;
    }
    return false;
}

bool PropertyEditor::multivalued(const Setting& s) const {
    // Veusz SettingsProxyMulti.multivalued()
    if (m_others.isEmpty())
        return false;
    const QString text = s.editText();
    for (const QString& path : otherSettingPaths(s.path())) {
        try {
            if (const Setting* o = m_doc->resolveSetting(nullptr, path); o && o->editText() != text)
                return true;
        } catch (const Error&) {
        }
    }
    return false;
}

QWidget* PropertyEditor::valueEditor(QWidget* cell) {
    if (cell)
        if (auto* inner = cell->property("valueEditor").value<QWidget*>())
            return inner;
    return cell;
}

namespace {

// Veusz Dataset._populateEntries(): of the dimensions and type wanted
bool datasetWanted(const SettingSpec& sp, const Dataset& ds) {
    const bool okdims = sp.dimensions == 0 || ds.dimensions() == sp.dimensions;
    const bool oktype = sp.datatype.isEmpty() || sp.datatype == QLatin1String("all") ||
                        ds.dataType() == sp.datatype;
    return okdims && oktype;
}

} // namespace

QWidget* PropertyEditor::makeEditor(Setting* s) {
    const SettingSpec& sp = s->spec();
    const QString path = s->path();
    QString text;
    try {
        text = s->editText();
    } catch (const Error& e) {
        text = e.message();
    }

    // (Feusz, plan §7.6, D33) an expression is typed, whatever the setting
    if (s->state().expression)
        return expressionEditor(path, text);

    if (sp.cls == QLatin1String("Colormap")) {
        // Veusz controls Colormap: the maps, with previews
        QComboBox* combo = textCombo(path, render::colorMapNames(*m_doc), text);
        combo->setIconSize(settingIconSize(sp.cls));
        for (int i = 0; i < combo->count(); ++i)
            combo->setItemIcon(i, settingIcon(*m_doc, sp.cls, combo->itemText(i)));
        return combo;
    }

    if (sp.cls == QLatin1String("Palette")) {
        // (Feusz) the palettes, with previews
        QComboBox* combo = textCombo(path, render::paletteNames(*m_doc), text);
        combo->setIconSize(settingIconSize(sp.cls));
        for (int i = 0; i < combo->count(); ++i)
            combo->setItemIcon(i, settingIcon(*m_doc, sp.cls, combo->itemText(i)));
        return combo;
    }

    if (sp.cls == QLatin1String("Color"))
        return colorEditor(path, text);

    if (sp.name == QLatin1String("gradient") && s->parentGroup() && fillStyle(*s->parentGroup()))
        return gradientEditor(*s);

    if (sp.cls == QLatin1String("FloatSlider"))
        return sliderEditor(path, sp, text);

    if (sp.cls == QLatin1String("Notes") || sp.cls == QLatin1String("FloatDict"))
        return multiLineEditor(path, text, sp.cls == QLatin1String("Notes"));

    if (sp.cls == QLatin1String("Int")) {
        // Veusz controls Int: a spin box within the setting's limits
        auto* spin = new QSpinBox;
        spin->setRange(sp.minval.isValid() ? sp.minval.toInt() : -1000000000,
                       sp.maxval.isValid() ? sp.maxval.toInt() : 1000000000);
        spin->setValue(text.toInt());
        spin->setKeyboardTracking(false); // (typed numbers count when done)
        connect(spin, &QSpinBox::valueChanged, this,
                [this, path](int v) { commit(path, QString::number(v)); });
        return spin;
    }

    if (sp.cls == QLatin1String("DatasetOrStr")) {
        // Veusz controls DatasetOrString: a dataset, or text in a larger
        // editor
        QComboBox* combo = datasetCombo(path, sp, text);
        markMissingDataset(combo, text, true);
        return withTextBox(path, combo, [combo] { return combo->currentText(); }, sp.readonly);
    }

    if (sp.cls == QLatin1String("BindingValues")) {
        // (Feusz, colour design §2) one field, as X data: a dataset's name
        // (listed), a list, a number or text, or an expression; how it
        // reads shown beside it
        auto* box = new QWidget;
        auto* layout = new QHBoxLayout(box);
        layout->setContentsMargins(0, 0, 0, 0);
        QComboBox* combo = datasetCombo(path, sp, text);
        layout->addWidget(combo, 1);
        auto* reading = new QLabel;
        reading->setObjectName(QStringLiteral("ValuesReading"));
        if (const Widget* b = s->widget()) {
            const binding::ValuesReading r = binding::readValues(*m_doc, *b);
            reading->setText(r.problem.isEmpty() ? binding::describe(r) : r.problem);
            reading->setToolTip(r.values.join(QStringLiteral(", ")));
            if (!r.problem.isEmpty())
                reading->setStyleSheet(QStringLiteral("color: ") + errorTextColor().name());
        }
        layout->addWidget(reading);
        return box;
    }

    if (sp.cls == QLatin1String("Dataset") || sp.cls == QLatin1String("DatasetExtended")) {
        QComboBox* combo = datasetCombo(path, sp, text);
        markMissingDataset(combo, text, sp.cls == QLatin1String("DatasetExtended"));
        return withDataButton(combo);
    }

    if (sp.cls == QLatin1String("DataScope"))
        return dataScopeEditor(path, text);

    if (sp.cls == QLatin1String("Axis"))
        return textCombo(path, axisNames(*s), text);

    if (sp.cls == QLatin1String("WidgetChoice")) {
        // Veusz controls WidgetChoice: the widgets it may name
        QStringList names;
        try {
            if (const Widget* w = m_doc->resolveWidget(nullptr, m_widgetPath))
                for (const auto& [name, widget] : widgetChoices(*w, sp.widgetTypes))
                    names << name;
        } catch (const Error&) {
        }
        return textCombo(path, names, text);
    }

    if (sp.cls == QLatin1String("Str")) {
        if (s->widget() && takesFunction(s->widget()->typeName(), sp.name))
            return functionCombo(path, s->widget()->typeName(), sp.name, text);
        return stringEditor(path, sp, text);
    }

    if (sp.cls == QLatin1String("LineSet") || sp.cls == QLatin1String("FillSet"))
        return styleSetEditor(path, *s);

    if (sp.cls == QLatin1String("Datasets") || sp.cls == QLatin1String("Strings") ||
        sp.cls == QLatin1String("BindingTargets")) {
        QVariantList items;
        pySequence(s->value(), &items);
        QStringList values;
        for (const QVariant& v : items)
            values << v.toString();
        return listEditor(path, sp, values);
    }

    if (sp.cls == QLatin1String("ImageFilename") || sp.cls == QLatin1String("SVGFilename") ||
        sp.cls == QLatin1String("Filename"))
        return filenameEditor(path, sp, text);

    if (sp.cls == QLatin1String("DistancePt")) {
        // Veusz controls DistancePt: common sizes in points
        static const QStringList points{
            QStringLiteral("0pt"),  QStringLiteral("0.25pt"), QStringLiteral("0.5pt"),
            QStringLiteral("1pt"),  QStringLiteral("1.5pt"),  QStringLiteral("2pt"),
            QStringLiteral("3pt"),  QStringLiteral("4pt"),    QStringLiteral("5pt"),
            QStringLiteral("6pt"),  QStringLiteral("8pt"),    QStringLiteral("10pt"),
            QStringLiteral("12pt"), QStringLiteral("14pt"),   QStringLiteral("16pt"),
            QStringLiteral("18pt"), QStringLiteral("20pt"),   QStringLiteral("22pt"),
            QStringLiteral("24pt"), QStringLiteral("26pt"),   QStringLiteral("28pt"),
            QStringLiteral("30pt"), QStringLiteral("34pt"),   QStringLiteral("40pt"),
            QStringLiteral("44pt"), QStringLiteral("50pt"),   QStringLiteral("60pt"),
            QStringLiteral("70pt")};
        return textCombo(path, points, text);
    }

    if (sp.cls == QLatin1String("Distance") || sp.cls == QLatin1String("DistanceOrAuto") ||
        sp.cls == QLatin1String("DistancePhysical"))
        return textCombo(path,
                         distanceChoices(text, sp.cls == QLatin1String("DistanceOrAuto"),
                                         sp.cls == QLatin1String("DistancePhysical")),
                         text);

    if (sp.cls == QLatin1String("FontFamily")) {
        // Veusz controls FontFamily: the fonts installed
        return textCombo(path, QFontDatabase::families(), text);
    }

    if (sp.cls == QLatin1String("Bool") || sp.cls == QLatin1String("BoolSwitch")) {
        auto* cb = new QCheckBox;
        // (Qt's Windows 11 style paints the background of the current row's
        // editor when the mouse is over the row, by the role it names. For a
        // check box that is Button, which then fills the box instead of the
        // accent: the white check was not seen)
        cb->setBackgroundRole(QPalette::Window);
        cb->setChecked(text == QLatin1String("True"));
        connect(cb, &QCheckBox::toggled, this, [this, path](bool on) {
            commit(path, on ? QStringLiteral("True") : QStringLiteral("False"));
        });
        return cb;
    }

    if (isChoiceLike(sp) || sp.cls == QLatin1String("FloatOrAuto") ||
        sp.cls == QLatin1String("AxisBound")) {
        auto* combo = new QComboBox;
        for (const QVariant& c : sp.choices)
            combo->addItem(settingIcon(*m_doc, sp.cls, c.toString()), c.toString());
        combo->setIconSize(settingIconSize(sp.cls));
        if (sp.cls == QLatin1String("FloatOrAuto") || sp.cls == QLatin1String("AxisBound"))
            combo->addItem(QStringLiteral("Auto"));
        const bool editable = isEditableChoice(sp) || sp.cls == QLatin1String("FloatOrAuto") ||
                              sp.cls == QLatin1String("AxisBound");
        combo->setEditable(editable);
        if (combo->findText(text) < 0 && editable)
            combo->addItem(text);
        combo->setCurrentIndex(combo->findText(text));
        if (editable) {
            connect(combo->lineEdit(), &QLineEdit::editingFinished, this,
                    [this, path, combo] { commitTyped(path, combo->lineEdit()); });
        }
        connect(combo, &QComboBox::activated, this,
                [this, path, combo](int) { commit(path, combo->currentText()); });
        return combo;
    }

    auto* edit = new QLineEdit(text);
    connect(edit, &QLineEdit::editingFinished, this, [this, path, edit] {
        if (edit->isModified())
            commit(path, edit->text());
    });
    return edit;
}

namespace {} // namespace

QStringList PropertyEditor::distanceChoices(const QString& text, bool allowAuto, bool physical) {
    // Veusz controls Distance.updateComboList(): the number in other units
    static const QRegularExpression stripnum(QStringLiteral("[0-9]*/|[^0-9.,]"));
    QString num = text;
    num.remove(stripnum);
    QStringList out{num + QStringLiteral("pt"), num + QStringLiteral("cm"),
                    num + QStringLiteral("mm"), num + QStringLiteral("in")};
    if (!physical)
        out << num + QStringLiteral("%") << QStringLiteral("1/") + num;
    if (allowAuto)
        out.prepend(QStringLiteral("Auto"));
    return out;
}

QWidget* PropertyEditor::sliderEditor(const QString& path, const SettingSpec& sp,
                                      const QString& text) {
    // Veusz controls FloatSlider: a slider (positions of `scale`) and the
    // value as text
    auto* box = new QWidget;
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const double scale = sp.slider.scale != 0 ? sp.slider.scale : 1;
    auto* slider = new QSlider(Qt::Horizontal);
    slider->setMinimum(int(sp.minval.toDouble() / scale));
    slider->setMaximum(int(sp.maxval.toDouble() / scale));
    slider->setPageStep(int(sp.slider.step / scale));
    slider->setTickInterval(int(sp.slider.tick / scale));
    slider->setTickPosition(QSlider::TicksAbove);
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (ok)
        slider->setValue(int(std::lround(value / scale)));
    layout->addWidget(slider, 2);
    auto* edit = new QLineEdit(text);
    layout->addWidget(edit, 1);
    // Veusz movedPosition(): the position times the scale. (Feusz: when it
    // is dragged, set once it is let go. A change makes the editors again,
    // and this slider with them, which ended the drag at its first step.)
    connect(slider, &QSlider::valueChanged, this, [this, path, scale, slider, edit](int pos) {
        const QString value = QString::number(pos * scale);
        if (slider->isSliderDown())
            edit->setText(value);
        else
            commit(path, value);
    });
    connect(slider, &QSlider::sliderReleased, this, [this, path, scale, slider, start = slider->value()] {
        if (slider->value() != start)
            commit(path, QString::number(slider->value() * scale));
    });
    connect(edit, &QLineEdit::editingFinished, this, [this, path, edit] {
        if (edit->isModified())
            commit(path, edit->text());
    });
    return box;
}

namespace {

// Veusz utils.positionFloatingPopup(): `popup` below `anchor`, on the
// screen
void placeBelow(QWidget* popup, QWidget* anchor) {
    if (!anchor)
        return;
    QPoint p =
        anchor->mapToGlobal(QPoint(anchor->width(), anchor->height())) - QPoint(popup->width(), 0);
    if (const QScreen* screen = anchor->screen()) {
        const QRect avail = screen->availableGeometry();
        p.setX(std::clamp(p.x(), avail.left(),
                          std::max(avail.left(), avail.right() - popup->width())));
        p.setY(std::clamp(p.y(), avail.top(),
                          std::max(avail.top(), avail.bottom() - popup->height())));
    }
    popup->move(p);
}

// Veusz controls _FillBox: a popup editing all the options of one fill of a
// list (Veusz BrushExtended); the row is given when it closes
class FillPopup : public QFrame {
    Q_OBJECT

public:
    FillPopup(const Document& doc, const render::DocColors& colors, QVariantList row,
              QWidget* anchor, std::function<void(const QVariantList&)> closing)
        : QFrame(anchor), m_closing(std::move(closing)) {
        setObjectName(QStringLiteral("FillPopup"));
        setWindowFlags(Qt::Popup);
        setAttribute(Qt::WA_DeleteOnClose);
        setFrameShape(QFrame::StyledPanel);
        // (Veusz returnBrushExtended(): the BrushExtended defaults for
        // options not given)
        if (row.size() != 10)
            row = row.mid(0, 3) + QVariantList{0,
                                               QStringLiteral("0.5pt"),
                                               QStringLiteral("solid"),
                                               QStringLiteral("5pt"),
                                               QStringLiteral("background"),
                                               0,
                                               true};
        m_row = row;
        auto* form = new QFormLayout(this);
        auto combo = [&](const QString& cls, const QStringList& items, bool typed, int col) {
            auto* c = new QComboBox;
            c->setEditable(typed);
            c->setInsertPolicy(QComboBox::NoInsert);
            const bool color = cls == QLatin1String("Color");
            c->setIconSize(color ? QSize(16, 12) : settingIconSize(cls));
            for (const QString& item : items) {
                // ((Feusz) "auto:<palette>": the palette's preview)
                const QString pal = color ? render::elementPalette(item) : QString();
                c->addItem(!pal.isEmpty() ? settingIcon(doc, QStringLiteral("Palette"), pal)
                           : color        ? colorIcon(colors, item)
                                          : settingIcon(doc, cls, item),
                           cls == QLatin1String("LineStyle") ? QString() : item, item);
            }
            if (typed) {
                c->setEditText(m_row[col].toString());
                connect(c, &QComboBox::currentTextChanged, this,
                        [this, col](const QString& t) { m_row[col] = t; });
            } else {
                c->setCurrentIndex(c->findData(m_row[col]));
                connect(c, &QComboBox::activated, this,
                        [this, c, col](int i) { m_row[col] = c->itemData(i); });
            }
            return c;
        };
        auto check = [&](int col) {
            auto* c = new QCheckBox;
            c->setChecked(m_row[col].toBool());
            connect(c, &QCheckBox::toggled, this, [this, col](bool on) { m_row[col] = on; });
            return c;
        };
        auto percent = [&](int col) {
            auto* s = new QSpinBox;
            s->setRange(0, 100);
            s->setValue(m_row[col].toInt());
            connect(s, &QSpinBox::valueChanged, this,
                    [this, col](int v) { m_row[col] = qlonglong(v); });
            return s;
        };
        auto distance = [&](int col) {
            auto* e = new QLineEdit(m_row[col].toString());
            connect(e, &QLineEdit::textChanged, this, [this, col](const QString& t) {
                if (isDistance(t))
                    m_row[col] = t;
            });
            return e;
        };
        QStringList styles, lineStyles;
        for (const QVariant& v : settingClassChoices(QStringLiteral("FillStyleExtended")))
            styles << v.toString();
        for (const QVariant& v : settingClassChoices(QStringLiteral("LineStyle")))
            lineStyles << v.toString();
        // ((Feusz, colour design §1) also each dataset's place on a
        // palette, "auto:<palette>")
        QStringList fillColors = colors.names();
        for (const QString& p : render::paletteNames(doc))
            fillColors << QStringLiteral("auto:") + p;
        // (in the order of Veusz BrushExtended)
        const std::pair<QString, QWidget*> rows[] = {
            {tr("Style"), combo(QStringLiteral("FillStyleExtended"), styles, false, 0)},
            {tr("Color"), combo(QStringLiteral("Color"), fillColors, true, 1)},
            {tr("Hide"), check(2)},
            {tr("Transparency"), percent(3)},
            {tr("Line width"), distance(4)},
            {tr("Line style"), combo(QStringLiteral("LineStyle"), lineStyles, false, 5)},
            {tr("Spacing"), distance(6)},
            {tr("Back color"), combo(QStringLiteral("Color"), colors.names(), true, 7)},
            {tr("Back trans."), percent(8)},
            {tr("Back hide"), check(9)}};
        static const char* const names[] = {
            "style",     "color",          "hide",      "transparency",     "linewidth",
            "linestyle", "patternspacing", "backcolor", "backtransparency", "backhide"};
        for (size_t i = 0; i < std::size(rows); ++i) {
            rows[i].second->setObjectName(QString::fromLatin1(names[i]));
            form->addRow(rows[i].first, rows[i].second);
        }
        adjustSize();
        placeBelow(this, anchor);
    }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        // (Veusz: Escape closes, keeping the changes)
        if (event->key() == Qt::Key_Escape) {
            close();
            return;
        }
        QFrame::keyPressEvent(event);
    }
    void closeEvent(QCloseEvent* event) override {
        // (Veusz onSettingChanged(): the options beyond the first three
        // only for a pattern or a transparent fill)
        QVariantList row = m_row;
        if (row[0].toString() == QLatin1String("solid") && row[3].toInt() <= 0)
            row = row.mid(0, 3);
        if (m_closing)
            m_closing(row);
        m_closing = nullptr;
        event->accept();
    }

private:
    QVariantList m_row;
    std::function<void(const QVariantList&)> m_closing;
};

// Veusz controls _EditBox: a popup editor for long text; Return keeps the
// text, Escape the original, a click outside closes it (keeping it)
// the text being edited in TextPopup: Escape puts it back, Return or
// Enter closes it, Ctrl+B, I and U format it
class TextPopupEdit : public QTextEdit {
public:
    TextPopupEdit(QWidget* parent, std::function<void(bool)> done)
        : QTextEdit(parent), m_done(std::move(done)) {}

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) {
            m_done(false);
            return;
        }
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            m_done(true);
            return;
        }
        if (TextFormatBar::formatKey(this, event))
            return;
        QTextEdit::keyPressEvent(event);
    }

private:
    std::function<void(bool)> m_done;
};

// Veusz _EditBox, with PR #840's formatting buttons above the text
class TextPopup : public QFrame {
public:
    // (`doc`: of a label, which can show values of it)
    TextPopup(const QString& text, bool readOnly, const Document* doc, QWidget* parent,
              std::function<void(const QString&)> closing)
        : QFrame(parent), m_orig(text), m_closing(std::move(closing)) {
        setObjectName(QStringLiteral("TextPopupFrame"));
        setWindowFlags(Qt::Popup);
        setAttribute(Qt::WA_DeleteOnClose);
        setFrameShape(QFrame::StyledPanel);
        m_edit = new TextPopupEdit(this, [this](bool keep) {
            if (!keep)
                m_edit->setPlainText(m_orig);
            close();
        });
        m_edit->setObjectName(QStringLiteral("TextPopup"));
        m_edit->setPlainText(text);
        m_edit->moveCursor(QTextCursor::End);
        m_edit->setReadOnly(readOnly);
        auto* bar = new TextFormatBar(m_edit, this);
        bar->setEnabled(!readOnly);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(1, 1, 1, 1);
        layout->setSpacing(0);
        layout->addWidget(bar);
        layout->addWidget(m_edit, 1);
        if (doc && !readOnly) {
            // (Feusz, plan §7.6) what the document's parts give
            auto* values = new QToolButton(this);
            values->setObjectName(QStringLiteral("InsertValueButton"));
            values->setText(PropertyEditor::tr("Insert value"));
            values->setAutoRaise(true);
            values->setPopupMode(QToolButton::InstantPopup);
            auto* menu = new QMenu(values);
            menu->setObjectName(QStringLiteral("InsertValueMenu"));
            fillValueMenu(menu, *doc, [this](const QString& markup) {
                m_edit->insertPlainText(markup);
                m_edit->setFocus();
            });
            values->setMenu(menu);
            bar->layout()->addWidget(values);
        }
        const int h = fontMetrics().height();
        resize(h * 40, h * 3 + bar->sizeHint().height());
        placeBelow(this, parent);
        setFocusProxy(m_edit);
    }

protected:
    void closeEvent(QCloseEvent* event) override {
        // (Veusz: one line)
        if (m_closing)
            m_closing(m_edit->toPlainText().remove(QLatin1Char('\n')));
        m_closing = nullptr;
        event->accept();
    }

private:
    QString m_orig;
    TextPopupEdit* m_edit;
    std::function<void(const QString&)> m_closing;
};

} // namespace

QWidget* PropertyEditor::stringEditor(const QString& path, const SettingSpec& sp,
                                      const QString& text) {
    // Veusz controls String: the text, and a button for a larger editor
    auto* edit = new QLineEdit(text);
    edit->setReadOnly(sp.readonly);
    // (PR #840: Ctrl+B, I and U format the text here too)
    edit->installEventFilter(this);
    edit->setProperty("formatKeys", true);
    connect(edit, &QLineEdit::editingFinished, this, [this, path, edit] {
        if (edit->isModified())
            commit(path, edit->text());
    });
    return withTextBox(path, edit, [edit] { return edit->text(); }, sp.readonly);
}

bool PropertyEditor::eventFilter(QObject* watched, QEvent* event) {
    auto* edit = qobject_cast<QLineEdit*>(watched);
    if (edit && edit->property("formatKeys").toBool() &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        const bool format =
            key->modifiers() == Qt::ControlModifier &&
            (key->key() == Qt::Key_B || key->key() == Qt::Key_I || key->key() == Qt::Key_U);
        if (format && event->type() == QEvent::ShortcutOverride) {
            // (taken here, not by the window's shortcuts)
            event->accept();
            return true;
        }
        if (format && TextFormatBar::formatKey(edit, key))
            return true;
    }
    return QTreeWidget::eventFilter(watched, event);
}

QWidget* PropertyEditor::withTextBox(const QString& path, QWidget* editor,
                                     std::function<QString()> current, bool readOnly) {
    // Veusz DotDotButton and _EditBox
    auto* cell = new QWidget;
    auto* more = new QToolButton;
    more->setObjectName(QStringLiteral("EditTextButton"));
    more->setText(QStringLiteral("…"));
    more->setToolTip(tr("Edit text"));
    more->setAutoRaise(true);
    connect(more, &QToolButton::clicked, this, [this, path, current, more, readOnly] {
        const QString before = current();
        const Setting* s = m_doc->findSetting(path);
        const bool label = s && isLabelSetting(*s);
        auto* popup =
            new TextPopup(before, readOnly, label ? m_doc : nullptr, more, [this, path, before, readOnly](const QString& t) {
                // (Veusz boxClosing())
                if (!readOnly && t != before)
                    commit(path, t);
            });
        popup->show();
        popup->setFocus();
    });
    auto* layout = new QHBoxLayout(cell);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(editor, 1);
    layout->addWidget(more);
    cell->setProperty("valueEditor", QVariant::fromValue<QWidget*>(editor));
    return cell;
}

QWidget* PropertyEditor::withDataButton(QComboBox* combo) {
    // Feusz (dataset_editor.md §4): "→ Data" beside a dataset setting:
    // the datasets it names (or its expression does) in the Data mode
    auto* cell = new QWidget;
    auto* toData = new QToolButton;
    toData->setObjectName(QStringLiteral("ShowDataButton"));
    toData->setText(QStringLiteral("→"));
    toData->setToolTip(tr("Show the data in the Data mode"));
    toData->setAutoRaise(true);
    connect(toData, &QToolButton::clicked, this, [this, combo] {
        const QString text = combo->currentText().trimmed();
        QStringList names;
        const QString scope = dataScope(); // (what the names are relative to)
        const DataScopeGuard in(scope);
        const QString key = m_doc->scopedKey(text);
        for (const auto& [name, entry] : m_doc->datasets())
            if (name == key || expressionNamesDataset(text, name, scope, m_doc))
                names << name;
        emit showDataRequested(names);
    });
    auto* layout = new QHBoxLayout(cell);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(combo, 1);
    layout->addWidget(toData);
    cell->setProperty("valueEditor", QVariant::fromValue<QWidget*>(combo));
    return cell;
}

namespace {

// A reorder never leaves this editor. The pressed handle keeps receiving
// mouse events until release, without entering a platform drag loop.
class ListCell : public QWidget {
public:
    using Move = std::function<void(int from, int to)>;
    ListCell() { setObjectName(QStringLiteral("ListCell")); }
    void setMove(Move move) { m_move = std::move(move); }
    std::vector<QWidget*> rows;

    void indicate(const QPoint& pos) {
        m_dropAt = rect().contains(pos) ? insertionAt(pos.y()) : -1;
        update();
    }
    void finish(int from, const QPoint& pos) {
        indicate(pos);
        const int at = m_dropAt;
        m_dropAt = -1;
        update();
        const int to = at > from ? at - 1 : at;
        if (at >= 0 && from != to && m_move) {
            auto move = m_move; // committing can rebuild the editor
            move(from, to);
        }
    }

private:
    // the row a drop at `y` goes before (rows.size(): after the last)
    int insertionAt(int y) const {
        int i = 0;
        for (QWidget* r : rows) {
            if (y < r->geometry().center().y())
                break;
            ++i;
        }
        return i;
    }
    void paintEvent(QPaintEvent* e) override {
        QWidget::paintEvent(e);
        if (m_dropAt < 0 || rows.empty())
            return;
        // (where it goes: a line between the rows)
        const int y = m_dropAt < int(rows.size()) ? rows[size_t(m_dropAt)]->geometry().top() - 1
                                                  : rows.back()->geometry().bottom() + 1;
        QPainter p(this);
        p.setPen(QPen(palette().color(QPalette::Highlight), 2));
        p.drawLine(0, y, width(), y);
    }

    Move m_move;
    int m_dropAt = -1;
};

// The handle a list's item is dragged by
class DragHandle : public QLabel {
public:
    DragHandle(ListCell* cell, int row) : QLabel(QStringLiteral("⠿")), m_cell(cell), m_row(row) {
        setObjectName(QStringLiteral("ListDrag"));
        setCursor(Qt::OpenHandCursor);
        setToolTip(QObject::tr("Drag to move this item"));
        setContentsMargins(2, 0, 4, 0);
        setForegroundRole(QPalette::PlaceholderText);
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            setFocus(Qt::MouseFocusReason);
            m_start = e->position().toPoint();
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!m_cell || !m_start || !(e->buttons() & Qt::LeftButton))
            return;
        const QPoint pos = e->position().toPoint();
        if (!m_dragging && (pos - *m_start).manhattanLength() < QApplication::startDragDistance())
            return;
        m_dragging = true;
        setCursor(Qt::ClosedHandCursor);
        m_cell->indicate(mapTo(m_cell, pos));
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton)
            return;
        m_start.reset();
        if (m_dragging && m_cell) {
            m_dragging = false;
            setCursor(Qt::OpenHandCursor);
            m_cell->finish(m_row, mapTo(m_cell, e->position().toPoint()));
        }
    }
    void keyPressEvent(QKeyEvent* e) override {
        if (e->key() == Qt::Key_Escape && m_start)
            cancel();
        else
            QLabel::keyPressEvent(e);
    }
    bool event(QEvent* e) override {
        if (e->type() == QEvent::UngrabMouse || e->type() == QEvent::WindowDeactivate)
            cancel();
        return QLabel::event(e);
    }

private:
    void cancel() {
        m_start.reset();
        if (m_dragging && m_cell)
            m_cell->indicate(QPoint(-1, -1));
        m_dragging = false;
        setCursor(Qt::OpenHandCursor);
    }
    QPointer<ListCell> m_cell;
    int m_row;
    std::optional<QPoint> m_start;
    bool m_dragging = false;
};

} // namespace

QWidget* PropertyEditor::listEditor(const QString& path, const SettingSpec& sp,
                                    const QStringList& values) {
    // Veusz controls MultiSettingWidget (Datasets and Strings): a row for
    // each item, a dataset list or text, with + (a new item after it) and -
    // ((Feusz) and a handle to drag it to another place by)
    auto* cell = new ListCell;
    auto* grid = new QGridLayout(cell);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(0);
    grid->setVerticalSpacing(1);
    // (an empty list shown as one empty item, to type into)
    const QStringList shown = values.isEmpty() ? QStringList{QString()} : values;
    const bool datasets = sp.cls == QLatin1String("Datasets");
    // (Enter sends more than one signal: a list set once, one undo step)
    auto last = std::make_shared<QStringList>(shown);
    auto set = [this, path, last](const QStringList& list) {
        if (list == std::exchange(*last, list))
            return;
        QVariantList items;
        for (const QString& v : list)
            items << v;
        commitValue(path, QVariant::fromValue(PyTuple{items}));
    };
    // the rows as they are now, with what is being typed
    const auto typed = [cell] {
        QStringList list;
        for (QWidget* w : cell->rows) {
            const auto* combo = qobject_cast<QComboBox*>(w);
            list << (combo ? combo->currentText() : static_cast<QLineEdit*>(w)->text());
        }
        return list;
    };
    cell->setMove([set, typed](int from, int to) {
        QStringList list = typed();
        list.move(from, to);
        set(list);
    });
    for (int row = 0; row < shown.size(); ++row) {
        QWidget* control;
        if (datasets) {
            // ((Feusz, dataset hierarchy H4) a tree of them, in the scope)
            auto* combo = new DatasetPicker(m_doc);
            combo->setScope(dataScope());
            combo->setFilter([sp](const Dataset& ds) { return datasetWanted(sp, ds); });
            combo->addItems(datasetNames(sp));
            combo->updateCompleter();
            combo->setEditText(shown[row]);
            connect(combo->lineEdit(), &QLineEdit::editingFinished, this, [set, typed] { set(typed()); });
            connect(combo, &QComboBox::activated, this, [set, typed](int) { set(typed()); });
            control = combo;
        } else {
            auto* edit = new QLineEdit(shown[row]);
            connect(edit, &QLineEdit::editingFinished, this, [set, typed, edit] {
                if (edit->isModified())
                    set(typed());
            });
            control = edit;
        }
        control->setObjectName(QStringLiteral("ListItem"));
        auto* add = new QToolButton;
        add->setObjectName(QStringLiteral("ListAdd"));
        add->setText(QStringLiteral("+"));
        add->setToolTip(tr("Add another item"));
        add->setAutoRaise(true);
        connect(add, &QToolButton::clicked, this, [set, typed, row] {
            QStringList list = typed();
            list.insert(row + 1, QString());
            set(list);
        });
        auto* sub = new QToolButton;
        sub->setObjectName(QStringLiteral("ListRemove"));
        sub->setText(QStringLiteral("−"));
        sub->setToolTip(tr("Remove item"));
        sub->setAutoRaise(true);
        sub->setEnabled(shown.size() > 1);
        connect(sub, &QToolButton::clicked, this, [set, typed, row] {
            QStringList list = typed();
            list.removeAt(row);
            set(list);
        });
        auto* handle = new DragHandle(cell, row);
        handle->setVisible(shown.size() > 1);
        grid->addWidget(handle, row, 0);
        grid->addWidget(control, row, 1);
        grid->addWidget(add, row, 2);
        grid->addWidget(sub, row, 3);
        cell->rows.push_back(control);
        if (sp.cls == QLatin1String("BindingTargets")) {
            // (Feusz) the value each target has now, read only
            QString now;
            try {
                const Setting* t = m_doc->resolveSetting(m_doc->resolveSetting(nullptr, path)->widget(),
                                                         shown[row].trimmed());
                now = t ? t->toUIText() : QString();
            } catch (const Error&) {
                now = shown[row].trimmed().isEmpty() ? QString() : tr("(not found)");
            }
            auto* value = new QLabel(now);
            value->setObjectName(QStringLiteral("TargetValue"));
            value->setEnabled(false); // (greyed)
            value->setToolTip(tr("Its value now"));
            grid->addWidget(value, row, 4);
        }
    }
    grid->setColumnStretch(1, 1);
    return cell;
}

void PropertyEditor::commitTyped(const QString& settingPath, QLineEdit* edit) {
    // (Feusz) an editable box losing the focus sets only what was typed
    // in it: with several widgets selected it shows the first one's value,
    // which Feusz set to all of them when the box was merely left
    if (!edit->isModified())
        return;
    edit->setModified(false);
    commit(settingPath, edit->text());
}

void PropertyEditor::commitValue(const QString& settingPath, const QVariant& value) {
    // (as commit(), for a value rather than text)
    try {
        std::unique_ptr<Operation> op;
        if (const QStringList others = otherSettingPaths(settingPath); others.isEmpty()) {
            op = OperationSettingSet::value(settingPath, value);
        } else {
            auto multi = std::make_unique<OperationMultiple>(tr("change settings"));
            for (const QString& path : QStringList{settingPath} + others)
                multi->add(OperationSettingSet::value(path, value));
            op = std::move(multi);
        }
        auto shared = std::make_shared<std::unique_ptr<Operation>>(std::move(op));
        QMetaObject::invokeMethod(
            this,
            [this, shared] {
                try {
                    m_doc->applyOperation(std::move(*shared));
                } catch (const Error& e) {
                    emit errorMessage(e.message());
                }
            },
            Qt::QueuedConnection);
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

QWidget* PropertyEditor::filenameEditor(const QString& path, const SettingSpec& sp,
                                        const QString& text) {
    // Veusz controls Filename: the name, completed from the files there,
    // and a button to browse for one
    auto* cell = new QWidget;
    auto* edit = new QLineEdit(text);
    edit->setReadOnly(sp.readonly);
    auto* completer = new QCompleter(edit);
    auto* files = new QFileSystemModel(completer);
    files->setRootPath(QString());
    completer->setModel(files);
    edit->setCompleter(completer);
    connect(edit, &QLineEdit::editingFinished, this, [this, path, edit] {
        if (edit->isModified())
            commit(path, edit->text());
    });
    auto* browse = new QToolButton;
    browse->setObjectName(QStringLiteral("BrowseButton"));
    browse->setText(QStringLiteral("…"));
    browse->setToolTip(tr("Browse for file"));
    browse->setAutoRaise(true);
    browse->setEnabled(!sp.readonly);
    const QString cls = sp.cls;
    connect(browse, &QToolButton::clicked, this, [this, path, edit, cls] {
        // Veusz buttonClicked()
        QString title = tr("Choose file");
        QString filter = tr("All files (*)");
        if (cls == QLatin1String("ImageFilename")) {
            title = tr("Choose image");
            filter = tr("Images (*.png *.jpg *.jpeg *.bmp *.svg *.tiff *.tif *.gif *.xbm "
                        "*.xpm);;") +
                     filter;
        } else if (cls == QLatin1String("SVGFilename")) {
            title = tr("Choose SVG file");
            filter = tr("Images (*.svg);;") + filter;
        }
        const QString file = QFileDialog::getOpenFileName(this, title, edit->text(), filter);
        if (!file.isEmpty())
            commit(path, file);
    });
    auto* layout = new QHBoxLayout(cell);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    cell->setProperty("valueEditor", QVariant::fromValue<QWidget*>(edit));
    return cell;
}

QWidget* PropertyEditor::multiLineEditor(const QString& path, const QString& text, bool wrap) {
    // Veusz controls MultiLine (Notes wraps words): as high as its text,
    // set when it loses the focus
    auto* edit = new MultiLineEdit;
    edit->setPlainText(text);
    edit->setWordWrapMode(wrap ? QTextOption::WordWrap : QTextOption::NoWrap);
    edit->setTabChangesFocus(true);
    // (with its frame, as Veusz: an empty one showed nothing at all)
    auto fit = [this, edit] {
        const QMargins m = edit->contentsMargins();
        const double h = edit->document()->size().height() + m.top() + m.bottom() +
                         2 * edit->frameWidth();
        const int height = int(std::clamp(h, double(edit->fontMetrics().height() + 8), 2048.0));
        if (edit->minimumHeight() == height && edit->maximumHeight() == height)
            return;
        edit->setFixedHeight(height);
        scheduleDelayedItemsLayout(); // (its row follows)
    };
    connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            edit, fit);
    fit();
    // (only what was typed: with several widgets selected, the text
    // shown is the first one's)
    connect(edit, &MultiLineEdit::focusLost, this, [this, path, edit] {
        if (!edit->document()->isModified())
            return;
        edit->document()->setModified(false);
        commit(path, edit->toPlainText());
    });
    return edit;
}

namespace {

// The settings that give a colour setting its modes: the series' place on
// its palette (Color/value: the widget's colours may be a palette's) and the
// element's colour map with the points' values (MarkerFill/colorMap,
// Color/points); nullptr if it has none
struct ColorModeSettings {
    Setting* seriesValue = nullptr;
    Setting* colorMap = nullptr;
    Setting* points = nullptr;
};

ColorModeSettings colorModeSettings(const Document& doc, const Setting& color) {
    ColorModeSettings out;
    const Widget* w = color.widget();
    if (!w || color.spec().cls != QLatin1String("Color"))
        return out;
    auto find = [&](const QString& rel) -> Setting* {
        try {
            return doc.resolveSetting(w, rel);
        } catch (const Error&) {
            return nullptr;
        }
    };
    out.seriesValue = find(QStringLiteral("Color/value"));
    const QString rel = color.relativePath();
    const qsizetype slash = rel.lastIndexOf(QLatin1Char('/'));
    if (slash > 0) {
        out.points = find(QStringLiteral("Color/points"));
        out.colorMap = out.points ? find(rel.left(slash) + QStringLiteral("/colorMap")) : nullptr;
        if (!out.colorMap)
            out.points = nullptr;
    }
    return out;
}

bool havePointValues(const ColorModeSettings& ms) {
    return ms.points && !ms.points->value().toString().trimmed().isEmpty();
}

// 0 Fixed, 1 Series, 2 Points (PropertyEditor::ColorMode). Points: a
// colour map chosen; Veusz' marker fill map (grey, at its default) only
// once the points' values are
int colorModeOf(const Setting& color, const ColorModeSettings& ms) {
    if (ms.colorMap && ms.colorMap->value().toString() != QLatin1String("none") &&
        (!ms.colorMap->isDefault() || havePointValues(ms)))
        return 2;
    // (Series: a palette's colours, "auto:<palette>"; "auto", Veusz' own
    // automatic colours of the theme, is a fixed choice)
    if (ms.seriesValue && !render::elementPalette(color.value().toString()).isEmpty())
        return 1;
    return 0;
}

// The first palette a widget's colours name ("auto:<palette>"), else
// viridis: the palette Series starts with
QString firstPaletteOf(const Widget& w) {
    QString found;
    w.settings().forEachSetting([&](const Setting* s) {
        if (found.isEmpty() && s->spec().cls == QLatin1String("Color"))
            found = render::elementPalette(s->value().toString());
    });
    return found.isEmpty() ? QStringLiteral("viridis") : found;
}

} // namespace

QToolButton* PropertyEditor::colorModeButton(const QString& path, ColorMode& mode,
                                             Setting*& other) {
    Setting* s = nullptr;
    try {
        s = m_doc->resolveSetting(nullptr, path);
    } catch (const Error&) {
        return nullptr;
    }
    const ColorModeSettings ms = colorModeSettings(*m_doc, *s);
    if (!ms.seriesValue && !ms.colorMap)
        return nullptr;
    mode = ColorMode(colorModeOf(*s, ms));
    other = mode == ColorMode::Points ? ms.colorMap : nullptr;
    auto* button = new QToolButton;
    button->setObjectName(QStringLiteral("ColorMode"));
    button->setAutoRaise(true);
    button->setPopupMode(QToolButton::InstantPopup);
    static const char* const letters[] = {"F", "S", "P"};
    button->setText(QLatin1String(letters[int(mode)]));
    auto* menu = new QMenu(button);
    auto add = [&](ColorMode m, const QString& text, const QString& tip, bool enabled) {
        QAction* a = menu->addAction(text, this, [this, path, m] { setColorMode(path, m); });
        a->setCheckable(true);
        a->setChecked(m == mode);
        a->setEnabled(enabled);
        a->setToolTip(tip);
        a->setObjectName(QStringLiteral("ColorMode") + QLatin1String(letters[int(m)]));
        if (m == mode)
            button->setToolTip(tip);
    };
    add(ColorMode::Fixed, tr("Fixed"), tr("Fixed: this colour"), true);
    if (ms.seriesValue)
        add(ColorMode::Series, tr("Series"),
            tr("Series: the series' place on a palette (Color mapping → Series value)"), true);
    if (ms.colorMap)
        add(ColorMode::Points, tr("Points"),
            tr("Points: each point's value (Color mapping → Point values) on this colour map"), true);
    menu->setToolTipsVisible(true);
    button->setMenu(menu);
    return button;
}

void PropertyEditor::setColorMode(const QString& path, ColorMode mode) {
    auto multi = std::make_unique<OperationMultiple>(tr("change colour mode"));
    for (const QString& p : QStringList{path} + otherSettingPaths(path)) {
        Setting* s = nullptr;
        try {
            s = m_doc->resolveSetting(nullptr, p);
        } catch (const Error&) {
            continue;
        }
        const ColorModeSettings ms = colorModeSettings(*m_doc, *s);
        auto set = [&](const Setting* t, const QString& v) {
            if (t && t->value().toString() != v)
                multi->add(OperationSettingSet::value(t->path(), v));
        };
        switch (mode) {
        case ColorMode::Fixed:
            if (ms.colorMap)
                set(ms.colorMap, QStringLiteral("none"));
            // (from a palette: the colour it has now; "auto" stays, Veusz'
            // automatic colour)
            if (const QString pal = render::elementPalette(s->value().toString());
                !pal.isEmpty())
                set(s, render::autoPaletteColorName(*m_doc, *s->widget(), pal));
            break;
        case ColorMode::Series:
            if (ms.colorMap)
                set(ms.colorMap, QStringLiteral("none"));
            if (render::elementPalette(s->value().toString()).isEmpty())
                set(s, QStringLiteral("auto:") + firstPaletteOf(*s->widget()));
            break;
        case ColorMode::Points:
            if (ms.colorMap && ms.colorMap->value().toString() == QLatin1String("none")) {
                // (the colour's palette if it is a colour map, else Veusz')
                const QString pal = render::elementPalette(s->value().toString());
                set(ms.colorMap, render::colorMapNames(*m_doc).contains(pal) ? pal
                                                                             : QStringLiteral("grey"));
            } else if (ms.colorMap && ms.colorMap->isDefault()) {
                // (Veusz' marker fill map, grey: chosen, as it is)
                multi->add(OperationSettingSet::value(ms.colorMap->path(), ms.colorMap->value()));
            }
            break;
        }
    }
    if (multi->isEmpty())
        return;
    auto shared = std::make_shared<std::unique_ptr<Operation>>(std::move(multi));
    QMetaObject::invokeMethod(
        this,
        [this, shared] {
            try {
                m_doc->applyOperation(std::move(*shared));
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        },
        Qt::QueuedConnection);
}

QWidget* PropertyEditor::colorEditor(const QString& path, const QString& text) {
    auto* box = new QWidget;
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    ColorMode mode = ColorMode::Fixed;
    Setting* other = nullptr;
    if (QToolButton* modeButton = colorModeButton(path, mode, other)) {
        layout->addWidget(modeButton);
        if (mode == ColorMode::Series) {
            layout->addWidget(seriesPaletteEditor(path, text), 1);
            return box;
        }
        if (other) {
            // (Points: the colour map instead)
            QWidget* e = makeEditor(other);
            e->setToolTip(other->spec().usertext);
            layout->addWidget(e, 1);
            return box;
        }
    }

    QStringList names = m_colors->names();
    if (!names.contains(text))
        names << text; // (a colour typed in, as "#ff8000")
    QComboBox* combo = textCombo(path, names, text);
    for (int i = 0; i < combo->count(); ++i)
        combo->setItemIcon(i, colorIcon(*m_colors, combo->itemText(i)));
    layout->addWidget(combo, 1);

    // Veusz Color.slotButtonClicked(): QColorDialog, giving #rrggbb
    auto* button = new QToolButton;
    button->setText(QStringLiteral("..."));
    button->setToolTip(tr("Choose a colour"));
    button->setAutoRaise(true);
    const QColor current = m_colors->get(text);
    connect(button, &QToolButton::clicked, this, [this, path, current] {
        // (Feusz: transparent colours too, as Veusz writes them: #rrggbbaa)
        const QColor c =
            QColorDialog::getColor(current, this, QString(), QColorDialog::ShowAlphaChannel);
        if (c.isValid())
            commit(path, c.alpha() == 255
                             ? c.name()
                             : c.name() + QStringLiteral("%1").arg(c.alpha(), 2, 16,
                                                                   QLatin1Char('0')));
    });
    layout->addWidget(button);
    return box;
}

QWidget* PropertyEditor::seriesPaletteEditor(const QString& path, const QString& text) {
    // (colour design §1) Series: the palette of this colour, the series'
    // place on it ("auto:<palette>"; "auto:-<palette>" reversed)
    auto* box = new QWidget;
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    try {
        m_doc->resolveSetting(nullptr, path);
    } catch (const Error&) {
        return box;
    }
    QString pal = render::elementPalette(text);
    const bool reversed = pal.startsWith(QLatin1Char('-'));
    if (reversed)
        pal = pal.mid(1).trimmed();
    auto* combo = new QComboBox;
    combo->setObjectName(QStringLiteral("ElementPalette"));
    combo->setIconSize(settingIconSize(QStringLiteral("Palette")));
    // (the palettes; the colour theme is "auto"'s, a fixed choice)
    for (const QString& n : render::paletteNames(*m_doc))
        combo->addItem(settingIcon(*m_doc, QStringLiteral("Palette"), n), n,
                       QStringLiteral("auto:") + n);
    if (combo->findData(QStringLiteral("auto:") + pal) < 0)
        combo->addItem(pal, QStringLiteral("auto:") + pal); // (an unknown name)
    combo->setCurrentIndex(combo->findData(QStringLiteral("auto:") + pal));
    combo->setToolTip(tr("The palette of this colour: the series' place on it, among the "
                         "graph's series using it, or Color mapping → Series value"));
    auto* invert = new QToolButton;
    invert->setObjectName(QStringLiteral("PaletteInvert"));
    invert->setText(QStringLiteral("⇄"));
    invert->setAutoRaise(true);
    invert->setCheckable(true);
    invert->setChecked(reversed);
    invert->setEnabled(!pal.isEmpty());
    invert->setToolTip(tr("Reverse the palette"));
    connect(combo, &QComboBox::activated, this, [this, path, combo, invert](int i) {
        QString v = combo->itemData(i).toString();
        if (invert->isChecked() && v.startsWith(QLatin1String("auto:")))
            v = QStringLiteral("auto:-") + v.mid(5);
        commit(path, v);
    });
    connect(invert, &QToolButton::toggled, this, [this, path, pal](bool on) {
        commit(path, (on ? QStringLiteral("auto:-") : QStringLiteral("auto:")) + pal);
    });
    layout->addWidget(combo, 1);
    layout->addWidget(invert);
    return box;
}

void PropertyEditor::applyToOtherParts(const QString& settingPath) {
    // (in each widget edited, from its own setting)
    auto op = std::make_unique<OperationMultiple>(tr("apply to the other parts"));
    for (const QString& path : QStringList{settingPath} + otherSettingPaths(settingPath)) {
        const Setting* s = nullptr;
        try {
            s = m_doc->resolveSetting(nullptr, path);
        } catch (const Error&) {
            continue;
        }
        const Widget* w = s->widget();
        const SettingsGroup* from = s->parentGroup();
        if (!w || !from)
            continue;
        const QVariant v = s->value();
        // (a colour's mode goes with it: its colour map and Invert)
        const bool color = s->spec().cls == QLatin1String("Color");
        for (const auto& node : w->settings().children()) {
            if (!node->isGroup() || node.get() == from)
                continue;
            const auto& to = *static_cast<const SettingsGroup*>(node.get());
            if (isGroupedSettings(to))
                continue;
            const Setting* o = to.findSetting(s->spec().name);
            if (!o || o->spec().hidden || o->spec().cls != s->spec().cls)
                continue;
            if (o->value() != v || o->isDefault())
                op->add(OperationSettingSet::value(o->path(), v));
            if (!color)
                continue;
            for (const char* n : {"colorMap", "colorMapInvert"}) {
                const Setting* a = from->findSetting(QLatin1String(n));
                const Setting* b = to.findSetting(QLatin1String(n));
                if (a && b && (b->value() != a->value() || (b->isDefault() && !a->isDefault())))
                    op->add(OperationSettingSet::value(b->path(), a->value()));
                // (from a part with no colour map: no longer Points)
                else if (!a && b && QLatin1String(n) == QLatin1String("colorMap") &&
                         colorModeOf(*o, colorModeSettings(*m_doc, *o)) == 2)
                    op->add(OperationSettingSet::value(b->path(), QStringLiteral("none")));
            }
        }
    }
    if (op->isEmpty())
        return;
    try {
        m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

bool PropertyEditor::hiddenByColorMode(const Setting& s) const {
    // (colour design §1) a colour and its colour map are one choice: the
    // colour map is chosen in the colour's row (Points), and its Invert
    // shown with it
    const QString name = s.spec().name;
    const Widget* w = s.widget();
    if (!w)
        return false;
    if (name != QLatin1String("colorMap") && name != QLatin1String("colorMapInvert"))
        return false;
    auto find = [&](const QString& rel) -> Setting* {
        try {
            return m_doc->resolveSetting(w, rel);
        } catch (const Error&) {
            return nullptr;
        }
    };
    const QString rel = s.relativePath();
    const QString group = rel.left(rel.lastIndexOf(QLatin1Char('/')) + 1);
    const Setting* color = group.isEmpty() ? nullptr : find(group + QStringLiteral("color"));
    if (!color)
        return false;
    const ColorModeSettings ms = colorModeSettings(*m_doc, *color);
    if (!ms.colorMap)
        return false;
    return name == QLatin1String("colorMap") || colorModeOf(*color, ms) != 2;
}

void PropertyEditor::addFillKind(QTreeWidgetItem* parentItem, const SettingsGroup& fill) {
    const Setting* style = fillStyle(fill);
    if (!othersHave(style->relativePath(), &style->spec().cls))
        return;
    auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(this);
    item->setText(0, tr("Type"));
    item->setToolTip(0, tr("What the area is filled with"));
    const Setting* gradient = fill.setting(QStringLiteral("gradient"));
    auto* combo = new QComboBox;
    combo->setObjectName(QStringLiteral("FillKind"));
    combo->addItem(tr("Color"), int(FillKind::Color));
    if (gradient)
        combo->addItem(tr("Gradient"), int(FillKind::Gradient));
    combo->addItem(tr("Pattern"), int(FillKind::Pattern));
    // (the parts chosen may differ)
    const int kind = fillKindOf(fill);
    bool same = true;
    for (const QString& p : otherSettingPaths(style->path())) {
        try {
            same = same && fillKindOf(*m_doc->resolveSetting(nullptr, p)->parentGroup()) == kind;
        } catch (const Error&) {
        }
    }
    combo->setCurrentIndex(combo->findData(kind));
    QFont f = item->font(0);
    f.setBold(!style->isDefault() || (gradient && !gradient->isDefault()) || !same);
    f.setItalic(!same);
    item->setFont(0, f);
    const QString path = style->path();
    connect(combo, &QComboBox::activated, this, [this, path, combo] {
        setFillKind(path, FillKind(combo->currentData().toInt()));
    });
    setItemWidget(item, 1, combo);
}

void PropertyEditor::setFillKind(const QString& stylePath, FillKind kind) {
    auto multi = std::make_shared<std::unique_ptr<OperationMultiple>>(
        std::make_unique<OperationMultiple>(tr("change fill type")));
    for (const QString& p : QStringList{stylePath} + otherSettingPaths(stylePath)) {
        try {
            const SettingsGroup* g = m_doc->resolveSetting(nullptr, p)->parentGroup();
            if (!g)
                continue;
            // (chosen to be seen: many fills are hidden at first)
            if (const Setting* hide = g->setting(QStringLiteral("hide"));
                hide && hide->value().toBool())
                (*multi)->add(OperationSettingSet::value(hide->path(), false));
            if (fillKindOf(*g) == int(kind))
                continue;
            const auto set = [&](const char* name, const QString& v) {
                const Setting* s = g->setting(QLatin1String(name));
                if (s && s->value().toString() != v)
                    (*multi)->add(OperationSettingSet::value(s->path(), v));
            };
            set("style", kind == FillKind::Pattern ? QStringLiteral("forward diagonals")
                                                   : QStringLiteral("solid"));
            set("gradient", kind == FillKind::Gradient ? QStringLiteral("vertical")
                                                       : QStringLiteral("none"));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    }
    if ((*multi)->isEmpty())
        return;
    // (the rows are made anew: not while this one's list is in use)
    QMetaObject::invokeMethod(
        this,
        [this, multi] {
            try {
                m_doc->applyOperation(std::move(*multi));
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        },
        Qt::QueuedConnection);
}

QWidget* PropertyEditor::gradientEditor(const Setting& s) {
    // the directions, drawn with the fill's colours, and a button to put
    // each colour in the other's place
    const SettingsGroup& g = *s.parentGroup();
    const QString path = s.path();
    const Setting* first = g.setting(QStringLiteral("color"));
    const Setting* second = g.setting(QStringLiteral("gradientColor"));
    auto* box = new QWidget;
    auto* layout = new QHBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* combo = new QComboBox;
    combo->setIconSize(QSize(32, 16));
    const std::pair<const char*, QString> ways[] = {
        {"horizontal", tr("Horizontal")},
        {"vertical", tr("Vertical")},
        {"diagonal down", tr("Diagonal") + QStringLiteral(" \u2198")},
        {"diagonal up", tr("Diagonal") + QStringLiteral(" \u2197")},
        {"radial", tr("Radial")}};
    for (const auto& [value, text] : ways)
        combo->addItem(gradientIcon(*m_colors, QLatin1String(value), first->value().toString(),
                                    second->value().toString()),
                       text, QLatin1String(value));
    combo->setCurrentIndex(combo->findData(s.value().toString()));
    connect(combo, &QComboBox::activated, this,
            [this, path, combo] { commit(path, combo->currentData().toString()); });
    box->setProperty("valueEditor", QVariant::fromValue<QWidget*>(combo));
    layout->addWidget(combo, 1);
    auto* swap = new QToolButton;
    swap->setObjectName(QStringLiteral("SwapColors"));
    swap->setText(QStringLiteral("\u21c4"));
    swap->setToolTip(tr("Swap the two colors"));
    swap->setAutoRaise(true);
    connect(swap, &QToolButton::clicked, this, [this, path] {
        auto multi = std::make_shared<std::unique_ptr<OperationMultiple>>(
            std::make_unique<OperationMultiple>(tr("swap the colors")));
        for (const QString& p : QStringList{path} + otherSettingPaths(path)) {
            const SettingsGroup* fill = m_doc->resolveSetting(nullptr, p)->parentGroup();
            const Setting* a = fill->setting(QStringLiteral("color"));
            const Setting* b = fill->setting(QStringLiteral("gradientColor"));
            (*multi)->add(OperationSettingSet::value(a->path(), b->value()));
            (*multi)->add(OperationSettingSet::value(b->path(), a->value()));
        }
        QMetaObject::invokeMethod(
            this,
            [this, multi] {
                try {
                    m_doc->applyOperation(std::move(*multi));
                } catch (const Error& e) {
                    emit errorMessage(e.message());
                }
            },
            Qt::QueuedConnection);
    });
    layout->addWidget(swap);
    return box;
}

QWidget* PropertyEditor::styleSetEditor(const QString& path, const Setting& s) {
    // Veusz controls ListSet, LineSet and FillSet: a row for each line
    // (style, width, colour, hidden) or fill (style, colour, hidden), and
    // Add (a copy of the last) and Delete (the last)
    const bool lines = s.spec().cls == QLatin1String("LineSet");
    QVariantList rows;
    pySequence(s.value(), &rows);
    std::vector<QVariantList> items;
    for (const QVariant& r : rows) {
        QVariantList f;
        pySequence(r, &f);
        items.push_back(f);
    }
    auto set = [this, path](std::vector<QVariantList> list) {
        QVariantList out;
        for (const QVariantList& f : list)
            out << QVariant::fromValue(PyTuple{f});
        commitValue(path, out);
    };
    auto change = [set, items](int row, int col, const QVariant& v) {
        std::vector<QVariantList> list = items;
        if (list[size_t(row)][col] == v)
            return;
        list[size_t(row)][col] = v;
        set(list);
    };

    auto* frame = new QFrame;
    frame->setFrameShape(QFrame::Box);
    auto* grid = new QGridLayout(frame);
    grid->setContentsMargins(2, 2, 2, 2);
    grid->setSpacing(2);
    const QString styleCls =
        lines ? QStringLiteral("LineStyle") : QStringLiteral("FillStyleExtended");
    const QVariantList& styles = settingClassChoices(styleCls);
    for (int row = 0; row < int(items.size()); ++row) {
        const QVariantList& f = items[size_t(row)];
        if (f.size() < (lines ? 4 : 3))
            continue;
        int col = 0;
        auto* style = new QComboBox;
        style->setObjectName(QStringLiteral("SetStyle"));
        style->setToolTip(lines ? tr("Line style") : tr("Fill style"));
        style->setIconSize(settingIconSize(styleCls));
        for (const QVariant& v : styles)
            style->addItem(settingIcon(*m_doc, styleCls, v.toString()),
                           lines ? QString() : v.toString(), v);
        style->setCurrentIndex(style->findData(f[0]));
        connect(style, &QComboBox::activated, this,
                [change, row, style](int i) { change(row, 0, style->itemData(i)); });
        grid->addWidget(style, row, col++);
        if (lines) {
            auto* width = new QLineEdit(f[1].toString());
            width->setObjectName(QStringLiteral("SetWidth"));
            width->setToolTip(tr("Line width"));
            connect(width, &QLineEdit::editingFinished, this, [this, change, row, width] {
                // (Veusz onWidthChanged(): only a distance)
                if (!width->isModified())
                    return;
                if (isDistance(width->text()))
                    change(row, 1, width->text());
                else
                    emit errorMessage(tr("'%1' is not a distance").arg(width->text()));
            });
            grid->addWidget(width, row, col++);
        }
        const int colorCol = lines ? 2 : 1;
        auto* color = new QToolButton;
        color->setObjectName(QStringLiteral("SetColor"));
        color->setToolTip(lines ? tr("Line color") : tr("Fill color"));
        color->setAutoRaise(true);
        color->setIcon(colorIcon(*m_colors, f[colorCol].toString()));
        const QColor current = m_colors->get(f[colorCol].toString());
        connect(color, &QToolButton::clicked, this, [this, change, row, colorCol, current] {
            // (Veusz onColorClicked(): with its transparency)
            const QColor c = QColorDialog::getColor(current, this, tr("Choose color"),
                                                    QColorDialog::ShowAlphaChannel);
            if (c.isValid())
                change(row, colorCol,
                       c.alpha() == 255
                           ? c.name(QColor::HexRgb)
                           : c.name(QColor::HexRgb) +
                                 QStringLiteral("%1").arg(c.alpha(), 2, 16, QLatin1Char('0')));
        });
        // ((Feusz, colour design §1) or automatic: "auto", or the
        // dataset's place on a palette, "auto:<palette>")
        color->setPopupMode(QToolButton::MenuButtonPopup);
        auto* autoMenu = new QMenu(color);
        autoMenu->setObjectName(QStringLiteral("SetColorAuto"));
        const QString now = f[colorCol].toString();
        auto addAuto = [&](const QString& value, const QString& text, const QIcon& icon) {
            QAction* a = autoMenu->addAction(icon, text, this, [change, row, colorCol, value] {
                change(row, colorCol, value);
            });
            a->setCheckable(true);
            a->setChecked(now == value);
            a->setData(value);
        };
        addAuto(QStringLiteral("auto"), tr("Automatic"), QIcon());
        autoMenu->addSeparator();
        for (const QString& pal : render::paletteNames(*m_doc))
            addAuto(QStringLiteral("auto:") + pal, pal,
                    settingIcon(*m_doc, QStringLiteral("Palette"), pal));
        color->setMenu(autoMenu);
        if (const QString pal = render::elementPalette(now); !pal.isEmpty())
            color->setIcon(settingIcon(*m_doc, QStringLiteral("Palette"), pal));
        grid->addWidget(color, row, col++);
        const int hideCol = lines ? 3 : 2;
        auto* hide = new QCheckBox;
        hide->setObjectName(QStringLiteral("SetHide"));
        hide->setToolTip(lines ? tr("Hide line") : tr("Hide fill"));
        hide->setChecked(f[hideCol].toBool());
        connect(hide, &QCheckBox::toggled, this,
                [change, row, hideCol](bool on) { change(row, hideCol, on); });
        grid->addWidget(hide, row, col++);
        if (!lines) {
            // Veusz FillSet: "..." for the other options of the fill
            auto* more = new QToolButton;
            more->setObjectName(QStringLiteral("SetMore"));
            more->setText(QStringLiteral("…"));
            more->setToolTip(tr("More options"));
            more->setAutoRaise(true);
            connect(more, &QToolButton::clicked, this, [this, set, items, row, more] {
                auto* popup = new FillPopup(*m_doc, *m_colors, items[size_t(row)], more,
                                            [set, items, row](const QVariantList& f) {
                                                if (f == items[size_t(row)])
                                                    return;
                                                std::vector<QVariantList> list = items;
                                                list[size_t(row)] = f;
                                                set(list);
                                            });
                popup->show();
            });
            grid->addWidget(more, row, col++);
        }
    }
    auto* buttons = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add"));
    add->setObjectName(QStringLiteral("SetAdd"));
    connect(add, &QPushButton::clicked, this, [set, items, lines] {
        std::vector<QVariantList> list = items;
        list.push_back(!list.empty() ? list.back()
                       : lines
                           ? QVariantList{QStringLiteral("solid"), QStringLiteral("1pt"),
                                          QStringLiteral("black"), false}
                           : QVariantList{QStringLiteral("solid"), QStringLiteral("black"), false});
        set(list);
    });
    auto* del = new QPushButton(tr("Delete"));
    del->setObjectName(QStringLiteral("SetDelete"));
    del->setEnabled(!items.empty());
    connect(del, &QPushButton::clicked, this, [set, items] {
        std::vector<QVariantList> list = items;
        list.pop_back();
        set(list);
    });
    buttons->addWidget(add);
    buttons->addWidget(del);
    grid->addLayout(buttons, int(items.size()), 0, 1, -1);
    return frame;
}

QComboBox* PropertyEditor::textCombo(const QString& path, const QStringList& items,
                                     const QString& text, QComboBox* made) {
    QComboBox* combo = made ? made : new QComboBox;
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->addItems(items);
    if (combo->findText(text) < 0)
        combo->addItem(text);
    combo->setCurrentIndex(combo->findText(text));
    connect(combo->lineEdit(), &QLineEdit::editingFinished, this,
            [this, path, combo] { commitTyped(path, combo->lineEdit()); });
    connect(combo, &QComboBox::activated, this,
            [this, path, combo](int) { commit(path, combo->currentText()); });
    return combo;
}

QComboBox* PropertyEditor::datasetCombo(const QString& path, const SettingSpec& sp,
                                        const QString& text) {
    // (Feusz, dataset hierarchy H4) the datasets of the dimensions and
    // type wanted, in the data scope, as a tree
    auto* picker = new DatasetPicker(m_doc);
    picker->setObjectName(QStringLiteral("DatasetPicker"));
    picker->setScope(dataScope());
    picker->setFilter([sp](const Dataset& ds) { return datasetWanted(sp, ds); });
    textCombo(path, picker->names(), text, picker);
    picker->updateCompleter();
    // (Veusz #758) several datasets for several widgets, in turn
    if (!m_others.isEmpty()) {
        picker->setMultiple(true);
        connect(picker, &DatasetPicker::pickedSeveral, this,
                [this, path](const QStringList& values) { commitInTurn(path, values); });
    }
    return picker;
}

QWidget* PropertyEditor::functionCombo(const QString& path, const QString& type,
                                       const QString& setting, const QString& text) {
    // (Feusz) an expression, or one of the functions of the document
    auto* combo = new QComboBox;
    combo->setObjectName(QStringLiteral("FunctionPicker"));
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->setCompleter(nullptr); // (what is typed is not made into a name)
    combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    using Settings = QList<std::pair<QString, QVariant>>;
    const auto add = [&](const QString& name, const Function& f, const Settings& settings) {
        for (const auto& [key, value] : settings)
            if (key == setting) {
                combo->addItem(value.toString());
                combo->setItemData(combo->count() - 1,
                                   QStringLiteral("%1: %2").arg(name, f.exprs.join(QStringLiteral(", "))),
                                   Qt::ToolTipRole);
                combo->setItemData(combo->count() - 1, QVariant::fromValue(settings));
            }
    };
    for (const auto& [name, part] : m_doc->parts()) {
        const Function* f = std::get_if<Function>(&part);
        if (!f)
            continue;
        const auto plot = functionPlot(name, *f);
        if (plot && plot->widget == type) {
            // (what it runs along is the function's to say)
            Settings all(plot->settings.begin(), plot->settings.end());
            if (type == QLatin1String("function") &&
                std::none_of(all.begin(), all.end(), [](const auto& p) {
                    return p.first == QLatin1String("variable");
                }))
                all.emplace_back(QStringLiteral("variable"), QStringLiteral("x"));
            add(name, *f, all);
        } else if ((type == QLatin1String("axis-function") ||
                    type == QLatin1String("nonorthfunc")) &&
                   f->over.size() == 1 && f->exprs.size() == 1 && !f->implicit) {
            add(name, *f, {{setting, partReference(name)}});
        }
    }
    if (!combo->count()) {
        combo->addItem(tr("(no function of this kind in the Functions mode)"));
        qobject_cast<QStandardItemModel*>(combo->model())->item(0)->setEnabled(false);
    }
    combo->setCurrentIndex(combo->findText(text));
    combo->setEditText(text);
    combo->lineEdit()->setCursorPosition(0);
    connect(combo->lineEdit(), &QLineEdit::editingFinished, this,
            [this, path, combo] { commitTyped(path, combo->lineEdit()); });
    connect(combo, &QComboBox::activated, this, [this, path, combo](int i) {
        const auto settings = combo->itemData(i).value<Settings>();
        const QString group = path.left(path.lastIndexOf(QLatin1Char('/')) + 1);
        const QString own = path.mid(group.size());
        try {
            auto multi = std::make_unique<OperationMultiple>(tr("change settings"));
            for (const auto& [key, value] : settings)
                for (const QString& p :
                     QStringList{path} + otherSettingPaths(path)) {
                    const QString to = p.left(p.size() - own.size()) + key;
                    if (const Setting* s = m_doc->findSetting(to); s && s->value() != value)
                        multi->add(OperationSettingSet::value(to, value));
                }
            if (multi->isEmpty())
                return;
            // (as commit(): after the box is done with its event)
            auto shared = std::make_shared<std::unique_ptr<Operation>>(std::move(multi));
            QMetaObject::invokeMethod(
                this,
                [this, shared] {
                    try {
                        m_doc->applyOperation(std::move(*shared));
                    } catch (const Error& e) {
                        emit errorMessage(e.message());
                    }
                },
                Qt::QueuedConnection);
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    });
    return withTextBox(path, combo, [combo] { return combo->currentText(); }, false);
}

void PropertyEditor::commitInTurn(const QString& settingPath, const QStringList& values) {
    // Veusz SettingsProxyMulti.onSettingChangedIteratively(): widget i gets
    // value i mod n; ((Feusz, dataset hierarchy) each named in its widget's
    // data scope)
    if (values.isEmpty())
        return;
    try {
        const QString scope = dataScope();
        auto multi = std::make_unique<OperationMultiple>(tr("change settings"));
        const QStringList paths = QStringList{settingPath} + otherSettingPaths(settingPath);
        for (qsizetype i = 0; i < paths.size(); ++i) {
            QString value = values[i % values.size()];
            const Setting* s = m_doc->resolveSetting(nullptr, paths[i]);
            if (!s)
                continue;
            const QString bare = value.startsWith(QLatin1Char('`')) && value.endsWith(QLatin1Char('`'))
                                     ? value.mid(1, value.size() - 2)
                                     : value;
            if (const auto key = datapath::resolve(bare, scope); key && s->widget())
                value = scopedReference(*s->widget(), *key);
            if (s->toUIText() != value)
                multi->add(OperationSettingSet::value(paths[i], value));
        }
        if (!multi->isEmpty())
            m_doc->applyOperation(std::move(multi));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

QStringList PropertyEditor::datasetNames(const SettingSpec& sp) const {
    // Veusz Dataset._populateEntries(): of the dimensions and type wanted;
    // (Feusz, dataset hierarchy H3) in the data scope, named in it
    const QString scope = dataScope();
    QStringList out;
    for (const auto& [name, entry] : m_doc->datasets())
        if (datapath::isWithin(name, scope) && datasetWanted(sp, *entry.dataset))
            out << datapath::reference(name, scope);
    out.sort();
    return out;
}

QString PropertyEditor::dataScope() const {
    try {
        if (const Widget* w = m_doc->resolveWidget(nullptr, m_widgetPath))
            return effectiveDataScope(*w);
    } catch (const Error&) {
    }
    return {};
}

QString PropertyEditor::parentDataScope() const {
    try {
        if (const Widget* w = m_doc->resolveWidget(nullptr, m_widgetPath); w && w->parent())
            return effectiveDataScope(*w->parent());
    } catch (const Error&) {
    }
    return {};
}

QWidget* PropertyEditor::dataScopeEditor(const QString& path, const QString& text) {
    // (Feusz, dataset hierarchy H4) the folders, from the parent's scope
    const QString parent = parentDataScope();
    auto* picker = new DatasetPicker(m_doc);
    picker->setObjectName(QStringLiteral("DataScopePicker"));
    picker->setMode(DatasetPicker::Mode::Folders);
    picker->setScope(parent);
    QComboBox* combo = textCombo(path, picker->names(), text, picker);
    picker->updateCompleter();
    const QString scope = dataScope();
    auto shown = [](const QString& s) {
        return s.isEmpty() ? tr("top level") : s == kNoDataScope ? tr("none") : s;
    };
    // (empty: the parent's, shown faintly)
    combo->lineEdit()->setPlaceholderText(tr("(inherited: %1)").arg(shown(parent)));
    combo->setToolTip(tr("Dataset names here are relative to: %1").arg(shown(scope)));
    bool exists = scope.isEmpty();
    for (const auto& kv : m_doc->datasets())
        exists = exists || datapath::isWithin(kv.first, scope);
    if (!exists) {
        auto* warn = combo->lineEdit()->addAction(
            style()->standardIcon(QStyle::SP_MessageBoxWarning), QLineEdit::TrailingPosition);
        warn->setObjectName(QStringLiteral("DataScopeMissing"));
        warn->setToolTip(scope == kNoDataScope
                             ? tr("The data scope goes above the top level")
                             : tr("No datasets in the folder '%1'").arg(scope));
    }
    return combo;
}

void PropertyEditor::markMissingDataset(QComboBox* combo, const QString& text,
                                        bool nameOnly) const {
    // (an expression is not a name; nor, for some, text)
    if (text.trimmed().isEmpty() || (nameOnly && !isIdentifier(text.trimmed())))
        return;
    const QString scope = dataScope();
    const DataScopeGuard in(scope);
    if (!m_doc->scopedKey(text).isEmpty())
        return;
    const std::optional<QString> path = datapath::resolve(text, scope == kNoDataScope ? QString() : scope);
    auto* warn = combo->lineEdit()->addAction(style()->standardIcon(QStyle::SP_MessageBoxWarning),
                                              QLineEdit::TrailingPosition);
    warn->setObjectName(QStringLiteral("DatasetMissing"));
    warn->setToolTip(tr("Not found: %1").arg(path ? *path : text));
}

QStringList PropertyEditor::axisNames(const Setting& s) const {
    // Veusz Axis._populateEntries(): the children of the widget and its
    // ancestors that are axes in the setting's direction
    QStringList out;
    const Widget* w = nullptr;
    try {
        w = m_doc->resolveWidget(nullptr, m_widgetPath);
    } catch (const Error&) {
        return out;
    }
    const QString direction = s.spec().direction;
    for (; w; w = w->parent())
        for (const auto& c : w->children()) {
            const QString t = c->typeName();
            if (t != QLatin1String("axis") && t != QLatin1String("axis-broken") &&
                t != QLatin1String("axis-function") && t != QLatin1String("axis3d"))
                continue;
            const Setting* d = c->settings().setting(QStringLiteral("direction"));
            if ((direction.isEmpty() || direction == QLatin1String("both") ||
                 (d && d->value().toString() == direction)) &&
                !out.contains(c->name()))
                out << c->name();
        }
    out.sort();
    return out;
}

namespace {
// What typed `text` does to setting `s`: "= limit*1.1" is what it follows
std::unique_ptr<OperationSettingSet> changeTo(const Setting& s, const QString& path,
                                              const QString& text) {
    if (s.takesExpression() && text.trimmed().startsWith(QLatin1Char('=')))
        return OperationSettingSet::expression(path, text.trimmed().mid(1).trimmed());
    return OperationSettingSet::value(path, s.fromUIText(text));
}
} // namespace

QWidget* PropertyEditor::expressionEditor(const QString& path, const QString& text) {
    auto* edit = new QLineEdit(text);
    edit->setObjectName(QStringLiteral("SettingExpression"));
    connect(edit, &QLineEdit::editingFinished, this,
            [this, path, edit] { commit(path, edit->text()); });
    return edit;
}

void PropertyEditor::followExpression(const QString& settingPath, const QString& expr) {
    commit(settingPath, QStringLiteral("= ") + expr.trimmed());
}

void PropertyEditor::commit(const QString& settingPath, const QString& text) {
    if (const QStringList others = otherSettingPaths(settingPath); !others.isEmpty()) {
        // Veusz SettingsProxyMulti.onSettingChanged(): each widget's that
        // differs, in one step
        try {
            auto op = std::make_unique<OperationMultiple>(tr("change settings"));
            for (const QString& path : QStringList{settingPath} + others) {
                Setting* s = m_doc->resolveSetting(nullptr, path);
                if (s->editText() != text)
                    op->add(changeTo(*s, path, text));
            }
            if (op->isEmpty())
                return;
            auto shared = std::make_shared<std::unique_ptr<OperationMultiple>>(std::move(op));
            QMetaObject::invokeMethod(
                this,
                [this, shared] {
                    try {
                        m_doc->applyOperation(std::move(*shared));
                    } catch (const Error& e) {
                        emit errorMessage(e.message());
                    }
                },
                Qt::QueuedConnection);
        } catch (const Error& e) {
            emit errorMessage(e.message());
            rebuild();
        }
        return;
    }
    try {
        Setting* s = m_doc->resolveSetting(nullptr, settingPath);
        if (s->editText() == text)
            return;
        auto change = std::make_shared<std::unique_ptr<OperationSettingSet>>(
            changeTo(*s, settingPath, text));
        // Defer: the edit may come from an editor that rebuild() deletes.
        QMetaObject::invokeMethod(
            this,
            [this, change] {
                try {
                    m_doc->applyOperation(std::move(*change));
                } catch (const Error& e) {
                    emit errorMessage(e.message());
                }
            },
            Qt::QueuedConnection);
    } catch (const Error& e) {
        emit errorMessage(e.message());
        rebuild();
    }
}

void PropertyEditor::stopFollowing(const QString& settingPath) {
    try {
        auto op = std::make_unique<OperationMultiple>(tr("change settings"));
        for (const QString& path : QStringList{settingPath} + otherSettingPaths(settingPath))
            if (const Setting* s = m_doc->resolveSetting(nullptr, path); s && s->state().expression)
                op->add(OperationSettingSet::value(path, s->value()));
        if (!op->isEmpty())
            m_doc->applyOperation(std::move(op));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

void PropertyEditor::resetToDefault(const QString& settingPath) {
    try {
        if (const QStringList others = otherSettingPaths(settingPath); !others.isEmpty()) {
            auto op = std::make_unique<OperationMultiple>(tr("change settings"));
            for (const QString& path : QStringList{settingPath} + others)
                op->add(OperationSettingSet::reset(path));
            m_doc->applyOperation(std::move(op));
            return;
        }
        m_doc->applyOperation(OperationSettingSet::reset(settingPath));
    } catch (const Error& e) {
        emit errorMessage(e.message());
    }
}

void PropertyEditor::showContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = itemAt(pos);
    if (!item)
        return;
    const QString path = item->data(0, kPathRole).toString();
    if (path.isEmpty())
        return;
    std::unique_ptr<QMenu> menu(settingMenu(path));
    if (menu)
        menu->exec(viewport()->mapToGlobal(pos));
}

void PropertyEditor::keyPressEvent(QKeyEvent* event) {
    // Veusz SettingLabel.keyReleaseEvent(): Space shows the menu
    if (event->key() == Qt::Key_Space && currentItem() &&
        !currentItem()->data(0, kPathRole).toString().isEmpty()) {
        const QRect r = visualItemRect(currentItem());
        std::unique_ptr<QMenu> menu(settingMenu(currentItem()->data(0, kPathRole).toString()));
        if (menu)
            menu->exec(viewport()->mapToGlobal(r.bottomLeft()));
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

QMenu* PropertyEditor::settingMenu(const QString& settingPath) {
    // Veusz SettingLabel.settingMenu()
    const Setting* s = nullptr;
    try {
        s = m_doc->resolveSetting(nullptr, settingPath);
    } catch (const Error&) {
    }
    if (!s)
        return nullptr;
    const auto [widget, rel] = settingWidget(*m_doc, settingPath);
    if (!widget)
        return nullptr;
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("SettingMenu"));
    QAction* reset = menu->addAction(tr("Reset to default"));
    reset->setObjectName(QStringLiteral("ResetDefault"));
    connect(reset, &QAction::triggered, this, [this, settingPath] { resetToDefault(settingPath); });

    // (Feusz, plan §7.6, D33) following a variable or an expression
    if (s->takesExpression()) {
        const QString now = s->state().expression.value_or(QString());
        const QString cls = s->spec().cls;
        const bool color = cls == QLatin1String("Color");
        const bool onOff = cls == QLatin1String("Bool") || cls == QLatin1String("BoolSwitch");
        const bool list = cls == QLatin1String("FloatList");
        // (a choice whose items are texts, not numbers)
        const QVariantList& choices = s->spec().choices;
        const bool choice =
            !color && cls != QLatin1String("FloatChoice") &&
            ((!choices.isEmpty() && choices.first().metaType().id() == QMetaType::QString) ||
             cls == QLatin1String("Colormap") || cls == QLatin1String("Palette") ||
             cls == QLatin1String("FontFamily"));
        QMenu* follow = menu->addMenu(tr("Follow a variable"));
        follow->setObjectName(QStringLiteral("FollowVariable"));
        QString one; // (the variable it follows, if that is all)
        for (const auto& [name, part] : m_doc->parts()) {
            const auto* v = std::get_if<Variable>(&part);
            if (!v || ((color || choice) && v->kind != Variable::Kind::Text))
                continue;
            const QString expr = partReference(name);
            if (expr == now)
                one = name;
            const auto value = m_doc->variableValue(name);
            QString shown = value->ok ? variableText(*value, v->kind, v->format).simplified()
                                      : tr("(no value)");
            if (shown.size() > 30)
                shown = shown.left(29) + QChar(0x2026);
            QAction* a = follow->addAction(
                QStringLiteral("%1 = %2").arg(name, shown).replace(QLatin1Char('&'), QLatin1String("&&")));
            a->setData(expr);
            a->setCheckable(true);
            a->setChecked(expr == now);
            connect(a, &QAction::triggered, this,
                    [this, settingPath, expr] { followExpression(settingPath, expr); });
        }
        if (!follow->isEmpty())
            follow->addSeparator();
        QAction* typed = follow->addAction(tr("Expression…"));
        typed->setObjectName(QStringLiteral("FollowExpression"));
        connect(typed, &QAction::triggered, this,
                [this, settingPath, now, color, cls, onOff, list, choice, choices] {
            QStringList names;
            for (const QVariant& c : choices)
                if (names.size() < 6)
                    names << c.toString();
            bool ok = false;
            const QString expr = QInputDialog::getText(
                this, tr("Follow an expression"),
                color ? tr("A variable that is a text, such as “red” or “#2060a0”, or an "
                           "expression, such as “'red' if n > 3 else 'blue'”:")
                : onOff ? tr("An expression that is true or false, such as “n > 3”:")
                : list  ? tr("An expression that gives numbers, such as “[0, limit, 2*limit]”, or "
                            "a dataset:")
                : choice
                    ? (names.isEmpty()
                           ? tr("A variable that is a text, or an expression, such as "
                                "“'grey' if n > 3 else 'spectrum'”:")
                           : tr("An expression that gives one of the choices (%1), such as "
                                "“'%2' if n > 3 else '%3'”:")
                                 .arg(names.join(QStringLiteral(", ")) +
                                          (choices.size() > names.size() ? QStringLiteral(", …")
                                                                         : QString()),
                                      names.first(), names.last()))
                : cls.startsWith(QLatin1String("Dis"))
                    ? tr("An expression in points, such as “size*2”, or a variable that is a "
                         "text such as “2cm”:")
                    : tr("An expression of variables and datasets, such as “limit*1.1”:"),
                QLineEdit::Normal, now, &ok);
            if (ok && !expr.trimmed().isEmpty())
                followExpression(settingPath, expr);
        });
        if (!one.isEmpty()) {
            QAction* go = menu->addAction(tr("Go to variable “%1”").arg(one));
            go->setObjectName(QStringLiteral("GoToVariable"));
            connect(go, &QAction::triggered, this, [this, one] { emit partRequested(one); });
        }
        if (s->state().expression) {
            QAction* stop = menu->addAction(tr("Stop following (keep the value)"));
            stop->setObjectName(QStringLiteral("StopFollowing"));
            connect(stop, &QAction::triggered, this,
                    [this, settingPath] { stopFollowing(settingPath); });
        }
    }

    // (colour design §1, 3B) the same setting of the widget's other parts
    // (its other groups) given this one's value; a colour with its mode,
    // the colour map
    if (const SettingsGroup* part = s->parentGroup();
        part && part->parentGroup() == &widget->settings() && !isGroupedSettings(*part)) {
        std::vector<const Setting*> others;
        for (const auto& node : widget->settings().children()) {
            if (!node->isGroup() || node.get() == part)
                continue;
            const auto& g = *static_cast<const SettingsGroup*>(node.get());
            const Setting* o = g.findSetting(s->spec().name);
            if (o && !o->spec().hidden && o->spec().cls == s->spec().cls)
                others.push_back(o);
        }
        if (!others.empty()) {
            QAction* apply = menu->addAction(tr("Apply to the other parts"));
            apply->setObjectName(QStringLiteral("ApplyToOtherParts"));
            connect(apply, &QAction::triggered, this,
                    [this, settingPath] { applyToOtherParts(settingPath); });
        }
    }

    // the setting's state given to the same setting of other widgets
    // (Veusz OperationSettingPropagate copies what is stored: a value, a
    // link or nothing)
    const SettingState state = s->state();
    const QString relPath = rel;
    auto copyTo = [this, state, relPath](const std::vector<const Widget*>& to,
                                         const QString& descr) {
        auto op = std::make_unique<OperationMultiple>(descr);
        for (const Widget* w : to) {
            const QString path = settingPrefix(w->path()).chopped(1) + relPath;
            if (state.reference || state.expression)
                op->add(OperationSettingSet::state(path, state));
            else if (state.value)
                op->add(OperationSettingSet::value(path, *state.value));
            else
                op->add(OperationSettingSet::reset(path));
        }
        if (op->isEmpty())
            return;
        try {
            m_doc->applyOperation(std::move(op));
        } catch (const Error& e) {
            emit errorMessage(e.message());
        }
    };

    if (!settingPath.startsWith(QLatin1String("/StyleSheet/")) && !widget->isRoot()) {
        // (settings not of the style sheet)
        const QString type = widget->typeName();
        const QString name = widget->name();
        const QString widgetPath = widget->path();
        QMenu* copy = menu->addMenu(tr("Copy to"));
        copy->setObjectName(QStringLiteral("CopyTo"));
        const auto add = [&](const QString& text, const char* objectName, const Widget* root,
                             const QString& called, int levels) {
            QAction* a = copy->addAction(text);
            a->setObjectName(QLatin1String(objectName));
            const QString rootPath = root->path();
            connect(a, &QAction::triggered, this, [this, copyTo, rootPath, type, called, levels] {
                try {
                    const Widget* r = rootPath == QLatin1String("/")
                                          ? m_doc->root()
                                          : m_doc->resolveWidget(nullptr, rootPath);
                    std::vector<const Widget*> to;
                    if (r)
                        widgetsUnder(*r, type, called, levels, to);
                    copyTo(to, tr("propagate setting"));
                } catch (const Error& e) {
                    emit errorMessage(e.message());
                }
            });
        };
        add(tr("all '%1' widgets").arg(type), "CopyTypedWidgets", m_doc->root(), {}, -1);
        add(tr("'%1' siblings").arg(type), "CopyTypedSiblings", widget->parent(), {}, 1);
        add(tr("'%1' widgets called '%2'").arg(type, name), "CopyTypedNamedWidgets", m_doc->root(),
            name, -1);
        copy->addSeparator();
        // (Veusz addCopyToWidgets(): each other widget of the type, its
        // value set there)
        std::vector<const Widget*> all;
        widgetsUnder(*m_doc->root(), type, {}, -1, all);
        QStringList paths;
        for (const Widget* w : all)
            if (w->path() != widgetPath)
                paths << w->path();
        paths.sort();
        const QVariant value = s->value();
        for (const QString& p : paths) {
            QAction* a = copy->addAction(p);
            connect(a, &QAction::triggered, this, [this, p, relPath, value] {
                try {
                    m_doc->applyOperation(
                        OperationSettingSet::value(settingPrefix(p).chopped(1) + relPath, value));
                } catch (const Error& e) {
                    emit errorMessage(e.message());
                }
            });
        }

        // Veusz actionSetStyleSheet(): the value made the style sheet's,
        // the setting back to its default (which follows it)
        QAction* style = menu->addAction(tr("Use as default style"));
        style->setObjectName(QStringLiteral("UseAsDefaultStyle"));
        const QString sheet = s->stylesheetPath();
        bool hasSheet = false;
        try {
            hasSheet = !sheet.isEmpty() && m_doc->resolveSetting(nullptr, sheet);
        } catch (const Error&) {
        }
        style->setEnabled(hasSheet);
        connect(style, &QAction::triggered, this, [this, sheet, settingPath, value] {
            auto op = std::make_unique<OperationMultiple>(tr("make default style"));
            op->add(OperationSettingSet::value(sheet, value));
            op->add(OperationSettingSet::reset(settingPath));
            try {
                m_doc->applyOperation(std::move(op));
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        });
    }

    // (Feusz, colour design §2) bindings: of this setting in the widgets
    // edited, in the order they were chosen; the binding of this one
    if (const Widget* bound = binding::bindingOf(*m_doc, *s)) {
        menu->addSeparator();
        const QString bindingPath = bound->path();
        QAction* go = menu->addAction(tr("Go to binding"));
        go->setObjectName(QStringLiteral("GoToBinding"));
        connect(go, &QAction::triggered, this,
                [this, bindingPath] { emit widgetRequested(bindingPath); });
        QAction* unbind = menu->addAction(tr("Unbind (keep the value)"));
        unbind->setObjectName(QStringLiteral("Unbind"));
        connect(unbind, &QAction::triggered, this,
                [this, settingPath] { unbindSetting(settingPath); });
    } else if (!settingPath.startsWith(QLatin1String("/StyleSheet/")) && !m_others.isEmpty()) {
        menu->addSeparator();
        QAction* bind = menu->addAction(tr("Bind to dataset…"));
        bind->setObjectName(QStringLiteral("BindSetting"));
        bind->setToolTip(tr("Give this setting of the widgets chosen the values of a dataset "
                            "in turn, from a binding widget"));
        connect(bind, &QAction::triggered, this, [this, settingPath] { bindSetting(settingPath); });
    }

    // (Feusz) a binding's targets in the order of the widget tree
    if (s->spec().cls == QLatin1String("BindingTargets")) {
        menu->addSeparator();
        QAction* sort = menu->addAction(tr("Sort in tree order"));
        sort->setObjectName(QStringLiteral("SortTargets"));
        connect(sort, &QAction::triggered, this, [this, settingPath] {
            const Setting* t = m_doc->findSetting(settingPath);
            if (!t)
                return;
            const Widget* b = t->widget();
            // (each widget's place in the tree, depth first)
            std::map<const Widget*, int> order;
            std::function<void(const Widget&)> walk = [&](const Widget& w) {
                order.emplace(&w, int(order.size()));
                for (const auto& c : w.children())
                    walk(*c);
            };
            walk(*m_doc->root());
            const QStringList paths = binding::targetPaths(*b);
            const std::vector<Setting*> resolved = binding::targets(*m_doc, *b);
            std::vector<int> index(size_t(paths.size()));
            std::iota(index.begin(), index.end(), 0);
            auto key = [&](int i) {
                const Setting* r = size_t(i) < resolved.size() ? resolved[size_t(i)] : nullptr;
                return r ? order[r->widget()] : int(order.size()) + i;
            };
            std::stable_sort(index.begin(), index.end(),
                             [&](int a, int c) { return key(a) < key(c); });
            QVariantList sorted;
            for (int i : index)
                sorted << paths[i];
            try {
                m_doc->applyOperation(
                    OperationSettingSet::value(settingPath, QVariant::fromValue(PyTuple{sorted})));
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        });
    }

    // (Feusz, plan §7.6) a label showing a value; an expression plotted made a
    // function of the document, or the one it is shown
    if (isLabelSetting(*s) && !s->spec().readonly) {
        menu->addSeparator();
        QMenu* values = menu->addMenu(tr("Insert value"));
        values->setObjectName(QStringLiteral("InsertValueMenu"));
        const QString text = s->value().toString();
        fillValueMenu(values, *m_doc, [this, settingPath, text](const QString& markup) {
            const bool space = !text.isEmpty() && !text.back().isSpace();
            commit(settingPath, text + (space ? QStringLiteral(" ") : QString()) + markup);
        });
    }
    if (isFunctionSetting(*s)) {
        menu->addSeparator();
        const QString name = [&] {
            const DataScopeGuard scope(effectiveDataScope(*widget));
            const Function* f = functionNamed(*m_doc, s->value().toString());
            for (const auto& [n, part] : m_doc->parts())
                if (f && std::get_if<Function>(&part) == f)
                    return n;
            return QString();
        }();
        QAction* a = menu->addAction(name.isEmpty() ? tr("Register as function")
                                                    : tr("Edit function “%1”").arg(name));
        a->setObjectName(name.isEmpty() ? QStringLiteral("RegisterFunction")
                                        : QStringLiteral("EditFunction"));
        a->setEnabled(!name.isEmpty() || !s->value().toString().trimmed().isEmpty());
        connect(a, &QAction::triggered, this, [this, name, settingPath] {
            if (!name.isEmpty()) {
                emit partRequested(name);
                return;
            }
            try {
                QString made;
                m_doc->applyOperation(registerFunctionOperation(*m_doc, settingPath, &made));
                emit partRequested(made);
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        });
    }

    // Veusz actionUnlinkSetting(): a linked setting given its value
    if (!referencePaths(*s).isEmpty()) {
        menu->addSeparator();
        QAction* unlink = menu->addAction(tr("Unlink setting"));
        unlink->setObjectName(QStringLiteral("UnlinkSetting"));
        const QVariant value = s->value();
        connect(unlink, &QAction::triggered, this, [this, settingPath, value] {
            try {
                m_doc->applyOperation(OperationSettingSet::value(settingPath, value));
            } catch (const Error& e) {
                emit errorMessage(e.message());
            }
        });
    }
    return menu;
}

FormattingTabs::FormattingTabs(Document* doc, QWidget* parent) : QTabWidget(parent), m_doc(doc) {
    setObjectName(QStringLiteral("FormattingTabs"));
    setUsesScrollButtons(true);
    setDocumentMode(true);
    // (no line under the tabs: in document mode the tab bar draws its base
    // as a dark rule across the tabs)
    tabBar()->setDrawBase(false);
    // Veusz slotCurrentChanged(): a tab's editor made when it is shown
    connect(this, &QTabWidget::currentChanged, this, &FormattingTabs::loadTab);
    connect(doc, &Document::changed, this, &FormattingTabs::updateIcons);
}

void FormattingTabs::setWidgetPaths(const QStringList& paths) {
    // Veusz FormatDock.selectedWidgets() and TabbedFormatting.__init__():
    // a Main tab if the widget has formatting settings of its own, then
    // a tab for each group the widgets all have
    QStringList groups;
    const Widget* w = nullptr;
    try {
        w = paths.isEmpty() ? nullptr : m_doc->resolveWidget(nullptr, paths.front());
    } catch (const Error&) {
    }
    if (w) {
        const auto allHave = [&](const QString& rel) {
            for (const QString& other : paths.mid(1)) {
                try {
                    if (!m_doc->resolve(nullptr, settingPrefix(other) + rel).group)
                        return false;
                } catch (const Error&) {
                    return false;
                }
            }
            return true;
        };
        bool main = false;
        for (const auto& node : w->settings().children()) {
            if (node->isGroup()) {
                const auto& g = *static_cast<SettingsGroup*>(node.get());
                if (!isGroupedSettings(g) &&
                    !(w->isRoot() && g.name() == QLatin1String("StyleSheet")) &&
                    allHave(g.relativePath()))
                    groups << g.relativePath();
            } else {
                const auto* st = static_cast<Setting*>(node.get());
                main = main || (st->spec().formatting && !st->spec().hidden);
            }
        }
        if (main)
            groups.prepend(QString());
    }
    const QString shown = currentIndex() >= 0 ? m_groups.value(currentIndex()) : QString();
    const int shownIndex = currentIndex();
    m_paths = paths;
    {
        const QSignalBlocker block(this);
        if (groups != m_groups) {
            // (new tabs)
            while (count())
                delete widget(0);
            m_editors.clear();
            m_groups = groups;
            for (qsizetype i = 0; i < groups.size(); ++i) {
                auto* page = new QWidget;
                auto* layout = new QVBoxLayout(page);
                layout->setContentsMargins(0, 0, 0, 0);
                addTab(page, QString());
                m_editors.push_back(nullptr);
            }
        } else {
            // (the same tabs: the editors shown again when their tab is)
            for (size_t i = 0; i < m_editors.size(); ++i)
                if (m_editors[i] && int(i) != shownIndex) {
                    delete m_editors[i];
                    m_editors[i] = nullptr;
                }
        }
        // (the tab of the same group, else the same place: Veusz)
        int index = int(m_groups.indexOf(shown));
        // (none: a widget without formatting, a binding)
        if (index < 0 && count() > 0)
            index = std::clamp(shownIndex, 0, int(count()) - 1);
        setCurrentIndex(index);
    }
    updateIcons();
    if (currentIndex() >= 0) {
        if (PropertyEditor* e = m_editors[size_t(currentIndex())])
            e->setTab(m_paths, m_groups[currentIndex()]);
        else
            loadTab(currentIndex());
    }
}

bool FormattingTabs::showGroup(const QString& group) {
    const int index = int(m_groups.indexOf(group));
    if (index < 0)
        return false;
    setCurrentIndex(index);
    loadTab(index);
    return true;
}

PropertyEditor* FormattingTabs::currentEditor() const {
    const int i = currentIndex();
    return i >= 0 && size_t(i) < m_editors.size() ? m_editors[size_t(i)] : nullptr;
}

void FormattingTabs::loadTab(int index) {
    if (index < 0 || size_t(index) >= m_editors.size() || m_editors[size_t(index)])
        return;
    auto* e = new PropertyEditor(m_doc, PropertyEditor::Mode::Formatting);
    connect(e, &PropertyEditor::errorMessage, this, &FormattingTabs::errorMessage);
    connect(e, &PropertyEditor::showDataRequested, this, &FormattingTabs::showDataRequested);
    connect(e, &PropertyEditor::widgetRequested, this, &FormattingTabs::widgetRequested);
    m_editors[size_t(index)] = e;
    widget(index)->layout()->addWidget(e);
    e->setTab(m_paths, m_groups[index]);
}

void FormattingTabs::updateIcons() {
    // Veusz TabbedFormatting.updateIcon(): the group's icon, greyed while
    // it is hidden; its name as the tip (and as the text if it has none)
    const Widget* w = nullptr;
    try {
        w = m_paths.isEmpty() ? nullptr : m_doc->resolveWidget(nullptr, m_paths.front());
    } catch (const Error&) {
    }
    for (int i = 0; i < count(); ++i) {
        const QString& g = m_groups[i];
        const SettingsGroup* group = !w            ? nullptr
                                     : g.isEmpty() ? &w->settings()
                                                   : w->settings().group(g);
        QString pixmap = g.isEmpty() ? QStringLiteral("settings_main")
                         : group     ? group->pixmap()
                                     : QString();
        QIcon ic = pixmap.isEmpty() ? QIcon() : icon(pixmap);
        const Setting* hide = group ? group->setting(QStringLiteral("hide")) : nullptr;
        const bool hidden = hide && !g.isEmpty() && hide->value().toBool();
        if (hidden && !ic.isNull())
            ic = QIcon(ic.pixmap(iconSize(), QIcon::Disabled));
        setTabIcon(i, ic);
        const QString name = g.isEmpty()                             ? tr("Main")
                             : group && !group->usertext().isEmpty() ? specText(group->usertext())
                                                                     : g;
        setTabText(i, ic.isNull() ? name : QString());
        setTabToolTip(i, g.isEmpty() ? tr("Main formatting")
                         : hidden    ? tr("%1 (hidden)").arg(name)
                                     : name);
    }
}

} // namespace feusz::app

#include "propertyeditor.moc"
