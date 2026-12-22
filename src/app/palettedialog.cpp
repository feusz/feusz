// SPDX-License-Identifier: GPL-3.0-or-later
#include "palettedialog.h"

#include "customdialog.h"

#include "core/document.h"
#include "core/operations.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/colormap.h"
#include "render/style.h"

#include <QAbstractTableModel>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace feusz::app {

using render::PaletteDef;

namespace {

using Kind = CustomKind;

QIcon swatch(const QColor& c) {
    QPixmap p(16, 12);
    p.fill(Qt::transparent);
    QPainter painter(&p);
    // (a chequer under transparent colours)
    painter.fillRect(0, 0, 8, 6, Qt::lightGray);
    painter.fillRect(8, 6, 8, 6, Qt::lightGray);
    painter.fillRect(p.rect(), c);
    painter.setPen(Qt::black);
    painter.drawRect(p.rect().adjusted(0, 0, -1, -1));
    return QIcon(p);
}

// The list of a kind with `name`'s entry replaced (appended if none;
// later duplicates, which would win, dropped)
CustomList replaced(const CustomList& list, const QString& name, const QVariant& value) {
    CustomList out;
    bool done = false;
    for (const auto& c : list) {
        if (c.first != name)
            out.push_back(c);
        else if (!done) {
            out.emplace_back(name, value);
            done = true;
        }
    }
    if (!done)
        out.emplace_back(name, value);
    return out;
}

CustomList without(CustomList list, const QString& name) {
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const auto& c) { return c.first == name; }),
               list.end());
    return list;
}

bool isThemeColor(const QString& name) {
    static const QRegularExpression re(QStringLiteral("^theme[1-9][0-9]*$"));
    return re.match(name).hasMatch();
}

// The document's colour theme as a palette (its custom theme colours
// included)
PaletteDef themeDef(const Document& doc) {
    const render::DocColors colors(doc);
    PaletteDef def;
    def.discrete = true;
    const int n = colors.themeCount();
    for (int i = 0; i < n; ++i)
        def.stops.push_back({n > 1 ? double(i) / (n - 1) : 0.,
                             colors.get(QStringLiteral("theme%1").arg(i + 1))});
    return def;
}

// The definition of any palette name (render::paletteNames())
PaletteDef anyDef(const Document& doc, const QString& name) {
    if (name == render::kThemePalette)
        return themeDef(doc);
    if (name.startsWith(render::kThemePalettePrefix)) {
        PaletteDef def;
        def.discrete = true;
        const QStringList c = render::colorThemeColors(name.mid(render::kThemePalettePrefix.size()));
        for (qsizetype i = 0; i < c.size(); ++i)
            def.stops.push_back({c.size() > 1 ? double(i) / double(c.size() - 1) : 0.,
                                 render::DocColors::parse(c[i])});
        return def;
    }
    if (auto def = render::documentPaletteDef(doc, name))
        return *def;
    return PaletteDef::fromColorMap(render::colorMap(doc, name, false));
}

void evenOut(PaletteDef& def) {
    const size_t n = def.stops.size();
    for (size_t i = 0; i < n; ++i)
        def.stops[i].place = n > 1 ? double(i) / double(n - 1) : 0.;
}

} // namespace

QString PaletteDialog::libraryDir() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("palettes"));
}

std::vector<std::pair<QString, QString>> PaletteDialog::libraryPalettes() {
    std::vector<std::pair<QString, QString>> out;
    const QDir dir(libraryDir());
    for (const QString& f : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(dir.filePath(f));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        if (const auto p = PaletteDef::fromJson(file.readAll()))
            out.emplace_back(p->first.isEmpty() ? QFileInfo(f).completeBaseName() : p->first,
                             dir.filePath(f));
    }
    std::sort(out.begin(), out.end());
    return out;
}

PaletteDialog::PaletteDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("PaletteDialog"));
    setWindowTitle(tr("Colors and palettes"));
    resize(760, 520);

    auto* tabs = new QTabWidget(this);

    // ---- palettes
    auto* page = new QWidget(tabs);
    m_list = new QListWidget(page);
    m_list->setObjectName(QStringLiteral("PaletteList"));
    m_source = new QComboBox(page);
    m_source->setObjectName(QStringLiteral("PaletteSource"));
    m_source->setToolTip(tr("The palette a new one starts as"));
    auto* add = new QPushButton(tr("&Add"), page);
    add->setObjectName(QStringLiteral("PaletteAdd"));
    add->setToolTip(tr("Add a palette to the document, a copy of the one chosen beside"));
    m_remove = new QPushButton(tr("&Remove"), page);
    m_remove->setObjectName(QStringLiteral("PaletteRemove"));
    auto* import = new QPushButton(tr("&Import…"), page);
    import->setObjectName(QStringLiteral("PaletteImport"));
    import->setToolTip(tr("Add the palettes of a GIMP palette (.gpl) or ParaView color map "
                          "(.json) file"));
    auto* toLibrary = new QPushButton(tr("Save to &library"), page);
    toLibrary->setObjectName(QStringLiteral("PaletteToLibrary"));
    toLibrary->setToolTip(tr("Keep this palette for other documents"));
    m_fromLibrary = new QToolButton(page);
    m_fromLibrary->setObjectName(QStringLiteral("PaletteFromLibrary"));
    m_fromLibrary->setText(tr("From library"));
    m_fromLibrary->setPopupMode(QToolButton::InstantPopup);
    auto* libraryMenu = new QMenu(m_fromLibrary);
    m_fromLibrary->setMenu(libraryMenu);
    connect(libraryMenu, &QMenu::aboutToShow, this, [this, libraryMenu] {
        libraryMenu->clear();
        const auto palettes = libraryPalettes();
        if (palettes.empty())
            libraryMenu->addAction(tr("(none saved)"))->setEnabled(false);
        for (const auto& [name, file] : palettes)
            libraryMenu->addAction(name, this, [this, f = file] {
                if (const QString e = importFile(f); !e.isEmpty())
                    QMessageBox::warning(this, tr("Colors and palettes"), e);
            });
        libraryMenu->addSeparator();
        libraryMenu->addAction(tr("Open library folder"), this, [] {
            QDir().mkpath(libraryDir());
            QDesktopServices::openUrl(QUrl::fromLocalFile(libraryDir()));
        });
    });

    auto* left = new QVBoxLayout;
    left->addWidget(m_list, 1);
    auto* addRow = new QHBoxLayout;
    addRow->addWidget(m_source, 1);
    addRow->addWidget(add);
    left->addLayout(addRow);
    auto* fileRow = new QHBoxLayout;
    fileRow->addWidget(import);
    fileRow->addWidget(m_remove);
    left->addLayout(fileRow);
    auto* libRow = new QHBoxLayout;
    libRow->addWidget(toLibrary);
    libRow->addWidget(m_fromLibrary);
    left->addLayout(libRow);

    m_name = new QLineEdit(page);
    m_name->setObjectName(QStringLiteral("PaletteName"));
    m_kind = new QComboBox(page);
    m_kind->setObjectName(QStringLiteral("PaletteKind"));
    m_kind->addItem(tr("Continuous"));
    m_kind->addItem(tr("Discrete (steps)"));
    m_space = new QComboBox(page);
    m_space->setObjectName(QStringLiteral("PaletteSpace"));
    m_space->setToolTip(tr("The colour space colours between the stops are blended in"));
    for (auto [space, text] :
         {std::pair{PaletteDef::Space::SRGB, tr("sRGB (as Veusz)")},
          std::pair{PaletteDef::Space::OKLab, tr("OKLab (even lightness)")},
          std::pair{PaletteDef::Space::OKLCH, tr("OKLCH (round the hues)")},
          std::pair{PaletteDef::Space::OKLCHLong, tr("OKLCH (the long way round)")},
          std::pair{PaletteDef::Space::HSV, tr("HSV")}})
        m_space->addItem(text, int(space));
    m_stops = new QTableWidget(0, 2, page);
    m_stops->setObjectName(QStringLiteral("PaletteStops"));
    m_stops->setHorizontalHeaderLabels({tr("Place"), tr("Color")});
    m_stops->horizontalHeader()->setStretchLastSection(true);
    m_stops->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_stops->setSelectionMode(QAbstractItemView::SingleSelection);
    auto* stopAdd = new QPushButton(tr("Add stop"), page);
    stopAdd->setObjectName(QStringLiteral("StopAdd"));
    auto* stopRemove = new QPushButton(tr("Remove stop"), page);
    stopRemove->setObjectName(QStringLiteral("StopRemove"));
    auto* stopColor = new QPushButton(tr("Color…"), page);
    stopColor->setObjectName(QStringLiteral("StopColor"));
    auto* even = new QPushButton(tr("Even out"), page);
    even->setObjectName(QStringLiteral("StopsEven"));
    even->setToolTip(tr("Space the stops evenly"));
    auto* invert = new QPushButton(tr("Invert"), page);
    invert->setObjectName(QStringLiteral("PaletteInvert"));
    auto* stopButtons = new QHBoxLayout;
    for (QPushButton* b : {stopAdd, stopRemove, stopColor, even, invert})
        stopButtons->addWidget(b);
    m_start = new QDoubleSpinBox(page);
    m_start->setObjectName(QStringLiteral("RangeStart"));
    m_end = new QDoubleSpinBox(page);
    m_end->setObjectName(QStringLiteral("RangeEnd"));
    for (QDoubleSpinBox* s : {m_start, m_end}) {
        s->setRange(0, 1);
        s->setSingleStep(0.05);
        s->setDecimals(3);
        s->setKeyboardTracking(false);
    }
    auto* range = new QHBoxLayout;
    range->addWidget(m_start);
    range->addWidget(new QLabel(tr("to"), page));
    range->addWidget(m_end);
    range->addStretch();
    m_vision = new QComboBox(page);
    m_vision->setObjectName(QStringLiteral("PreviewVision"));
    m_vision->addItem(tr("Normal vision"), QString());
    m_vision->addItem(tr("Protanopia"), QStringLiteral("protanopia"));
    m_vision->addItem(tr("Deuteranopia"), QStringLiteral("deuteranopia"));
    m_vision->addItem(tr("Tritanopia"), QStringLiteral("tritanopia"));
    m_vision->addItem(tr("Greyscale"), QStringLiteral("greyscale"));
    m_preview = new QLabel(page);
    m_preview->setObjectName(QStringLiteral("PalettePreview"));
    m_preview->setMinimumHeight(48);

    auto* form = new QFormLayout;
    form->addRow(tr("&Name:"), m_name);
    form->addRow(tr("&Kind:"), m_kind);
    form->addRow(tr("&Blending:"), m_space);
    form->addRow(tr("Stops:"), m_stops);
    form->addRow(QString(), stopButtons);
    form->addRow(tr("Series &range:"), range);
    form->addRow(tr("&Preview:"), m_vision);
    form->addRow(QString(), m_preview);
    auto* columns = new QHBoxLayout(page);
    columns->addLayout(left, 2);
    columns->addLayout(form, 3);
    tabs->addTab(page, tr("Palettes"));

    // ---- named colours (Veusz' custom colors)
    auto* named = new QWidget(tabs);
    auto* help = new QLabel(tr("Add user-defined colors. The definition of a color is an RGB "
                               "value, e.g. #102030 or another color name. theme1, theme2, … "
                               "replace the colors of the color theme."),
                            named);
    help->setWordWrap(true);
    m_colors = makeCustomModel(m_doc, Kind::Color, this);
    auto* view = new QTableView(named);
    view->setObjectName(QStringLiteral("ColorView"));
    view->setModel(m_colors);
    view->horizontalHeader()->setStretchLastSection(true);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    auto* removeColor = new QPushButton(tr("&Remove"), named);
    removeColor->setObjectName(QStringLiteral("NamedColorRemove"));
    connect(removeColor, &QPushButton::clicked, this, [this, view] {
        if (view->currentIndex().isValid())
            removeCustomRow(m_colors, view->currentIndex().row());
    });
    auto* nl = new QVBoxLayout(named);
    nl->addWidget(help);
    nl->addWidget(view, 1);
    auto* nb = new QHBoxLayout;
    nb->addStretch();
    nb->addWidget(removeColor);
    nl->addLayout(nb);
    tabs->addTab(named, tr("Named colors"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);

    // ---- behaviour
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { showCurrent(); });
    connect(add, &QPushButton::clicked, this, [this] {
        const QString src = m_source->currentText();
        QString base = src.startsWith(render::kThemePalettePrefix)
                           ? src.mid(render::kThemePalettePrefix.size())
                           : src;
        if (base == render::kThemePalette)
            base = QStringLiteral("palette");
        addPalette(base, anyDef(*m_doc, src));
    });
    connect(m_remove, &QPushButton::clicked, this, &PaletteDialog::removeCurrent);
    connect(import, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(
            this, tr("Import palettes"), {},
            tr("Palettes (*.gpl *.json);;All files (*)"));
        if (f.isEmpty())
            return;
        if (const QString e = importFile(f); !e.isEmpty())
            QMessageBox::warning(this, tr("Colors and palettes"), e);
    });
    connect(toLibrary, &QPushButton::clicked, this, [this] {
        if (const QString e = saveToLibrary(); !e.isEmpty())
            QMessageBox::warning(this, tr("Colors and palettes"), e);
    });
    connect(m_name, &QLineEdit::editingFinished, this, [this] { rename(m_name->text().trimmed()); });
    auto edited = [this] {
        if (!m_updating)
            commit(editedDef());
    };
    connect(m_kind, &QComboBox::currentIndexChanged, this, [this, edited] {
        if (m_updating)
            return;
        edited();
        showCurrent(); // (the places and blending only for continuous ones)
    });
    connect(m_space, &QComboBox::currentIndexChanged, this, edited);
    connect(m_start, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_end, &QDoubleSpinBox::valueChanged, this, edited);
    connect(m_stops, &QTableWidget::itemChanged, this, [this, edited](QTableWidgetItem* item) {
        if (m_updating)
            return;
        if (item->column() == 1) {
            // a colour typed: kept if it is one
            const QColor c = render::DocColors::parse(item->text());
            m_updating = true;
            if (c.isValid()) {
                item->setData(Qt::UserRole, c);
                item->setIcon(swatch(c));
            } else {
                item->setText(render::colorName(item->data(Qt::UserRole).value<QColor>()));
            }
            m_updating = false;
        }
        edited();
    });
    connect(m_vision, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    connect(stopColor, &QPushButton::clicked, this, [this] {
        const int row = m_stops->currentRow();
        if (row < 0)
            return;
        QTableWidgetItem* item = m_stops->item(row, 1);
        const QColor c = QColorDialog::getColor(item->data(Qt::UserRole).value<QColor>(), this,
                                                tr("Stop color"),
                                                QColorDialog::ShowAlphaChannel);
        if (c.isValid())
            item->setText(render::colorName(c)); // (itemChanged commits)
    });
    connect(stopAdd, &QPushButton::clicked, this, [this] {
        PaletteDef def = editedDef();
        const int row = std::max(m_stops->currentRow(), 0);
        PaletteDef::Stop s;
        if (def.stops.empty()) {
            s = {0, Qt::black};
        } else if (size_t(row) + 1 < def.stops.size()) {
            s.place = (def.stops[size_t(row)].place + def.stops[size_t(row) + 1].place) / 2;
            s.color = def.discrete ? def.stops[size_t(row)].color : def.colorAt(s.place);
        } else {
            s = def.stops[size_t(row)];
            s.place = std::min(s.place + 0.1, 1.);
        }
        def.stops.insert(def.stops.begin() + std::min<size_t>(size_t(row) + 1, def.stops.size()), s);
        if (def.discrete)
            evenOut(def);
        commit(def);
        showCurrent();
        m_stops->selectRow(std::min(row + 1, m_stops->rowCount() - 1));
    });
    connect(stopRemove, &QPushButton::clicked, this, [this] {
        PaletteDef def = editedDef();
        const int row = m_stops->currentRow();
        if (row < 0 || def.stops.size() <= (def.discrete ? 1u : 2u))
            return;
        def.stops.erase(def.stops.begin() + row);
        if (def.discrete)
            evenOut(def);
        commit(def);
        showCurrent();
    });
    connect(even, &QPushButton::clicked, this, [this] {
        PaletteDef def = editedDef();
        evenOut(def);
        commit(def);
        showCurrent();
    });
    connect(invert, &QPushButton::clicked, this, [this] {
        commit(editedDef().inverted());
        showCurrent();
    });
    // (undo and other changes to the document show here)
    connect(m_doc, &Document::changed, this, [this] {
        if (m_updating)
            return;
        refreshList();
    });

    m_source->addItems(render::paletteNames(*m_doc));
    m_source->setCurrentText(QStringLiteral("viridis"));
    refreshList();
}

QString PaletteDialog::current() const {
    const QListWidgetItem* item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void PaletteDialog::setCurrent(const QString& name) {
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(Qt::UserRole).toString() == name) {
            m_list->setCurrentRow(i);
            return;
        }
}

void PaletteDialog::refreshList() {
    const QString was = current();
    const bool updating = m_updating;
    m_updating = true;
    m_list->clear();
    auto* theme = new QListWidgetItem(tr("Color theme (theme1, theme2, …)"), m_list);
    theme->setData(Qt::UserRole, render::kThemePalette);
    QStringList seen;
    for (const auto& [name, value] : m_doc->customs(Kind::Colormap)) {
        if (seen.contains(name))
            continue;
        seen << name;
        auto* item = new QListWidgetItem(name, m_list);
        item->setData(Qt::UserRole, name);
    }
    m_updating = updating;
    setCurrent(was.isEmpty() || (was != render::kThemePalette && !seen.contains(was))
                   ? render::kThemePalette
                   : was);
    showCurrent();
}

void PaletteDialog::showCurrent() {
    const QString name = current();
    if (name.isEmpty())
        return;
    const bool theme = name == render::kThemePalette;
    m_def = anyDef(*m_doc, name);
    const bool updating = m_updating;
    m_updating = true;
    m_name->setText(theme ? tr("(the document's color theme)") : name);
    m_name->setEnabled(!theme);
    m_remove->setEnabled(!theme);
    m_kind->setCurrentIndex(m_def.discrete ? 1 : 0);
    m_kind->setEnabled(!theme);
    m_space->setCurrentIndex(m_space->findData(int(m_def.space)));
    m_space->setEnabled(!m_def.discrete);
    m_start->setValue(m_def.start);
    m_end->setValue(m_def.end);
    m_start->setEnabled(!m_def.discrete);
    m_end->setEnabled(!m_def.discrete);
    m_stops->setRowCount(int(m_def.stops.size()));
    m_stops->setColumnHidden(0, m_def.discrete);
    for (size_t i = 0; i < m_def.stops.size(); ++i) {
        const auto& s = m_def.stops[i];
        m_stops->setItem(int(i), 0, new QTableWidgetItem(QString::number(s.place, 'g', 6)));
        auto* c = new QTableWidgetItem(swatch(s.color), render::colorName(s.color));
        c->setData(Qt::UserRole, s.color);
        m_stops->setItem(int(i), 1, c);
    }
    m_updating = updating;
    updatePreview();
}

PaletteDef PaletteDialog::editedDef() const {
    PaletteDef def = m_def;
    def.discrete = m_kind->currentIndex() == 1;
    def.space = PaletteDef::Space(m_space->currentData().toInt());
    def.start = std::min(m_start->value(), m_end->value());
    def.end = std::max(m_start->value(), m_end->value());
    def.stops.clear();
    for (int r = 0; r < m_stops->rowCount(); ++r) {
        bool ok = false;
        const double place = m_stops->item(r, 0) ? m_stops->item(r, 0)->text().toDouble(&ok) : 0;
        const QColor c = m_stops->item(r, 1)->data(Qt::UserRole).value<QColor>();
        def.stops.push_back({ok ? std::clamp(place, 0., 1.) : 0., c});
    }
    if (def.discrete)
        evenOut(def);
    return def;
}

void PaletteDialog::updatePreview() {
    const PaletteDef def = editedDef();
    const QString vision = m_vision->currentData().toString();
    constexpr int w = 320, h = 44, series = 6;
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(Qt::white);
    for (int x = 0; x < w; ++x) {
        const double f = (x + 0.5) / w;
        QColor c;
        if (def.discrete && !def.stops.empty())
            c = def.stops[std::min(size_t(f * double(def.stops.size())), def.stops.size() - 1)].color;
        else
            c = def.colorAt(f);
        c = render::simulateVision(c, vision);
        for (int y = 0; y < 24; ++y)
            img.setPixelColor(x, y, c);
    }
    // the colours `series` series take
    QPainter p(&img);
    const int sw = w / series;
    for (int i = 0; i < series; ++i) {
        QColor c;
        if (def.discrete)
            c = def.stops.empty() ? QColor(Qt::black) : def.stops[size_t(i) % def.stops.size()].color;
        else
            c = def.colorAt(def.start + (def.end - def.start) * i / (series - 1));
        p.fillRect(i * sw + 2, 28, sw - 4, h - 30, render::simulateVision(c, vision));
    }
    p.end();
    m_preview->setPixmap(QPixmap::fromImage(img));
}

void PaletteDialog::commit(const PaletteDef& def) {
    const QString name = current();
    if (name.isEmpty() || def.stops.empty())
        return;
    m_updating = true;
    if (name == render::kThemePalette) {
        // the theme's colours as theme1, theme2, … named colours
        CustomList colors;
        for (const auto& c : m_doc->customs(Kind::Color))
            if (!isThemeColor(c.first))
                colors.push_back(c);
        for (size_t i = 0; i < def.stops.size(); ++i)
            colors.emplace_back(QStringLiteral("theme%1").arg(i + 1),
                                render::colorName(def.stops[i].color));
        auto op = std::make_unique<OperationMultiple>(QStringLiteral("edit palette"));
        op->add(std::make_unique<OperationCustomsSet>(Kind::Color, std::move(colors)));
        m_doc->applyOperation(std::move(op));
    } else {
        auto op = std::make_unique<OperationMultiple>(QStringLiteral("edit palette"));
        op->add(std::make_unique<OperationCustomsSet>(
            Kind::Colormap, replaced(m_doc->customs(Kind::Colormap), name, def.colorMapValue())));
        op->add(std::make_unique<OperationCustomsSet>(
            Kind::Palette, replaced(m_doc->customs(Kind::Palette), name, def.toVariant())));
        m_doc->applyOperation(std::move(op));
    }
    m_def = def;
    m_updating = false;
    updatePreview();
}

QString PaletteDialog::uniqueName(const QString& base) const {
    const QString b = base.trimmed().isEmpty() ? QStringLiteral("palette") : base.trimmed();
    QStringList taken = render::paletteNames(*m_doc);
    taken << render::kThemePalette;
    if (!taken.contains(b))
        return b;
    for (int i = 2;; ++i) {
        const QString n = QStringLiteral("%1_%2").arg(b).arg(i);
        if (!taken.contains(n))
            return n;
    }
}

QString PaletteDialog::addPalette(const QString& name, const PaletteDef& def) {
    const QString unique = uniqueName(name);
    m_updating = true;
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("add palette"));
    CustomList maps = m_doc->customs(Kind::Colormap);
    maps.emplace_back(unique, def.colorMapValue());
    CustomList defs = m_doc->customs(Kind::Palette);
    defs.emplace_back(unique, def.toVariant());
    op->add(std::make_unique<OperationCustomsSet>(Kind::Colormap, std::move(maps)));
    op->add(std::make_unique<OperationCustomsSet>(Kind::Palette, std::move(defs)));
    m_doc->applyOperation(std::move(op));
    m_updating = false;
    refreshList();
    setCurrent(unique);
    m_source->clear();
    m_source->addItems(render::paletteNames(*m_doc));
    return unique;
}

void PaletteDialog::rename(const QString& to) {
    const QString from = current();
    if (from.isEmpty() || from == render::kThemePalette || to.isEmpty() || to == from)
        return;
    const QString unique = uniqueName(to);
    auto renamed = [&](CustomList list) {
        for (auto& c : list)
            if (c.first == from)
                c.first = unique;
        return list;
    };
    m_updating = true;
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("rename palette"));
    op->add(std::make_unique<OperationCustomsSet>(Kind::Colormap,
                                                  renamed(m_doc->customs(Kind::Colormap))));
    op->add(std::make_unique<OperationCustomsSet>(Kind::Palette,
                                                  renamed(m_doc->customs(Kind::Palette))));
    // the settings that name it (palettes, colour maps, colours of an
    // element's palette "auto:<name>", and those of the style sheet) name
    // it still
    std::vector<std::pair<QString, QString>> changes;
    std::function<void(const Widget&)> walk = [&](const Widget& w) {
        w.settings().forEachSetting([&](const Setting* s) {
            if (s->state().reference)
                return;
            const QString cls = s->spec().cls;
            const QString v = s->value().toString();
            if ((cls == QLatin1String("Palette") || cls == QLatin1String("Colormap")) && v == from)
                changes.emplace_back(s->path(), unique);
            else if (cls == QLatin1String("Color") && render::elementPalette(v) == from)
                changes.emplace_back(s->path(), QStringLiteral("auto:") + unique);
            else if (cls == QLatin1String("Color") &&
                     render::elementPalette(v) == QLatin1Char('-') + from)
                changes.emplace_back(s->path(), QStringLiteral("auto:-") + unique);
        });
        for (const auto& c : w.children())
            walk(*c);
    };
    walk(*m_doc->root());
    for (const auto& [p, v] : changes)
        op->add(OperationSettingSet::value(p, v));
    m_doc->applyOperation(std::move(op));
    m_updating = false;
    refreshList();
    setCurrent(unique);
}

void PaletteDialog::removeCurrent() {
    const QString name = current();
    if (name.isEmpty() || name == render::kThemePalette)
        return;
    m_updating = true;
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("remove palette"));
    op->add(std::make_unique<OperationCustomsSet>(Kind::Colormap,
                                                  without(m_doc->customs(Kind::Colormap), name)));
    op->add(std::make_unique<OperationCustomsSet>(Kind::Palette,
                                                  without(m_doc->customs(Kind::Palette), name)));
    m_doc->applyOperation(std::move(op));
    m_updating = false;
    refreshList();
}

QString PaletteDialog::importFile(const QString& filename) {
    const render::ImportedPalettes got = render::importPalettes(filename);
    if (!got.error.isEmpty())
        return got.error;
    for (const auto& [name, def] : got.palettes)
        addPalette(name, def);
    return {};
}

QString PaletteDialog::saveToLibrary() {
    const QString name = current();
    if (name.isEmpty())
        return tr("No palette chosen");
    if (!QDir().mkpath(libraryDir()))
        return tr("Cannot make the folder '%1'").arg(libraryDir());
    QString file = name;
    file.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")), QStringLiteral("_"));
    QSaveFile f(QDir(libraryDir()).filePath(file + QStringLiteral(".json")));
    if (!f.open(QIODevice::WriteOnly))
        return f.errorString();
    f.write(editedDef().toJson(name));
    if (!f.commit())
        return f.errorString();
    return {};
}

} // namespace feusz::app
