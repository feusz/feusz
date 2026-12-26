// SPDX-License-Identifier: GPL-3.0-or-later
#include "analysispane.h"

#include "backgroundwork.h"
#include "icons.h"
#include "insertgroups.h"
#include "plugindialog.h"
#include "pluginfields.h"
#include "uicolors.h"

#include "core/analysis.h"
#include "core/commandinterface.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/pyrepr.h"
#include "render/export.h"
#include "render/renderer.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

namespace {

QString shownNumber(const QVariant& v) {
    return v.isValid() && !v.isNull() ? v.typeId() == QMetaType::QString ? v.toString() : pyRepr(v)
                                      : QString();
}

// the older datasets that make others with them, as one line: the first of
// each command, its kind and what it is
struct Older {
    QString name, kind, value;
};
QList<Older> olderOperations(const Document& doc) {
    QList<Older> out;
    std::set<const void*> seen;
    for (const auto& [name, entry] : doc.datasets()) {
        const Dataset* ds = entry.dataset.get();
        if (const auto* f = dynamic_cast<const DatasetFiltered*>(ds)) {
            if (seen.insert(f->params().get()).second)
                out << Older{name, QStringLiteral("Filter"), f->params()->expr};
        } else if (const auto* h = dynamic_cast<const DatasetHistoBins*>(ds)) {
            if (seen.insert(h->params().get()).second)
                out << Older{name, QStringLiteral("Histogram"), h->params()->expr};
        } else if (const auto* v = dynamic_cast<const DatasetHistoValues*>(ds)) {
            if (seen.insert(v->params().get()).second)
                out << Older{name, QStringLiteral("Histogram"), v->params()->expr};
        } else if (const auto* p = dynamic_cast<const DatasetPluginOutput*>(ds)) {
            if (seen.insert(&p->call()).second)
                out << Older{name, p->call().plugin, QString()};
        }
    }
    return out;
}

// what operation `name` makes, as its kind lists it
QStringList outputsInOrder(const Document& doc, const QString& name) {
    QStringList all = analysisOutputs(doc, name), out;
    const Analysis* a = doc.analysis(name);
    try {
        if (const auto kind = a ? analysisKind(a->kind) : nullptr)
            for (const AnalysisOutput& o : kind->outputs(doc, a->settings))
                if (const QString n = datapath::joined(name, o.name); all.removeAll(n))
                    out << n;
    } catch (const Error&) {
    }
    return out + all;
}

} // namespace

AnalysisPane::AnalysisPane(Document* doc, QWidget* parent) : PartsPane(doc, parent) {
    setObjectName(QStringLiteral("AnalysisPane"));
    setEmptyText(tr("An operation calculates from the data: a fit gives the parameters of a "
                    "function, statistics give a mean, a filter gives datasets. What it gives has "
                    "names, to be used and plotted.\n\n“New” makes one."));
    m_kind = new QLabel(this);
    m_kind->setWordWrap(true);
    editorLayout()->addWidget(m_kind);
    m_params = new QTableWidget(0, 6, this);
    m_params->setObjectName(QStringLiteral("AnalysisParams"));
    m_params->setHorizontalHeaderLabels(
        {tr("Parameter"), tr("Start"), tr("Fixed"), tr("Lowest"), tr("Highest"), tr("Result")});
    m_params->verticalHeader()->hide();
    m_params->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    editorLayout()->addWidget(m_params);
    connect(m_params, &QTableWidget::itemChanged, this, &AnalysisPane::commit);
    m_auto = new QCheckBox(tr("Calculate again whenever something it uses changes"), this);
    m_auto->setObjectName(QStringLiteral("AnalysisAuto"));
    editorLayout()->addWidget(m_auto);
    connect(m_auto, &QCheckBox::clicked, this, &AnalysisPane::commit);
    m_state = new QLabel(this);
    m_state->setObjectName(QStringLiteral("AnalysisState"));
    m_state->setWordWrap(true);
    editorLayout()->addWidget(m_state);
    m_other = new QLabel(tr("Made by an older command. It is calculated again whenever something "
                            "it uses changes."),
                         this);
    m_other->setWordWrap(true);
    editorLayout()->addWidget(m_other);
    m_edit = new QPushButton(tr("Edit…"), this);
    m_edit->setObjectName(QStringLiteral("AnalysisEdit"));
    editorLayout()->addWidget(m_edit, 0, Qt::AlignLeft);
    connect(m_edit, &QPushButton::clicked, this, [this] { emit editDatasetRequested(current()); });

    m_picture = new QLabel(this);
    m_picture->setObjectName(QStringLiteral("AnalysisPreview"));
    m_picture->setAlignment(Qt::AlignCenter);
    m_picture->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_picture->setMinimumSize(120, 150);
    setPicture(m_picture);
    m_outputs = new QTableWidget(0, 3, this);
    m_outputs->setObjectName(QStringLiteral("AnalysisOutputs"));
    m_outputs->setHorizontalHeaderLabels({tr("Gives"), tr("Value"), tr("Format")});
    m_outputs->verticalHeader()->hide();
    m_outputs->horizontalHeader()->setStretchLastSection(true);
    previewLayout()->addWidget(m_outputs, 1);
    connect(m_outputs, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem* item) { commitFormat(item->row()); });
    connect(m_outputs, &QTableWidget::itemDoubleClicked, this, [this](QTableWidgetItem* item) {
        if (item->column() < 2)
            emit nameRequested(item->data(Qt::UserRole).toString());
    });
    m_log = new QLabel(this);
    m_log->setObjectName(QStringLiteral("AnalysisLog"));
    m_log->setWordWrap(true);
    m_log->setTextInteractionFlags(Qt::TextSelectableByMouse);
    previewLayout()->addWidget(m_log);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(50);
    connect(m_timer, &QTimer::timeout, this, [this] {
        m_undrawn = m_picture->isHidden();
        if (!m_undrawn)
            drawPreview();
    });
    connect(newMenu(), &QMenu::aboutToShow, this, &AnalysisPane::fillNewMenu);
    refresh();
}

const QList<AnalysisPane::NewGroup>& AnalysisPane::newGroups() {
    const auto list = [](std::initializer_list<const char*> kinds) {
        QStringList out;
        for (const char* k : kinds)
            out << QLatin1String(k);
        return out;
    };
    static const QList<NewGroup> groups = {
        {"NewFit", QT_TR_NOOP("Fit"), QT_TR_NOOP("A new fit of a function to data"), "feusz-fit",
         list({"Fit", "Fit peaks"})},
        {"NewStatistics", QT_TR_NOOP("Statistics"),
         QT_TR_NOOP("Mean, spread and distribution of values"), "feusz-statistics",
         list({"Statistics", "Histogram"})},
        {"NewCurve", QT_TR_NOOP("Curve"),
         QT_TR_NOOP("Smooth a curve, or find its slope, area or peaks"), "feusz-curves",
         list({"Smooth", "Derivative", "Integral", "Peaks"})},
        {"NewFilter", QT_TR_NOOP("Filter"), QT_TR_NOOP("Only the points where a condition is true"),
         "feusz-filter", list({"Filter"})},
        {"NewOther", QT_TR_NOOP("More"), QT_TR_NOOP("Other operations on datasets, and plugins"),
         "feusz-more", {}},
    };
    return groups;
}

void AnalysisPane::addKinds(QMenu* menu, const QStringList& kinds) {
    static const std::map<QString, const char*> icons = {
        {QStringLiteral("Fit"), "feusz-fit"},
        {QStringLiteral("Fit peaks"), "feusz-fit-peaks"},
        {QStringLiteral("Statistics"), "feusz-statistics"},
        {QStringLiteral("Histogram"), "feusz-histogram"},
        {QStringLiteral("Smooth"), "feusz-smooth"},
        {QStringLiteral("Derivative"), "feusz-derivative"},
        {QStringLiteral("Integral"), "feusz-integral"},
        {QStringLiteral("Peaks"), "feusz-peaks"},
        {QStringLiteral("Filter"), "feusz-filter"}};
    for (const QString& name : kinds) {
        const QString object = QStringLiteral("NewOperation") + name;
        if (menu->findChild<QAction*>(object)) // (filled before)
            continue;
        const auto kind = analysisKind(name);
        if (!kind)
            continue;
        const bool fit = kind->field(QStringLiteral("start"));
        QAction* a = menu->addAction(name, this, [this, name, fit] {
            addOperation(name, fit && m_fitSettings ? m_fitSettings() : QVariantMap{});
        });
        a->setObjectName(object);
        a->setParent(menu);
        a->setToolTip(kind->description);
        a->setStatusTip(kind->description);
        if (const auto it = icons.find(name); it != icons.end())
            a->setIcon(icon(QLatin1String(it->second)));
    }
}

void AnalysisPane::fillNewMenu() {
    QMenu* menu = newMenu();
    if (!menu->isEmpty())
        return;
    for (const NewGroup& g : newGroups()) {
        if (g.kinds.isEmpty()) {
            addMenuHeading(menu, tr(g.title));
            addOtherKinds(menu);
        } else {
            if (g.kinds.size() > 1)
                addMenuHeading(menu, tr(g.title));
            else if (!menu->isEmpty())
                menu->addSeparator();
            addKinds(menu, g.kinds);
        }
    }
}

void AnalysisPane::addOtherKinds(QMenu* menu) {
    if (menu->property("feuszFilled").toBool())
        return;
    menu->setProperty("feuszFilled", true);
    QStringList known, others;
    for (const NewGroup& g : newGroups())
        known << g.kinds;
    for (const auto& kind : analysisKinds())
        if (!known.contains(kind->name))
            others << kind->name;
    addKinds(menu, others);
    const auto add = [this](QMenu* to, const QString& kind, const QString& text) {
        QAction* a = to->addAction(text, this, [this, kind] { addOperation(kind); });
        a->setObjectName(QStringLiteral("NewOperation") + kind);
    };
    // (the plugins by their menu paths, read when first shown)
    QString error;
    for (const auto& plugin : PluginDialog::plugins(&error)) {
        QMenu* m = menu;
        for (qsizetype i = 0; i + 1 < plugin.menu.size(); ++i) {
            QMenu* sub = nullptr;
            for (QAction* a : m->actions())
                if (a->menu() && a->text() == plugin.menu[i])
                    sub = a->menu();
            m = sub ? sub : m->addMenu(plugin.menu[i]);
        }
        add(m, plugin.name, plugin.menu.isEmpty() ? plugin.name : plugin.menu.last());
    }
    if (!error.isEmpty())
        menu->addAction(error)->setEnabled(false);
}

QList<PartsPane::Row> AnalysisPane::rows() const {
    const Document& doc = *document();
    QList<Row> out;
    for (const auto& [name, part] : doc.parts()) {
        const auto* a = std::get_if<Analysis>(&part);
        if (!a)
            continue;
        Row r{name, a->kind};
        const auto result = doc.analysisResult(name);
        if (a->manual && !a->results)
            r.value = tr("%1 (not calculated yet)").arg(a->kind);
        else if (!result->ok)
            r.problem = result->problem();
        else if (doc.outOfDate(name))
            r.value = tr("%1 (out of date)").arg(a->kind);
        out << r;
    }
    for (const Older& o : olderOperations(doc)) {
        Row r{o.name, o.value.isEmpty() ? o.kind : QStringLiteral("%1: %2").arg(o.kind, o.value)};
        r.group = tr("Made by older commands");
        r.problem = doc.evaluationProblem(o.name);
        r.editable = false;
        out << r;
    }
    return out;
}

void AnalysisPane::load(const QString& name) {
    const Document& doc = *document();
    const Analysis* a = doc.analysis(name);
    const bool older = !name.isEmpty() && !a;
    m_other->setVisible(older);
    m_edit->setVisible(older);
    nameEdit()->setEnabled(!older);
    for (QWidget* w : {static_cast<QWidget*>(m_auto), static_cast<QWidget*>(m_state),
                       static_cast<QWidget*>(m_outputs), static_cast<QWidget*>(m_log)})
        w->setVisible(a);
    const auto kind = a ? analysisKind(a->kind) : nullptr;
    if (!a || a->kind != m_fieldsOf) {
        // (perhaps in one's own signal)
        if (m_fields) {
            m_fields->hide();
            m_fields->deleteLater();
            m_fields = nullptr;
        }
        m_fieldsOf.clear();
    }
    m_kind->clear();
    if (older)
        for (const Older& o : olderOperations(doc))
            if (o.name == name)
                m_kind->setText(o.kind);
    const bool fit = kind && kind->field(QStringLiteral("start"));
    m_params->setVisible(fit);
    if (!a) {
        loadOutputs({});
        m_image = {};
        return;
    }
    m_kind->setText(kind ? QStringLiteral("<b>%1</b> — %2").arg(a->kind.toHtmlEscaped(),
                                                                kind->description.toHtmlEscaped())
                         : tr("%1 (not known here)").arg(a->kind));
    if (kind && !m_fields) {
        m_fields = new PluginFields(document(), kind->fields, this);
        m_fields->setObjectName(QStringLiteral("AnalysisFields"));
        // (after the name and the kind)
        editorLayout()->insertWidget(3, m_fields);
        connect(m_fields, &PluginFields::edited, this, &AnalysisPane::commit);
        m_fieldsOf = a->kind;
    }
    if (m_fields)
        m_fields->setValues(a->settings);
    m_auto->setChecked(!a->manual);
    const auto result = doc.analysisResult(name);
    const bool old = doc.outOfDate(name);
    m_state->setText(!a->manual ? old ? tr("It uses results that are out of date") : QString()
                     : !a->results ? tr("Not calculated yet")
                     : old         ? tr("Out of date: something it uses has changed")
                                   : tr("Up to date"));
    m_log->setText(result->ok ? result->log.join(QLatin1Char('\n')) : QString());
    if (!result->ok && !(a->manual && !a->results))
        showProblem(result->problem());

    if (fit) {
        const QSignalBlocker quiet(m_params);
        const QVariantMap start = a->settings.value(QStringLiteral("start")).toMap();
        const QVariantMap lower = a->settings.value(QStringLiteral("lower")).toMap();
        const QVariantMap upper = a->settings.value(QStringLiteral("upper")).toMap();
        const QVariantList fixed = a->settings.value(QStringLiteral("fixed")).toList();
        const QStringList names = kind->parameters ? kind->parameters(a->settings) : start.keys();
        m_params->setRowCount(int(names.size()));
        for (int r = 0; r < int(names.size()); ++r) {
            const QString& parameter = names[r];
            const auto set = [&](int column, const QString& text, bool edit) {
                auto* item = new QTableWidgetItem(text);
                if (!edit)
                    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                m_params->setItem(r, column, item);
                return item;
            };
            set(0, parameter, false);
            // (Auto: found from the data)
            set(1, start.contains(parameter) ? shownNumber(start.value(parameter)) : tr("Auto"), true);
            auto* check = set(2, QString(), false);
            check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            check->setCheckState(fixed.contains(parameter) ? Qt::Checked : Qt::Unchecked);
            set(3, shownNumber(lower.value(parameter)), true);
            set(4, shownNumber(upper.value(parameter)), true);
            const auto v = doc.variableValue(datapath::joined(name, parameter));
            set(5, v && v->ok ? variableText(*v, Variable::Kind::Number, {}) : QString(), false);
        }
        const int h = m_params->fontMetrics().height() + 8;
        m_params->verticalHeader()->setDefaultSectionSize(h);
        m_params->setFixedHeight(m_params->horizontalHeader()->sizeHint().height() + 4 +
                                 h * std::clamp(int(names.size()), 1, 10));
        m_timer->start();
    }
    loadOutputs(name);
}

void AnalysisPane::loadOutputs(const QString& name) {
    const Document& doc = *document();
    const QSignalBlocker quiet(m_outputs);
    m_outputs->setRowCount(0);
    if (doc.analysis(name))
        for (const QString& n : outputsInOrder(doc, name)) {
            const int r = m_outputs->rowCount();
            m_outputs->insertRow(r);
            const auto set = [&](int column, const QString& text, bool edit = false) {
                auto* item = new QTableWidgetItem(text);
                if (!edit)
                    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                item->setData(Qt::UserRole, n);
                item->setToolTip(partReference(n));
                m_outputs->setItem(r, column, item);
                return item;
            };
            set(0, n.mid(name.size() + 1));
            if (const Variable* v = doc.variable(n)) {
                const auto value = doc.variableValue(n);
                auto* item = set(1, value->ok ? variableText(*value, v->kind, v->format)
                                              : value->problem());
                if (!value->ok)
                    item->setForeground(errorTextColor());
                set(2, v->format, true);
            } else if (const Function* f = doc.function(n)) {
                set(1, f->exprs.join(QStringLiteral(", ")));
                set(2, QString());
            } else {
                const auto ds = doc.evaluated(n);
                const QString why = doc.evaluationProblem(n);
                auto* item = set(1, why.isEmpty() ? tr("dataset of %1").arg(ds ? ds->size() : 0) : why);
                if (!why.isEmpty())
                    item->setForeground(errorTextColor());
                set(2, QString());
            }
        }
    m_outputs->verticalHeader()->setDefaultSectionSize(m_outputs->fontMetrics().height() + 6);
    m_outputs->resizeColumnToContents(0);
    m_outputs->resizeColumnToContents(1);
    // (as high as what is in it, to a limit: the rest is the page's)
    m_outputs->setFixedHeight(m_outputs->horizontalHeader()->sizeHint().height() + 4 +
                              std::clamp(m_outputs->rowCount(), 1, 12) *
                                  m_outputs->verticalHeader()->defaultSectionSize());
}

bool AnalysisPane::hasPicture() const {
    const Analysis* a = document()->analysis(current());
    const auto kind = a ? analysisKind(a->kind) : nullptr;
    return kind && (kind->picture != AnalysisKind::Picture::None ||
                    kind->field(QStringLiteral("start")));
}

void AnalysisPane::pictureShown() {
    if (m_timer)
        m_timer->start();
}

QString AnalysisPane::curve() const {
    // (of several the first)
    if (document()->analysis(current()))
        for (const QString& n : outputsInOrder(*document(), current()))
            if (document()->function(n))
                return n;
    return {};
}

QStringList AnalysisPane::components() const {
    const Analysis* a = document()->analysis(current());
    const auto kind = a ? analysisKind(a->kind) : nullptr;
    if (!kind || !kind->parameters)
        return {};
    QStringList out;
    QString baseline;
    for (const QString& n : outputsInOrder(*document(), current())) {
        if (!document()->function(n) || n == curve())
            continue;
        const QString call = partReference(n) + QStringLiteral("(x)");
        if (n.endsWith(QLatin1String("/baseline")))
            baseline = QStringLiteral(" + ") + call;
        else
            out << call;
    }
    for (QString& n : out)
        n += baseline;
    return out;
}

std::optional<AnalysisPane::Plot> AnalysisPane::plotted() const {
    const Analysis* a = document()->analysis(current());
    const auto kind = a ? analysisKind(a->kind) : nullptr;
    if (!kind || kind->picture == AnalysisKind::Picture::None)
        return std::nullopt;
    if (kind->picture == AnalysisKind::Picture::Bars) {
        const QString bins = current() + QStringLiteral("/bins"),
                      values = current() + QStringLiteral("/values");
        QVariantList edges;
        pySequence(a->settings.value(QStringLiteral("edges")), &edges);
        if (edges.isEmpty() && !a->settings.value(QStringLiteral("log")).toBool())
            return Plot{QStringLiteral("bar"),
                        {{QStringLiteral("posn"), bins},
                         {QStringLiteral("lengths"), QVariantList{values}},
                         {QStringLiteral("barfill"), 1.0},
                         {QStringLiteral("groupfill"), 1.0}}};
        // (bars are all of one width: these as lines from edge to edge)
        return Plot{QStringLiteral("xy"),
                    {{QStringLiteral("xData"), bins},
                     {QStringLiteral("yData"), values},
                     {QStringLiteral("marker"), QStringLiteral("none")},
                     {QStringLiteral("PlotLine/hide"), true}}};
    }
    QList<std::pair<QString, QVariant>> out{
        {QStringLiteral("xData"), current() + QStringLiteral("/x")},
        {QStringLiteral("yData"), current() + QStringLiteral("/y")}};
    if (kind->picture == AnalysisKind::Picture::PointsOverData)
        out.emplace_back(QStringLiteral("PlotLine/hide"), true);
    else
        out.emplace_back(QStringLiteral("marker"), QStringLiteral("none"));
    return Plot{QStringLiteral("xy"), out};
}

QVariantMap AnalysisPane::settingsShown() const {
    const Analysis* a = document()->analysis(current());
    if (!a)
        return {};
    QVariantMap out = a->settings;
    if (m_fields)
        out.insert(m_fields->values());
    if (!m_params->isVisibleTo(this) || !out.contains(QStringLiteral("start")))
        return out;
    const auto kind = analysisKind(a->kind);
    const bool findsStarts = kind && kind->parameters;
    QVariantMap start, lower, upper;
    QVariantList fixed;
    for (int r = 0; r < m_params->rowCount(); ++r) {
        const QString n = m_params->item(r, 0)->text();
        const auto number = [&](int column) -> std::optional<double> {
            const QString text = m_params->item(r, column)->text().trimmed();
            double v = 0;
            if (text.isEmpty() || (column == 1 && findsStarts &&
                                   (text == tr("Auto") ||
                                    !text.compare(QLatin1String("auto"), Qt::CaseInsensitive))))
                return std::nullopt;
            if (!plainNumber(text, &v))
                throw Error(tr("“%1” is not a number").arg(text));
            return v;
        };
        if (const auto v = number(1))
            start[n] = *v;
        else if (!findsStarts || m_params->item(r, 2)->checkState() == Qt::Checked)
            throw Error(tr("“%1” needs a value to start from").arg(n));
        if (const auto v = number(3))
            lower[n] = *v;
        if (const auto v = number(4))
            upper[n] = *v;
        if (m_params->item(r, 2)->checkState() == Qt::Checked)
            fixed << n;
    }
    out[QStringLiteral("start")] = start;
    out[QStringLiteral("lower")] = lower;
    out[QStringLiteral("upper")] = upper;
    out[QStringLiteral("fixed")] = fixed;
    return out;
}

void AnalysisPane::commit() {
    const QString name = current();
    const Analysis* old = document()->analysis(name);
    if (!old)
        return;
    if (!attempt([&] {
            Analysis a = *old;
            a.settings = settingsShown();
            if (const auto kind = analysisKind(a.kind); kind && kind->complete)
                a.settings = kind->complete(*document(), a.settings, false);
            a.manual = !m_auto->isChecked();
            if (!a.manual) {
                a.results.reset();
                a.inputs.clear();
            } else if (!old->manual) {
                // (what it gives now is kept)
                const Document::AnalysisRun run = document()->runAnalysis(name);
                if (run.result->ok) {
                    a.results = run.result;
                    a.inputs = run.inputs;
                }
            }
            if (!(a == *old))
                document()->applyOperation(OperationPartsSet::one(name, a));
        }))
        load(name);
}

void AnalysisPane::commitFormat(int row) {
    const QString name = current();
    const Analysis* old = document()->analysis(name);
    if (!old || !m_outputs->item(row, 2))
        return;
    const QString n = m_outputs->item(row, 2)->data(Qt::UserRole).toString();
    const QString format = m_outputs->item(row, 2)->text().trimmed();
    if (!document()->variable(n))
        return;
    attempt([&] {
        Analysis a = *old;
        const QString output = n.mid(name.size() + 1);
        if (format.isEmpty())
            a.formats.remove(output);
        else
            a.formats[output] = format;
        if (!(a == *old))
            document()->applyOperation(OperationPartsSet::one(name, a));
    });
}

void AnalysisPane::calculate() {
    const QString name = current();
    if (!document()->analysis(name))
        return;
    Document::AnalysisRun run;
    const std::unique_ptr<Document> copy = document()->snapshot();
    const quint64 changeset = document()->changeset();
    if (!runInBackground(this, tr("Calculating %1…").arg(name), 0,
                         [&](const std::atomic<bool>&, std::atomic<int>&) {
                             run = copy->runAnalysis(name);
                         }))
        return;
    attempt([&] {
        // (the window is responsive meanwhile, but not to be edited)
        if (document()->changeset() != changeset)
            throw Error(tr("The document was changed meanwhile: calculate again"));
        if (!run.result->ok)
            throw Error(run.result->problem());
        document()->applyOperation(analysisResultOperation(*document(), name, run));
    });
}

QString AnalysisPane::create() { return addOperation(QStringLiteral("Statistics")); }

QString AnalysisPane::addOperation(const QString& kindName, const QVariantMap& settings) {
    QString made;
    if (!attempt([&] {
            const auto kind = analysisKind(kindName);
            if (!kind)
                throw Error(analysisKindProblem(kindName));
            // ("fit", "movingaverage")
            QString stem;
            for (const QChar c : kindName.toLower())
                if (c.isLetterOrNumber() && c.unicode() < 128)
                    stem += c;
            if (!partNameProblem(stem).isEmpty())
                stem = QStringLiteral("operation");
            const QString name = uniquePartName(*document(), stem + QLatin1Char('1'));
            CommandInterface ci(*document());
            ci.AddOperation(name, kindName, settings);
            made = name;
        }))
        return {};
    select(made);
    return made;
}

void AnalysisPane::copy(const QString& name, const QString& copy) {
    if (const Analysis* a = document()->analysis(name))
        document()->applyOperation(OperationPartsSet::one(copy, *a));
    else
        throw Error(tr("It cannot be copied here"));
}

void AnalysisPane::remove(const QString& name) {
    if (document()->analysis(name))
        document()->applyOperation(OperationPartsSet::one(name, std::nullopt));
    else
        throw Error(tr("Its datasets are deleted in the Data mode"));
}

void AnalysisPane::rename(const QString& from, const QString& to) {
    renamePart(*document(), from, to);
}

void AnalysisPane::resizeEvent(QResizeEvent* event) {
    PartsPane::resizeEvent(event);
    m_timer->start();
}

const QImage& AnalysisPane::preview() {
    if (m_timer->isActive() || m_undrawn) {
        m_timer->stop();
        m_undrawn = false;
        drawPreview();
    }
    return m_image;
}

void AnalysisPane::drawPreview() {
    // the data and the fitted function or curve, as the page would draw them
    m_image = {};
    m_picture->clear();
    const Analysis* a = document()->analysis(current());
    const auto curve = plotted();
    if (!a || (!curve && !a->settings.contains(QStringLiteral("start"))) ||
        !document()->analysisResult(current())->ok)
        return;
    const std::unique_ptr<Document> doc = document()->snapshot();
    try {
        while (!doc->root()->children().empty())
            doc->applyOperation(std::make_unique<OperationWidgetDelete>(
                doc->root()->children().back()->path()));
        CommandInterface ci(*doc);
        const QSize size = m_picture->size().expandedTo(QSize(120, 90));
        ci.Add(QStringLiteral("page"), {{QStringLiteral("name"), QStringLiteral("p")}});
        ci.To(QStringLiteral("/p"));
        ci.Set(QStringLiteral("width"), QStringLiteral("%1cm").arg(size.width() / 37.8));
        ci.Set(QStringLiteral("height"), QStringLiteral("%1cm").arg(size.height() / 37.8));
        ci.Add(QStringLiteral("graph"), {{QStringLiteral("name"), QStringLiteral("g")}});
        ci.To(QStringLiteral("g"));
        const auto kind = analysisKind(a->kind);
        const bool peaks = kind && kind->picture == AnalysisKind::Picture::PointsOverData;
        const bool over = kind && (kind->picture == AnalysisKind::Picture::LineOverData || peaks);
        if (!curve || over) {
            KwArgs points{{QStringLiteral("xData"), a->settings.value(QStringLiteral("x"))},
                          {QStringLiteral("yData"), a->settings.value(QStringLiteral("y"))}};
            if (peaks)
                points << qMakePair(QStringLiteral("marker"), QVariant(QStringLiteral("none")));
            else
                points << qMakePair(QStringLiteral("PlotLine/hide"), QVariant(true));
            ci.Add(QStringLiteral("xy"), points);
        }
        if (curve) {
            KwArgs args;
            for (const auto& [key, value] : curve->settings)
                args << qMakePair(key, value);
            ci.Add(curve->widget, args);
        } else {
            const QString model = partReference(current()) + QStringLiteral(".model");
            const QStringList parts = components();
            const int steps = parts.isEmpty() ? 50 : kPeakSteps;
            for (const QString& part : parts)
                ci.Add(QStringLiteral("function"),
                       {{QStringLiteral("function"), part},
                        {QStringLiteral("steps"), steps},
                        {QStringLiteral("Line/style"), QStringLiteral("dashed")}});
            ci.Add(QStringLiteral("function"), {{QStringLiteral("function"), model},
                                                 {QStringLiteral("steps"), steps}});
        }
        const render::RenderResult r = render::renderPage(*doc, *render::pages(*doc).front());
        m_image = render::renderImage(r.list, 96 * devicePixelRatioF(), Qt::white);
        m_image.setDevicePixelRatio(devicePixelRatioF());
        m_picture->setPixmap(QPixmap::fromImage(m_image));
    } catch (const Error& e) {
        m_picture->setText(e.message());
    }
}

} // namespace feusz::app
