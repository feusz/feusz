// SPDX-License-Identifier: GPL-3.0-or-later
// Dataset plugins from the Data > Operations menu and tools plugins from
// the Tools menu (Veusz dialogs/plugin.py): a dialog with a control for
// each input field of a plugin, which makes the plugin's datasets (and
// re-edits them) or changes the document.
#pragma once

#include "core/expression.h"

#include <QDialog>
#include <QVariantMap>

#include <functional>
#include <vector>

class QLabel;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class PluginFields;

class PluginDialog : public QDialog {
    Q_OBJECT

public:
    using Info = ExpressionEvaluator::PluginInfo;
    enum class Kind { Dataset, Tools };

    // `currentWidget` gives the path of the widget selected (Veusz
    // "currentwidget"), "/" if none is given
    PluginDialog(Document* doc, Info plugin, QWidget* parent = nullptr, Kind kind = Kind::Dataset,
                 std::function<QString()> currentWidget = {});
    ~PluginDialog() override;

    const QString& pluginName() const { return m_plugin.name; }
    Kind kind() const { return m_kind; }

    // The plugins, read once (empty, with `error` set, without Python)
    static const std::vector<Info>& plugins(QString* error = nullptr, Kind kind = Kind::Dataset);
    static const Info* plugin(const QString& name, Kind kind = Kind::Dataset);

    // Veusz reEditDataset(): the fields of the plugin call that made
    // `name`; false for datasets not made by this plugin
    bool reEdit(const QString& name);
    // the name of the plugin that made dataset `name`, or empty
    static QString pluginOf(const Document& doc, const QString& name);

    // Veusz runPlugin(): runs `plugin` with `fields`, showing problems in
    // a message box; the status text ("Created datasets: ...", "Done") or
    // empty. Tools plugins are given "currentwidget" in `fields`.
    static QString run(QWidget* window, Document& doc, const QString& plugin,
                       const QVariantMap& fields, Kind kind = Kind::Dataset);

signals:
    // (Feusz, plan §7.6) an operation of the Analysis mode with what is
    // chosen here, in place of datasets of their own
    void operationRequested(const QString& kind, const QVariantMap& settings);

private:
    void makeOperation();
    void addFields();
    void apply();

    QString currentWidgetPath() const;

    Document* m_doc;
    Info m_plugin;
    Kind m_kind;
    std::function<QString()> m_currentWidget;
    QWidget* m_fieldBox;
    PluginFields* m_fields = nullptr;
    QLabel* m_status;
};

} // namespace feusz::app
