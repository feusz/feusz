// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Declarative specification of Veusz-compatible widget types and
// settings, loaded from the JSON produced by
// tools/spec_extract/extract_veusz_spec.py.

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <memory>
#include <optional>
#include <vector>

namespace feusz {

// One setting (leaf) of a widget's settings tree.
struct SettingSpec {
    QString name;
    QString cls;      // Veusz setting class, e.g. "Bool", "DistancePt"
    QString typeName; // Veusz setting typename, e.g. "bool"
    QString usertext;
    QString descr;
    bool formatting = false;
    bool hidden = false;
    bool readonly = false; // never saved (Veusz Setting.readonly)
    // added by Feusz (spec/feusz-extensions.json): Veusz has no such
    // setting, so it is saved only when not at its default
    bool feuszOnly = false;
    QVariant defaultValue;    // invalid if the default is a reference
    QString defaultRef;       // path of referenced setting, if any
    QVariantList choices;     // Veusz vallist (Choice-like settings)
    QStringList feuszChoices; // (those of them Feusz added: Veusz cannot read them)
    QVariant minval;
    QVariant maxval;
    // FloatSlider: page step and tick interval of its slider, and the value
    // of one slider position
    struct Slider {
        double step = 10;
        double tick = 50;
        double scale = 1;
    } slider;
    int dimensions = 0;      // DatasetExtended: dataset dimensions (0: any)
    QString datatype;        // Dataset settings: "numeric", "text", ... or "all"
    QString direction;       // Axis: "horizontal", "vertical", ... or "both"
    QStringList widgetTypes; // WidgetChoice: the types of widget it may name
    // State of a new setting when it differs from the default.
    std::optional<QVariant> initialValue;
    QString initialRef;
    // SettingBackwardCompat: path (relative to the parent group) of the
    // setting that values are forwarded to, and an optional translation
    // of the old values into new ones. Never saved.
    QString forward;
    QList<QPair<QVariant, QVariant>> translate;

    bool isBackwardCompat() const { return !forward.isEmpty(); }
};

// A default value or reference (one of the two is set).
struct DefaultSpec {
    QVariant value;
    QString ref;
};

// A node of the settings tree: either a setting or a group of settings.
struct SpecNode {
    bool isGroup = false;
    SettingSpec setting; // valid if !isGroup
    QString groupName;   // valid if isGroup
    QString groupClass;
    QString groupUsertext;
    QString groupPixmap;            // Veusz Settings.pixmap: the icon of its formatting tab
    std::vector<SpecNode> children; // valid if isGroup (ordered)

    const QString& name() const { return isGroup ? groupName : setting.name; }
};

struct DefaultChild {
    QString name;
    QString type;
};

struct WidgetTypeSpec {
    QString name; // Veusz typename, e.g. "xy"
    QString className;
    QString description;
    bool allowUserCreation = false;
    bool isPlotter = false;
    bool feuszOnly = false; // (a type of Feusz' own, not Veusz')
    QStringList allowedParents;
    SpecNode settings; // root settings group
    std::vector<DefaultChild> defaultChildren;
    // Defaults changed by Veusz Widget.addSettingsCompatLevel(), by level
    // and setting path relative to the widget.
    QHash<int, QHash<QString, DefaultSpec>> compatDefaults;

    // Effective default override for `relpath` at compatibility `level`,
    // or nullptr if the spec default applies.
    const DefaultSpec* compatDefault(const QString& relpath, int level) const;
};

struct CommandSpec {
    QString name;
    QString signature;
    QString doc;
};

class Spec {
public:
    // Parse a spec JSON document; throws feusz::Error on malformed input.
    static std::shared_ptr<const Spec> fromJson(const QByteArray& json);
    // The settings Feusz adds (a "feusz-spec-extensions" document), each
    // inserted after a named setting of a widget type; throws
    // feusz::Error on malformed input
    void addExtensions(const QByteArray& json);

    // The bundled Veusz 4.2.1 compatibility spec (loaded once).
    static std::shared_ptr<const Spec> veusz();

    QString veuszVersion() const { return m_veuszVersion; }
    const WidgetTypeSpec* widgetType(const QString& name) const;
    QStringList widgetTypeNames() const;
    const SpecNode& rootSettings() const { return m_rootSettings; }
    const QHash<QString, CommandSpec>& commands() const { return m_commands; }
    // Highest Veusz document compatibility level (Document.maxcompatlevel).
    int maxCompatLevel() const { return m_maxCompatLevel; }

    // Can a widget of type `child` be placed in a widget of type `parent`?
    bool isAllowedParent(const QString& child, const QString& parent) const;

private:
    QString m_veuszVersion;
    QHash<QString, WidgetTypeSpec> m_widgets;
    SpecNode m_rootSettings;
    QHash<QString, CommandSpec> m_commands;
    int m_maxCompatLevel = 0;
};

} // namespace feusz
