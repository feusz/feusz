// SPDX-License-Identifier: GPL-3.0-or-later
#include "plugindialog.h"

#include "pluginfields.h"
#include "datasetpicker.h"

#include "core/commandinterface.h"
#include "core/derived.h"
#include "core/document.h"
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/setting.h"
#include "core/simpleread.h"
#include "core/widget.h"
#include "render/colormap.h"
#include "render/style.h"
#include "settingicons.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <functional>
#include <limits>

namespace feusz::app {

PluginDialog::PluginDialog(Document* doc, Info plugin, QWidget* parent, Kind kind,
                           std::function<QString()> currentWidget)
    : QDialog(parent), m_doc(doc), m_plugin(std::move(plugin)), m_kind(kind),
      m_currentWidget(std::move(currentWidget)) {
    setObjectName(QStringLiteral("PluginDialog"));
    setWindowTitle(m_plugin.menu.join(QStringLiteral(": ")));

    QString descr = m_plugin.descriptionFull;
    if (!m_plugin.author.isEmpty())
        descr += QStringLiteral("\n ") + tr("Author: %1").arg(m_plugin.author);
    auto* description = new QLabel(descr, this);
    description->setObjectName(QStringLiteral("Description"));
    description->setWordWrap(true);

    auto* group = new QGroupBox(tr("Fields"), this);
    m_fieldBox = group;
    new QVBoxLayout(group);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("Status"));
    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Apply | QDialogButtonBox::Reset | QDialogButtonBox::Close, this);
    QPushButton* reset = buttons->button(QDialogButtonBox::Reset);
    reset->setAutoDefault(false);
    reset->setDefault(false);
    connect(reset, &QPushButton::clicked, this, &PluginDialog::addFields);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            &PluginDialog::apply);
    if (m_kind == Kind::Dataset) {
        QPushButton* operation = buttons->addButton(tr("As operation"), QDialogButtonBox::ActionRole);
        operation->setObjectName(QStringLiteral("AsOperation"));
        operation->setAutoDefault(false);
        operation->setToolTip(tr("Make an operation of the Analysis mode instead"));
        connect(operation, &QPushButton::clicked, this, &PluginDialog::makeOperation);
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(description);
    layout->addWidget(group);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    addFields();
}

PluginDialog::~PluginDialog() = default;

QString PluginDialog::currentWidgetPath() const {
    return m_currentWidget ? m_currentWidget() : QStringLiteral("/");
}

void PluginDialog::addFields() {
    // Veusz addFields(): controls set to the defaults, replacing any
    delete m_fields;
    m_fields = new PluginFields(m_doc, m_plugin.fields, m_fieldBox,
                                [this] { return currentWidgetPath(); });
    m_fieldBox->layout()->addWidget(m_fields);
}

const std::vector<PluginDialog::Info>& PluginDialog::plugins(QString* error, Kind kind) {
    struct Cache {
        std::vector<Info> list;
        QString problem;
        bool loaded = false;
    };
    static Cache caches[2];
    Cache& c = caches[kind == Kind::Tools ? 1 : 0];
    if (!c.loaded) {
        if (ExpressionEvaluator* evaluator = expressionEvaluator()) {
            try {
                // (one that cannot be used does not take the others with it)
                QStringList problems;
                for (auto& p :
                     kind == Kind::Tools ? evaluator->toolsPlugins() : evaluator->datasetPlugins()) {
                    if (p.problem.isEmpty())
                        c.list.push_back(std::move(p));
                    else
                        problems << QStringLiteral("%1: %2").arg(p.name, p.problem);
                }
                c.problem = problems.join(QStringLiteral("; "));
                c.loaded = true;
            } catch (const Error& e) {
                c.problem = e.message();
            }
        } else {
            c.problem = kind == Kind::Tools
                            ? tr("Tools plugins need Python, which this build of Feusz does "
                                 "not have")
                            : tr("Dataset plugins need Python, which this build of Feusz does "
                                 "not have");
        }
    }
    if (error)
        *error = c.problem;
    return c.list;
}

const PluginDialog::Info* PluginDialog::plugin(const QString& name, Kind kind) {
    for (const Info& i : plugins(nullptr, kind))
        if (i.name == name)
            return &i;
    return nullptr;
}

QString PluginDialog::pluginOf(const Document& doc, const QString& name) {
    const auto* o = dynamic_cast<const DatasetPluginOutput*>(doc.dataset(name).get());
    return o ? o->call().plugin : QString();
}

bool PluginDialog::reEdit(const QString& name) {
    // Veusz reEditDataset()
    const auto* o = dynamic_cast<const DatasetPluginOutput*>(m_doc->dataset(name).get());
    if (!o || o->call().plugin != m_plugin.name)
        return false;
    m_fields->setValues(o->call().fields);
    return true;
}

QString PluginDialog::run(QWidget* window, Document& doc, const QString& plugin,
                          const QVariantMap& fields, Kind kind) {
    // Veusz runPlugin(): the outputs evaluated before they are kept (Veusz
    // applies the operation, then validates it and undoes it on failure)
    const QString title = tr("Error in %1").arg(plugin);
    ExpressionEvaluator* evaluator = expressionEvaluator();
    if (!evaluator) {
        QMessageBox::warning(window, title,
                             tr("Plugins need Python, which this build of Feusz does not have"));
        return {};
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    struct Restore {
        ~Restore() { QApplication::restoreOverrideCursor(); }
    } restore;
    if (kind == Kind::Tools) {
        // Veusz OperationToolsPlugin: one undoable step, undone on a problem
        try {
            const QStringList warnings = evaluator->toolsPlugin(doc, plugin, fields);
            if (!warnings.isEmpty())
                QMessageBox::warning(window, title, warnings.join(QLatin1Char('\n')));
            return tr("Done");
        } catch (const Error& e) {
            QMessageBox::warning(window, title, e.message());
        }
        return {};
    }
    try {
        QStringList log;
        const auto result = evaluator->datasetPlugin(doc, plugin, fields, true, log);
        if (!log.isEmpty()) {
            QMessageBox::warning(window, title, log.join(QLatin1Char('\n')));
            return {};
        }
        CommandInterface ci(doc);
        ci.DatasetPlugin(plugin, fields, {});
        QStringList names;
        for (const auto& o : result.outputs)
            names << o.name;
        return tr("Created datasets: ") + names.join(QStringLiteral(", "));
    } catch (const Error& e) {
        QMessageBox::warning(window, title, e.message());
    }
    return {};
}

void PluginDialog::makeOperation() {
    try {
        emit operationRequested(m_plugin.name, m_fields->values());
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Error in %1").arg(m_plugin.name), e.message());
        return;
    }
    close();
}

void PluginDialog::apply() {
    // Veusz slotApply()
    QVariantMap fields;
    if (m_kind == Kind::Tools)
        fields.insert(QStringLiteral("currentwidget"), currentWidgetPath());
    try {
        fields.insert(m_fields->values());
    } catch (const Error& e) {
        QMessageBox::warning(this, tr("Error in %1").arg(m_plugin.name), e.message());
        return;
    }
    m_status->setText(run(this, *m_doc, m_plugin.name, fields, m_kind));
    QTimer::singleShot(3000, m_status, &QLabel::clear);
}

} // namespace feusz::app
