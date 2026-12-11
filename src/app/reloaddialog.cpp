// SPDX-License-Identifier: GPL-3.0-or-later
#include "reloaddialog.h"

#include "core/dataset.h"
#include "core/document.h"
#include "core/linkedfile.h"
#include "core/reload.h"
#include "importdialog.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace feusz::app {

ReloadDialog::ReloadDialog(Document* doc, QWidget* parent, const QSet<QString>* filenames)
    : QDialog(parent), m_doc(doc), m_timer(new QTimer(this)) {
    setObjectName(QStringLiteral("ReloadDialog"));
    setWindowTitle(tr("Reload data - Feusz"));
    if (filenames)
        m_filenames = *filenames;

    auto* label = new QLabel(tr("Results of reload data"), this);
    m_output = new QPlainTextEdit(this);
    m_output->setObjectName(QStringLiteral("Output"));
    m_output->setReadOnly(true);

    m_intervalCheck = new QCheckBox(tr("Reload if files change every"), this);
    m_intervalCheck->setObjectName(QStringLiteral("IntervalCheck"));
    m_interval = new QSpinBox(this);
    m_interval->setObjectName(QStringLiteral("IntervalTime"));
    m_interval->setSuffix(tr(" sec"));
    m_interval->setRange(1, 99999);
    m_interval->setValue(5);
    auto* intervalRow = new QHBoxLayout;
    intervalRow->addWidget(m_intervalCheck);
    intervalRow->addWidget(m_interval);
    intervalRow->addStretch();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton* again = buttons->addButton(tr("&Reload again"), QDialogButtonBox::ApplyRole);
    again->setObjectName(QStringLiteral("ReloadAgain"));
    again->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Close)->setDefault(true);
    connect(again, &QPushButton::clicked, this, &ReloadDialog::reload);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(m_output, 1);
    layout->addLayout(intervalRow);
    layout->addWidget(buttons);

    connect(m_intervalCheck, &QCheckBox::clicked, this, &ReloadDialog::intervalUpdate);
    connect(m_interval, &QSpinBox::valueChanged, this, &ReloadDialog::intervalUpdate);
    connect(m_timer, &QTimer::timeout, this, &ReloadDialog::reloadIfChanged);

    // Veusz: reloaded at once
    reload();
}

ReloadDialog::~ReloadDialog() = default;

ReloadDialog::FileStats ReloadDialog::statLinkedFiles() const {
    // Veusz statLinkedFiles(): (filename, modification time, size)
    FileStats out;
    for (const auto& link : linkedFiles(*m_doc, m_filenames ? &*m_filenames : nullptr)) {
        const QFileInfo info(link->filename());
        if (info.exists())
            out.emplace_back(link->filename(), info.lastModified().toMSecsSinceEpoch(),
                             info.size());
    }
    std::sort(out.begin(), out.end());
    return out;
}

void ReloadDialog::intervalUpdate() {
    if (m_intervalCheck->isChecked())
        m_timer->start(m_interval->value() * 1000);
    else
        m_timer->stop();
}

void ReloadDialog::reloadIfChanged() {
    FileStats now = statLinkedFiles();
    if (now != m_stats) {
        m_stats = std::move(now);
        reload();
    }
}

void ReloadDialog::reload() {
    QStringList lines;
    // (Veusz notes the files only when it reloads for a change, so
    // reloads again after "Reload again")
    m_stats = statLinkedFiles();
    const ReloadResult r = reloadLinkedDatasets(*m_doc, m_filenames ? &*m_filenames : nullptr);
    // (Veusz logs these to its console)
    for (const QString& p : r.problems)
        lines << tr("Error reading file: %1").arg(p);
    if (!r.read.isEmpty())
        lines << tr("Reloaded (%1)").arg(m_count++);
    for (auto it = r.errors.cbegin(); it != r.errors.cend(); ++it)
        if (it.value())
            lines << tr("%1 conversions failed for dataset \"%2\"").arg(it.value()).arg(it.key());

    // the datasets read, by file
    QMap<QString, QStringList> byFile;
    for (const QString& name : r.read) {
        const auto it = m_doc->datasets().find(name);
        if (it != m_doc->datasets().end() && it->second.link)
            byFile[it->second.link->filename()] << name;
    }
    for (auto it = byFile.cbegin(); it != byFile.cend(); ++it) {
        lines << QString();
        lines << tr("Linked to %1").arg(it.key());
        for (const QString& name : it.value())
            lines << QStringLiteral(" %1: %2").arg(name,
                                                   datasetDescription(*m_doc->evaluated(name)));
    }
    if (r.read.isEmpty())
        lines << tr("Nothing to do. No linked datasets.");
    m_output->setPlainText(lines.join(QLatin1Char('\n')));
}

} // namespace feusz::app
