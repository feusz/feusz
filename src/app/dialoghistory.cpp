// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/dialoghistory.h"

#include "core/error.h"
#include "core/preferences.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QLineEdit>
#include <QSpinBox>

namespace feusz::app {

DialogHistory::DialogHistory(QDialog* dialog) : QObject(dialog), m_dialog(dialog) {
    dialog->installEventFilter(this);
}

QString DialogHistory::key(QWidget* box, const QString& scope, const char* kind) const {
    const QString name =
        scope.isEmpty() ? box->objectName() : scope + QLatin1Char('.') + box->objectName();
    return QStringLiteral("%1_%2_History%3")
        .arg(m_dialog->objectName(), name, QLatin1String(kind));
}

void DialogHistory::add(QComboBox* box, const QString& scope) {
    m_entries.push_back({box, key(box, scope, box->isEditable() ? "Combo" : "ValueCombo")});
}

void DialogHistory::addText(QComboBox* box, const QString& scope) {
    m_entries.push_back({box, key(box, scope, "ValueCombo"), true});
}

void DialogHistory::add(QCheckBox* box, const QString& scope) {
    m_entries.push_back({box, key(box, scope, "Check")});
}

void DialogHistory::add(QSpinBox* box, const QString& scope) {
    m_entries.push_back({box, key(box, scope, "SpinBox")});
}

void DialogHistory::addAll(QWidget* parent, const QString& scope) {
    // (the boxes directly in `parent`'s tree, by their names)
    for (QComboBox* c : parent->findChildren<QComboBox*>())
        if (!c->objectName().isEmpty())
            add(c, scope);
    for (QCheckBox* c : parent->findChildren<QCheckBox*>())
        if (!c->objectName().isEmpty())
            add(c, scope);
    for (QSpinBox* s : parent->findChildren<QSpinBox*>())
        if (!s->objectName().isEmpty())
            add(s, scope);
}

void DialogHistory::addToHistory(QComboBox* box, const QString& text) {
    // Veusz replaceAndAddHistory()
    if (const int i = box->findText(text); i >= 0)
        box->removeItem(i);
    box->insertItem(0, text);
    box->setCurrentIndex(0);
    box->setEditText(text);
}

void DialogHistory::load() {
    m_loaded = true;
    const Preferences& prefs = Preferences::instance();
    for (const Entry& e : m_entries) {
        if (!e.box || !prefs.isSet(e.key))
            continue; // (the box's own default)
        const QVariant v = prefs.value(e.key);
        if (auto* combo = qobject_cast<QComboBox*>(e.box.data())) {
            if (e.textOnly) {
                combo->setEditText(v.toString());
            } else if (combo->isEditable()) {
                // Veusz HistoryCombo.loadHistory(): the entries used, the
                // last first; (Feusz) then the box's own choices not among
                // them
                const QStringList history = v.toStringList();
                if (history.isEmpty())
                    continue;
                QStringList items = history;
                for (int i = 0; i < combo->count(); ++i)
                    if (!items.contains(combo->itemText(i)))
                        items << combo->itemText(i);
                combo->clear();
                combo->addItems(items);
                combo->setCurrentIndex(0);
                combo->setEditText(history.front());
            } else if (const int i = combo->findText(v.toString()); i >= 0) {
                combo->setCurrentIndex(i);
            }
        } else if (auto* check = qobject_cast<QCheckBox*>(e.box.data())) {
            check->setChecked(v.toBool());
        } else if (auto* spin = qobject_cast<QSpinBox*>(e.box.data())) {
            spin->setValue(v.toInt());
        }
    }
}

void DialogHistory::save() {
    if (!m_loaded)
        return;
    QVariantMap values;
    for (const Entry& e : m_entries) {
        if (!e.box)
            continue;
        if (auto* combo = qobject_cast<QComboBox*>(e.box.data())) {
            if (combo->isEditable() && !e.textOnly) {
                // Veusz HistoryCombo.saveHistory(): the text first, then
                // the entries, once each
                QStringList history{combo->currentText()};
                for (int i = 0; i < combo->count(); ++i)
                    if (!history.contains(combo->itemText(i)))
                        history << combo->itemText(i);
                values.insert(e.key, history.mid(0, 50));
            } else {
                values.insert(e.key, combo->currentText());
            }
        } else if (auto* check = qobject_cast<QCheckBox*>(e.box.data())) {
            values.insert(e.key, check->isChecked());
        } else if (auto* spin = qobject_cast<QSpinBox*>(e.box.data())) {
            values.insert(e.key, spin->value());
        }
    }
    try {
        Preferences::instance().setValues(values);
    } catch (const Error&) {
        // (a box named so that it cannot be kept: nothing to remember)
    }
}

bool DialogHistory::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_dialog) {
        if (event->type() == QEvent::Show && !m_loaded)
            load();
        else if (event->type() == QEvent::Hide)
            save();
    }
    return QObject::eventFilter(watched, event);
}

} // namespace feusz::app
