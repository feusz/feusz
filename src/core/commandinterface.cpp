// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/commandinterface.h"

#include "core/analysis.h"
#include "core/expression.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

#include "core/clipboard.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/datapath.h"
#include "core/datasetrename.h"
#include "core/dates.h"
#include "core/error.h"
#include "core/importplugins.h"
#include "core/linkedfile.h"
#include "core/readfits.h"
#include "core/readhdf5.h"
#include "core/pyrepr.h"
#include "core/simpleread.h"
#include "core/widget.h"

#include <QDir>
#include <QFileInfo>

namespace feusz {

CommandInterface::CommandInterface(Document& doc) : m_doc(doc) {}

Widget* CommandInterface::currentWidget() const {
    try {
        return m_doc.resolveWidget(nullptr, m_currentPath);
    } catch (const Error&) {
        return m_doc.root();
    }
}

QString CommandInterface::Add(const QString& widgetType, const KwArgs& kwargs) {
    Widget* at = currentWidget();
    QString name;
    bool autoadd = true;
    int index = -1;
    KwArgs settings;
    for (const auto& kv : kwargs) {
        if (kv.first == QLatin1String("name")) {
            if (!kv.second.isNull())
                name = kv.second.toString();
        } else if (kv.first == QLatin1String("autoadd")) {
            autoadd = kv.second.toBool();
        } else if (kv.first == QLatin1String("widget")) {
            at = m_doc.resolveWidget(at, kv.second.toString());
        } else if (kv.first == QLatin1String("index")) {
            index = kv.second.toInt();
        } else {
            settings.append(kv);
        }
    }
    return m_doc
        .applyOperation(std::make_unique<OperationWidgetAdd>(
            at->path(), widgetType, name, autoadd, index, settings))
        .toString();
}

namespace {

// (Feusz, dataset hierarchy H5) a folder argument: from the top level
// ("/a" is "a"), "" the top level
QString folderArg(const QString& folder) {
    const QString f = datapath::canonical(folder);
    if (!f.isEmpty())
        if (const QString problem = datapath::nameProblem(f); !problem.isEmpty())
            throw Error(problem);
    return f;
}
std::map<std::pair<QString, QString>, WidgetAction>& widgetActions() {
    static std::map<std::pair<QString, QString>, WidgetAction> actions;
    return actions;
}
} // namespace

void registerWidgetAction(const QString& widgetType, const QString& action, WidgetAction fn) {
    widgetActions()[{widgetType, action}] = std::move(fn);
}

namespace {
std::map<std::pair<QString, QString>, WidgetActionOperation>& widgetActionOperations() {
    static std::map<std::pair<QString, QString>, WidgetActionOperation> actions;
    return actions;
}
} // namespace

void registerWidgetActionOperation(const QString& widgetType, const QString& action,
                                   WidgetActionOperation fn) {
    widgetActionOperations()[{widgetType, action}] = std::move(fn);
}

const WidgetActionOperation* widgetActionOperation(const QString& widgetType,
                                                   const QString& action) {
    const auto& actions = widgetActionOperations();
    const auto it = actions.find({widgetType, action});
    return it == actions.end() ? nullptr : &it->second;
}

void CommandInterface::Action(const QString& action, const QString& widget) {
    Widget* w = m_doc.resolveWidget(currentWidget(), widget);
    m_actionLog.clear();
    if (const WidgetActionOperation* op = widgetActionOperation(w->typeName(), action)) {
        m_doc.applyOperation((*op)(m_doc, w->path(), m_actionLog));
        return;
    }
    if (auto it = widgetActions().find({w->typeName(), action}); it != widgetActions().end()) {
        it->second(m_doc, w->path(), m_actionLog);
        return;
    }
    if (w->typeName() == QLatin1String("grid") && action == QLatin1String("zeroMargins")) {
        // Veusz Grid.actionZeroMargins()
        auto ops = std::make_unique<OperationMultiple>(QStringLiteral("zero margins"));
        for (const auto& c : w->children()) {
            if (c->typeName() != QLatin1String("graph"))
                continue;
            for (const char* m : {"leftMargin", "topMargin", "rightMargin", "bottomMargin"})
                ops->add(OperationSettingSet::value(
                    c->path() + QLatin1Char('/') + QString::fromLatin1(m), QStringLiteral("0cm")));
        }
        m_doc.applyOperation(std::move(ops));
        return;
    }
    throw Error(QStringLiteral("Action '%1' of widget type '%2' is not supported by Feusz yet")
                    .arg(action, w->typeName()));
}

void CommandInterface::To(const QString& where) {
    m_currentPath = m_doc.resolveWidget(currentWidget(), where)->path();
}

QString CommandInterface::CurrentPath() const { return currentWidget()->path(); }

namespace {

// A value with its colours `from` (in lists too) as `to`
QVariant withColorsReplaced(const QVariant& v, const QString& from, const QString& to,
                            bool& changed) {
    if (v.typeId() == QMetaType::QString) {
        if (v.toString().trimmed().compare(from, Qt::CaseInsensitive) != 0)
            return v;
        changed = true;
        return to;
    }
    QVariantList items;
    if (!pySequence(v, &items))
        return v;
    bool any = false;
    for (QVariant& i : items)
        i = withColorsReplaced(i, from, to, any);
    if (!any)
        return v;
    changed = true;
    if (v.userType() == qMetaTypeId<PyTuple>())
        return QVariant::fromValue(PyTuple{items});
    return items;
}

// (colour design §1) The colours of a palette of the colour theme,
// "auto:theme" or "auto:theme:<name>" (reversed too), older Feusz files
// name: "auto", the theme's colour
// The settings holding colours (single, or in a bar's lines or fills)
bool isColorClass(const QString& cls) {
    return cls == QLatin1String("Color") || cls == QLatin1String("FillSet") ||
           cls == QLatin1String("LineSet");
}

QVariant withThemePalettesAsAuto(const QVariant& v, bool& changed) {
    if (v.typeId() == QMetaType::QString) {
        QString pal = v.toString().trimmed();
        if (!pal.startsWith(QLatin1String("auto:"), Qt::CaseInsensitive))
            return v;
        pal = pal.mid(5).trimmed();
        if (pal.startsWith(QLatin1Char('-')))
            pal = pal.mid(1).trimmed();
        if (pal != QLatin1String("theme") && !pal.startsWith(QLatin1String("theme:")))
            return v;
        changed = true;
        return QStringLiteral("auto");
    }
    QVariantList items;
    if (!pySequence(v, &items))
        return v;
    bool any = false;
    for (QVariant& i : items)
        i = withThemePalettesAsAuto(i, any);
    if (!any)
        return v;
    changed = true;
    if (v.userType() == qMetaTypeId<PyTuple>())
        return QVariant::fromValue(PyTuple{items});
    return items;
}

// The colour settings of a widget's own (not those following others)
void ownColorSettings(SettingsGroup& g, std::vector<Setting*>& out) {
    for (const auto& node : g.children()) {
        if (node->isGroup()) {
            ownColorSettings(*static_cast<SettingsGroup*>(node.get()), out);
            continue;
        }
        auto* s = static_cast<Setting*>(node.get());
        if (!isColorClass(s->spec().cls))
            continue;
        if (s->state().reference || s->state().expression || (s->isDefault() && !s->effectiveDefault().ref.isEmpty()))
            continue;
        out.push_back(s);
    }
}

// The palette of a widget's first colour "auto:<palette>", or empty
QString seriesPaletteOf(Widget& w) {
    std::vector<Setting*> colors;
    ownColorSettings(w.settings(), colors);
    for (Setting* c : colors) {
        QVariantList items{c->value()};
        while (!items.isEmpty()) {
            const QVariant v = items.takeFirst();
            QVariantList inner;
            if (v.typeId() == QMetaType::QString) {
                if (v.toString().startsWith(QLatin1String("auto:"), Qt::CaseInsensitive))
                    return v.toString().mid(5).trimmed();
            } else if (pySequence(v, &inner)) {
                items = inner + items;
            }
        }
    }
    return {};
}

} // namespace

void CommandInterface::Set(const QString& settingPath, const QVariant& value) {
    Setting* s = m_doc.resolveSetting(currentWidget(), settingPath);
    // (older Feusz files' colours of a colour theme's palette: "auto")
    QVariant v = value;
    if (isColorClass(s->spec().cls)) {
        bool changed = false;
        v = withThemePalettesAsAuto(value, changed);
    }
    m_doc.applyOperation(OperationSettingSet::value(s->path(), v));
    convertOldColorSetting(*s);
    convertOldBindingSetting(*s);
}

void CommandInterface::convertOldBindingSetting(Setting& s) {
    // (colour design §2) a binding's values were a dataset or a list, as
    // "Values from" said: now one field, Values, as X data
    Widget* w = s.widget();
    const QString name = s.spec().name;
    if (!w || !s.spec().hidden || w->typeName() != QLatin1String("binding") ||
        (name != QLatin1String("dataset") && name != QLatin1String("list")))
        return;
    const Setting* mode = w->settings().setting(QStringLiteral("mode"));
    const bool list = mode && mode->value().toString() == QLatin1String("list");
    if (list != (name == QLatin1String("list")))
        return;
    QString text;
    if (list) {
        // (each item quoted: a text as it is)
        QStringList items;
        QVariantList values;
        pySequence(s.value(), &values);
        for (const QVariant& v : values) {
            QString t = v.toString();
            if (t.trimmed().isEmpty())
                continue;
            t.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
            const QChar quote = t.contains(QLatin1Char('\'')) ? QLatin1Char('"') : QLatin1Char('\'');
            t.replace(QLatin1Char('"'), QLatin1String(quote == QLatin1Char('"') ? "\\\"" : "\""));
            items << quote + t + quote;
        }
        text = items.join(QStringLiteral(", "));
    } else {
        text = s.value().toString().trimmed();
    }
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("convert binding setting"));
    if (Setting* to = w->settings().setting(QStringLiteral("values")))
        op->add(OperationSettingSet::value(to->path(), text));
    op->add(OperationSettingSet::reset(s.path()));
    if (mode && !mode->isDefault())
        op->add(OperationSettingSet::reset(mode->path()));
    m_doc.applyOperationJoined(std::move(op));
}

void CommandInterface::convertOldColorSetting(Setting& s) {
    // (colour design §1) settings Feusz reads but does not show: the
    // series' palette and its reversal (Color/palette, Color/paletteInvert),
    // as the colours "auto:<palette>" ("auto:-<palette>"); Veusz' master
    // colour among them (hidden too, the parts following it: kept, so that
    // Veusz' files and the links to it stay as they are)
    Widget* w = s.widget();
    if (!s.spec().hidden || !w || !s.parentGroup() ||
        s.parentGroup()->name() != QLatin1String("Color"))
        return;
    const QString name = s.spec().name;
    if (name != QLatin1String("palette") && name != QLatin1String("paletteInvert"))
        return;
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("convert colour setting"));
    auto replaceColors = [&](const QString& from, const QString& to) {
        std::vector<Setting*> colors;
        ownColorSettings(w->settings(), colors);
        for (Setting* c : colors) {
            bool changed = false;
            const QVariant v = withColorsReplaced(c->value(), from, to, changed);
            if (changed)
                op->add(OperationSettingSet::value(c->path(), v));
        }
    };
    const QVariant v = s.value();
    if (name == QLatin1String("palette")) {
        const QString pal = v.toString().trimmed();
        // (a colour theme's: "auto" as it is)
        if (!pal.isEmpty() && pal != QLatin1String("theme") &&
            !pal.startsWith(QLatin1String("theme:")))
            replaceColors(QStringLiteral("auto"), QStringLiteral("auto:") + pal);
    } else {
        // (the theme is never reversed)
        const QString pal = seriesPaletteOf(*w);
        if (v.toBool() && !pal.isEmpty() && !pal.startsWith(QLatin1Char('-')))
            replaceColors(QStringLiteral("auto:") + pal, QStringLiteral("auto:-") + pal);
    }
    op->add(OperationSettingSet::reset(s.path()));
    m_doc.applyOperationJoined(std::move(op));
}

void CommandInterface::SetToReference(const QString& settingPath, const QString& reference) {
    Setting* s = m_doc.resolveSetting(currentWidget(), settingPath);
    m_doc.applyOperation(OperationSettingSet::reference(s->path(), reference));
}

void CommandInterface::SetToExpression(const QString& settingPath, const QString& expression) {
    Setting* s = m_doc.resolveSetting(currentWidget(), settingPath);
    m_doc.applyOperation(OperationSettingSet::expression(s->path(), expression));
}

QVariant CommandInterface::Get(const QString& path) const {
    return m_doc.resolveSetting(currentWidget(), path)->value();
}

void CommandInterface::Remove(const QString& path) {
    Widget* w = m_doc.resolveWidget(currentWidget(), path);
    m_doc.applyOperation(std::make_unique<OperationWidgetDelete>(w->path()));
}

void CommandInterface::Rename(const QString& path, const QString& newName) {
    Widget* w = m_doc.resolveWidget(currentWidget(), path);
    const bool wasCurrent = (w == currentWidget());
    const QString newPath =
        m_doc.applyOperation(std::make_unique<OperationWidgetRename>(w->path(), newName)).toString();
    if (wasCurrent)
        m_currentPath = newPath;
}

void CommandInterface::MoveWidget(const QString& path, const QString& newParent, int index) {
    Widget* w = m_doc.resolveWidget(currentWidget(), path);
    Widget* p = m_doc.resolveWidget(currentWidget(), newParent);
    m_doc.applyOperation(std::make_unique<OperationWidgetMove>(w->path(), p->path(), index));
}

QString CommandInterface::WidgetType(const QString& path) const {
    return m_doc.resolveWidget(currentWidget(), path)->typeName();
}

QString CommandInterface::NodeType(const QString& path) const {
    return m_doc.resolve(currentWidget(), path).nodeType();
}

QStringList CommandInterface::NodeChildren(const QString& path, const QString& types) const {
    const ResolvedNode n = m_doc.resolve(currentWidget(), path);
    const bool all = types == QLatin1String("all");
    const bool groups =
        types == QLatin1String("settinggroup") || types == QLatin1String("settings");
    QStringList out;
    if (n.widget) {
        if (all || types == QLatin1String("widget"))
            out << n.widget->childNames();
        for (const auto& c : n.widget->settings().children()) {
            if ((all || types == QLatin1String("setting")) && !c->isGroup())
                out << c->name();
            if ((all || groups) && c->isGroup())
                out << c->name();
        }
    } else if (n.group) {
        for (const auto& c : n.group->children()) {
            if ((all || types == QLatin1String("setting")) && !c->isGroup())
                out << c->name();
            if ((all || groups) && c->isGroup())
                out << c->name();
        }
    }
    return out;
}

QString CommandInterface::SettingType(const QString& settingPath) const {
    return m_doc.resolveSetting(currentWidget(), settingPath)->spec().typeName;
}

QVariant CommandInterface::ResolveReference(const QString& settingPath) const {
    // (Veusz Setting.isReference(): an explicit reference, or the default
    // linked to the stylesheet, followed to the setting with a value)
    const Setting* s = m_doc.resolveSetting(currentWidget(), settingPath);
    const Setting* real = s;
    for (int depth = 0; depth < 100 && real; ++depth) {
        const Setting* next = nullptr;
        if (real->state().reference)
            next = real->followReference(*real->state().reference);
        else if (!real->state().value && !real->state().expression)
            next = real->stylesheetSetting();
        if (!next)
            break;
        real = next;
    }
    if (!real || real == s)
        return {};
    return real->path();
}

QString CommandInterface::CloneWidget(const QString& path, const QString& newParent,
                                      const QString& newName) {
    // Veusz OperationWidgetClone: a paste of a copy
    const Widget* w = m_doc.resolveWidget(currentWidget(), path);
    const Widget* p = m_doc.resolveWidget(currentWidget(), newParent);
    const QStringList made = pasteWidgets(m_doc, p->path(), widgetsMimeText({w}), -1,
                                          newName.isEmpty() ? QStringList{} : QStringList{newName});
    if (made.isEmpty())
        throw Error(QStringLiteral("Could not clone widget"));
    return made.front();
}

namespace {
CommandInterface::ColormapProvider& colormapProvider() {
    static CommandInterface::ColormapProvider p;
    return p;
}
} // namespace

void CommandInterface::setColormapProvider(ColormapProvider provider) {
    colormapProvider() = std::move(provider);
}

QVariant CommandInterface::GetColormap(const QString& name, bool invert, int nvals) const {
    if (!colormapProvider())
        throw Error(QStringLiteral("Colour maps are not available"));
    if (nvals < 1)
        throw Error(QStringLiteral("GetColormap() needs at least one value"));
    return colormapProvider()(m_doc, name, invert, nvals);
}

QStringList CommandInterface::GetChildren(const QString& where) const {
    return m_doc.resolveWidget(currentWidget(), where)->childNames();
}

// --------------------------------------------------------------------------
// Datasets

namespace {

// N.array(val, dtype=float64) for a sequence of Python values
std::optional<Column> toColumn(const QVariant& v, const char* what) {
    if (!v.isValid())
        return std::nullopt;
    QVariantList items;
    if (!pySequence(v, &items))
        throw Error(QStringLiteral("%1 must be a sequence of numbers").arg(QLatin1String(what)));
    Column out;
    out.reserve(size_t(items.size()));
    for (const QVariant& i : items) {
        std::optional<double> f;
        switch (i.metaType().id()) {
        case QMetaType::Bool:
        case QMetaType::Int:
        case QMetaType::LongLong:
        case QMetaType::Double:
            f = i.toDouble();
            break;
        case QMetaType::QString:
            f = pyFloatFromString(i.toString());
            break;
        default:
            break;
        }
        if (!f)
            throw Error(QStringLiteral("%1 contains %2, which is not a number")
                            .arg(QLatin1String(what), pyRepr(i)));
        out.push_back(*f);
    }
    return out;
}

} // namespace

void CommandInterface::SetData(const QString& name, const QVariant& val, const QVariant& symerr,
                               const QVariant& negerr, const QVariant& poserr) {
    std::optional<Column> data = toColumn(val, "val");
    if (!data)
        throw Error(QStringLiteral("SetData() needs values"));
    auto ds = std::make_shared<Dataset1D>(std::move(*data), toColumn(symerr, "symerr"),
                                          toColumn(negerr, "negerr"), toColumn(poserr, "poserr"));
    m_doc.applyOperation(OperationDatasetsSet::one(name, std::move(ds)));
}

void CommandInterface::SetDataText(const QString& name, const QVariant& val) {
    QVariantList items;
    if (!pySequence(val, &items))
        throw Error(QStringLiteral("SetDataText() needs a list of strings"));
    QStringList strings;
    for (const QVariant& i : items) {
        if (i.metaType().id() != QMetaType::QString)
            throw Error(QStringLiteral("SetDataText() needs a list of strings"));
        strings << i.toString();
    }
    m_doc.applyOperation(
        OperationDatasetsSet::one(name, std::make_shared<DatasetText>(std::move(strings))));
}

void CommandInterface::SetDataRange(const QString& name, int numsteps, const QVariant& val,
                                    const QVariant& symerr, const QVariant& negerr,
                                    const QVariant& poserr, bool linked) {
    auto range = std::make_shared<DatasetRange>(numsteps,
                                                DatasetRange::Ranges{val, symerr, negerr, poserr});
    std::shared_ptr<const Dataset> ds = range;
    if (!linked) // a plain copy of the values (Veusz OperationDatasetCreateRange)
        ds = std::make_shared<Dataset1D>(range->data(), range->serr(), range->nerr(),
                                         range->perr());
    m_doc.applyOperation(OperationDatasetsSet::one(name, std::move(ds)));
}

void CommandInterface::SetDataExpression(const QString& name, const QString& val,
                                         const QString& symerr, const QString& negerr,
                                         const QString& poserr, bool linked,
                                         const QVariant& parametric) {
    if (parametric.isValid()) {
        QVariantList p;
        if (!pySequence(parametric, &p) || p.size() != 3)
            throw Error(QStringLiteral("parametric must be (min, max, steps)"));
    }
    auto expr = std::make_shared<DatasetExpression>(
        DatasetExpression::Parts{val, symerr, negerr, poserr}, parametric);
    std::shared_ptr<const Dataset> ds = expr;
    if (!linked) {
        // Veusz OperationDatasetCreateExpression: a copy of the values
        const auto values = std::static_pointer_cast<const Dataset1D>(computed(name, *expr));
        ds = std::make_shared<Dataset1D>(values->data(), values->serr(), values->nerr(),
                                         values->perr());
    }
    m_doc.applyOperation(OperationDatasetsSet::one(name, std::move(ds)));
}

std::shared_ptr<const Dataset> CommandInterface::computed(const QString& name,
                                                          const DerivedDataset& ds) {
    QStringList log;
    auto values = ds.compute(m_doc, log);
    if (!log.isEmpty())
        warn(QStringLiteral("Dataset '%1': %2")
                 .arg(name, log.join(QStringLiteral("; "))
                                .replace(QLatin1Char('\n'), QLatin1Char(' '))));
    return values;
}

std::shared_ptr<const Dataset> CommandInterface::link2D(const QString& name,
                                                        std::shared_ptr<const DerivedDataset> ds,
                                                        bool linked) {
    if (linked)
        return ds;
    return computed(name, *ds);
}

// Veusz OperationDatasetHistogram
void CommandInterface::CreateHistogram(const QString& inexpr, const QString& outbinsds,
                                       const QString& outvalsds, const QVariant& binparams,
                                       const QVariant& binmanual, const QString& method,
                                       const QString& cumulative, bool errors) {
    auto params = std::make_shared<HistogramParams>();
    params->expr = inexpr;
    params->binparams = binparams;
    params->binmanual = binmanual;
    params->method = method;
    params->cumulative = cumulative;
    params->errors = errors;
    OperationDatasetsSet::Datasets out;
    if (!outvalsds.isEmpty())
        out[outvalsds] = std::make_shared<DatasetHistoValues>(params);
    if (!outbinsds.isEmpty())
        out[outbinsds] = std::make_shared<DatasetHistoBins>(params);
    if (!out.empty())
        m_doc.applyOperation(std::make_unique<OperationDatasetsSet>(
            std::move(out), QStringLiteral("make histogram")));
}

// Veusz OperationDatasetPlugin
void CommandInterface::DatasetPlugin(const QString& pluginname, const QVariantMap& fields,
                                     const QVariantMap& datasetnames) {
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator)
        throw Error(QStringLiteral("Dataset plugins need Python, which this build of Feusz does "
                                   "not have"));
    QStringList log;
    const ExpressionEvaluator::PluginResult setup =
        evaluator->datasetPlugin(m_doc, pluginname, fields, false, log);
    auto call = std::make_shared<PluginCall>();
    call->plugin = pluginname;
    call->fields = setup.fields;
    OperationDatasetsSet::Datasets out;
    for (const auto& o : setup.outputs) {
        if (o.kind == QLatin1String("constant"))
            throw Error(QStringLiteral("Plugin '%1' also gives values: use AddOperation()")
                            .arg(pluginname));
        auto ds = std::make_shared<DatasetPluginOutput>(call, int(call->names.size()));
        call->names << o.name;
        call->kinds << o.kind;
        call->outputs.push_back(ds);
        QVariant name = o.name;
        if (datasetnames.contains(o.name))
            name = datasetnames.value(o.name);
        if (name.isValid() && !name.isNull())
            out[name.toString()] = std::move(ds);
    }
    if (!out.empty())
        m_doc.applyOperation(
            std::make_unique<OperationDatasetsSet>(std::move(out), pluginname));
}

// Veusz OperationDatasetsFilter
void CommandInterface::FilterDatasets(const QString& filterexpr, const QStringList& datasets,
                                      const QString& prefix, const QString& suffix, bool invert,
                                      bool replaceblanks) {
    if (prefix.isEmpty() && suffix.isEmpty())
        throw Error(QStringLiteral("Prefix and/or suffix must be given"));
    auto params = std::make_shared<FilterParams>();
    params->expr = filterexpr;
    params->datasets = datasets;
    params->prefix = prefix;
    params->suffix = suffix;
    params->invert = invert;
    params->replaceblanks = replaceblanks;
    OperationDatasetsSet::Datasets out;
    for (const QString& name : datasets) {
        const auto in = m_doc.dataset(name);
        out[prefix + name + suffix] = std::make_shared<DatasetFiltered>(
            params, name, in ? in->dataType() : QStringLiteral("numeric"));
    }
    if (!out.empty())
        m_doc.applyOperation(std::make_unique<OperationDatasetsSet>(
            std::move(out), QStringLiteral("filter datasets")));
}

void CommandInterface::SetData2DXYFunc(const QString& name, const QVariant& xstep,
                                       const QVariant& ystep, const QString& expr, bool linked) {
    m_doc.applyOperation(OperationDatasetsSet::one(
        name, link2D(name, std::make_shared<Dataset2DXYFunc>(xstep, ystep, expr), linked)));
}

void CommandInterface::SetData2DExpression(const QString& name, const QString& expr,
                                           bool linked) {
    m_doc.applyOperation(OperationDatasetsSet::one(
        name, link2D(name, std::make_shared<Dataset2DExpression>(expr), linked)));
}

void CommandInterface::SetData2DExpressionXYZ(const QString& name, const QString& xexpr,
                                              const QString& yexpr, const QString& zexpr,
                                              bool linked) {
    m_doc.applyOperation(OperationDatasetsSet::one(
        name,
        link2D(name, std::make_shared<Dataset2DXYZExpression>(xexpr, yexpr, zexpr), linked)));
}

namespace {

// Veusz Evaluate.validateProcessColormap()
void checkColormap(const QVariant& v) {
    QVariantList entries;
    if (!pySequence(v, &entries))
        throw Error(QStringLiteral("Invalid type for colormap"));
    if (entries.size() < 2)
        throw Error(QStringLiteral("Need at least two entries in colormap"));
    for (const QVariant& e : entries) {
        QVariantList vals;
        if (!pySequence(e, &vals))
            throw Error(QStringLiteral("Invalid type for colormap"));
        for (const QVariant& x : vals) {
            const int t = x.metaType().id();
            if (t != QMetaType::LongLong && t != QMetaType::Double && t != QMetaType::Bool)
                throw Error(QStringLiteral("Colormap entries should be numerical"));
            const double d = x.toDouble();
            if ((d < 0 || d > 255) && vals.size() != 4)
                throw Error(QStringLiteral("Colormap entries should be between 0 and 255"));
        }
        const bool marker = vals.size() == 4 && vals[0].toDouble() == -1 &&
                            vals[1].toDouble() == 0 && vals[2].toDouble() == 0 &&
                            vals[3].toDouble() == 0;
        if (!marker)
            for (const QVariant& x : vals)
                if (x.toDouble() < 0 || x.toDouble() > 255)
                    throw Error(QStringLiteral("Colormap entries should be between 0 and 255"));
        if (vals.size() != 3 && vals.size() != 4)
            throw Error(QStringLiteral(
                "Each colormap entry consists of R,G,B and optionally alpha values"));
    }
}

} // namespace

// Veusz CommandInterface.AddCustom()
void CommandInterface::AddCustom(const QString& ctype, const QString& name, const QVariant& val,
                                 const QString& mode) {
    using Kind = Document::CustomKind;
    Kind kind;
    if (ctype == QLatin1String("definition") || ctype == QLatin1String("function") ||
        ctype == QLatin1String("constant"))
        kind = Kind::Definition;
    else if (ctype == QLatin1String("import"))
        kind = Kind::Import;
    else if (ctype == QLatin1String("color"))
        kind = Kind::Color;
    else if (ctype == QLatin1String("colormap"))
        kind = Kind::Colormap;
    else if (ctype == QLatin1String("palette"))
        kind = Kind::Palette; // (Feusz)
    else
        throw Error(QStringLiteral("Invalid type"));
    if (kind == Kind::Definition)
        if (const Part* p = m_doc.part(definitionName(name)))
            throw Error(QStringLiteral("There is a %1 named '%2' already")
                            .arg(partKind(*p), definitionName(name)));
    if (kind == Kind::Colormap)
        checkColormap(val);
    else if (kind == Kind::Palette) {
        if (val.metaType().id() != QMetaType::QVariantMap)
            throw Error(QStringLiteral("Value should be a dict"));
    }
    else if (val.metaType().id() != QMetaType::QString)
        throw Error(QStringLiteral("Value should be string"));
    if (mode != QLatin1String("appendalways") && mode != QLatin1String("append") &&
        mode != QLatin1String("replace"))
        throw Error(QStringLiteral("Invalid mode"));

    Document::CustomList list = m_doc.customs(kind);
    std::pair<QString, QVariant> item{name.trimmed(), val};
    auto it = std::find_if(list.begin(), list.end(),
                           [&](const auto& p) { return p.first == name; });
    if (mode == QLatin1String("appendalways") || it == list.end()) {
        list.push_back(std::move(item));
    } else if (mode == QLatin1String("append")) {
        list.erase(it);
        list.push_back(std::move(item));
    } else {
        *it = std::move(item);
    }
    m_doc.applyOperation(std::make_unique<OperationCustomsSet>(kind, std::move(list)));
}

// Veusz CommandInterface.RemoveCustom()
void CommandInterface::RemoveCustom(const QString& name) {
    using Kind = Document::CustomKind;
    for (Kind kind : {Kind::Import, Kind::Definition, Kind::Color, Kind::Colormap, Kind::Palette}) {
        Document::CustomList list = m_doc.customs(kind);
        auto it = std::find_if(list.begin(), list.end(),
                               [&](const auto& p) { return p.first == name; });
        if (it != list.end()) {
            list.erase(it);
            m_doc.applyOperation(std::make_unique<OperationCustomsSet>(kind, std::move(list)));
            return;
        }
    }
    throw Error(QStringLiteral("Custom variable not defined"));
}

namespace {

// A number or the text of an expression, as its text
QString expressionText(const QVariant& v, const char* what) {
    if (v.isNull())
        return {};
    if (v.metaType().id() == QMetaType::QString)
        return v.toString();
    if (const int t = v.metaType().id();
        t == QMetaType::LongLong || t == QMetaType::Int || t == QMetaType::Double)
        return pyRepr(v);
    throw Error(QStringLiteral("%1 must be a number or a text").arg(QLatin1String(what)));
}

} // namespace

void CommandInterface::SetVariable(const QString& name, const QVariant& value,
                                   const QVariant& error, const QString& kind,
                                   const QString& format) {
    Variable v;
    v.kind = variableKind(kind);
    v.value = expressionText(value, "The value");
    v.error = expressionText(error, "The error");
    v.format = format;
    m_doc.applyOperation(OperationPartsSet::one(name, v));
}

QVariant CommandInterface::GetVariable(const QString& name, const QString& part) const {
    const Variable* v = m_doc.variable(name);
    if (!v)
        throw Error(QStringLiteral("There is no variable '%1'").arg(name));
    const auto value = m_doc.variableValue(name);
    if (!value->ok)
        throw Error(QStringLiteral("Variable '%1': %2").arg(name, value->problem()));
    if (part == QLatin1String("text"))
        return variableText(*value, v->kind, v->format);
    if (part == QLatin1String("error"))
        return std::isfinite(value->error) ? QVariant(value->error) : QVariant();
    if (part != QLatin1String("value"))
        throw Error(QStringLiteral("The part of a variable is \"value\", \"error\" or \"text\""));
    if (v->kind == Variable::Kind::Text)
        return value->text;
    if (v->kind == Variable::Kind::Date)
        return dateFloatToString(value->number);
    return value->number;
}

void CommandInterface::SetFunction(const QString& name, const QVariant& expr, const QVariant& over,
                                   const QVariantMap& params, const QVariantMap& domain,
                                   bool implicit, const QString& format) {
    const auto texts = [](const QVariant& v, const char* what) {
        QVariantList items;
        if (!pySequence(v, &items))
            items = {v};
        QStringList out;
        for (const QVariant& i : std::as_const(items))
            out << expressionText(i, what);
        return out;
    };
    Function f;
    f.exprs = texts(expr, "The expression");
    if (!over.isNull())
        f.over = texts(over, "The variable");
    for (auto it = params.begin(); it != params.end(); ++it)
        f.params[it.key()] = expressionText(it.value(), "A parameter");
    for (auto it = domain.begin(); it != domain.end(); ++it) {
        const QStringList ends = texts(it.value(), "The end of a domain");
        if (ends.size() != 2)
            throw Error(QStringLiteral("The domain of '%1' must be [min, max]").arg(it.key()));
        f.domain[it.key()] = {ends[0], ends[1]};
    }
    f.implicit = implicit;
    f.format = format;
    m_doc.applyOperation(OperationPartsSet::one(name, f));
}

QStringList CommandInterface::GetParts(const QString& kind) const {
    QStringList out;
    for (const auto& [name, part] : m_doc.parts())
        if (kind.isEmpty() || partKind(part) == kind)
            out << name;
    return out;
}

void CommandInterface::RemovePart(const QString& name) {
    m_doc.applyOperation(OperationPartsSet::one(name, std::nullopt));
}

void CommandInterface::RenamePart(const QString& oldname, const QString& newname) {
    renamePart(m_doc, oldname, newname);
}

void CommandInterface::AddOperation(const QString& name, const QString& kindName,
                                    const QVariantMap& settings, const QString& update,
                                    const QVariantMap& formats,
                                    const std::optional<QVariantMap>& results,
                                    const QVariantMap& inputs) {
    if (!update.isEmpty() && update != QLatin1String("auto") && update != QLatin1String("manual"))
        throw Error(QStringLiteral("update is 'auto' or 'manual'"));
    Analysis a;
    a.kind = kindName;
    a.settings = settings;
    const auto kind = analysisKind(kindName);
    if (kind) {
        a.settings = completeSettings(*kind, settings);
        if (kind->complete && !results)
            a.settings = kind->complete(m_doc, a.settings, true);
    } else if (!results && update.isEmpty()) {
        // (a saved one of a plugin that is not there is kept)
        throw Error(QStringLiteral("There is no kind of operation '%1'").arg(kindName));
    }
    a.manual = update.isEmpty() ? kind && kind->manual : update == QLatin1String("manual");
    for (auto it = formats.begin(); it != formats.end(); ++it)
        a.formats[it.key()] = it.value().toString();
    OperationDatasetsSet::Datasets replaced;
    if (results) {
        // its datasets are saved as datasets, which it takes
        const auto saved = resultsFromMap(*results);
        const QString key = datapath::canonical(name);
        if (kind)
            try {
                for (const auto& o : kind->outputs(m_doc, a.settings))
                    if (o.what == AnalysisOutput::What::Dataset)
                        if (const QString n = datapath::joined(key, o.name);
                            m_doc.dataset(n) && madeBy(m_doc, n).isEmpty()) {
                            saved->datasets[o.name] = m_doc.dataset(n);
                            replaced[n] = nullptr;
                        }
            } catch (const Error&) {
                // (as when it runs)
            }
        if (a.manual) {
            a.results = saved;
            a.inputs = inputs;
        }
    }
    auto set = OperationPartsSet::one(name, a, QStringLiteral("set operation"));
    if (replaced.empty()) {
        m_doc.applyOperation(std::move(set));
        return;
    }
    auto both = std::make_unique<OperationMultiple>(QStringLiteral("set operation"));
    both->add(std::make_unique<OperationDatasetsSet>(std::move(replaced)));
    both->add(std::move(set));
    m_doc.applyOperation(std::move(both));
}

QStringList CommandInterface::RunOperation(const QString& name) {
    QStringList names;
    if (!name.isEmpty()) {
        names << name;
    } else {
        for (const auto& [n, part] : m_doc.parts())
            if (const auto* a = std::get_if<Analysis>(&part); a && a->manual && m_doc.outOfDate(n))
                names << n;
    }
    QStringList done;
    // (those that use what others give after them)
    while (!names.isEmpty()) {
        qsizetype next = 0;
        for (qsizetype i = 0; i < names.size(); ++i) {
            const QStringList uses = partInputs(m_doc, names[i]);
            const bool waits = std::any_of(names.begin(), names.end(), [&](const QString& other) {
                return other != names[i] &&
                       std::any_of(uses.begin(), uses.end(), [&](const QString& u) {
                           return u == other || madeBy(m_doc, u) == other;
                       });
            });
            if (!waits) {
                next = i;
                break;
            }
        }
        const QString n = names.takeAt(next);
        const Document::AnalysisRun run = m_doc.runAnalysis(n);
        if (!run.result->ok)
            throw Error(QStringLiteral("Operation '%1': %2").arg(n, run.result->problem()));
        if (m_doc.analysis(n)->manual)
            m_doc.applyOperation(analysisResultOperation(m_doc, n, run));
        done << n;
    }
    return done;
}

QStringList CommandInterface::ImportString(const QString& descriptor, const QString& dstring,
                                           bool useblocks) {
    SimpleReadOptions opts;
    opts.useBlocks = useblocks;
    SimpleReadResult r = simpleRead(descriptor, dstring, opts);
    OperationDatasetsSet::Datasets sets(r.datasets.begin(), r.datasets.end());
    const QVariant names = m_doc.applyOperation(
        std::make_unique<OperationDatasetsSet>(std::move(sets), QStringLiteral("import data")));
    return names.toStringList();
}

namespace {

std::optional<Dataset2D::Range> toRange(const QVariant& v, const char* what) {
    const std::optional<Column> c = toColumn(v, what);
    if (!c)
        return std::nullopt;
    if (c->size() != 2)
        throw Error(QStringLiteral("%1 must be a (min, max) pair").arg(QLatin1String(what)));
    return Dataset2D::Range((*c)[0], (*c)[1]);
}

QStringList toNames(const QVariant& v) {
    if (v.metaType().id() == QMetaType::QString)
        return {v.toString()};
    QVariantList items;
    if (!pySequence(v, &items))
        throw Error(QStringLiteral("dataset names must be a string or a list of strings"));
    QStringList names;
    for (const QVariant& i : items) {
        if (i.metaType().id() != QMetaType::QString)
            throw Error(QStringLiteral("dataset names must be a string or a list of strings"));
        names << i.toString();
    }
    return names;
}

} // namespace

void CommandInterface::SetDataND(const QString& name, const QVariant& val) {
    // (lists in lists, all of one shape)
    std::vector<qsizetype> shape;
    QVariantList items;
    for (QVariant v = val; pySequence(v, &items); v = items.first()) {
        shape.push_back(items.size());
        if (items.isEmpty())
            break;
    }
    if (shape.empty())
        throw Error(QStringLiteral("SetDataND() needs an array"));
    const auto uneven = [] {
        return Error(QStringLiteral("SetDataND() needs rows of one length in each dimension"));
    };
    Column data;
    const std::function<void(const QVariant&, size_t)> read = [&](const QVariant& v, size_t axis) {
        QVariantList l;
        if (!pySequence(v, &l) || l.size() != shape[axis])
            throw uneven();
        if (axis + 1 < shape.size()) {
            for (const QVariant& x : l)
                read(x, axis + 1);
            return;
        }
        for (const QVariant& x : l)
            if (pySequence(x))
                throw uneven();
        const Column row = *toColumn(v, "val");
        data.insert(data.end(), row.begin(), row.end());
    };
    read(val, 0);
    m_doc.applyOperation(OperationDatasetsSet::one(
        name, std::make_shared<DatasetND>(std::move(shape), std::move(data))));
}

void CommandInterface::SetDataDateTime(const QString& name, const QVariant& vals) {
    const std::optional<Column> c = toColumn(vals, "vals");
    if (!c)
        throw Error(QStringLiteral("SetDataDateTime() needs a list of times"));
    m_doc.applyOperation(
        OperationDatasetsSet::one(name, std::make_shared<DatasetDateTime>(*c)));
}

void CommandInterface::SetData2D(const QString& name, const QVariant& data, const QVariant& xrange,
                                 const QVariant& yrange, const QVariant& xedge,
                                 const QVariant& yedge, const QVariant& xcent,
                                 const QVariant& ycent) {
    QVariantList rowItems;
    if (!pySequence(data, &rowItems) || rowItems.isEmpty())
        throw Error(QStringLiteral("SetData2D() needs a 2D array"));
    std::vector<Column> rows;
    for (const QVariant& r : rowItems) {
        if (!pySequence(r))
            throw Error(QStringLiteral("SetData2D() needs a 2D array"));
        rows.push_back(*toColumn(r, "data"));
    }
    for (const Column& r : rows)
        if (r.size() != rows.front().size())
            throw Error(QStringLiteral("SetData2D() needs a 2D array"));
    const size_t ny = rows.size(), nx = rows.front().size();

    const auto xe = toColumn(xedge, "xedge"), ye = toColumn(yedge, "yedge");
    const auto xc = toColumn(xcent, "xcent"), yc = toColumn(ycent, "ycent");
    if ((xe && checkOrder(*xe) != 1) || (ye && checkOrder(*ye) != 1))
        throw Error(QStringLiteral("xedge and yedge must be ascending, if given"));
    if ((xc && checkOrder(*xc) != 1) || (yc && checkOrder(*yc) != 1))
        throw Error(QStringLiteral("xcent and ycent must be ascending, if given"));
    if ((xe && xe->size() != nx + 1) || (ye && ye->size() != ny + 1))
        throw Error(QStringLiteral("xedge and yedge lengths must be data shape+1"));
    if ((xc && xc->size() != nx) || (yc && yc->size() != ny))
        throw Error(QStringLiteral("xcent and ycent lengths must be data shape"));

    auto ds = std::make_shared<Dataset2D>(std::move(rows), toRange(xrange, "xrange"),
                                          toRange(yrange, "yrange"), xe, ye, xc, yc);
    m_doc.applyOperation(OperationDatasetsSet::one(name, std::move(ds)));
}

QStringList CommandInterface::ImportString2D(const QVariant& datasetnames, const QString& dstring,
                                             const QVariant& xrange, const QVariant& yrange,
                                             bool invertrows, bool invertcols, bool transpose) {
    Read2DOptions opts;
    opts.xrange = toRange(xrange, "xrange");
    opts.yrange = toRange(yrange, "yrange");
    opts.invertRows = invertrows;
    opts.invertCols = invertcols;
    opts.transpose = transpose;
    auto read = read2D(toNames(datasetnames), dstring, opts);
    OperationDatasetsSet::Datasets sets(read.begin(), read.end());
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(std::move(sets),
                                                               QStringLiteral("import 2D data")))
        .toStringList();
}

QString CommandInterface::findFileOnImportPath(const QString& filename) const {
    for (const QString& dir : m_importPath) {
        const QString f = QDir(dir).filePath(filename);
        const QFileInfo fi(f);
        if (fi.isFile() && fi.isReadable())
            return f;
    }
    return filename;
}

namespace {

// Veusz OperationDataImportBase: apply `renames` to the datasets read.
OperationDatasetsSet::Datasets renamed(std::map<QString, std::shared_ptr<const Dataset>> read,
                                       const QVariantMap& renames) {
    OperationDatasetsSet::Datasets out;
    for (auto& [name, ds] : read)
        out[renames.contains(name) ? renames.value(name).toString() : name] = std::move(ds);
    return out;
}

QVariant noneIfEmpty(const QVariantMap& m) { return m.isEmpty() ? QVariant() : QVariant(m); }

} // namespace

QStringList CommandInterface::ImportFile(const QString& filename, const QString& descriptor,
                                         bool useblocks, bool linked, const QString& prefix,
                                         const QString& suffix, bool ignoretext,
                                         const QString& encoding, const QVariantMap& renames,
                                         bool blockfolders) {
    const QString realname = findFileOnImportPath(filename);
    SimpleReadOptions opts;
    opts.useBlocks = useblocks;
    opts.blockFolders = blockfolders;
    opts.ignoreText = ignoretext;
    opts.prefix = prefix;
    opts.suffix = suffix;
    SimpleReadResult r = simpleRead(descriptor, readTextFile(realname, encoding), opts);
    m_invalids = r.invalidConversions;

    std::shared_ptr<const LinkedFile> link;
    if (linked) {
        // Veusz ImportParamsSimple
        const QVariantMap defaults{
            {QStringLiteral("descriptor"), QString()}, {QStringLiteral("useblocks"), false},
            {QStringLiteral("datastr"), QVariant()},   {QStringLiteral("ignoretext"), false},
            {QStringLiteral("filename"), QVariant()},  {QStringLiteral("linked"), false},
            {QStringLiteral("encoding"), QStringLiteral("utf_8")},
            {QStringLiteral("prefix"), QString()},     {QStringLiteral("suffix"), QString()},
            {QStringLiteral("tags"), QVariant()},      {QStringLiteral("renames"), QVariant()},
            {QStringLiteral("blockfolders"), false}};
        const QVariantMap params{
            {QStringLiteral("blockfolders"), blockfolders},
            {QStringLiteral("descriptor"), descriptor}, {QStringLiteral("useblocks"), useblocks},
            {QStringLiteral("ignoretext"), ignoretext}, {QStringLiteral("filename"), realname},
            {QStringLiteral("linked"), linked},         {QStringLiteral("encoding"), encoding},
            {QStringLiteral("prefix"), prefix},         {QStringLiteral("suffix"), suffix},
            {QStringLiteral("renames"), noneIfEmpty(renames)}};
        link = std::make_shared<LinkedFile>(QStringLiteral("ImportFile"),
                                            QStringList{QStringLiteral("filename"),
                                                        QStringLiteral("descriptor")},
                                            defaults, params);
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(r.datasets), renames), QStringLiteral("import data"), m_importTags,
            std::move(link)))
        .toStringList();
}

QStringList CommandInterface::ImportFileCSV(const QString& filename, const CsvImport& a) {
    const QString realname = findFileOnImportPath(filename);
    auto read = readCsv(readTextFile(realname, a.encoding), a.csv);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        // Veusz ImportParamsCSV
        const QVariantMap defaults{
            {QStringLiteral("readrows"), false},
            {QStringLiteral("delimiter"), QStringLiteral(",")},
            {QStringLiteral("skipwhitespace"), false},
            {QStringLiteral("textdelimiter"), QStringLiteral("\"")},
            {QStringLiteral("headerignore"), qlonglong(0)},
            {QStringLiteral("rowsignore"), qlonglong(0)},
            {QStringLiteral("blanksaredata"), false},
            {QStringLiteral("numericlocale"), QStringLiteral("en_US")},
            {QStringLiteral("dateformat"), QStringLiteral("YYYY-MM-DD|T|hh:mm:ss")},
            {QStringLiteral("headermode"), QStringLiteral("multi")},
            {QStringLiteral("filename"), QVariant()},
            {QStringLiteral("linked"), false},
            {QStringLiteral("encoding"), QStringLiteral("utf_8")},
            {QStringLiteral("prefix"), QString()},
            {QStringLiteral("suffix"), QString()},
            {QStringLiteral("tags"), QVariant()},
            {QStringLiteral("renames"), QVariant()},
            // (Feusz, dataset hierarchy H5)
            {QStringLiteral("splitcolumn"), QString()}};
        const CsvOptions& c = a.csv;
        const QVariantMap params{
            {QStringLiteral("readrows"), c.readRows},
            {QStringLiteral("delimiter"), c.delimiter},
            {QStringLiteral("skipwhitespace"), c.skipWhitespace},
            {QStringLiteral("textdelimiter"), c.textDelimiter},
            {QStringLiteral("headerignore"), qlonglong(c.headerIgnore)},
            {QStringLiteral("rowsignore"), qlonglong(c.rowsIgnore)},
            {QStringLiteral("blanksaredata"), c.blanksAreData},
            {QStringLiteral("numericlocale"), c.numericLocale},
            {QStringLiteral("dateformat"), c.dateFormat},
            {QStringLiteral("headermode"), c.headerMode},
            {QStringLiteral("filename"), realname},
            {QStringLiteral("linked"), a.linked},
            {QStringLiteral("encoding"), a.encoding},
            {QStringLiteral("prefix"), c.prefix},
            {QStringLiteral("suffix"), c.suffix},
            {QStringLiteral("renames"), noneIfEmpty(a.renames)},
            {QStringLiteral("splitcolumn"), c.splitColumn}};
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFileCSV"), QStringList{QStringLiteral("filename")}, defaults,
            params,
            QMap<QString, QString>{{QStringLiteral("prefix"), QStringLiteral("dsprefix")},
                                   {QStringLiteral("suffix"), QStringLiteral("dssuffix")}});
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(read), a.renames), QStringLiteral("import CSV data"), m_importTags,
            std::move(link)))
        .toStringList();
}

QStringList CommandInterface::ImportStringND(const QString& dataset, const QString& dstring,
                                             const QVariant& shape, bool transpose) {
    ReadNDOptions o;
    o.transpose = transpose;
    if (const std::optional<Column> s = toColumn(shape, "shape")) {
        std::vector<qsizetype> sizes;
        for (double d : *s)
            sizes.push_back(qsizetype(d));
        o.shape = sizes;
    }
    DataSource src;
    src.text = dstring;
    auto read = readND(dataset, src, o);
    OperationDatasetsSet::Datasets sets(read.begin(), read.end());
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(std::move(sets),
                                                               QStringLiteral("import nD data")))
        .toStringList();
}

namespace {

DataSource fileSource(const QString& text, const CommandInterface::FileMatrixImport& a) {
    DataSource s;
    s.text = text;
    s.csv = a.mode == QLatin1String("csv");
    s.delimiter = a.csvdelimiter;
    s.textDelimiter = a.csvtextdelimiter;
    s.locale = a.csvlocale;
    return s;
}

// parameters common to ImportParams2D and ImportParamsND, with defaults
void matrixParams(const CommandInterface::FileMatrixImport& a, const QString& realname,
                  QVariantMap& defaults, QVariantMap& params) {
    defaults.insert({{QStringLiteral("datastr"), QVariant()},
                     {QStringLiteral("transpose"), false},
                     {QStringLiteral("mode"), QStringLiteral("text")},
                     {QStringLiteral("csvdelimiter"), QStringLiteral(",")},
                     {QStringLiteral("csvtextdelimiter"), QStringLiteral("\"")},
                     {QStringLiteral("csvlocale"), QStringLiteral("en_US")},
                     {QStringLiteral("filename"), QVariant()},
                     {QStringLiteral("linked"), false},
                     {QStringLiteral("encoding"), QStringLiteral("utf_8")},
                     {QStringLiteral("prefix"), QString()},
                     {QStringLiteral("suffix"), QString()},
                     {QStringLiteral("tags"), QVariant()},
                     {QStringLiteral("renames"), QVariant()}});
    params.insert({{QStringLiteral("transpose"), a.transpose},
                   {QStringLiteral("mode"), a.mode},
                   {QStringLiteral("csvdelimiter"), a.csvdelimiter},
                   {QStringLiteral("csvtextdelimiter"), a.csvtextdelimiter},
                   {QStringLiteral("csvlocale"), a.csvlocale},
                   {QStringLiteral("filename"), realname},
                   {QStringLiteral("linked"), a.linked},
                   {QStringLiteral("prefix"), a.prefix},
                   {QStringLiteral("suffix"), a.suffix}});
}

} // namespace

QStringList CommandInterface::ImportFile2D(const QString& filename, const QVariant& datasetnames,
                                           const File2DImport& a) {
    const QString realname = findFileOnImportPath(filename);
    const QStringList names = toNames(datasetnames);
    Read2DOptions o;
    o.xrange = toRange(a.xrange, "xrange");
    o.yrange = toRange(a.yrange, "yrange");
    o.invertRows = a.invertrows;
    o.invertCols = a.invertcols;
    o.transpose = a.transpose;
    o.gridAtEdge = a.gridatedge;
    o.prefix = a.prefix;
    o.suffix = a.suffix;
    auto read = read2D(names, fileSource(readTextFile(realname, a.encoding), a), o);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        QVariantMap defaults{{QStringLiteral("datasetnames"), QVariant()},
                             {QStringLiteral("xrange"), QVariant()},
                             {QStringLiteral("yrange"), QVariant()},
                             {QStringLiteral("invertrows"), false},
                             {QStringLiteral("invertcols"), false},
                             {QStringLiteral("gridatedge"), false}};
        QVariantList nameList;
        for (const QString& n : names)
            nameList << n;
        QVariantMap params{{QStringLiteral("datasetnames"), nameList},
                           {QStringLiteral("xrange"), a.xrange},
                           {QStringLiteral("yrange"), a.yrange},
                           {QStringLiteral("invertrows"), a.invertrows},
                           {QStringLiteral("invertcols"), a.invertcols},
                           {QStringLiteral("gridatedge"), a.gridatedge},
                           {QStringLiteral("encoding"), a.encoding},
                           {QStringLiteral("renames"), noneIfEmpty(a.renames)}};
        matrixParams(a, realname, defaults, params);
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFile2D"),
            QStringList{QStringLiteral("filename"), QStringLiteral("datasetnames")}, defaults,
            params);
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(read), a.renames), QStringLiteral("import 2D data"), m_importTags,
            std::move(link)))
        .toStringList();
}

QStringList CommandInterface::ImportFileND(const QString& filename, const QString& dataset,
                                           const FileNDImport& a) {
    const QString realname = findFileOnImportPath(filename);
    ReadNDOptions o;
    o.transpose = a.transpose;
    o.prefix = a.prefix;
    o.suffix = a.suffix;
    // (Veusz' command uses neither, though Veusz' dialog saves both)
    if (const std::optional<Column> s = toColumn(a.shape, "shape")) {
        std::vector<qsizetype> sizes;
        for (double d : *s)
            sizes.push_back(qsizetype(d));
        o.shape = sizes;
    }
    auto read = readND(dataset, fileSource(readTextFile(realname, a.encoding), a), o);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        QVariantMap defaults{{QStringLiteral("dataset"), QVariant()},
                             {QStringLiteral("shape"), QVariant()}};
        QVariantMap params{{QStringLiteral("dataset"), dataset},
                           {QStringLiteral("shape"), a.shape},
                           {QStringLiteral("encoding"), a.encoding}};
        matrixParams(a, realname, defaults, params);
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFileND"),
            QStringList{QStringLiteral("filename"), QStringLiteral("dataset")}, defaults, params);
    }
    OperationDatasetsSet::Datasets sets(read.begin(), read.end());
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            std::move(sets), QStringLiteral("import nD data"), m_importTags, std::move(link)))
        .toStringList();
}

// Veusz dataimport/defn_plugin.py ImportFilePlugin()
QStringList CommandInterface::ImportFilePlugin(const QString& plugin, const QString& filename,
                                               const FilePluginImport& a) {
    const QString realname = findFileOnImportPath(filename);
    std::map<QString, std::shared_ptr<const Dataset>> read;
    for (auto& [name, ds] : importWithPlugin(plugin, realname, a.encoding, a.fields))
        read[a.prefix + name + a.suffix] = std::move(ds);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        // Veusz LinkedFilePlugin: ImportParamsBase's parameters, then the
        // plugin's fields as given
        QVariantMap defaults{{QStringLiteral("plugin"), QVariant()},
                             {QStringLiteral("filename"), QVariant()},
                             {QStringLiteral("linked"), false},
                             {QStringLiteral("encoding"), QStringLiteral("utf_8")},
                             {QStringLiteral("prefix"), QString()},
                             {QStringLiteral("suffix"), QString()},
                             {QStringLiteral("tags"), QVariant()},
                             {QStringLiteral("renames"), QVariant()}};
        QVariantMap params{{QStringLiteral("plugin"), plugin},
                           {QStringLiteral("filename"), realname},
                           {QStringLiteral("linked"), a.linked},
                           {QStringLiteral("encoding"), a.encoding},
                           {QStringLiteral("prefix"), a.prefix},
                           {QStringLiteral("suffix"), a.suffix},
                           {QStringLiteral("renames"), noneIfEmpty(a.renames)}};
        const auto& plugins = importPlugins();
        const auto info = std::find_if(plugins.begin(), plugins.end(),
                                       [&](const ImportPluginInfo& p) { return p.name == plugin; });
        for (auto it = a.fields.constBegin(); it != a.fields.constEnd(); ++it) {
            QVariant def;
            // (one that is false or 0 is saved if the plugin's default is not)
            if (!pyTruth(it.value()) && info != plugins.end())
                for (const ImportPluginField& field : info->fields)
                    if (field.name == it.key())
                        def = field.defaultValue;
            defaults.insert(it.key(), def);
            params.insert(it.key(), it.value());
        }
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFilePlugin"),
            QStringList{QStringLiteral("plugin"), QStringLiteral("filename")}, defaults, params);
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(read), a.renames), QStringLiteral("import using plugin"),
            m_importTags, std::move(link)))
        .toStringList();
}

// Veusz dataimport/defn_fits.py ImportFileFITS()
QStringList CommandInterface::ImportFileFITS(const QString& filename, const FitsImport& a) {
    const QString realname = findFileOnImportPath(filename);
    FitsImportParams p;
    QVariantList items;
    if (!pySequence(a.items, &items))
        throw Error(QStringLiteral("ImportFileFITS() needs a list of items"));
    for (const QVariant& i : items)
        p.items << i.toString();
    p.namemap = a.namemap.toMap();
    p.slices = a.slices.toMap();
    p.twodranges = a.twodranges.toMap();
    p.wcsmodes = a.wcsmodes.toMap();
    QVariantList oned;
    if (pySequence(a.twodAsOned, &oned))
        for (const QVariant& i : oned)
            p.twodAsOned << i.toString();
    std::map<QString, std::shared_ptr<const Dataset>> read;
    for (auto& [name, ds] : importFits(realname, p))
        read[a.prefix + name + a.suffix] = std::move(ds);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        // Veusz LinkedFileFITS and ImportParamsFITS
        QVariantMap defaults{{QStringLiteral("items"), QVariant()},
                             {QStringLiteral("namemap"), QVariant()},
                             {QStringLiteral("slices"), QVariant()},
                             {QStringLiteral("twodranges"), QVariant()},
                             {QStringLiteral("twod_as_oned"), QVariant()},
                             {QStringLiteral("wcsmodes"), QVariant()},
                             {QStringLiteral("filename"), QVariant()},
                             {QStringLiteral("linked"), false},
                             {QStringLiteral("encoding"), QStringLiteral("utf_8")},
                             {QStringLiteral("prefix"), QString()},
                             {QStringLiteral("suffix"), QString()},
                             {QStringLiteral("tags"), QVariant()},
                             {QStringLiteral("renames"), QVariant()}};
        QVariantMap params{{QStringLiteral("items"), a.items},
                           {QStringLiteral("namemap"), a.namemap},
                           {QStringLiteral("slices"), a.slices},
                           {QStringLiteral("twodranges"), a.twodranges},
                           {QStringLiteral("twod_as_oned"), a.twodAsOned},
                           {QStringLiteral("wcsmodes"), a.wcsmodes},
                           {QStringLiteral("filename"), realname},
                           {QStringLiteral("linked"), a.linked},
                           {QStringLiteral("prefix"), a.prefix},
                           {QStringLiteral("suffix"), a.suffix},
                           {QStringLiteral("renames"), noneIfEmpty(a.renames)}};
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFileFITS"),
            QStringList{QStringLiteral("filename"), QStringLiteral("items")}, defaults, params);
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(read), a.renames), QStringLiteral("import FITS file"),
            m_importTags, std::move(link)))
        .toStringList();
}

// Veusz ImportFITSFile(): the HDU's new name, then ImportFileFITS()
QStringList CommandInterface::ImportFITSFile(const QString& dsname, const QString& filename,
                                             const QVariant& hdu, const QVariantMap& args) {
    const QString realname = findFileOnImportPath(filename);
    const QStringList names = fitsHduNames(realname);
    const qsizetype idx = fitsHduIndex(realname, hdu);
    if (idx < 0)
        throw Error(QStringLiteral("Cannot find HDU '%1' in FITS file").arg(hdu.toString()));
    const QString hduname = names[idx];

    FitsImport a;
    a.renames = args.value(QStringLiteral("renames")).toMap();
    a.linked = pyTruth(args.value(QStringLiteral("linked")));
    const QString datacol = args.value(QStringLiteral("datacol")).toString();
    if (datacol.isEmpty()) {
        const QString full = QLatin1Char('/') + hduname;
        const QVariant mode = args.value(QStringLiteral("wcsmode"));
        a.items = QVariantList{full};
        a.namemap = QVariantMap{{full, dsname}};
        a.wcsmodes = QVariantMap{{full, mode.isValid() ? mode : QStringLiteral("pixel")}};
    } else {
        QVariantList items;
        QVariantMap namemap;
        auto add = [&](const QString& col, const QString& name) {
            const QString n = QStringLiteral("/%1/%2").arg(hduname, col);
            namemap[n] = name;
            items << n;
        };
        add(datacol, dsname);
        for (const auto& [key, suffix] :
             {std::pair{"symerrcol", " (+-)"}, {"poserrcol", " (+)"}, {"negerrcol", " (-)"}}) {
            const QString col = args.value(QString::fromLatin1(key)).toString();
            if (!col.isEmpty())
                add(col, dsname + QString::fromLatin1(suffix));
        }
        a.items = items;
        a.namemap = namemap;
    }
    return ImportFileFITS(filename, a);
}

// Veusz dataimport/defn_hdf5.py ImportFileHDF5()
QStringList CommandInterface::ImportFileHDF5(const QString& filename, const Hdf5Import& a) {
    const QString realname = findFileOnImportPath(filename);
    Hdf5ImportParams p;
    QVariantList items;
    if (!pySequence(a.items, &items))
        throw Error(QStringLiteral("ImportFileHDF5() needs a list of items"));
    for (const QVariant& i : items)
        p.items << i.toString();
    p.array.namemap = a.namemap.toMap();
    p.array.slices = a.slices.toMap();
    p.array.twodranges = a.twodranges.toMap();
    QVariantList oned;
    if (pySequence(a.twodAsOned, &oned))
        for (const QVariant& i : oned)
            p.array.twodAsOned << i.toString();
    p.array.dateTimes = true;
    p.array.convertDatetime = a.convertDatetime.toMap();
    p.array.groupFolders = a.groupFolders;
    std::map<QString, std::shared_ptr<const Dataset>> read;
    for (auto& [name, ds] : importHdf5(realname, p))
        read[a.prefix + name + a.suffix] = std::move(ds);

    std::shared_ptr<const LinkedFile> link;
    if (a.linked) {
        // Veusz LinkedFileHDF5 and ImportParamsHDF5
        QVariantMap defaults{{QStringLiteral("items"), QVariant()},
                             {QStringLiteral("namemap"), QVariant()},
                             {QStringLiteral("slices"), QVariant()},
                             {QStringLiteral("twodranges"), QVariant()},
                             {QStringLiteral("twod_as_oned"), QVariant()},
                             {QStringLiteral("convert_datetime"), QVariant()},
                             {QStringLiteral("filename"), QVariant()},
                             {QStringLiteral("linked"), false},
                             {QStringLiteral("encoding"), QStringLiteral("utf_8")},
                             {QStringLiteral("prefix"), QString()},
                             {QStringLiteral("suffix"), QString()},
                             {QStringLiteral("tags"), QVariant()},
                             {QStringLiteral("renames"), QVariant()},
                             {QStringLiteral("groupfolders"), false}};
        QVariantMap params{{QStringLiteral("groupfolders"), a.groupFolders},
                           {QStringLiteral("items"), a.items},
                           {QStringLiteral("namemap"), a.namemap},
                           {QStringLiteral("slices"), a.slices},
                           {QStringLiteral("twodranges"), a.twodranges},
                           {QStringLiteral("twod_as_oned"), a.twodAsOned},
                           {QStringLiteral("convert_datetime"), a.convertDatetime},
                           {QStringLiteral("filename"), realname},
                           {QStringLiteral("linked"), a.linked},
                           {QStringLiteral("prefix"), a.prefix},
                           {QStringLiteral("suffix"), a.suffix},
                           {QStringLiteral("renames"), noneIfEmpty(a.renames)}};
        link = std::make_shared<LinkedFile>(
            QStringLiteral("ImportFileHDF5"),
            QStringList{QStringLiteral("filename"), QStringLiteral("items")}, defaults, params);
    }
    return m_doc
        .applyOperation(std::make_unique<OperationDatasetsSet>(
            renamed(std::move(read), a.renames), QStringLiteral("import HDF5 file"),
            m_importTags, std::move(link)))
        .toStringList();
}

void CommandInterface::TagDatasets(const QString& tag, const QVariant& datasets) {
    QVariantList items;
    if (!pySequence(datasets, &items))
        throw Error(QStringLiteral("TagDatasets() needs a list of dataset names"));
    QStringList names;
    for (const QVariant& i : items)
        names << i.toString();
    m_doc.applyOperation(std::make_unique<OperationDataTag>(tag, names));
}

QStringList CommandInterface::GetDatasets(const QString& folder, bool recursive) const {
    const QString f = folderArg(folder);
    QStringList names;
    for (const auto& kv : m_doc.datasets())
        if (recursive ? datapath::isWithin(kv.first, f) : datapath::folderOf(kv.first) == f)
            names << kv.first;
    return names;
}

QStringList CommandInterface::GetFolders(const QString& folder, bool recursive) const {
    const QString f = folderArg(folder);
    QStringList out;
    for (const QString& g : datapath::folders(GetDatasets()))
        if (g != f && (recursive ? datapath::isWithin(g, f) : datapath::folderOf(g) == f))
            out << g;
    return out;
}

void CommandInterface::RenameFolder(const QString& oldname, const QString& newname) {
    const QString from = folderArg(oldname), to = folderArg(newname);
    if (from.isEmpty())
        throw Error(QStringLiteral("The top level cannot be renamed"));
    if (from == to)
        return;
    applyRenames(m_doc, folderRenames(m_doc, from, to), true, QStringLiteral("rename folder"),
                 {{from, to}});
}

void CommandInterface::MoveDatasets(const QStringList& names, const QString& folder) {
    QStringList keys;
    for (const QString& n : names)
        keys << datapath::canonical(n);
    const DatasetRenames renames = moveRenames(m_doc, keys, folderArg(folder));
    if (!renames.empty())
        applyRenames(m_doc, renames, true, QStringLiteral("move datasets"));
}

QString CommandInterface::DatasetReference(const QString& name, const QString& widget) const {
    return scopedReference(*m_doc.resolveWidget(currentWidget(), widget),
                           datapath::canonical(name));
}

void CommandInterface::DeleteFolder(const QString& folder) {
    const QString f = folderArg(folder);
    if (f.isEmpty())
        throw Error(QStringLiteral("The top level cannot be deleted"));
    OperationDatasetsSet::Datasets gone;
    for (const QString& n : GetDatasets(f))
        gone[n] = nullptr;
    if (gone.empty())
        throw Error(QStringLiteral("No folder '%1'").arg(f));
    m_doc.applyOperation(
        std::make_unique<OperationDatasetsSet>(std::move(gone), QStringLiteral("delete folder")));
}

} // namespace feusz
