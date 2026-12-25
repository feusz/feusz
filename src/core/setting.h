// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/spec.h"

#include <QString>
#include <QVariant>

#include <memory>
#include <optional>
#include <vector>

namespace feusz {

class Widget;
class SettingsGroup;
class Setting;

// Base for the two kinds of node in a widget's settings tree.
class SettingNode {
public:
    virtual ~SettingNode() = default;
    virtual bool isGroup() const = 0;
    virtual QString name() const = 0;

    SettingsGroup* parentGroup() const { return m_parent; }
    // Widget owning this settings tree.
    Widget* widget() const;
    // Path relative to the owning widget, e.g. "Label/color".
    QString relativePath() const;
    // Absolute document path, e.g. "/page1/graph1/x/Label/color".
    QString path() const;

protected:
    SettingNode(SettingsGroup* parent, Widget* owner) : m_parent(parent), m_owner(owner) {}

private:
    SettingsGroup* m_parent;
    Widget* m_owner;
};

// The value-carrying state of a setting, used to undo changes.
struct SettingState {
    std::optional<QVariant> value;   // explicitly set value
    std::optional<QString> reference; // explicit SetToReference path
    // (Feusz, plan §7.6, D33) what it is worth, from variables and
    // datasets: "limit*1.1" (SetToExpression)
    std::optional<QString> expression = {};
    friend bool operator==(const SettingState&, const SettingState&) = default;
};

class Setting final : public SettingNode {
public:
    Setting(const SettingSpec* spec, SettingsGroup* parent, Widget* owner);

    bool isGroup() const override { return false; }
    QString name() const override { return m_spec->name; }
    const SettingSpec& spec() const { return *m_spec; }

    // Effective value, following explicit references, then the
    // document stylesheet, then the spec default.
    QVariant value() const;

    // Validate and normalise a value as Veusz' Setting.normalize() does.
    // Throws feusz::Error if the value is not valid for this setting.
    QVariant normalize(const QVariant& v) const;

    // Text shown in property editors (Veusz Setting.toUIText), and the
    // inverse conversion of user-typed text into a normalised value
    // (Veusz Setting.fromUIText). fromUIText throws feusz::Error.
    // Numbers currently use the C locale ('.' decimal point).
    QString toUIText() const;
    QVariant fromUIText(const QString& text) const;

    // Set an explicit value (validated). Prefer CommandInterface/Operations
    // so the change is undoable.
    void setValue(const QVariant& v);
    // Link this setting to another setting (Veusz SetToReference).
    void setReference(const QString& path);
    // (Feusz, plan §7.6, D33) Give it the value of an expression, which it
    // follows. Its names are those of the top level. Throws feusz::Error if
    // the setting cannot have one: numbers, distances, colours, switches,
    // choices and lists of numbers do.
    void setExpression(const QString& expr);
    bool takesExpression() const;
    // Why its expression has no value, or empty. It then has its default.
    QString expressionProblem() const;
    // What an editor shows, and is given: "= limit*1.1", else toUIText()
    QString editText() const;
    void resetToDefault();

    // Veusz Setting.isDefault(): true unless the setting differs from its
    // (stylesheet-linked) default. Non-default settings are saved.
    bool isDefault() const;
    // True if an explicit value or reference is set.
    bool hasExplicitState() const { return m_state.value || m_state.reference || m_state.expression; }

    const SettingState& state() const { return m_state; }
    void restoreState(const SettingState& s) { m_state = s; }

    // Path of the stylesheet setting this widget setting falls back to,
    // or empty if there is none (hidden settings are never linked).
    QString stylesheetPath() const;
    // The stylesheet setting this setting is linked to, if it exists.
    const Setting* stylesheetSetting() const;

    // Spec default, adjusted for the document compatibility level.
    DefaultSpec effectiveDefault() const;
    // Default override from the document compatibility level, if any.
    const DefaultSpec* compatOverride() const;

    // Resolve a Veusz reference path relative to this setting.
    const Setting* followReference(const QString& ref) const;

    // Backward-compatibility settings (spec().isBackwardCompat()) forward
    // values, translated by translateForward(), to forwardTarget().
    Setting* forwardTarget() const;
    QVariant translateForward(const QVariant& v) const;

private:
    QVariant resolve(int depth) const;
    // the value of its expression; invalid, and why, if it has none
    QVariant expressionValue(QString* problem) const;
    QVariant expressionText(const QString& text) const;

    const SettingSpec* m_spec;
    SettingState m_state;
};

class SettingsGroup final : public SettingNode {
public:
    // Build a settings tree from its spec.
    SettingsGroup(const SpecNode* spec, SettingsGroup* parent, Widget* owner);

    bool isGroup() const override { return true; }
    QString name() const override { return m_spec->groupName; }
    QString usertext() const { return m_spec->groupUsertext; }
    QString pixmap() const { return m_spec->groupPixmap; }
    const SpecNode& spec() const { return *m_spec; }

    // Children in Veusz order.
    const std::vector<std::unique_ptr<SettingNode>>& children() const { return m_children; }
    SettingNode* child(const QString& name) const;
    Setting* setting(const QString& name) const;
    SettingsGroup* group(const QString& name) const;

    // Find a setting by relative path "Group/Sub/name"; nullptr if absent.
    Setting* findSetting(const QString& relpath) const;

    // Visit all settings recursively (depth first, Veusz order).
    template <typename F> void forEachSetting(F&& fn) const {
        for (const auto& c : m_children) {
            if (c->isGroup())
                static_cast<const SettingsGroup*>(c.get())->forEachSetting(fn);
            else
                fn(static_cast<Setting*>(c.get()));
        }
    }

private:
    const SpecNode* m_spec;
    std::vector<std::unique_ptr<SettingNode>> m_children;
};

// The values of a choice setting class (Veusz LineStyle._linestyles,
// utils.extfillstyles, ...), from the spec; empty if not a choice
const QVariantList& settingClassChoices(const QString& cls);

// Veusz Distance.isDist(): whether `text` is a distance ("1pt", "2cm", ...)
bool isDistance(const QString& text);

} // namespace feusz
