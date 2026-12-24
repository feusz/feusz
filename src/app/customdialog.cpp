// SPDX-License-Identifier: GPL-3.0-or-later
#include "customdialog.h"

#include "recentfilesbutton.h"

#include "core/document.h"
#include "core/error.h"
#include "core/linkedfile.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"

#include <QAbstractTableModel>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTabWidget>
#include <QTableView>
#include <QVBoxLayout>

namespace feusz::app {

namespace {

using Kind = CustomKind;

// Veusz identifier_re, module_re and function_re
const QRegularExpression& identifierRe() {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    return re;
}
const QRegularExpression& moduleRe() {
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_][A-Za-z0-9_]*)*$"));
    return re;
}
const QRegularExpression& functionRe() {
    static const QRegularExpression re(QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*)[ ]*\\(("
                                                      "(?:[ ]*,?[ ]*[A-Za-z_][A-Za-z0-9_]*)*"
                                                      "(?:[ ]*,?[ ]*\\*[A-Za-z_][A-Za-z0-9_]*)?"
                                                      "(?:[ ]*,?[ ]*\\*\\*[A-Za-z_][A-Za-z0-9_]*)?"
                                                      ")\\)$"));
    return re;
}

// Python ast.literal_eval() of `text`, or nullopt
std::optional<QVariant> literal(const QString& text) {
    try {
        const auto st = parseCommandScript(QStringLiteral("f(%1)").arg(text));
        if (st.size() == 1 && st[0].isLiteralCall && st[0].args.size() == 1 &&
            st[0].args[0].keyword.isEmpty())
            return st[0].args[0].value;
    } catch (const ScriptSyntaxError&) {
    }
    return std::nullopt;
}

} // namespace

// Veusz CustomItemModel: one kind of custom definition
class CustomItemModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    CustomItemModel(Document* doc, Kind kind, QObject* parent)
        : QAbstractTableModel(parent), m_doc(doc), m_kind(kind) {
        // (the document changes under the views: their layout follows)
        connect(m_doc, &Document::aboutToChange, this, [this] { emit layoutAboutToBeChanged(); });
        connect(m_doc, &Document::changed, this, [this] { emit layoutChanged(); });
        connect(m_doc, &Document::changeAborted, this, [this] { emit layoutChanged(); });
    }

    const CustomList& list() const { return m_doc->customs(m_kind); }

    int rowCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : int(list().size()) + 1;
    }
    int columnCount(const QModelIndex& parent = {}) const override {
        return parent.isValid() ? 0 : 2;
    }

    QVariant data(const QModelIndex& index, int role) const override {
        if (role == Qt::DisplayRole || role == Qt::EditRole) {
            if (index.row() >= int(list().size()))
                return QString(); // (the empty row for new entries)
            const auto& [name, value] = list()[size_t(index.row())];
            if (index.column() == 0)
                return name;
            return m_kind == Kind::Colormap ? pyRepr(value) : value.toString();
        }
        if (role == Qt::ToolTipRole && index.row() == int(list().size()))
            return tooltip(index.column());
        return {};
    }

    Qt::ItemFlags flags(const QModelIndex&) const override {
        return Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsEnabled;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
        if (role != Qt::DisplayRole)
            return {};
        if (orientation == Qt::Vertical)
            return QString::number(section + 1);
        if (m_kind == Kind::Import)
            return section == 0 ? tr("Module") : tr("Symbol list");
        return section == 0 ? tr("Name") : tr("Definition");
    }

    bool setData(const QModelIndex& index, const QVariant& value, int role) override {
        // Veusz setData(): checked, then the list replaced
        if (!index.isValid() || role != Qt::EditRole)
            return false;
        const QString text = value.toString();
        QVariant stored = text;
        if (index.column() == 0) {
            if (!validName(text))
                return false;
        } else if (m_kind == Kind::Colormap) {
            const auto v = literal(text);
            if (!v)
                return false;
            stored = *v;
        } else if (text.trimmed().isEmpty() &&
                   (m_kind != Kind::Import || index.row() >= int(list().size()))) {
            return false; // (no symbols: the module itself is imported)
        }
        CustomList l = list();
        while (int(l.size()) < index.row() + 1) {
            if (m_kind == Kind::Colormap)
                l.emplace_back(QString(), *literal(QStringLiteral("((0,0,0),(255,255,255))")));
            else
                l.emplace_back(QString(), QString());
        }
        if (index.column() == 0)
            l[size_t(index.row())].first = text;
        else
            l[size_t(index.row())].second = stored;
        m_doc->applyOperation(std::make_unique<OperationCustomsSet>(m_kind, std::move(l)));
        emit dataChanged(index, index);
        return true;
    }

    // Veusz deleteEntry(), moveUpEntry(), moveDownEntry()
    bool remove(int row) {
        CustomList l = list();
        if (row < 0 || row >= int(l.size()))
            return false;
        l.erase(l.begin() + row);
        m_doc->applyOperation(std::make_unique<OperationCustomsSet>(m_kind, std::move(l)));
        return true;
    }
    bool move(int row, int direction) {
        CustomList l = list();
        const int to = row + direction;
        if (row < 0 || row >= int(l.size()) || to < 0 || to >= int(l.size()))
            return false;
        std::swap(l[size_t(row)], l[size_t(to)]);
        m_doc->applyOperation(std::make_unique<OperationCustomsSet>(m_kind, std::move(l)));
        return true;
    }

private:
    bool validName(const QString& text) const {
        switch (m_kind) {
        case Kind::Import:
            return moduleRe().match(text).hasMatch();
        case Kind::Definition:
            return identifierRe().match(text).hasMatch() || functionRe().match(text).hasMatch();
        default:
            return !text.trimmed().isEmpty();
        }
    }

    QString tooltip(int column) const {
        switch (m_kind) {
        case Kind::Definition:
            return column == 0
                       ? tr("Name for constant, or function name and arguments, e.g. \"f(x,y)\"")
                       : tr("Python expression defining constant or function, e.g. \"x+y\"");
        case Kind::Import:
            return column == 0 ? tr("Module to import symbols from, e.g. \"scipy.special\"")
                               : tr("Comma-separated list of symbols to import or \"*\" to "
                                    "import everything");
        case Kind::Color:
            return column == 0 ? tr("Name of color")
                               : tr("Definition of color (\"#RRGGBB\", \"#RRGGBBAA\" or \"red\")");
        case Kind::Colormap:
            return column == 0 ? tr("Name of colormap")
                               : tr("Definition of colormap, defined as lists of RGB tuples, e.g. "
                                    "\"((0,0,0),(255,255,255))\"");
        case Kind::Palette: // (palettes have a dialog of their own)
            break;
        }
        return {};
    }

    Document* m_doc;
    Kind m_kind;
};

QAbstractTableModel* makeCustomModel(Document* doc, CustomKind kind, QObject* parent) {
    return new CustomItemModel(doc, kind, parent);
}

bool removeCustomRow(QAbstractTableModel* model, int row) {
    auto* m = qobject_cast<CustomItemModel*>(model);
    return m && m->remove(row);
}

CustomDialog::CustomDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("CustomDialog"));
    setWindowTitle(tr("Custom definitions"));
    resize(600, 400);

    m_tabs = new QTabWidget(this);
    struct Tab {
        Kind kind;
        QString title, help, name;
    };
    const Tab tabs[] = {
        {Kind::Definition, tr("Definitions"),
         tr("Define constants and functions for use in expressions. Functions should be "
            "specified as f(x,y) to specify arguments. Functions and constants are evaluated "
            "in order."),
         QStringLiteral("DefinitionView")},
        {Kind::Import, tr("Imports"),
         tr("Add external Python functions and constants using an import. Enter a module name "
            "and list of symbols to import (comma-separated or \"*\" for all symbols). A blank "
            "list of symbols will import the module with its name."),
         QStringLiteral("ImportView")},
        {Kind::Color, tr("Colors"),
         tr("Add user-defined colors. The definition of a color is an RGB value, e.g. #102030 "
            "or another color name. theme1, theme2, … replace the colors of the color theme, "
            "the automatic colors (auto)."),
         QStringLiteral("ColorView")},
        {Kind::Colormap, tr("Colormaps"),
         tr("Define colormaps as (C1, C2, …) where CX is a color specified as (R,G,B) or "
            "(R,G,B,A), where R,G,B and A are integers between 0 and 255 (red, green, blue and "
            "alpha). Specify a stepped colormap using (-1,0,0,0) as the first entry. Palettes "
            "built from them are edited in Edit → Palettes."),
         QStringLiteral("ColormapView")}};
    for (size_t i = 0; i < m_views.size(); ++i) {
        auto* page = new QWidget(m_tabs);
        auto* help = new QLabel(tabs[i].help, page);
        help->setWordWrap(true);
        m_models[i] = new CustomItemModel(m_doc, tabs[i].kind, this);
        m_views[i] = new QTableView(page);
        m_views[i]->setObjectName(tabs[i].name);
        m_views[i]->setModel(m_models[i]);
        m_views[i]->horizontalHeader()->setStretchLastSection(true);
        m_views[i]->setSelectionMode(QAbstractItemView::SingleSelection);
        auto* l = new QVBoxLayout(page);
        l->addWidget(help);
        l->addWidget(m_views[i]);
        m_tabs->addTab(page, tabs[i].title);
    }

    auto* up = new QPushButton(tr("Move up"), this);
    up->setObjectName(QStringLiteral("UpButton"));
    auto* down = new QPushButton(tr("Move down"), this);
    down->setObjectName(QStringLiteral("DownButton"));
    auto* remove = new QPushButton(tr("&Remove"), this);
    remove->setObjectName(QStringLiteral("RemoveButton"));
    connect(up, &QPushButton::clicked, this, [this] { move(-1); });
    connect(down, &QPushButton::clicked, this, [this] { move(1); });
    connect(remove, &QPushButton::clicked, this, &CustomDialog::remove);
    auto* rowButtons = new QHBoxLayout;
    rowButtons->addStretch();
    rowButtons->addWidget(up);
    rowButtons->addWidget(down);
    rowButtons->addWidget(remove);

    auto* save = new QPushButton(tr("Save…"), this);
    save->setToolTip(tr("Save definitions to a vsz script file"));
    auto* load = new QPushButton(tr("Load…"), this);
    load->setToolTip(tr("Load definitions from a vsz script file"));
    auto* recent = new RecentFilesButton(QStringLiteral("customdialog_recent"), this);
    connect(save, &QPushButton::clicked, this, [this, recent] {
        const QString f = QFileDialog::getSaveFileName(this, tr("Save custom definitions"), {},
                                                       tr("Veusz document (*.vsz)"));
        if (f.isEmpty())
            return;
        if (const QString e = saveTo(f); !e.isEmpty())
            QMessageBox::critical(this, tr("Error - Feusz"),
                                  tr("Unable to save '%1'\n\n%2").arg(f, e));
        else
            recent->addFile(f);
    });
    const auto loadFile = [this, recent](const QString& f) {
        QString warning;
        if (const QString e = loadFrom(f, &warning); !e.isEmpty()) {
            QMessageBox::critical(this, tr("Error - Feusz"),
                                  tr("Unable to load '%1'\n\n%2").arg(f, e));
            return;
        }
        recent->addFile(f);
        if (!warning.isEmpty())
            QMessageBox::information(this, tr("Load custom definitions"),
                                     tr("%1 was loaded with the following limitations:\n\n%2")
                                         .arg(QFileInfo(f).fileName(), warning));
    };
    connect(load, &QPushButton::clicked, this, [this, loadFile] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Load custom definitions"), {},
                                                       tr("Veusz document (*.vsz)"));
        if (!f.isEmpty())
            loadFile(f);
    });
    // Veusz recentButton: the files last saved or loaded here
    connect(recent, &RecentFilesButton::fileChosen, this, loadFile);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(save);
    bottom->addWidget(load);
    bottom->addWidget(recent);
    bottom->addStretch();
    bottom->addWidget(buttons);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addLayout(rowButtons);
    layout->addLayout(bottom);
}

CustomDialog::~CustomDialog() = default;

QTableView* CustomDialog::currentView() const {
    return m_views[size_t(m_tabs->currentIndex())];
}

CustomItemModel* CustomDialog::currentModel() const {
    return m_models[size_t(m_tabs->currentIndex())];
}

void CustomDialog::remove() {
    // Veusz slotRemove()
    const QModelIndex i = currentView()->currentIndex();
    if (i.isValid())
        currentModel()->remove(i.row());
}

void CustomDialog::move(int direction) {
    // Veusz slotUp() / slotDown(): the entry moved stays current
    const QModelIndex i = currentView()->currentIndex();
    if (i.isValid() && currentModel()->move(i.row(), direction))
        currentView()->setCurrentIndex(currentModel()->index(i.row() + direction, i.column()));
}

QString CustomDialog::saveTo(const QString& filename) const {
    QSaveFile f(filename);
    if (!f.open(QIODevice::WriteOnly))
        return f.errorString();
    f.write(customsFileText(*m_doc).toUtf8());
    if (!f.commit())
        return f.errorString();
    return {};
}

QString CustomDialog::loadFrom(const QString& filename, QString* warning) {
    // Veusz OperationLoadCustom: the file's commands run on the document
    // (only literal calls: a file is never run as Python here)
    try {
        const QString w = runCommandFile(*m_doc, filename, tr("load custom definitions"));
        if (warning)
            *warning = w;
    } catch (const Error& e) {
        return e.message();
    }
    return {};
}

} // namespace feusz::app

#include "customdialog.moc"
