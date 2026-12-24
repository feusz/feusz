// SPDX-License-Identifier: GPL-3.0-or-later
// The inputs of a plugin or an operation (Veusz plugins/field.py) as
// controls: those of the plugins' dialog and of the Analysis mode.
#pragma once

#include "core/expression.h"

#include <QVariantMap>
#include <QWidget>

#include <functional>
#include <vector>

namespace feusz {
class Document;
}

namespace feusz::app {

class PluginFields : public QWidget {
    Q_OBJECT

public:
    using Field = ExpressionEvaluator::PluginField;

    // with the defaults of `fields`. `currentWidget` gives the path of the
    // widget selected, "/" if it is not given
    PluginFields(Document* doc, const std::vector<Field>& fields, QWidget* parent = nullptr,
                 std::function<QString()> currentWidget = {});
    ~PluginFields() override;

    // by the names of the fields; throws feusz::Error for one that is not
    // valid
    QVariantMap values() const;
    // (fields not in `values`, and one being typed in, are left)
    void setValues(const QVariantMap& values);

signals:
    // the user finished changing one
    void edited();

private:
    struct Control;
    void watch(QWidget* control);
    bool typing(QWidget* control) const;

    Document* m_doc;
    std::function<QString()> m_currentWidget;
    std::vector<Control> m_controls;
    bool m_quiet = false;
};

} // namespace feusz::app
