// SPDX-License-Identifier: GPL-3.0-or-later
#include "valuemenu.h"

#include "core/document.h"
#include "core/parts.h"
#include "core/setting.h"

#include <QCoreApplication>
#include <QMenu>
#include <QStringList>

namespace feusz::app {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("ValueMenu", text); }

} // namespace

bool isLabelSetting(const Setting& setting) {
    static const QStringList names{QStringLiteral("label"), QStringLiteral("key"),
                                   QStringLiteral("title"), QStringLiteral("text")};
    // (or a text dataset: a label's own)
    const QString& cls = setting.spec().cls;
    return names.contains(setting.name()) &&
           (cls == QLatin1String("Str") || cls == QLatin1String("DatasetOrStr"));
}

void fillValueMenu(QMenu* menu, const Document& doc,
                   const std::function<void(const QString&)>& insert) {
    const auto add = [&](const QString& name, const QString& shown, const QString& expr) {
        QAction* a = menu->addAction(QStringLiteral("%1\t%2").arg(name, shown.left(60)));
        a->setData(expr);
        QObject::connect(a, &QAction::triggered, menu,
                         [insert, expr] { insert(QStringLiteral("%{{ %1 }}%").arg(expr)); });
    };
    for (const auto& [name, part] : doc.parts()) {
        const QString ref = partReference(name);
        if (const auto* v = std::get_if<Variable>(&part)) {
            const auto value = doc.variableValue(name);
            add(ref, value->ok ? variableText(*value, v->kind, v->format) : tr("(no value)"), ref);
        } else if (const auto* f = std::get_if<Function>(&part)) {
            add(tr("%1: equation").arg(ref), f->exprs.join(QStringLiteral(", ")),
                QStringLiteral("EQ(%1)").arg(ref));
            if (!f->params.empty())
                add(tr("%1: equation with the names").arg(ref), QString(),
                    QStringLiteral("EQ(%1, 'symbols')").arg(ref));
        } else {
            add(tr("%1: all results").arg(ref), std::get<Analysis>(part).kind,
                QStringLiteral("SUMMARY(%1)").arg(ref));
        }
    }
    if (menu->isEmpty())
        menu->addAction(tr("(there is no variable or function yet)"))->setEnabled(false);
}

} // namespace feusz::app
