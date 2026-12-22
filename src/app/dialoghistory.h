// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' History* widgets (qtwidgets/history*.py) for any dialog: its
// boxes get back what they held when it was last closed. An editable
// combo box also lists the entries used before (Veusz HistoryCombo, 50
// of them); a list to choose from, a check box and a spin box keep their
// value (HistoryValueCombo, HistoryCheck, HistorySpinBox). Kept in the
// preferences as "<dialog>_<box>_History<kind>", <box> being the box's
// object name, prefixed by its tab's if `scope` is given.
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <vector>

class QCheckBox;
class QComboBox;
class QDialog;
class QSpinBox;
class QWidget;

namespace feusz::app {

class DialogHistory : public QObject {
    Q_OBJECT

public:
    // loads when `dialog` is first shown, saves when it is hidden
    explicit DialogHistory(QDialog* dialog);

    // `scope`: a name for boxes of the same name in different tabs
    void add(QComboBox* box, const QString& scope = {});
    // (Feusz) an editable box whose text only is kept, not its entries
    // (they are made from the document: Import's Folder)
    void addText(QComboBox* box, const QString& scope = {});
    void add(QCheckBox* box, const QString& scope = {});
    void add(QSpinBox* box, const QString& scope = {});
    // every combo, check and spin box with an object name under `parent`
    void addAll(QWidget* parent, const QString& scope = {});

    // An editable box's text put first in its history now (Veusz
    // replaceAndAddHistory(), for a file chosen by browsing)
    static void addToHistory(QComboBox* box, const QString& text);

    void load();
    void save();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Entry {
        QPointer<QWidget> box;
        QString key;
        bool textOnly = false;
    };
    QString key(QWidget* box, const QString& scope, const char* kind) const;

    QDialog* m_dialog;
    std::vector<Entry> m_entries;
    bool m_loaded = false;
};

} // namespace feusz::app
