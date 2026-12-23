// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/widget.h"

#include "core/error.h"

#include <algorithm>

namespace feusz {

Widget::Widget(const WidgetTypeSpec* type, const QString& name, Widget* parent,
               Document* doc, const SpecNode* settingsSpec)
    : m_type(type), m_name(name), m_parent(parent), m_doc(doc) {
    m_settings = std::make_unique<SettingsGroup>(
        settingsSpec ? settingsSpec : &type->settings, nullptr, this);
}

Widget::~Widget() = default;

QString Widget::path() const {
    if (!m_parent)
        return QStringLiteral("/");
    const QString ppath = m_parent->path();
    return ppath == QLatin1String("/") ? ppath + m_name : ppath + QLatin1Char('/') + m_name;
}

Widget* Widget::child(const QString& name) const {
    for (const auto& c : m_children)
        if (c->m_name == name)
            return c.get();
    return nullptr;
}

int Widget::childIndex(const Widget* w) const {
    for (size_t i = 0; i < m_children.size(); ++i)
        if (m_children[i].get() == w)
            return static_cast<int>(i);
    return -1;
}

QStringList Widget::childNames() const {
    QStringList names;
    for (const auto& c : m_children)
        names << c->m_name;
    return names;
}

QString Widget::createUniqueName(const QString& prefix) const {
    const QStringList names = childNames();
    for (int i = 1;; ++i) {
        const QString n = prefix + QString::number(i);
        if (!names.contains(n))
            return n;
    }
}

void Widget::rename(const QString& newName) {
    if (!m_parent)
        throw Error(QStringLiteral("Cannot rename root widget"));
    if (newName.isEmpty())
        throw Error(QStringLiteral("Names cannot be empty"));
    if (newName.contains(QLatin1Char('/')))
        throw Error(QStringLiteral("Names cannot contain \"/\""));
    // (in a path these are the widget itself and its parent)
    if (newName == QLatin1String(".") || newName == QLatin1String(".."))
        throw Error(QStringLiteral("A widget cannot be named \"%1\"").arg(newName));
    for (const auto& s : m_parent->m_children)
        if (s.get() != this && s->m_name == newName)
            throw Error(QStringLiteral("New name \"%1\" already exists").arg(newName));
    m_name = newName;
}

Widget* Widget::insertChild(std::unique_ptr<Widget> w, int index) {
    w->m_parent = this;
    Widget* raw = w.get();
    if (index < 0 || index > static_cast<int>(m_children.size()))
        m_children.push_back(std::move(w));
    else
        m_children.insert(m_children.begin() + index, std::move(w));
    return raw;
}

std::unique_ptr<Widget> Widget::takeChild(Widget* w) {
    auto it = std::find_if(m_children.begin(), m_children.end(),
                           [w](const auto& c) { return c.get() == w; });
    if (it == m_children.end())
        throw Error(QStringLiteral("Widget is not a child of %1").arg(path()));
    std::unique_ptr<Widget> out = std::move(*it);
    m_children.erase(it);
    out->m_parent = nullptr;
    return out;
}

namespace {

// Veusz WidgetChoice.buildWidgetList()
void buildWidgetList(int level, const Widget& w, const QStringList& types,
                     std::map<QString, std::pair<const Widget*, int>>& out) {
    for (const auto& c : w.children()) {
        if (types.contains(c->typeName())) {
            const auto it = out.find(c->name());
            if (it == out.end() || it->second.second > level)
                out[c->name()] = {c.get(), level};
        } else {
            buildWidgetList(level + 1, *c, types, out);
        }
    }
}

} // namespace

std::map<QString, const Widget*> widgetChoices(const Widget& owner, const QStringList& types) {
    std::map<QString, const Widget*> out;
    if (!owner.parent())
        return out;
    std::map<QString, std::pair<const Widget*, int>> found;
    buildWidgetList(0, *owner.parent(), types, found);
    for (const auto& [name, w] : found)
        out[name] = w.first;
    return out;
}

} // namespace feusz
