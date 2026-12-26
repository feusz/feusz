// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QTabWidget>
#include <QTextEdit>
#include <QTreeWidget>

#include <functional>
#include <memory>
#include <vector>

class QComboBox;
class QLineEdit;
class QMenu;
class QToolButton;

namespace feusz {
class Document;
class Setting;
class SettingsGroup;
class Widget;
struct SettingSpec;
} // namespace feusz

namespace feusz::render {
class DocColors;
}

namespace feusz::app {

// Editor for the settings of one widget (Veusz "Properties" and
// "Formatting" panels). In Properties mode it lists the widget's
// non-formatting settings; in Formatting mode the formatting settings
// and setting groups (Line, Fill, Label, ...), or one tab of them
// (setTab(), in FormattingTabs).

// Veusz Settings setnsmode "groupedsetting": a group shown among the
// properties as its first setting, the others under it (only DataColor,
// setting/collections.py, has it), not as a formatting tab
bool isGroupedSettings(const SettingsGroup& group);
// A text box for several lines that tells when it loses the focus
class MultiLineEdit : public QTextEdit {
    Q_OBJECT

public:
    using QTextEdit::QTextEdit;

signals:
    void focusLost();

protected:
    void focusOutEvent(QFocusEvent* event) override;
};

class PropertyEditor : public QTreeWidget {
    Q_OBJECT

public:
    enum class Mode { Properties, Formatting };

    PropertyEditor(Document* doc, Mode mode, QWidget* parent = nullptr);
    ~PropertyEditor() override;

    // Path of the widget being edited ("" for none).
    void setWidgetPath(const QString& path);
    // Several widgets edited together (Veusz SettingsProxyMulti): the
    // settings and groups all of them have, shown as the first has them;
    // a change is made to each (one undo step, "change settings").
    void setWidgetPaths(const QStringList& paths);
    // Edit only the settings group `group` ("StyleSheet/xy": a path of
    // group names) of the widget at `path` (Veusz SettingsProxySingle,
    // as the stylesheet dialog uses); an empty group is the whole widget.
    void setGroup(const QString& path, const QString& group);
    // Veusz TabbedFormatting.slotCurrentChanged(): one formatting tab of
    // the widgets at `paths`, under a title (with an eye for its hide
    // setting): the formatting settings of the widget itself for "" (Veusz
    // "Main"), else all the settings of group `group`
    void setTab(const QStringList& paths, const QString& group);

    // Veusz SettingLabel.settingMenu(): the menu of the setting at
    // `settingPath` (the caller owns it): reset to default, copy to
    // other widgets, use as the default style, unlink. Shown by a click
    // on the setting's name, Space or the context menu.
    QMenu* settingMenu(const QString& settingPath);

    // The editor in a value cell (`cell`, as itemWidget() gives it): the
    // cell itself, or the editor beside its buttons
    static QWidget* valueEditor(QWidget* cell);

signals:
    void errorMessage(const QString& msg);
    // Feusz (dataset_editor.md §4): a dataset setting's "→" clicked:
    // datasets `names` to show in the Data mode (none if it names none)
    void showDataRequested(const QStringList& names);
    // (Feusz) a widget to select, such as the binding setting a setting
    void widgetRequested(const QString& path);
    // (Feusz, plan §7.6) a part of the document to show in its mode
    void partRequested(const QString& name);

protected:
    // (PR #840) Ctrl+B, I and U in the text editors
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    // Veusz widget actions: a button for each (the fit's Fit function)
    void addActions(const Widget& w);
    // (Feusz) the action `name` of the widgets `paths` run on a worker, if
    // each has a registered operation (WidgetActionOperation): false if not
    bool runActionInBackground(const QString& name, const QStringList& paths);
    void addGroup(QTreeWidgetItem* parentItem, const SettingsGroup& group);
    QTreeWidgetItem* addSetting(QTreeWidgetItem* parentItem, Setting* s);
    // Veusz PropertyList._addGroupedSettingsControl(): the group's first
    // setting, the others under it (collapsed)
    void addGroupedSetting(QTreeWidgetItem* parentItem, const SettingsGroup& group);
    // Veusz PropertyList.updateProperties(title=...) and VisibilityButton
    void addTitle(const Widget& w, const SettingsGroup& group);
    // Veusz SettingsProxyMulti.multivalued(): the widgets edited differ
    bool multivalued(const Setting& s) const;
    QWidget* makeEditor(Setting* s);
    QWidget* sliderEditor(const QString& path, const SettingSpec& sp, const QString& text);
    QWidget* multiLineEditor(const QString& path, const QString& text, bool wrap);
    // Veusz controls String: the text, and a button for a larger editor
    QWidget* stringEditor(const QString& path, const SettingSpec& sp, const QString& text);
    // `editor` with a "…" button for editing its text (current()) in a
    // larger popup
    QWidget* withTextBox(const QString& path, QWidget* editor, std::function<QString()> current,
                         bool readOnly);
    // Veusz controls LineSet and FillSet: a row for each line or fill
    QWidget* styleSetEditor(const QString& path, const Setting& s);
    // Veusz controls Datasets and Strings: a row for each item
    // `combo` (a dataset setting's) with a "→" button for the Data mode
    QWidget* withDataButton(QComboBox* combo);
    QWidget* listEditor(const QString& path, const SettingSpec& sp, const QStringList& values);
    // a new value for the setting, of each widget edited (one step)
    void commitTyped(const QString& settingPath, QLineEdit* edit);
    void commitValue(const QString& settingPath, const QVariant& value);
    // Veusz controls Filename: the name, and a button to browse for a file
    QWidget* filenameEditor(const QString& path, const SettingSpec& sp, const QString& text);
    // Veusz setting/controls.py Color: a list of the document's colours
    // and a button for any colour
    QWidget* colorEditor(const QString& path, const QString& text);
    QWidget* seriesPaletteEditor(const QString& path, const QString& text);
    bool hiddenByColorMode(const Setting& s) const;
    // Veusz BoolSwitch and ChoiceSwitch: a setting that does nothing for
    // what another one is set to
    bool hiddenBySwitch(const Setting& s) const;
    // (Feusz, knowledge.md §3.3) a fill is of one kind, chosen first; only
    // what that kind uses is shown after it
    enum class FillKind { Color, Gradient, Pattern };
    void addFillKind(QTreeWidgetItem* parentItem, const SettingsGroup& fill);
    void setFillKind(const QString& stylePath, FillKind kind);
    QWidget* gradientEditor(const Setting& s);
    void applyToOtherParts(const QString& settingPath);
    // (Feusz, colour design §1) the mode of a colour setting: a fixed
    // colour, the series' palette ("auto"), or the element's colour map
    // of the points' values
    enum class ColorMode { Fixed, Series, Points };
    QToolButton* colorModeButton(const QString& path, ColorMode& mode, Setting*& other);
    void setColorMode(const QString& path, ColorMode mode);
    // an editable list (Veusz controls Choice with free text)
    // (`made`: a combo box of its own to use, e.g. a DatasetPicker)
    QComboBox* textCombo(const QString& path, const QStringList& items, const QString& text,
                         QComboBox* made = nullptr);
    // Veusz controls Dataset: the datasets a setting may name
    // (Feusz, dataset hierarchy H3) those in the widget's data scope,
    // named relative to it
    QStringList datasetNames(const SettingSpec& spec) const;
    // the effective data scope of the widget edited ("" the top level)
    QString dataScope() const;
    // its parent's: the one its own dataScope is relative to
    QString parentDataScope() const;
    // the editor of a dataScope setting: the folders
    QWidget* dataScopeEditor(const QString& path, const QString& text);
    // a warning on `combo` if `text`, a dataset's name, names none in the
    // data scope
    void markMissingDataset(QComboBox* combo, const QString& text, bool nameOnly) const;
    // textCombo() of the datasets for a setting: (Feusz, dataset hierarchy
    // H4) a DatasetPicker, its tree from the data scope
    QComboBox* datasetCombo(const QString& path, const SettingSpec& spec, const QString& text);
    // (Feusz) for setting `setting` of a widget of type `type`: an
    // expression typed, or a function of the Functions mode that such a
    // widget can draw, with the other settings it needs
    QWidget* functionCombo(const QString& path, const QString& type, const QString& setting,
                           const QString& text);
    // (Veusz #758) setting `settingPath` of the widgets edited set to
    // `values` in turn: the n-th widget (the current first) the n-th
    // value, from the first again if fewer; one undo step
    void commitInTurn(const QString& settingPath, const QStringList& values);
    // (Feusz, colour design §2) a binding of this setting of the widgets
    // edited made (and asked for); the setting taken out of its binding
    void bindSetting(const QString& settingPath);
    void unbindSetting(const QString& settingPath);
    // Veusz controls Distance: the distance `text` in other units
    static QStringList distanceChoices(const QString& text, bool allowAuto, bool physical);
    // Veusz controls Axis: names of the axes up the tree from `s`
    QStringList axisNames(const Setting& s) const;
    void commit(const QString& settingPath, const QString& text);
    // the same setting of the other widgets edited (`settingPath` is the
    // first's); empty if only one is
    QStringList otherSettingPaths(const QString& settingPath) const;
    // do all the other widgets have the setting or group at `relPath`
    // (relative to the widget, of class `cls` for a setting)?
    bool othersHave(const QString& relPath, const QString* cls) const;
    void resetToDefault(const QString& settingPath);
    // (Feusz, plan §7.6, D33) the setting (of each widget edited) follows
    // expression `expr`, or keeps the value it had from one
    void followExpression(const QString& settingPath, const QString& expr);
    void stopFollowing(const QString& settingPath);
    QWidget* expressionEditor(const QString& path, const QString& text);
    void showContextMenu(const QPoint& pos);
    void keyPressEvent(QKeyEvent* event) override;

    Document* m_doc;
    Mode m_mode;
    QString m_widgetPath;
    QStringList m_others; // the other widgets edited with it
    QString m_group;
    bool m_tabbed = false;                       // (setTab())
    QStringList m_expanded;                      // relative group paths kept open across rebuilds
    std::unique_ptr<render::DocColors> m_colors; // the document's, per rebuild
};

// Veusz TabbedFormatting and FormatDock: the formatting of the widgets
// selected in tabs, one for the widget's own formatting settings
// ("Main") and one for each of its groups, shown by icon (greyed while
// the group is hidden) with the group's name as tip. A tab's editor is
// made when the tab is first shown.
class FormattingTabs : public QTabWidget {
    Q_OBJECT

public:
    explicit FormattingTabs(Document* doc, QWidget* parent = nullptr);

    // as PropertyEditor::setWidgetPaths(); the tab of the same group
    // stays shown
    void setWidgetPaths(const QStringList& paths);
    // the group of each tab ("" for Main)
    QStringList groups() const { return m_groups; }
    // the tab of group `group` shown (false if there is none)
    bool showGroup(const QString& group);
    // the editor of the tab shown
    PropertyEditor* currentEditor() const;

signals:
    void errorMessage(const QString& msg);
    void showDataRequested(const QStringList& names);
    void widgetRequested(const QString& path);
    // (Feusz, plan §7.6) a part of the document to show in its mode
    void partRequested(const QString& name);

private:
    void loadTab(int index);
    void updateIcons();

    Document* m_doc;
    QStringList m_paths;
    QStringList m_groups;
    std::vector<PropertyEditor*> m_editors; // (null until shown)
};

} // namespace feusz::app
