// SPDX-License-Identifier: GPL-3.0-or-later
// Editing a document's custom definitions (Veusz dialogs/custom.py):
// constants and functions, imports, colors and colormaps, each a table
// with an empty last row for new entries; saved to and loaded from files.
#pragma once

#include <QDialog>

#include <array>

class QTabWidget;
class QTableView;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class CustomItemModel;

class CustomDialog : public QDialog {
    Q_OBJECT

public:
    explicit CustomDialog(Document* doc, QWidget* parent = nullptr);
    ~CustomDialog() override;

    // Veusz slotSave() / loadFile(): empty on success, else the problem
    QString saveTo(const QString& filename) const;
    QString loadFrom(const QString& filename);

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
