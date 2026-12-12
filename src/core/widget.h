// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/setting.h"
#include "core/spec.h"

#include <QString>
#include <QStringList>

#include <map>
#include <memory>
#include <vector>

namespace feusz {

class Document;

// A node of the document's widget tree (page, graph, axis, xy, ...).
class Widget {
public:
    // `settingsSpec` defaults to the type's own settings spec; the root
    // document widget uses the spec's root settings (incl. StyleSheet).
    Widget(const WidgetTypeSpec* type, const QString& name, Widget* parent,
           Document* doc, const SpecNode* settingsSpec = nullptr);
    ~Widget();

    Widget(const Widget&) = delete;
    Widget& operator=(const Widget&) = delete;

    const WidgetTypeSpec& type() const { return *m_type; }
    QString typeName() const { return m_type->name; }
    QString name() const { return m_name; }
    Widget* parent() const { return m_parent; }
    Document* document() const { return m_doc; }
    bool isRoot() const { return m_parent == nullptr; }

    // "/" for the root, "/page1/graph1" otherwise.
    QString path() const;

    SettingsGroup& settings() { return *m_settings; }
    const SettingsGroup& settings() const { return *m_settings; }

    const std::vector<std::unique_ptr<Widget>>& children() const { return m_children; }
    Widget* child(const QString& name) const;
    int childIndex(const Widget* w) const;
    QStringList childNames() const;

    // Veusz Widget.createUniqueName(): prefix1, prefix2, ...
    QString createUniqueName(const QString& prefix) const;

    // Validated name change (no '/', unique among siblings).
    void rename(const QString& newName);

    // Tree manipulation; used by Operations only.
    Widget* insertChild(std::unique_ptr<Widget> w, int index = -1);
    std::unique_ptr<Widget> takeChild(Widget* w);

private:
    const WidgetTypeSpec* m_type;
    QString m_name;
    Widget* m_parent;
    Document* m_doc;
    std::unique_ptr<SettingsGroup> m_settings;
    std::vector<std::unique_ptr<Widget>> m_children;
};

// Veusz WidgetChoice.getWidgetList(): the widgets of `types` a widget
// choice of `owner` may name, by name: those under its parent, the one
// nearest the parent when names repeat (not looking inside a widget of
// those types)
std::map<QString, const Widget*> widgetChoices(const Widget& owner, const QStringList& types);

} // namespace feusz
