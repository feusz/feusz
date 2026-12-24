// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/spec.h"

#include "core/error.h"
#include "core/pyrepr.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

// Q_INIT_RESOURCE must be used outside of any namespace.
static void initSpecResource() {
    Q_INIT_RESOURCE(feusz_spec);
}

namespace feusz {

namespace {

// Convert a JSON value written by the extractor into a QVariant.
// Special floats are encoded as {"float": "nan"|"inf"|"-inf"}.
QVariant jsonToVariant(const QJsonValue& v) {
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (o.size() == 1 && o.contains(QStringLiteral("tuple"))) {
            PyTuple t;
            t.items = jsonToVariant(o.value(QStringLiteral("tuple"))).toList();
            return QVariant::fromValue(t);
        }
        if (o.size() == 1 && o.contains(QStringLiteral("dict"))) {
            const QJsonObject d = o.value(QStringLiteral("dict")).toObject();
            QVariantMap m;
            for (auto it = d.begin(); it != d.end(); ++it)
                m.insert(it.key(), jsonToVariant(it.value()));
            return m;
        }
        if (o.contains(QStringLiteral("float"))) {
            const QString f = o.value(QStringLiteral("float")).toString();
            if (f == QLatin1String("nan"))
                return std::numeric_limits<double>::quiet_NaN();
            if (f == QLatin1String("inf"))
                return std::numeric_limits<double>::infinity();
            if (f == QLatin1String("-inf"))
                return -std::numeric_limits<double>::infinity();
            bool ok = false;
            const double d = f.toDouble(&ok); // integral floats, e.g. "1.0"
            if (ok)
                return d;
        }
        QVariantMap m;
        for (auto it = o.begin(); it != o.end(); ++it)
            m.insert(it.key(), jsonToVariant(it.value()));
        return m;
    }
    if (v.isArray()) {
        QVariantList l;
        for (const QJsonValue& e : v.toArray())
            l.append(jsonToVariant(e));
        return l;
    }
    // JSON integers become qlonglong and other numbers double; integral
    // floats are written as {"float": "1.0"} by the extractor, so
    // Python's int/float distinction survives for repr().
    return v.toVariant();
}

DefaultSpec parseDefault(const QJsonValue& def) {
    DefaultSpec d;
    if (def.isObject() && def.toObject().contains(QStringLiteral("ref")))
        d.ref = def.toObject().value(QStringLiteral("ref")).toString();
    else
        d.value = jsonToVariant(def);
    return d;
}

SpecNode parseNode(const QJsonObject& o) {
    SpecNode n;
    n.isGroup = o.value(QStringLiteral("kind")).toString() == QLatin1String("settings");
    if (n.isGroup) {
        n.groupName = o.value(QStringLiteral("name")).toString();
        n.groupClass = o.value(QStringLiteral("class")).toString();
        n.groupUsertext = o.value(QStringLiteral("usertext")).toString();
        n.groupPixmap = o.value(QStringLiteral("pixmap")).toString();
        for (const QJsonValue& item : o.value(QStringLiteral("items")).toArray())
            n.children.push_back(parseNode(item.toObject()));
        return n;
    }

    SettingSpec& s = n.setting;
    s.name = o.value(QStringLiteral("name")).toString();
    s.cls = o.value(QStringLiteral("class")).toString();
    s.typeName = o.value(QStringLiteral("typename")).toString();
    s.usertext = o.value(QStringLiteral("usertext")).toString();
    s.descr = o.value(QStringLiteral("descr")).toString();
    s.formatting = o.value(QStringLiteral("formatting")).toBool();
    s.hidden = o.value(QStringLiteral("hidden")).toBool();

    s.readonly = o.value(QStringLiteral("readonly")).toBool();
    s.dimensions = o.value(QStringLiteral("dimensions")).toInt(0); // ("all": 0)
    s.datatype = o.value(QStringLiteral("datatype")).toString();
    s.direction = o.value(QStringLiteral("direction")).toString();
    for (const QJsonValue& t : o.value(QStringLiteral("widgettypes")).toArray())
        s.widgetTypes << t.toString();
    if (o.contains(QStringLiteral("initial"))) {
        const DefaultSpec init = parseDefault(o.value(QStringLiteral("initial")));
        if (!init.ref.isEmpty())
            s.initialRef = init.ref;
        else
            s.initialValue =
                parseDefault(
                    o.value(QStringLiteral("initial")).toObject().value(QStringLiteral("value")))
                    .value;
    }

    const DefaultSpec def = parseDefault(o.value(QStringLiteral("default")));
    s.defaultValue = def.value;
    s.defaultRef = def.ref;

    s.forward = o.value(QStringLiteral("forward")).toString();
    for (const QJsonValue& pair : o.value(QStringLiteral("translate")).toArray()) {
        const QJsonArray a = pair.toArray();
        s.translate.append({jsonToVariant(a.at(0)), jsonToVariant(a.at(1))});
    }

    if (o.contains(QStringLiteral("vallist")))
        pySequence(jsonToVariant(o.value(QStringLiteral("vallist"))), &s.choices);
    if (o.contains(QStringLiteral("minval")))
        s.minval = jsonToVariant(o.value(QStringLiteral("minval")));
    if (o.contains(QStringLiteral("maxval")))
        s.maxval = jsonToVariant(o.value(QStringLiteral("maxval")));
    if (o.contains(QStringLiteral("step"))) {
        s.slider.step = jsonToVariant(o.value(QStringLiteral("step"))).toDouble();
        s.slider.tick = jsonToVariant(o.value(QStringLiteral("tick"))).toDouble();
        s.slider.scale = jsonToVariant(o.value(QStringLiteral("scale"))).toDouble();
    }
    return n;
}

// a setting added by Feusz, or all those of a group it adds
void markFeuszOnly(SpecNode& n) {
    if (!n.isGroup)
        n.setting.feuszOnly = true;
    for (SpecNode& c : n.children)
        markFeuszOnly(c);
}

SpecNode parseGroup(const QJsonObject& o) {
    QJsonObject g = o;
    g.insert(QStringLiteral("kind"), QStringLiteral("settings"));
    return parseNode(g);
}

// a widget type of the spec's "widgets" (or the extensions' "newWidgets")
WidgetTypeSpec parseWidgetType(const QString& name, const QJsonObject& w) {
    WidgetTypeSpec t;
    t.name = name;
    t.className = w.value(QStringLiteral("class")).toString();
    t.description = w.value(QStringLiteral("description")).toString();
    t.allowUserCreation = w.value(QStringLiteral("allowusercreation")).toBool();
    t.isPlotter = w.value(QStringLiteral("isplotter")).toBool();
    for (const QJsonValue& p : w.value(QStringLiteral("allowedparents")).toArray())
        t.allowedParents.append(p.toString());
    t.settings = parseGroup(w.value(QStringLiteral("settings")).toObject());
    const QJsonObject compat = w.value(QStringLiteral("compat_defaults")).toObject();
    for (auto lv = compat.begin(); lv != compat.end(); ++lv) {
        QHash<QString, DefaultSpec>& level = t.compatDefaults[lv.key().toInt()];
        const QJsonObject entries = lv.value().toObject();
        for (auto e = entries.begin(); e != entries.end(); ++e)
            level.insert(e.key(), parseDefault(e.value()));
    }
    return t;
}

} // namespace

std::shared_ptr<const Spec> Spec::fromJson(const QByteArray& json) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (doc.isNull())
        throw Error(QStringLiteral("Invalid spec JSON: %1").arg(err.errorString()));

    const QJsonObject top = doc.object();
    if (top.value(QStringLiteral("format")).toString() != QLatin1String("feusz-veusz-spec"))
        throw Error(QStringLiteral("Not a Feusz spec file"));

    auto spec = std::make_shared<Spec>();
    spec->m_veuszVersion = top.value(QStringLiteral("veusz_version")).toString();

    const QJsonObject widgets = top.value(QStringLiteral("widgets")).toObject();
    const QJsonObject subw = top.value(QStringLiteral("default_subwidgets")).toObject();
    for (auto it = widgets.begin(); it != widgets.end(); ++it) {
        WidgetTypeSpec t = parseWidgetType(it.key(), it.value().toObject());
        const QJsonValue kids = subw.value(t.name);
        if (kids.isArray()) {
            for (const QJsonValue& k : kids.toArray()) {
                const QJsonObject ko = k.toObject();
                t.defaultChildren.push_back({ko.value(QStringLiteral("name")).toString(),
                                             ko.value(QStringLiteral("type")).toString()});
            }
        }
        spec->m_widgets.insert(t.name, std::move(t));
    }

    spec->m_maxCompatLevel = top.value(QStringLiteral("max_compat_level")).toInt(0);
    spec->m_rootSettings = parseGroup(top.value(QStringLiteral("root_settings")).toObject());

    const QJsonObject cmds = top.value(QStringLiteral("commands")).toObject();
    for (auto it = cmds.begin(); it != cmds.end(); ++it) {
        const QJsonObject c = it.value().toObject();
        spec->m_commands.insert(it.key(),
                                {it.key(), c.value(QStringLiteral("signature")).toString(),
                                 c.value(QStringLiteral("doc")).toString()});
    }

    if (!spec->m_widgets.contains(QStringLiteral("document")))
        throw Error(QStringLiteral("Spec has no 'document' widget type"));
    return spec;
}

std::shared_ptr<const Spec> Spec::veusz() {
    static QMutex mutex;
    static std::shared_ptr<const Spec> cached;
    QMutexLocker lock(&mutex);
    if (!cached) {
        initSpecResource();
        QFile f(QStringLiteral(":/feusz/spec/veusz-4.2.1.json"));
        QFile ext(QStringLiteral(":/feusz/spec/feusz-extensions.json"));
        if (!f.open(QIODevice::ReadOnly) || !ext.open(QIODevice::ReadOnly))
            throw Error(QStringLiteral("Bundled Veusz spec resource is missing"));
        auto spec = std::const_pointer_cast<Spec>(fromJson(f.readAll()));
        spec->addExtensions(ext.readAll());
        cached = std::move(spec);
    }
    return cached;
}

void Spec::addExtensions(const QByteArray& json) {
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (doc.isNull() || doc.object().value(QStringLiteral("format")).toString() !=
                            QLatin1String("feusz-spec-extensions"))
        throw Error(QStringLiteral("Invalid spec extensions: %1").arg(err.errorString()));
    // widget types of Feusz' own (plan D20: Veusz cannot read them)
    const QJsonObject added = doc.object().value(QStringLiteral("newWidgets")).toObject();
    for (auto it = added.begin(); it != added.end(); ++it) {
        if (m_widgets.contains(it.key()))
            throw Error(QStringLiteral("Spec extensions: widget type '%1' exists").arg(it.key()));
        WidgetTypeSpec t = parseWidgetType(it.key(), it.value().toObject());
        t.feuszOnly = true;
        m_widgets.insert(t.name, std::move(t));
    }
    const QJsonObject widgets = doc.object().value(QStringLiteral("widgets")).toObject();
    for (auto it = widgets.begin(); it != widgets.end(); ++it) {
        auto w = m_widgets.find(it.key());
        if (w == m_widgets.end())
            throw Error(QStringLiteral("Spec extensions: no widget type '%1'").arg(it.key()));
        for (const QJsonValue& place : it.value().toArray()) {
            const QJsonObject p = place.toObject();
            // "addChoices": values of Feusz' own for a choice setting;
            // "hide": a Veusz setting Feusz reads but does not show;
            // "usertext": Feusz' name for it ("setting", or in a group
            // "Group/setting")
            if (p.contains(QStringLiteral("addChoices")) || p.contains(QStringLiteral("hide")) ||
                p.contains(QStringLiteral("usertext"))) {
                QStringList path = p.value(QStringLiteral("setting")).toString().split(u'/');
                const QString name = path.takeLast();
                std::vector<SpecNode>* nodes = &w->settings.children;
                for (const QString& g : path) {
                    auto grp = std::find_if(nodes->begin(), nodes->end(), [&](const SpecNode& n) {
                        return n.isGroup && n.groupName == g;
                    });
                    if (grp == nodes->end())
                        throw Error(QStringLiteral("Spec extensions: no group '%1' in '%2'")
                                        .arg(g, it.key()));
                    nodes = &grp->children;
                }
                auto at = std::find_if(nodes->begin(), nodes->end(), [&](const SpecNode& n) {
                    return !n.isGroup && n.setting.name == name;
                });
                if (at == nodes->end())
                    throw Error(QStringLiteral("Spec extensions: no setting '%1' in '%2'")
                                    .arg(name, it.key()));
                if (p.value(QStringLiteral("hide")).toBool())
                    at->setting.hidden = true;
                if (p.contains(QStringLiteral("usertext")))
                    at->setting.usertext = p.value(QStringLiteral("usertext")).toString();
                if (!p.contains(QStringLiteral("addChoices")))
                    continue;
                if (at->setting.choices.isEmpty())
                    throw Error(QStringLiteral("Spec extensions: no choice setting '%1' in '%2'")
                                    .arg(name, it.key()));
                for (const QJsonValue& v : p.value(QStringLiteral("addChoices")).toArray()) {
                    at->setting.choices.append(v.toString());
                    at->setting.feuszChoices.append(v.toString());
                }
                continue;
            }
            // "after": a setting, or in a group "Group/setting"
            QStringList path = p.value(QStringLiteral("after")).toString().split(u'/');
            const QString after = path.takeLast();
            std::vector<SpecNode>* within = &w->settings.children;
            for (const QString& g : path) {
                auto grp = std::find_if(within->begin(), within->end(), [&](const SpecNode& n) {
                    return n.isGroup && n.groupName == g;
                });
                if (grp == within->end())
                    throw Error(
                        QStringLiteral("Spec extensions: no group '%1' in '%2'").arg(g, it.key()));
                within = &grp->children;
            }
            std::vector<SpecNode>& items = *within;
            // ("" first)
            auto at = after.isEmpty()
                          ? items.begin()
                          : std::find_if(items.begin(), items.end(),
                                         [&](const SpecNode& n) { return n.name() == after; });
            if (at == items.end())
                throw Error(QStringLiteral("Spec extensions: no setting '%1' in '%2'")
                                .arg(after, it.key()));
            if (!after.isEmpty())
                ++at;
            for (const QJsonValue& item : p.value(QStringLiteral("items")).toArray()) {
                SpecNode n = parseNode(item.toObject());
                markFeuszOnly(n);
                at = items.insert(at, std::move(n)) + 1;
            }
        }
    }
    // settings for every group of a Veusz class (e.g. all ShapeFill)
    const QJsonObject groups = doc.object().value(QStringLiteral("groups")).toObject();
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        int found = 0;
        std::function<void(std::vector<SpecNode>&)> visit = [&](std::vector<SpecNode>& nodes) {
            for (SpecNode& node : nodes) {
                if (!node.isGroup)
                    continue;
                visit(node.children);
                if (node.groupClass != it.key())
                    continue;
                ++found;
                for (const QJsonValue& place : it.value().toArray()) {
                    const QJsonObject p = place.toObject();
                    const QString after = p.value(QStringLiteral("after")).toString();
                    // ("" first)
                    auto at = after.isEmpty()
                                  ? node.children.begin()
                                  : std::find_if(
                                        node.children.begin(), node.children.end(),
                                        [&](const SpecNode& n) { return n.name() == after; });
                    if (at == node.children.end())
                        throw Error(QStringLiteral("Spec extensions: no setting '%1' in class '%2'")
                                        .arg(after, it.key()));
                    if (!after.isEmpty())
                        ++at;
                    for (const QJsonValue& item : p.value(QStringLiteral("items")).toArray()) {
                        SpecNode n = parseNode(item.toObject());
                        markFeuszOnly(n);
                        at = node.children.insert(at, std::move(n)) + 1;
                    }
                }
            }
        };
        for (WidgetTypeSpec& w : m_widgets)
            visit(w.settings.children);
        if (!found)
            throw Error(QStringLiteral("Spec extensions: no group of class '%1'").arg(it.key()));
    }
}

const WidgetTypeSpec* Spec::widgetType(const QString& name) const {
    auto it = m_widgets.constFind(name);
    return it == m_widgets.constEnd() ? nullptr : &it.value();
}

QStringList Spec::widgetTypeNames() const {
    QStringList names = m_widgets.keys();
    std::sort(names.begin(), names.end());
    return names;
}

const DefaultSpec* WidgetTypeSpec::compatDefault(const QString& relpath, int level) const {
    // the highest level <= `level` that overrides this setting wins
    const DefaultSpec* found = nullptr;
    int foundLevel = 0;
    for (auto it = compatDefaults.constBegin(); it != compatDefaults.constEnd(); ++it) {
        if (it.key() > level || it.key() <= foundLevel)
            continue;
        auto e = it.value().constFind(relpath);
        if (e != it.value().constEnd()) {
            found = &e.value();
            foundLevel = it.key();
        }
    }
    return found;
}

bool Spec::isAllowedParent(const QString& child, const QString& parent) const {
    const WidgetTypeSpec* t = widgetType(child);
    return t && t->allowedParents.contains(parent);
}

} // namespace feusz
