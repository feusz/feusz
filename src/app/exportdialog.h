// SPDX-License-Identifier: GPL-3.0-or-later
// File > Export (Veusz dialogs/export.py ExportDialog): pages written to
// files in a format chosen, the current page, all of them or a list, in
// one file (PDF) or a file each named from a template.
#pragma once

#include <QColor>
#include <QDialog>

#include <vector>

class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace feusz {
class Document;
}

namespace feusz::app {

class ExportDialog : public QDialog {
    Q_OBJECT

public:
    // `name` with the extension of `format` ("jpg"), put in place of that of
    // another format; one that means the same ("jpeg") stays
    static QString nameForFormat(const QString& name, const QString& format);
    // `docFilename`: where the document is (its name and folder start the
    // file name); `currentPage`: the page shown (counted from 0)
    ExportDialog(Document* doc, const QString& docFilename, int currentPage,
                 QWidget* parent = nullptr);

    // the page shown has changed
    void setCurrentPage(int page) { m_currentPage = page; }

    // Veusz accept(): the pages exported; false (and the status says why)
    // if nothing was
    bool exportPages();
    QString status() const;

private:
    // Veusz formatClicked(), pageClicked(), updateSingleMulti()
    void formatChosen(const QString& format);
    void pagesChosen(const QString& pages);
    void updateSingleMulti(bool force = false);
    bool isMultiFile() const;
    void browse();
    void setBackground(const QString& name);
    // Veusz _checkAndExport(): may `filename` be written?
    bool mayWrite(const QString& filename);

    Document* m_doc;
    int m_currentPage;
    QString m_dirname, m_docname;
    QString m_format, m_pages;
    int m_multiFile = -1; // (Veusz _oldsinglemulti: unknown at first)
    QLineEdit* m_filename;
    QString m_allPages; // the page list made for all pages
    QButtonGroup* m_formatGroup;
    QToolButton* m_also; // (Feusz, Veusz #113) the formats also written
    QStringList alsoFormats() const;
    void updateAlso();
    QButtonGroup* m_pageGroup;
    QLineEdit* m_pageList;
    QCheckBox* m_multiPage;
    QCheckBox* m_overwrite;
    QComboBox* m_dpi;
    QLabel* m_dpiLabel;
    QCheckBox* m_antialias;
    QCheckBox* m_embed;
    QPushButton* m_background;
    QLabel* m_backgroundLabel;
    QString m_backgroundName;
    QSpinBox* m_quality;
    QLabel* m_qualityLabel;
    QLabel* m_status;
};

} // namespace feusz::app
