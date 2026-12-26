// SPDX-License-Identifier: GPL-3.0-or-later
#include "functionspane.h"

#include "core/commandinterface.h"
#include "core/datasetrename.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/parts.h"
#include "core/preferences.h"
#include "render/export.h"
#include "render/renderer.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace feusz::app {

namespace {

std::optional<Function> functionNamedIn(const Document& doc, const QString& name) {
    if (const Function* f = doc.function(name))
        return *f;
    for (const auto& [n, value] : doc.customs(CustomKind::Definition))
        if (definitionName(n) == name && n.contains(QLatin1Char('(')))
            if (const auto part = definitionPart(n, value.toString()))
                return std::get<Function>(*part);
    return std::nullopt;
}

struct Kind {
    QString text;
    QStringList over;
    QString coords; // what its expressions give: "y", "xyz"
    bool implicit = false;
};

// (as they are shown in the list; the last for any other)
QList<Kind> kinds() {
    const QString x = QStringLiteral("x"), y = QStringLiteral("y"), z = QStringLiteral("z");
    const QString t = QStringLiteral("t"), u = QStringLiteral("u"), v = QStringLiteral("v");
    return {{QStringLiteral("y(x)"), {x}, y},
            {QStringLiteral("x(y)"), {y}, x},
            {QStringLiteral("(x, y)(t)"), {t}, x + y},
            {QStringLiteral("F(x, y) = 0"), {x, y}, QStringLiteral("F"), true},
            {QStringLiteral("z(x, y)"), {x, y}, z},
            {QStringLiteral("x(y, z)"), {y, z}, x},
            {QStringLiteral("y(x, z)"), {x, z}, y},
            {QStringLiteral("(x, y, z)(t)"), {t}, x + y + z},
            {QStringLiteral("(x, y, z)(u, v)"), {u, v}, x + y + z}};
}

int kindOf(const Function& f) {
    const QList<Kind> all = kinds();
    QStringList over = f.over;
    over.sort();
    int same = -1; // (as many variables, with other names)
    for (int i = 0; i < all.size(); ++i) {
        const Kind& k = all[i];
        if (k.coords.size() != f.exprs.size() || k.over.size() != over.size() ||
            k.implicit != f.implicit)
            continue;
        if (k.over == over)
            return i;
        if (same < 0)
            same = i;
    }
    // (two coordinates of two variables, or three variables, are none)
    return same < 0 ? int(all.size()) : same;
}

} // namespace

FunctionsPane::FunctionsPane(Document* doc, QWidget* parent) : PartsPane(doc, parent) {
    setObjectName(QStringLiteral("FunctionsPane"));
    setEmptyText(tr("A function is an expression such as a*x + b, with values for a and b. It can "
                    "be plotted, used in expressions and fitted to data.\n\n“New” makes one."));
    list()->setHeaderLabels({tr("Name"), tr("Expression")});
    m_kind = new QComboBox(this);
    m_kind->setObjectName(QStringLiteral("FunctionKind"));
    for (const Kind& k : kinds())
        m_kind->addItem(k.text);
    m_kind->addItem(tr("Helper for other expressions"));
    editorForm()->addRow(tr("Kind"), m_kind);
    m_over = new QLineEdit(this);
    m_over->setObjectName(QStringLiteral("FunctionOver"));
    m_over->setToolTip(tr("The names of the variables that run, in the order a call gives them"));
    editorForm()->addRow(tr("Variables"), m_over);
    static const char* const exprNames[] = {"FunctionExpr1", "FunctionExpr2", "FunctionExpr3"};
    for (size_t i = 0; i < 3; ++i) {
        m_exprLabels[i] = new QLabel(this);
        m_exprs[i] = new QLineEdit(this);
        m_exprs[i]->setObjectName(QLatin1String(exprNames[i]));
        editorForm()->addRow(m_exprLabels[i], m_exprs[i]);
        addInsertButton(m_exprs[i]);
        connect(m_exprs[i], &QLineEdit::editingFinished, this, &FunctionsPane::commit);
    }
    const auto table = [this](const QStringList& headers, const char* name) {
        auto* t = new QTableWidget(0, int(headers.size()), this);
        t->setObjectName(QLatin1String(name));
        t->setHorizontalHeaderLabels(headers);
        t->verticalHeader()->hide();
        t->horizontalHeader()->setStretchLastSection(true);
        t->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
        connect(t, &QTableWidget::itemChanged, this, &FunctionsPane::commit);
        return t;
    };
    m_params = table({tr("Parameter"), tr("Value")}, "FunctionParams");
    m_params->setToolTip(tr("Numbers or expressions, such as fit1.a. Names in the expression that "
                            "nothing else has are parameters."));
    editorForm()->addRow(tr("Parameters"), m_params);
    m_domain = table({tr("Variable"), tr("From"), tr("To")}, "FunctionDomain");
    m_domain->setToolTip(tr("Where it is drawn. Empty: as far as the plot goes (0 to 1 for t, u "
                            "and v)"));
    editorForm()->addRow(tr("Domain"), m_domain);
    m_format = new QLineEdit(this);
    m_format->setObjectName(QStringLiteral("FunctionFormat"));
    m_format->setPlaceholderText(tr("from the expression, or such as y = {a}x + {b}"));
    m_format->setToolTip(tr("How EQ() writes it in labels; {a} is the value of parameter a"));
    editorForm()->addRow(tr("Shown as"), m_format);
    m_other = new QLabel(this);
    m_other->setWordWrap(true);
    m_other->setText(tr("This definition cannot be a function here. It is edited as it is in "
                        "Custom definitions."));
    editorLayout()->addWidget(m_other);
    m_custom = new QPushButton(tr("Custom definitions…"), this);
    editorLayout()->addWidget(m_custom, 0, Qt::AlignLeft);
    connect(m_custom, &QPushButton::clicked, this, &FunctionsPane::customDefinitionsRequested);

    m_picture = new QLabel(this);
    m_picture->setObjectName(QStringLiteral("FunctionPreview"));
    m_picture->setAlignment(Qt::AlignCenter);
    m_picture->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_picture->setMinimumSize(120, 90);
    setPicture(m_picture);
    // (as wide as high, so that a circle is round; else as wide and high as
    // there is room, for what is much higher than wide)
    m_equal = new QToolButton(this);
    m_equal->setObjectName(QStringLiteral("PreviewEqual"));
    m_equal->setText(tr("Equal scales"));
    m_equal->setToolTip(tr("One unit of x as long as one of y: a circle is round. Off: all of "
                           "the function, as wide and high as there is room"));
    m_equal->setCheckable(true);
    m_equal->setAutoRaise(true);
    m_equal->setChecked(
        Preferences::instance().value(QStringLiteral("function_preview_equal")).toBool());
    setPictureOption(m_equal);
    connect(m_equal, &QToolButton::toggled, this, [this](bool on) {
        Preferences::instance().setValue(QStringLiteral("function_preview_equal"), on);
        m_timer->start();
    });
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(50);
    connect(m_timer, &QTimer::timeout, this, [this] {
        m_undrawn = m_picture->isHidden();
        if (!m_undrawn)
            drawPreview();
    });

    connect(m_kind, &QComboBox::activated, this, &FunctionsPane::kindChosen);
    connect(m_over, &QLineEdit::editingFinished, this, &FunctionsPane::commit);
    connect(m_format, &QLineEdit::editingFinished, this, &FunctionsPane::commit);
    refresh();
}

void FunctionsPane::pictureShown() {
    if (m_timer)
        m_timer->start();
}

bool FunctionsPane::hasPicture() const {
    const std::optional<Function> f = functionNamedIn(*document(), current());
    return f && functionPlot(current(), *f);
}

QString FunctionsPane::plotType() const {
    const Function* f = document()->function(current());
    const auto plot = f ? functionPlot(current(), *f) : std::nullopt;
    return plot ? plot->widget : QString();
}

bool FunctionsPane::canPlot() const { return !plotType().isEmpty(); }

bool FunctionsPane::isFunction() const {
    return !current().isEmpty() && functionNamedIn(*document(), current()).has_value();
}

bool FunctionsPane::canFit() const {
    const Function* f = document()->function(current());
    return f && f->over.size() == 1 && f->exprs.size() == 1 && !f->implicit && !f->params.empty();
}

QList<PartsPane::Row> FunctionsPane::rows() const {
    const Document& doc = *document();
    QList<Row> out;
    for (const auto& [name, part] : doc.parts())
        if (const auto* f = std::get_if<Function>(&part))
            out << Row{name, f->exprs.join(QStringLiteral(", "))};
    for (const auto& [name, value] : doc.customs(CustomKind::Definition)) {
        if (!name.contains(QLatin1Char('(')))
            continue; // (a constant)
        Row r{definitionName(name), value.toString()};
        r.note = tr("%1 (in Custom definitions)").arg(name);
        if (!definitionPart(name, value.toString())) {
            r.group = tr("Other definitions");
            r.editable = false;
        }
        out << r;
    }
    return out;
}

void FunctionsPane::load(const QString& name) {
    const Document& doc = *document();
    const std::optional<Function> f = functionNamedIn(doc, name);
    const bool other = !name.isEmpty() && !f;
    m_other->setVisible(other);
    m_custom->setVisible(other);
    nameEdit()->setEnabled(!other);
    const int kind = f ? kindOf(*f) : -1;
    const QList<Kind> all = kinds();
    for (QWidget* w :
         {static_cast<QWidget*>(m_kind), static_cast<QWidget*>(m_over),
          static_cast<QWidget*>(m_format), static_cast<QWidget*>(m_params),
          static_cast<QWidget*>(m_domain)})
        editorForm()->setRowVisible(w, f.has_value());
    for (size_t i = 0; i < 3; ++i)
        editorForm()->setRowVisible(m_exprs[i], f && qsizetype(i) < f->exprs.size());
    const bool plottable = f && functionPlot(name, *f).has_value();
    if (!f) {
        m_timer->stop();
        m_picture->clear();
        m_image = {};
        return;
    }
    m_kind->setCurrentIndex(kind);
    // (one an operation makes is changed there)
    for (QWidget* w : std::initializer_list<QWidget*>{m_kind, m_over, m_format, m_params, m_domain,
                                                      m_exprs[0], m_exprs[1], m_exprs[2]})
        w->setEnabled(f->from.isEmpty());
    // (not under the user's hands)
    const auto put = [](QLineEdit* e, const QString& text) {
        if (!e->hasFocus() || !e->isModified())
            e->setText(text);
    };
    put(m_over, f->over.join(QStringLiteral(", ")));
    put(m_format, f->format);
    for (size_t i = 0; i < 3 && qsizetype(i) < f->exprs.size(); ++i) {
        const QString coord = kind < all.size() ? QString(all[kind].coords[qsizetype(i)])
                              : f->exprs.size() > 1 ? QString(QStringLiteral("xyz")[qsizetype(i)])
                                                    : tr("Value");
        m_exprLabels[i]->setText(coord + QStringLiteral(" ="));
        put(m_exprs[i], f->exprs[qsizetype(i)]);
    }
    const auto fill = [](QTableWidget* t, const QList<QStringList>& rows) {
        const QSignalBlocker quiet(t);
        t->setRowCount(int(rows.size()));
        for (int r = 0; r < rows.size(); ++r)
            for (int c = 0; c < t->columnCount(); ++c) {
                auto* item = new QTableWidgetItem(rows[r][c]);
                if (c == 0)
                    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                t->setItem(r, c, item);
            }
        const int row = t->rowHeight(0) > 0 ? t->rowHeight(0) : t->fontMetrics().height() + 8;
        t->setFixedHeight(t->horizontalHeader()->sizeHint().height() + 4 +
                          row * int(std::clamp<qsizetype>(rows.size(), 1, 8)));
    };
    QList<QStringList> params, domain;
    for (const QString& p : parameterOrder(*f))
        params << QStringList{p, f->params.at(p)};
    fill(m_params, params);
    editorForm()->setRowVisible(m_params, !params.isEmpty());
    for (const QString& v : f->over) {
        const auto it = f->domain.find(v);
        domain << (it == f->domain.end() ? QStringList{v, {}, {}}
                                         : QStringList{v, it->second.min, it->second.max});
    }
    fill(m_domain, domain);
    editorForm()->setRowVisible(m_domain, plottable && !f->implicit);
    m_timer->start();
}

const QImage& FunctionsPane::preview() {
    if (m_timer->isActive() || m_undrawn) {
        m_timer->stop();
        m_undrawn = false;
        drawPreview();
    }
    return m_image;
}

double FunctionsPane::previewScales() {
    preview();
    return m_scales;
}

void FunctionsPane::resizeEvent(QResizeEvent* event) {
    PartsPane::resizeEvent(event);
    m_timer->start();
}

void FunctionsPane::setEqualScales(const Document& doc, CommandInterface& ci,
                                   const QString& along) const {
    render::RenderOptions options;
    options.layoutOnly = true;
    const render::RenderResult r = render::renderPage(doc, *render::pages(doc).front(), options);
    struct Side {
        double from = 0, to = 0, length = 0;
    };
    const auto sideOf = [&](const QString& axis) -> std::optional<Side> {
        const QString path = QStringLiteral("/p/g/") + axis;
        for (const render::AxisBox& b : r.axisBoxes)
            if (b.path == path) {
                Side s;
                s.length = b.maxpos - b.minpos;
                const Setting* min = doc.findSetting(path + QStringLiteral("/min"));
                const Setting* max = doc.findSetting(path + QStringLiteral("/max"));
                if (min->value().typeId() == QMetaType::Double &&
                    max->value().typeId() == QMetaType::Double) {
                    s.from = min->value().toDouble();
                    s.to = max->value().toDouble();
                } else if (const auto it = r.axisDataRanges.find(path);
                           it != r.axisDataRanges.end()) {
                    s.from = it->second[0];
                    s.to = it->second[1];
                }
                if (!std::isfinite(s.from) || !std::isfinite(s.to) || s.to < s.from)
                    s.from = s.to = 0;
                return s;
            }
        return std::nullopt;
    };
    const auto x = sideOf(QStringLiteral("x")), y = sideOf(QStringLiteral("y"));
    if (!x || !y || x->length <= 0 || y->length <= 0)
        return;
    const auto set = [&](const QString& axis, double from, double to) {
        ci.Set(axis + QStringLiteral("/min"), from);
        ci.Set(axis + QStringLiteral("/max"), to);
    };
    if (!along.isEmpty()) {
        // y(x): the part of it around y = 0 as high as there is room, or
        // where it comes nearest to it
        const bool onX = along == QLatin1String("x");
        const Side &run = onX ? *x : *y, &value = onX ? *y : *x;
        const double room = (run.to - run.from) / run.length * value.length;
        const double margin = room * 0.04, high = value.to - value.from + 2 * margin;
        const double middle = high <= room
                                  ? (value.from + value.to) / 2
                                  : std::clamp(0.0, value.from - margin + room / 2,
                                               value.to + margin - room / 2);
        if (room > 0)
            set(onX ? QStringLiteral("y") : QStringLiteral("x"), middle - room / 2,
                middle + room / 2);
        return;
    }
    // all of it, and more of the side with room to spare
    double scale = 1.06 * std::max((x->to - x->from) / x->length, (y->to - y->from) / y->length);
    if (scale <= 0)
        scale = 2 / x->length; // (a point)
    for (const auto& [axis, side] : {std::pair{QStringLiteral("x"), *x}, {QStringLiteral("y"), *y}}) {
        const double middle = (side.from + side.to) / 2, half = scale * side.length / 2;
        set(axis, middle - half, middle + half);
    }
}

void FunctionsPane::drawPreview() {
    // the function as the page would draw it, on a page of its own in a
    // copy of the document
    m_image = {};
    m_scales = 0;
    const QString name = current();
    const std::optional<Function> f = functionNamedIn(*document(), name);
    const auto plot = f ? functionPlot(name, *f) : std::nullopt;
    if (!plot) {
        m_picture->setText(f ? tr("(used by other expressions)") : QString());
        return;
    }
    const std::unique_ptr<Document> doc = document()->snapshot();
    QStringList problems;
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
        const bool flat = plot->widget != QLatin1String("function3d");
        m_equal->setEnabled(flat);
        if (!flat) {
            ci.Add(QStringLiteral("scene3d"), {{QStringLiteral("name"), QStringLiteral("s")}});
            ci.To(QStringLiteral("s"));
        }
        ci.Add(flat ? QStringLiteral("graph") : QStringLiteral("graph3d"),
               {{QStringLiteral("name"), QStringLiteral("g")}});
        ci.To(QStringLiteral("g"));
        KwArgs settings = plot->settings;
        settings.prepend({QStringLiteral("name"), QStringLiteral("f")});
        ci.Add(plot->widget, settings);
        if (flat) {
            // (as far as it goes, or a part around the origin)
            const bool curve = f->exprs.size() > 1;
            QString along; // (the axis it runs along: y(x) or x(y))
            for (const QString& axis : {QStringLiteral("x"), QStringLiteral("y")}) {
                const bool runs = f->implicit || (!curve && f->over.contains(axis)) ||
                                  (!curve && f->over.size() == 1 && axis == QLatin1String("x") &&
                                   !f->over.contains(QStringLiteral("y")));
                if (!runs)
                    continue;
                along = axis;
                const DomainRange d =
                    f->over.size() == 1 ? functionDomain(*doc, *f, f->over.first()) : DomainRange{};
                ci.Set(axis + QStringLiteral("/min"), d.min.value_or(d.max ? *d.max - 10 : -5));
                ci.Set(axis + QStringLiteral("/max"), d.max.value_or(d.min ? *d.min + 10 : 5));
            }
            if (m_equal->isChecked())
                setEqualScales(*doc, ci, curve || f->implicit ? QString() : along);
        }
        const render::RenderResult r = render::renderPage(*doc, *render::pages(*doc).front());
        problems = r.skippedTypes;
        double unit[2] = {0, 0};
        for (const render::AxisBox& b : r.axisBoxes)
            if (b.zoomable)
                unit[b.horizontal ? 0 : 1] =
                    (b.maxpos - b.minpos) /
                    std::abs(b.inverse(b.maxpos) - b.inverse(b.minpos));
        if (unit[1] > 0)
            m_scales = unit[0] / unit[1];
        if (!r.error.isEmpty())
            problems << r.error;
        m_image = render::renderImage(r.list, 96 * devicePixelRatioF(), Qt::white);
        m_image.setDevicePixelRatio(devicePixelRatioF());
    } catch (const Error& e) {
        problems << e.message();
    }
    // why it gives nothing, as an expression would say it
    if (problems.isEmpty())
        try {
            std::vector<std::pair<QString, Column>> at;
            for (const QString& v : f->over) {
                const DomainRange d = functionDomain(*document(), *f, v);
                at.emplace_back(v, Column{d.min.value_or(d.max.value_or(1))});
            }
            QStringList log;
            const DataScopeGuard top{QString()};
            if (ExpressionEvaluator* e = expressionEvaluator())
                e->evaluatePoints(*document(), QStringLiteral("`%1`").arg(name), at,
                                  int(f->exprs.size()), log);
        } catch (const Error& e) {
            problems << e.message();
        }
    if (m_image.isNull())
        m_picture->clear();
    else
        m_picture->setPixmap(QPixmap::fromImage(m_image));
    showProblem(problems.join(QStringLiteral("; ")));
}

void FunctionsPane::kindChosen(int index) {
    const std::optional<Function> old = functionNamedIn(*document(), current());
    const QList<Kind> all = kinds();
    if (!old || index == kindOf(*old))
        return;
    Function f = *old;
    if (index >= all.size()) {
        // (a helper: what it gives stays; its parameters are arguments too)
        f.exprs = f.exprs.mid(0, 1);
        f.implicit = false;
        f.domain.clear();
        for (const QString& p : parameterOrder(f))
            f.over << p;
        f.params.clear();
        if (f.over.size() < 3) {
            showProblem(tr("A helper runs over three variables or more: name them under "
                           "Variables"));
            m_kind->setCurrentIndex(kindOf(*old));
            return;
        }
        apply(f);
        return;
    }
    const Kind& k = all[index];
    // its variables by the names usual for the kind, in what it had
    QStringList from = f.over.mid(0, k.over.size());
    for (qsizetype i = 0; i < from.size(); ++i)
        for (QString& e : f.exprs)
            // (by way of names nothing has, as they may change places)
            e = renameDatasetInExpression(e, from[i], QStringLiteral("feusz_over_%1").arg(i));
    for (qsizetype i = 0; i < from.size(); ++i)
        for (QString& e : f.exprs)
            e = renameDatasetInExpression(e, QStringLiteral("feusz_over_%1").arg(i), k.over[i]);
    std::map<QString, Function::Range> domain;
    for (qsizetype i = 0; i < from.size(); ++i)
        if (const auto it = f.domain.find(from[i]); it != f.domain.end())
            domain[k.over[i]] = it->second;
    f.over = k.over;
    f.domain = domain;
    f.implicit = k.implicit;
    f.exprs = f.exprs.mid(0, k.coords.size());
    while (f.exprs.size() < k.coords.size())
        f.exprs << f.over.last();
    for (const QString& v : f.over)
        f.params.erase(v);
    f.format.clear();
    apply(f);
}

void FunctionsPane::commit() {
    const std::optional<Function> old = functionNamedIn(*document(), current());
    if (!old)
        return;
    Function f = *old;
    f.over.clear();
    for (const QString& v : m_over->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
        f.over << v.trimmed();
    bool expressions = f.over != old->over;
    for (qsizetype i = 0; i < f.exprs.size(); ++i) {
        expressions = expressions || m_exprs[size_t(i)]->text() != f.exprs[i];
        f.exprs[i] = m_exprs[size_t(i)]->text();
    }
    for (int r = 0; r < m_params->rowCount(); ++r)
        if (const auto it = f.params.find(m_params->item(r, 0)->text()); it != f.params.end())
            it->second = m_params->item(r, 1)->text().trimmed();
    std::map<QString, Function::Range> domain;
    for (int r = 0; r < m_domain->rowCount() && r < f.over.size(); ++r) {
        const Function::Range range{m_domain->item(r, 1)->text().trimmed(),
                                    m_domain->item(r, 2)->text().trimmed()};
        // (a variable given another name keeps it)
        if (!(range == Function::Range{}))
            domain[f.over[r]] = range;
    }
    f.domain = domain;
    f.format = m_format->text();
    if (expressions) {
        for (const QString& v : f.over)
            f.params.erase(v);
        // the names nothing has are parameters, those not in it are not
        for (auto it = f.params.begin(); it != f.params.end();) {
            Function without = f;
            without.params.erase(it->first);
            const bool used = std::any_of(f.exprs.begin(), f.exprs.end(), [&](const QString& e) {
                return expressionNamesDataset(e, it->first);
            });
            it = used ? std::next(it) : f.params.erase(it);
        }
        for (const QString& n : unknownNames(*document(), f))
            f.params[n] = QStringLiteral("1");
    }
    for (QLineEdit* e : {m_over, m_format, m_exprs[0], m_exprs[1], m_exprs[2]})
        e->setModified(false);
    if (!(f == *old))
        apply(f);
}

void FunctionsPane::apply(const Function& f) {
    Document& doc = *document();
    const QString name = current();
    if (!attempt([&] {
            checkFunction(f);
            if (!doc.function(name)) {
                // an old function stays one while it can be written as one
                Function plain;
                plain.over = f.over;
                plain.exprs = f.exprs;
                const QStringList inputs = expressionInputs(doc, f.exprs.first(), f.over);
                if (f == plain && f.exprs.size() == 1 &&
                    std::none_of(inputs.begin(), inputs.end(),
                                 [&](const QString& n) { return doc.nameTaken(n); })) {
                    CustomList list = doc.customs(CustomKind::Definition);
                    for (auto& d : list)
                        if (definitionName(d.first) == name)
                            d = {QStringLiteral("%1(%2)").arg(
                                     name, f.over.join(QStringLiteral(", "))),
                                 f.exprs.first()};
                    doc.applyOperation(std::make_unique<OperationCustomsSet>(
                        CustomKind::Definition, std::move(list)));
                    return;
                }
            }
            doc.applyOperation(std::make_unique<OperationPartsSet>(definitionsToParts(doc, name, f)));
        }))
        load(name); // (the fields as it is)
}

QString FunctionsPane::create() {
    const QString name = uniquePartName(*document(), QStringLiteral("f"));
    Function f;
    f.exprs = {QStringLiteral("x")};
    document()->applyOperation(OperationPartsSet::one(name, f));
    return name;
}

void FunctionsPane::copy(const QString& name, const QString& copy) {
    if (auto f = functionNamedIn(*document(), name)) {
        f->from.clear();
        document()->applyOperation(OperationPartsSet::one(copy, *f));
    }
}

void FunctionsPane::remove(const QString& name) {
    CommandInterface ci(*document());
    if (document()->part(name)) {
        ci.RemovePart(name);
        return;
    }
    for (const auto& [n, value] : document()->customs(CustomKind::Definition))
        if (definitionName(n) == name) {
            const QString full = n; // (the list changes)
            ci.RemoveCustom(full);
            return;
        }
}

void FunctionsPane::rename(const QString& from, const QString& to) {
    renamePart(*document(), from, to);
}

} // namespace feusz::app
