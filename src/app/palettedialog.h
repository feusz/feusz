// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, colour design §1.3.4) Editing a document's colours: its
// palettes (the colour theme "auto" takes from, and colormaps made from
// stops blended in a colour space), with previews as people with colour
// vision deficiencies see them, files of other programs and the user's
// library; and its named colours (Veusz' custom colors).
#pragma once

#include "render/palette.h"

#include <QDialog>

class QAbstractTableModel;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTableWidget;
class QToolButton;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class PaletteDialog : public QDialog {
    Q_OBJECT

public:
    explicit PaletteDialog(Document* doc, QWidget* parent = nullptr);

    // The folder of the user's library (one JSON file per palette)
    static QString libraryDir();

    // The palette shown ("theme" for the document's colour theme)
    QString current() const;
    void setCurrent(const QString& name);
    // Adds a palette to the document under a name not yet used (from
    // `name`); returns that name
    QString addPalette(const QString& name, const render::PaletteDef& def);
    // Adds the palettes of a file (importPalettes()); empty, or the problem
    QString importFile(const QString& filename);
    // Saves the palette shown to the library; empty, or the problem
    QString saveToLibrary();
    // The library's palettes, (name, file) by name
    static std::vector<std::pair<QString, QString>> libraryPalettes();

private:
    void refreshList();
    void showCurrent();
    void updatePreview();
    // The palette being edited, written to the document (one undo step)
    void commit(const render::PaletteDef& def);
    void rename(const QString& to);
    void removeCurrent();
    render::PaletteDef editedDef() const;
    QString uniqueName(const QString& base) const;

    Document* m_doc;
    render::PaletteDef m_def;
    bool m_updating = false;
    QListWidget* m_list;
    QComboBox* m_source;
    QToolButton* m_fromLibrary;
    QPushButton* m_remove;
    std::vector<QWidget*> m_onPalette; // (off when there is no palette)
    QLineEdit* m_name;
    QComboBox* m_kind;
    QComboBox* m_space;
    QTableWidget* m_stops;
    QDoubleSpinBox* m_start;
    QDoubleSpinBox* m_end;
    QComboBox* m_vision;
    QLabel* m_preview;
};

} // namespace feusz::app
