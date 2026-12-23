// SPDX-License-Identifier: GPL-3.0-or-later
// Editing a document's custom definitions (Veusz dialogs/custom.py):
// constants and functions, imports, colors (the colour theme's too,
// theme1, theme2, …: the automatic colours) and colormaps, each a table
// with an empty last row for new entries; saved to and loaded from files.
#pragma once

#include "core/customs.h"

#include <QDialog>

#include <array>

class QAbstractTableModel;
class QTabWidget;
class QTableView;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class CustomItemModel;

// The table of one kind of custom definition (an empty last row for new
// entries), each change one undo step; removeCustomRow() removes a row
QAbstractTableModel* makeCustomModel(Document* doc, CustomKind kind, QObject* parent);
bool removeCustomRow(QAbstractTableModel* model, int row);

class CustomDialog : public QDialog {
    Q_OBJECT

public:
    explicit CustomDialog(Document* doc, QWidget* parent = nullptr);
    ~CustomDialog() override;

    // Veusz slotSave() / loadFile(): empty on success, else the problem
    QString saveTo(const QString& filename) const;
    // (`warning`: what a file that was loaded lost)
    QString loadFrom(const QString& filename, QString* warning = nullptr);

private:
    // the table of the tab shown
    QTableView* currentView() const;
    CustomItemModel* currentModel() const;
    void remove();
    void move(int direction);

    Document* m_doc;
    QTabWidget* m_tabs;
    std::array<QTableView*, 4> m_views{};
    std::array<CustomItemModel*, 4> m_models{};
};

} // namespace feusz::app
