// SPDX-License-Identifier: GPL-3.0-or-later
// Editing the document's default styles (Veusz dialogs/stylesheet.py):
// the stylesheet's groups (default line and font, then each widget
// type), the settings of the one chosen, and saving and loading .vst files.
#pragma once

#include <QDialog>

class QListWidget;

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::app {

class PropertyEditor;

class StylesheetDialog : public QDialog {
    Q_OBJECT

public:
    explicit StylesheetDialog(Document* doc, QWidget* parent = nullptr);
    ~StylesheetDialog() override;

    // Veusz slotSaveStyleSheet() / loadStyleSheet(): empty on success,
    // else the problem
    QString saveTo(const QString& filename) const;
    // (`warning`: what a file that was loaded lost)
    QString loadFrom(const QString& filename, QString* warning = nullptr);

private:
    void showStyle();

    Document* m_doc;
    QListWidget* m_styles;
    PropertyEditor* m_properties;
    PropertyEditor* m_formatting;
};

} // namespace feusz::app
