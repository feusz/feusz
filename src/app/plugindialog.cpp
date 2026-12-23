// SPDX-License-Identifier: GPL-3.0-or-later
#include "plugindialog.h"

#include "datasetpicker.h"

#include "core/commandinterface.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/simpleread.h"
#include "core/widget.h"
#include "render/colormap.h"
#include "render/style.h"
#include "settingicons.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <limits>

namespace feusz::app {

namespace {

// Veusz field.py: the setting class whose control a field uses, or empty
QString settingClassOfField(const QString& type) {
    static const QHash<QString, QString> classes{
        {QStringLiteral("FieldColor"), QStringLiteral("Color")},
        {QStringLiteral("FieldColormap"), QStringLiteral("Colormap")},
        {QStringLiteral("FieldFillStyle"), QStringLiteral("FillStyle")},
        {QStringLiteral("FieldLineStyle"), QStringLiteral("LineStyle")},
        {QStringLiteral("FieldMarker"), QStringLiteral("Marker")},
        {QStringLiteral("FieldArrow"), QStringLiteral("Arrow")},
        {QStringLiteral("FieldErrorStyle"), QStringLiteral("ErrorStyle")}};
    return classes.value(type);
}

bool isNumber(const QVariant& v) {
    const int t = v.metaType().id();
    return t == QMetaType::Double || t == QMetaType::LongLong || t == QMetaType::Int ||
           t == QMetaType::Bool;
}

// Python str() of a value
QString pyStr(const QVariant& v) {
    if (!v.isValid() || v.isNull())
        return QString();
    if (v.metaType().id() == QMetaType::QString)
        return v.toString();
    if (v.metaType().id() == QMetaType::Double)
        return uiFloatToString(v.toDouble());
    return pyRepr(v);
}

// Veusz Datasets / Strings settings: a string is a one-item list
QStringList stringList(const QVariant& v) {
    QVariantList items;
    if (!pySequence(v, &items))
        return {pyStr(v)};
    QStringList out;
    for (const QVariant& i : items)
        out << pyStr(i);
    if (out.isEmpty())
        out << QString();
    return out;
}

// the datasets a FieldDataset offers (Veusz setting.Dataset: dimensions
// and datatype, or "all")
bool datasetWanted(const Dataset& ds, const QVariantMap& options) {
    const QVariant dims = options.value(QStringLiteral("dims"), qlonglong(1));
    const QString type =
        options.value(QStringLiteral("datatype"), QStringLiteral("numeric")).toString();
    return (dims.toString() == QLatin1String("all") || ds.dimensions() == dims.toInt()) &&
           (type == QLatin1String("all") || ds.dataType() == type);
}

QStringList datasetNames(const Document& doc, const QVariantMap& options) {
    QStringList out;
    for (const auto& [name, entry] : doc.datasets())
        if (datasetWanted(*entry.dataset, options))
            out << name;
    return out;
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

// Veusz MultiSettingWidget: a list of values, with + and - by each
class MultiEdit final : public QWidget {
    Q_OBJECT

public:
    MultiEdit(const Document* doc, const QVariantMap& options, QWidget* parent)
        : QWidget(parent), m_doc(doc), m_options(options), m_grid(new QGridLayout(this)) {
        m_grid->setContentsMargins(0, 0, 0, 0);
        m_grid->setHorizontalSpacing(0);
    }

    QStringList values() const {
        QStringList out;
        for (const Row& r : m_rows)
            out << (r.combo ? r.combo->currentText() : r.line->text());
        return out;
    }
    void setValues(QStringList values) {
        if (values.isEmpty())
            values << QString();
        for (const Row& r : m_rows)
            for (QWidget* w :
                 {r.editor(), static_cast<QWidget*>(r.add), static_cast<QWidget*>(r.sub)}) {
                // (later: this may be the button pressed)
                w->hide();
                m_grid->removeWidget(w);
                w->deleteLater();
            }
        m_rows.clear();
        for (const QString& v : values)
            addRow(v);
        updateButtons();
    }
    void refresh() {
        if (!m_doc)
            return;
        const QStringList items = datasetNames(*m_doc, m_options);
        for (const Row& r : m_rows)
            populate(r.combo, items);
    }

private:
    struct Row {
        DatasetPicker* combo = nullptr;
        QLineEdit* line = nullptr;
        QToolButton *add = nullptr, *sub = nullptr;
        QWidget* editor() const {
            return combo ? static_cast<QWidget*>(combo) : static_cast<QWidget*>(line);
        }
    };

    void addRow(const QString& value) {
        Row r;
        if (m_doc) {
            r.combo = new DatasetPicker(m_doc, this);
            r.combo->setFilter([opts = m_options](const Dataset& ds) {
                return datasetWanted(ds, opts);
            });
            r.combo->addItems(datasetNames(*m_doc, m_options));
            r.combo->setEditText(value);
        } else {
            r.line = new QLineEdit(value, this);
        }
        r.add = new QToolButton(this);
        r.add->setText(QStringLiteral("+"));
        r.add->setToolTip(tr("Add another item"));
        r.sub = new QToolButton(this);
        r.sub->setText(QStringLiteral("−"));
        r.sub->setToolTip(tr("Remove item"));
        const int row = int(m_rows.size());
        m_grid->addWidget(r.editor(), row, 0);
        m_grid->addWidget(r.add, row, 1);
        m_grid->addWidget(r.sub, row, 2);
        connect(r.add, &QToolButton::clicked, this, [this, add = r.add] {
            // Veusz addPressed(): an empty item after this one
            QStringList v = values();
            v.insert(indexOf(add) + 1, QString());
            setValues(v);
        });
        connect(r.sub, &QToolButton::clicked, this, [this, sub = r.sub] {
            QStringList v = values();
            v.removeAt(indexOf(sub));
            setValues(v);
        });
        m_rows.push_back(r);
    }
    int indexOf(const QToolButton* b) const {
        for (size_t i = 0; i < m_rows.size(); ++i)
            if (m_rows[i].add == b || m_rows[i].sub == b)
                return int(i);
        return 0;
    }
    void updateButtons() {
        for (const Row& r : m_rows)
            r.sub->setEnabled(m_rows.size() > 1);
    }

    const Document* m_doc;
    QVariantMap m_options;
    QGridLayout* m_grid;
    std::vector<Row> m_rows;
};

double option(const QVariantMap& options, const char* name, double fallback) {
    const QVariant v = options.value(QLatin1String(name));
    return isNumber(v) ? v.toDouble() : fallback;
}

} // namespace

// a field and its control (Veusz Field.makeControl(), setControlVal(),
// getControlResults())
struct PluginDialog::Control {
    ExpressionEvaluator::PluginField field;
    QLabel* label = nullptr;
    QWidget* widget = nullptr;
    std::function<void(const QVariant&)> set;
    // the value, or throws feusz::Error
    std::function<QVariant()> get;
    std::function<void()> refresh;
};

PluginDialog::PluginDialog(Document* doc, Info plugin, QWidget* parent, Kind kind,
                           std::function<QString()> currentWidget)
    : QDialog(parent), m_doc(doc), m_plugin(std::move(plugin)), m_kind(kind),
      m_currentWidget(std::move(currentWidget)) {
    setObjectName(QStringLiteral("PluginDialog"));
    setWindowTitle(m_plugin.menu.join(QStringLiteral(": ")));

    QString descr = m_plugin.descriptionFull;
    if (!m_plugin.author.isEmpty())
        descr += QStringLiteral("\n ") + tr("Author: %1").arg(m_plugin.author);
    auto* description = new QLabel(descr, this);
    description->setObjectName(QStringLiteral("Description"));
    description->setWordWrap(true);

    auto* group = new QGroupBox(tr("Fields"), this);
    m_fieldBox = group;
    new QGridLayout(group);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Apply | QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    QPushButton* reset = buttons->button(QDialogButtonBox::Reset);
    reset->setAutoDefault(false);
    reset->setDefault(false);
    connect(reset, &QPushButton::clicked, this, &PluginDialog::addFields);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &PluginDialog::apply);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(description);
    layout->addWidget(group);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    connect(m_doc, &Document::changed, this, [this] {
        for (const Control& c : m_controls)
            if (c.refresh)
                c.refresh();
    });
    addFields();
}

PluginDialog::~PluginDialog() = default;

QString PluginDialog::currentWidgetPath() const {
    return m_currentWidget ? m_currentWidget() : QStringLiteral("/");
}

void PluginDialog::addFields() {
    // Veusz addFields(): controls set to the defaults, replacing any
    for (const Control& c : m_controls) {
        delete c.label;
        delete c.widget;
    }
    m_controls.clear();
    auto* grid = static_cast<QGridLayout*>(m_fieldBox->layout());
    for (const auto& field : m_plugin.fields) {
        Control c;
        c.field = field;
        c.label = new QLabel(field.descr, m_fieldBox);
        const QString& type = field.type;
        const QVariantMap& opts = field.options;
        if (type == QLatin1String("FieldBool")) {
            auto* w = new QCheckBox(m_fieldBox);
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setChecked(v.toBool()); };
            c.get = [w] { return QVariant(w->isChecked()); };
        } else if (type == QLatin1String("FieldInt")) {
            auto* w = new QSpinBox(m_fieldBox);
            w->setRange(int(option(opts, "minval", -9999999)),
                        int(option(opts, "maxval", 9999999)));
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setValue(v.toInt()); };
            c.get = [w] { return QVariant(qlonglong(w->value())); };
        } else if (type == QLatin1String("FieldFloat") ||
                   type == QLatin1String("FieldFloatOrAuto")) {
            const bool orAuto = type == QLatin1String("FieldFloatOrAuto");
            const double lo = option(opts, "minval", -1e99), hi = option(opts, "maxval", 1e99);
            auto* w = new QComboBox(m_fieldBox);
            w->setEditable(true);
            w->setInsertPolicy(QComboBox::NoInsert);
            if (orAuto)
                w->addItem(QStringLiteral("Auto"));
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setEditText(pyStr(v)); };
            c.get = [w, orAuto, lo, hi, descr = field.descr]() -> QVariant {
                const QString text = w->currentText().trimmed();
                // Veusz setting.FloatOrAuto: "auto" in any case
                if (orAuto && text.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
                    return QStringLiteral("Auto");
                const auto v = pyFloatFromString(text);
                if (!v || *v < lo || *v > hi)
                    throw Error(tr("Invalid value for '%1': '%2'").arg(descr, text));
                return *v;
            };
        } else if (type == QLatin1String("FieldCombo")) {
            auto* w = new QComboBox(m_fieldBox);
            QVariantList items;
            pySequence(opts.value(QStringLiteral("items")), &items);
            for (const QVariant& i : items)
                w->addItem(pyStr(i));
            const QVariant editable = opts.value(QStringLiteral("editable"), true);
            w->setEditable(editable.toBool());
            c.widget = w;
            c.set = [w](const QVariant& v) {
                if (w->isEditable())
                    w->setEditText(pyStr(v));
                else
                    w->setCurrentIndex(w->findText(pyStr(v)));
            };
            c.get = [w] { return QVariant(w->currentText()); };
        } else if (type == QLatin1String("FieldWidget")) {
            // Veusz _WidgetCombo: the widgets (of the types given), named
            // indented as in the tree
            auto* w = new QComboBox(m_fieldBox);
            QStringList types;
            QVariantList typeList;
            if (pySequence(opts.value(QStringLiteral("widgettypes")), &typeList))
                for (const QVariant& t : typeList)
                    types << t.toString();
            const Document* doc = m_doc;
            c.refresh = [w, doc, types] {
                const QString current = w->currentData().toString();
                QSignalBlocker block(w);
                w->clear();
                std::function<void(const Widget*, int)> walk = [&](const Widget* wd, int level) {
                    if (types.isEmpty() || types.contains(wd->typeName())) {
                        w->addItem(QString(level * 2, QLatin1Char(' ')) + wd->name(), wd->path());
                        w->setItemData(w->count() - 1, wd->path(), Qt::ToolTipRole);
                    }
                    for (const auto& child : wd->children())
                        walk(child.get(), level + 1);
                };
                walk(doc->root(), 0);
                w->setCurrentIndex(std::max(0, w->findData(current)));
            };
            c.refresh();
            c.widget = w;
            const QString currentPath = currentWidgetPath();
            c.set = [w, currentPath](const QVariant& v) {
                // (Veusz: "" for the widget selected)
                const QString path = pyStr(v).isEmpty() ? currentPath : pyStr(v);
                w->setCurrentIndex(std::max(0, w->findData(path)));
            };
            c.get = [w] { return w->currentData(); };
        } else if (type == QLatin1String("FieldDataset")) {
            // ((Feusz, dataset hierarchy H4) the datasets as a tree)
            auto* w = new DatasetPicker(m_doc, m_fieldBox);
            w->setFilter([opts](const Dataset& ds) { return datasetWanted(ds, opts); });
            const Document* doc = m_doc;
            c.refresh = [w, doc, opts] {
                populate(w, datasetNames(*doc, opts));
                w->updateCompleter();
            };
            c.refresh();
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setEditText(pyStr(v)); };
            c.get = [w] { return QVariant(w->currentText()); };
        } else if (type == QLatin1String("FieldDatasetMulti") ||
                   type == QLatin1String("FieldTextMulti")) {
            const bool datasets = type == QLatin1String("FieldDatasetMulti");
            auto* w = new MultiEdit(datasets ? m_doc : nullptr, opts, m_fieldBox);
            c.widget = w;
            c.refresh = [w] { w->refresh(); };
            c.set = [w](const QVariant& v) { w->setValues(stringList(v)); };
            c.get = [w] {
                QVariantList l;
                for (const QString& s : w->values())
                    l << s;
                return QVariant(l);
            };
        } else if (type == QLatin1String("FieldTextEdit")) {
            auto* w = new QPlainTextEdit(m_fieldBox);
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setPlainText(pyStr(v)); };
            c.get = [w] { return QVariant(w->toPlainText()); };
        } else if (type == QLatin1String("FieldFloatList")) {
            // Veusz setting.FloatList: numbers separated by commas or spaces
            auto* w = new QLineEdit(m_fieldBox);
            c.widget = w;
            c.set = [w](const QVariant& v) {
                QVariantList items;
                pySequence(v, &items);
                QStringList t;
                for (const QVariant& i : items)
                    t << pyStr(i);
                w->setText(t.join(QStringLiteral(", ")));
            };
            c.get = [w, descr = field.descr] {
                QVariantList l;
                static const QRegularExpression sep(QStringLiteral("[,\\s]+"));
                for (const QString& p : w->text().split(sep, Qt::SkipEmptyParts)) {
                    const auto v = pyFloatFromString(p);
                    if (!v)
                        throw Error(tr("Invalid value for '%1': '%2'").arg(descr, w->text()));
                    l << *v;
                }
                return QVariant(l);
            };
        } else if (type == QLatin1String("FieldLineMulti") ||
                   type == QLatin1String("FieldFillMulti")) {
            // (not editable in Feusz yet: the value is kept)
            auto* w = new QLineEdit(m_fieldBox);
            w->setReadOnly(true);
            auto value = std::make_shared<QVariant>();
            c.widget = w;
            c.set = [w, value](const QVariant& v) {
                *value = v;
                w->setText(pyRepr(v));
            };
            c.get = [value] { return *value; };
        } else if (const QString cls = settingClassOfField(type); !cls.isEmpty()) {
            // Veusz _FieldSetting: the control of the setting (colours and
            // colour maps can be typed; styles are chosen)
            auto* box = new QWidget(m_fieldBox);
            auto* row = new QHBoxLayout(box);
            row->setContentsMargins(0, 0, 0, 0);
            row->setSpacing(0);
            auto* w = new QComboBox(box);
            w->setObjectName(QStringLiteral("Choice"));
            const bool typed = cls == QLatin1String("Color") || cls == QLatin1String("Colormap");
            w->setEditable(typed);
            w->setInsertPolicy(QComboBox::NoInsert);
            const render::DocColors colors(*m_doc);
            QStringList items;
            if (cls == QLatin1String("Color"))
                items = colors.names();
            else if (cls == QLatin1String("Colormap"))
                items = render::colorMapNames(*m_doc);
            else
                for (const QVariant& v : settingClassChoices(cls))
                    items << v.toString();
            w->setIconSize(cls == QLatin1String("Color") ? QSize(16, 12) : settingIconSize(cls));
            for (const QString& item : items)
                w->addItem(cls == QLatin1String("Color") ? colorIcon(colors, item)
                                                         : settingIcon(*m_doc, cls, item),
                           item);
            row->addWidget(w, 1);
            if (cls == QLatin1String("Color")) {
                // (Veusz Color: "..." for QColorDialog, giving #rrggbb)
                auto* more = new QToolButton(box);
                more->setText(QStringLiteral("..."));
                more->setToolTip(tr("Choose a colour"));
                const Document* doc = m_doc;
                connect(more, &QToolButton::clicked, w, [w, doc, box] {
                    const QColor c =
                        QColorDialog::getColor(render::DocColors(*doc).get(w->currentText()), box);
                    if (c.isValid())
                        w->setEditText(c.name());
                });
                row->addWidget(more);
            }
            c.widget = box;
            c.set = [w, typed](const QVariant& v) {
                if (typed)
                    w->setEditText(pyStr(v));
                else
                    w->setCurrentIndex(w->findText(pyStr(v)));
            };
            c.get = [w] { return QVariant(w->currentText()); };
        } else {
            // text: distances, file names, font families
            auto* w = new QLineEdit(m_fieldBox);
            c.widget = w;
            c.set = [w](const QVariant& v) { w->setText(pyStr(v)); };
            c.get = [w] { return QVariant(w->text()); };
        }
        c.widget->setObjectName(field.name);
        c.label->setBuddy(c.widget);
        c.set(field.defaultValue);
        grid->addWidget(c.label, field.row, field.column * 2);
        grid->addWidget(c.widget, field.row, field.column * 2 + 1);
        m_controls.push_back(std::move(c));
    }
}

const std::vector<PluginDialog::Info>& PluginDialog::plugins(QString* error, Kind kind) {
    struct Cache {
        std::vector<Info> list;
        QString problem;
        bool loaded = false;
    };
    static Cache caches[2];
    Cache& c = caches[kind == Kind::Tools ? 1 : 0];
    if (!c.loaded) {
        if (ExpressionEvaluator* evaluator = expressionEvaluator()) {
            try {
                c.list =
                    kind == Kind::Tools ? evaluator->toolsPlugins() : evaluator->datasetPlugins();
                c.loaded = true;
            } catch (const Error& e) {
                c.problem = e.message();
            }
        } else {
            c.problem = kind == Kind::Tools
                            ? tr("Tools plugins need Python, which this build of Feusz does "
                                 "not have")
                            : tr("Dataset plugins need Python, which this build of Feusz does "
                                 "not have");
        }
    }
    if (error)
        *error = c.problem;
    return c.list;
}

const PluginDialog::Info* PluginDialog::plugin(const QString& name, Kind kind) {
    for (const Info& i : plugins(nullptr, kind))
        if (i.name == name)
            return &i;
    return nullptr;
}

QString PluginDialog::pluginOf(const Document& doc, const QString& name) {
    const auto* o = dynamic_cast<const DatasetPluginOutput*>(doc.dataset(name).get());
    return o ? o->call().plugin : QString();
}

bool PluginDialog::reEdit(const QString& name) {
    // Veusz reEditDataset()
    const auto* o = dynamic_cast<const DatasetPluginOutput*>(m_doc->dataset(name).get());
    if (!o || o->call().plugin != m_plugin.name)
        return false;
    const QVariantMap& fields = o->call().fields;
    for (const Control& c : m_controls)
        if (fields.contains(c.field.name))
            c.set(fields.value(c.field.name));
    return true;
}

QString PluginDialog::run(QWidget* window, Document& doc, const QString& plugin,
                          const QVariantMap& fields, Kind kind) {
    // Veusz runPlugin(): the outputs evaluated before they are kept (Veusz
    // applies the operation, then validates it and undoes it on failure)
    const QString title = tr("Error in %1").arg(plugin);
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        QMessageBox::warning(window, title,
                             tr("Plugins need Python, which this build of Feusz does not have"));
        return {};
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    struct Restore {
        ~Restore() { QApplication::restoreOverrideCursor(); }
    } restore;
    if (kind == Kind::Tools) {
        // Veusz OperationToolsPlugin: one undoable step, undone on a problem
        try {
            const QStringList warnings = evaluator->toolsPlugin(doc, plugin, fields);
            if (!warnings.isEmpty())
                QMessageBox::warning(window, title, warnings.join(QLatin1Char('\n')));
            return tr("Done");
        } catch (const Error& e) {
            QMessageBox::warning(window, title, e.message());
        }
        return {};
    }
    try {
        QStringList log;
        const auto result = evaluator->datasetPlugin(doc, plugin, fields, true, log);
        if (!log.isEmpty()) {
            QMessageBox::warning(window, title, log.join(QLatin1Char('\n')));
            return {};
        }
        CommandInterface ci(doc);
        ci.DatasetPlugin(plugin, fields, {});
        QStringList names;
        for (const auto& o : result.outputs)
            names << o.name;
        return tr("Created datasets: ") + names.join(QStringLiteral(", "));
    } catch (const Error& e) {
        QMessageBox::warning(window, title, e.message());
    }
    return {};
}

void PluginDialog::apply() {
    // Veusz slotApply()
    QVariantMap fields;
    if (m_kind == Kind::Tools)
        fields.insert(QStringLiteral("currentwidget"), currentWidgetPath());
    try {
        for (const Control& c : m_controls)
            fields.insert(c.field.name, c.get());
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Error in %1").arg(m_plugin.name), e.message());
        return;
    }
    m_status->setText(run(this, *m_doc, m_plugin.name, fields, m_kind));
    QTimer::singleShot(3000, m_status, &QLabel::clear);
}

} // namespace feusz::app

#include "plugindialog.moc"
