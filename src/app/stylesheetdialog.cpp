// SPDX-License-Identifier: GPL-3.0-or-later
#include "stylesheetdialog.h"

#include "recentfilesbutton.h"

#include "core/document.h"
#include "core/error.h"
#include "core/linkedfile.h"
#include "core/setting.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"
#include "icons.h"
#include "propertyeditor.h"
#include "translation.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QVBoxLayout>

namespace feusz::app {

StylesheetDialog::StylesheetDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc) {
    setObjectName(QStringLiteral("StylesheetDialog"));
    setWindowTitle(tr("Edit default styles"));
    resize(700, 500);

    // Veusz fillStyleList(): the stylesheet's groups
    m_styles = new QListWidget(this);
    m_styles->setObjectName(QStringLiteral("StylesList"));
    m_styles->setMinimumWidth(100);
    for (const auto& node : m_doc->root()->settings().children()) {
        if (!node->isGroup() || node->name() != QLatin1String("StyleSheet"))
            continue;
        for (const auto& style : static_cast<const SettingsGroup*>(node.get())->children()) {
            if (!style->isGroup())
                continue;
            const auto* g = static_cast<const SettingsGroup*>(style.get());
            auto* item = new QListWidgetItem(
                g->usertext().isEmpty() ? g->name() : specText(g->usertext()), m_styles);
            item->setData(Qt::UserRole, g->name());
            // Veusz StylesheetDialog: each with its group's icon
            if (!g->pixmap().isEmpty())
                item->setIcon(icon(g->pixmap()));
        }
    }

    m_properties = new PropertyEditor(m_doc, PropertyEditor::Mode::Properties, this);
    m_properties->setObjectName(QStringLiteral("StyleProperties"));
    m_formatting = new PropertyEditor(m_doc, PropertyEditor::Mode::Formatting, this);
    m_formatting->setObjectName(QStringLiteral("StyleFormatting"));
    auto* propertiesBox = new QGroupBox(tr("Properties"), this);
    (new QVBoxLayout(propertiesBox))->addWidget(m_properties);
    auto* formattingBox = new QGroupBox(tr("Formatting"), this);
    (new QVBoxLayout(formattingBox))->addWidget(m_formatting);
    auto* settings = new QSplitter(Qt::Vertical, this);
    settings->addWidget(propertiesBox);
    settings->addWidget(formattingBox);
    auto* split = new QSplitter(this);
    split->addWidget(m_styles);
    split->addWidget(settings);
    split->setStretchFactor(1, 1);

    connect(m_styles, &QListWidget::currentRowChanged, this, &StylesheetDialog::showStyle);
    m_styles->setCurrentRow(0);

    auto* save = new QPushButton(tr("Save…"), this);
    save->setToolTip(tr("Save stylesheet to a file"));
    auto* load = new QPushButton(tr("Load…"), this);
    load->setToolTip(tr("Load stylesheet from a file"));
    auto* recent = new RecentFilesButton(QStringLiteral("stylesheetdialog_recent"), this);
    connect(save, &QPushButton::clicked, this, [this, recent] {
        const QString f = QFileDialog::getSaveFileName(this, tr("Save stylesheet"), {},
                                                       tr("Veusz stylesheet (*.vst)"));
        if (f.isEmpty())
            return;
        if (const QString e = saveTo(f); !e.isEmpty())
            QMessageBox::critical(this, tr("Error - Feusz"),
                                  tr("Unable to save '%1'\n\n%2").arg(f, e));
        else
            recent->addFile(f);
    });
    const auto loadFile = [this, recent](const QString& f) {
        QString warning;
        if (const QString e = loadFrom(f, &warning); !e.isEmpty()) {
            QMessageBox::critical(this, tr("Error - Feusz"),
                                  tr("Unable to load '%1'\n\n%2").arg(f, e));
            return;
        }
        recent->addFile(f);
        if (!warning.isEmpty())
            QMessageBox::information(this, tr("Load stylesheet"),
                                     tr("%1 was loaded with the following limitations:\n\n%2")
                                         .arg(QFileInfo(f).fileName(), warning));
    };
    connect(load, &QPushButton::clicked, this, [this, loadFile] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Load stylesheet"), {},
                                                       tr("Veusz stylesheet (*.vst)"));
        if (!f.isEmpty())
            loadFile(f);
    });
    // Veusz recentButton: the files last saved or loaded here
    connect(recent, &RecentFilesButton::fileChosen, this, loadFile);
    // (Veusz: the close button is not a default, it would take the
    // enter key from the editors)
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(save);
    bottom->addWidget(load);
    bottom->addWidget(recent);
    bottom->addStretch();
    bottom->addWidget(buttons);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(split, 1);
    layout->addLayout(bottom);
}

StylesheetDialog::~StylesheetDialog() = default;

void StylesheetDialog::showStyle() {
    // Veusz slotStyleItemChanged()
    const QListWidgetItem* item = m_styles->currentItem();
    if (!item)
        return;
    const QString group = QStringLiteral("StyleSheet/") + item->data(Qt::UserRole).toString();
    const QString root = m_doc->root()->path();
    m_properties->setGroup(root, group);
    m_formatting->setGroup(root, group);
}

QString StylesheetDialog::saveTo(const QString& filename) const {
    QSaveFile f(filename);
    if (!f.open(QIODevice::WriteOnly))
        return f.errorString();
    f.write(styleSheetFileText(*m_doc).toUtf8());
    if (!f.commit())
        return f.errorString();
    return {};
}

QString StylesheetDialog::loadFrom(const QString& filename, QString* warning) {
    // Veusz OperationLoadStyleSheet: the file's commands run on the
    // document (only literal calls: a file is never run as Python here)
    try {
        const QString w = runCommandFile(*m_doc, filename, tr("load stylesheet"));
        if (warning)
            *warning = w;
    } catch (const Error& e) {
        return e.message();
    }
    return {};
}

} // namespace feusz::app
