// SPDX-License-Identifier: GPL-3.0-or-later
#include "ole/oleplot.h"

#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "render/emfwriter.h"
#include "render/painter.h"
#include "render/renderer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProcess>
#include <QRandomGenerator>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace feusz::ole {

QString newPlotText() {
    Document doc;
    loadCommandScript(doc, QStringLiteral("Add('page', name='page1')\n"
                                          "To('page1')\n"
                                          "Add('graph', name='graph1')\n"));
    return documentSaveText(doc);
}

OlePlot::OlePlot(QWidget* parent) : QWidget(parent), m_doc(std::make_unique<Document>()) {
    setDocument({});
}

OlePlot::~OlePlot() = default;

void OlePlot::setDocument(const QString& text, const QByteArray& presentation) {
    m_text = text.isEmpty() ? newPlotText() : text;
    m_presentation =
        !text.isEmpty() && isPresentableMetafile(presentation) ? presentation : QByteArray();
    const LoadResult r = loadCommandScript(*m_doc, m_text);
    m_error = r.ok ? QString() : r.error;
    update();
}

QSize OlePlot::sizeHint() const {
    const std::vector<const Widget*> pages = render::pages(*m_doc);
    if (pages.empty())
        return {400, 300};
    const QSizeF size = render::renderPage(*m_doc, *pages.front()).list.pageSize();
    return (size * logicalDpiX() / 72.0).toSize();
}

void OlePlot::paintPlot(QPainter& painter, const QRectF& area) const {
    painter.fillRect(area, Qt::white);
    const std::vector<const Widget*> pages = render::pages(*m_doc);
    if (!m_error.isEmpty() || pages.empty()) {
        painter.drawText(area, Qt::AlignCenter | Qt::TextWordWrap,
                         m_error.isEmpty() ? tr("Empty Feusz plot") : m_error);
        return;
    }
    const render::DisplayList list = render::renderPage(*m_doc, *pages.front()).list;
    const QSizeF size = list.pageSize();
    if (size.isEmpty())
        return;
    const double scale = std::min(area.width() / size.width(), area.height() / size.height());
    painter.save();
    painter.translate(area.center() - QPointF(size.width(), size.height()) * scale / 2);
    painter.scale(scale, scale);
    render::replay(list, painter);
    painter.restore();
}

void trace(const QString& text) {
    static const QString file =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("feusz_ole.log"));
    static const bool enabled = QFile::exists(file);
    if (!enabled)
        return;
    QFile log(file);
    if (log.open(QIODevice::Append | QIODevice::Text))
        log.write((QDateTime::currentDateTime().toString(Qt::ISODateWithMs) + QLatin1Char(' ') +
                   text + QLatin1Char('\n'))
                      .toUtf8());
}

QByteArray OlePlot::enhancedMetafile() const {
    if (!m_presentation.isEmpty())
        return m_presentation;
    const std::vector<const Widget*> pages = render::pages(*m_doc);
    if (!m_error.isEmpty() || pages.empty())
        return {};
    return render::writeEmf(render::renderPage(*m_doc, *pages.front()).list);
}

QSize OlePlot::pageExtent() const {
    if (!m_presentation.isEmpty()) {
        const SIZEL extent = metafileExtent(m_presentation);
        return {int(extent.cx), int(extent.cy)};
    }
    const std::vector<const Widget*> pages = render::pages(*m_doc);
    if (!m_error.isEmpty() || pages.empty())
        return {10000, 7500};
    const QSizeF size = render::pageSize(*m_doc, *pages.front());
    // (as writeEmf's frame)
    return {std::max(1, int(std::lround(size.width() * 2540 / 72))),
            std::max(1, int(std::lround(size.height() * 2540 / 72)))};
}

void OlePlot::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    paintPlot(painter, rect());
}

void OlePlot::mouseDoubleClickEvent(QMouseEvent* event) {
    if (edit())
        QProcess::startDetached(
            QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("feusz.exe")),
            editorArguments());
    event->accept();
}

bool OlePlot::edit() {
    if (m_server || m_link)
        return true;
    auto server = std::make_unique<QLocalServer>();
    // (this user's only; a name and key no one can guess)
    server->setSocketOptions(QLocalServer::UserAccessOption);
    QRandomGenerator* random = QRandomGenerator::system();
    const auto token = [random] {
        QByteArray bytes(16, Qt::Uninitialized);
        random->fillRange(reinterpret_cast<quint32*>(bytes.data()), 4);
        return QString::fromLatin1(bytes.toHex());
    };
    if (!server->listen(QStringLiteral("feusz-ole-") + token()))
        return false;
    m_key = token();
    connect(server.get(), &QLocalServer::newConnection, this, &OlePlot::accept);
    m_server = std::move(server);
    return true;
}

void OlePlot::accept() {
    while (QLocalSocket* socket = m_server ? m_server->nextPendingConnection() : nullptr) {
        // (one Feusz edits the plot: others are refused until it says who
        // it is, and then all. Until then it may not send much, nor may
        // many wait.)
        if (findChildren<EditChannel*>(Qt::FindDirectChildrenOnly).size() >= 8) {
            trace(QStringLiteral("edit link refused: too many"));
            socket->abort();
            socket->deleteLater();
            continue;
        }
        auto* link = new EditChannel(socket, this);
        link->setMessageLimit(4096);
        connect(link, &EditChannel::closed, this, [this, link] {
            trace(QStringLiteral("edit link closed"));
            if (link == m_link)
                m_link = nullptr;
            link->deleteLater();
        });
        connect(link, &EditChannel::received, this,
                [this, link](const EditMessage& message) { receive(link, message); });
    }
}

void OlePlot::receive(EditChannel* link, const EditMessage& message) {
    if (link != m_link) {
        if (message.type != EditMessage::Hello || message.text != m_key ||
            message.value != editLinkVersion || !m_server) {
            trace(QStringLiteral("edit link refused"));
            link->close();
            link->deleteLater();
            return;
        }
        trace(QStringLiteral("edit link opened"));
        m_link = link;
        link->setMessageLimit(maxEditMessageBytes);
        m_server.reset();
        link->send({EditMessage::Plot, m_text, {}, 0, m_hostName});
        return;
    }
    if (message.type != EditMessage::Save) {
        link->close();
        m_link = nullptr;
        link->deleteLater();
        return;
    }
    // What is kept must be read again (plan §6: a document this program
    // cannot read, as a Python program, is refused when loaded)
    OlePlot candidate;
    candidate.setDocument(message.text);
    QString refused;
    if (message.text.isEmpty())
        refused = tr("The plot is empty.");
    else if (!candidate.error().isEmpty())
        refused = tr("The plot cannot be embedded: %1").arg(candidate.error());
    trace(QStringLiteral("edit saved%1").arg(refused.isEmpty() ? QString() : " (refused)"));
    if (!refused.isEmpty()) {
        link->send({EditMessage::Saved, {}, {}, 0, refused});
        return;
    }
    const QString text = m_text;
    const QByteArray presentation = m_presentation;
    setDocument(message.text, message.presentation);
    // A host callback may close the edit link, or let go of the plot.
    const QPointer<OlePlot> self(this);
    if (m_text != text || m_presentation != presentation) {
        documentChanged();
        emit documentEdited();
        if (!self || link != m_link)
            return;
    }
    const bool saved = !m_hostSave || m_hostSave();
    if (self && link == m_link)
        link->send({EditMessage::Saved, {}, {}, saved ? 1u : 0u,
                    saved ? QString() : tr("The host did not confirm the save. Retry or save to a file.")});
}

void OlePlot::readPendingEdits() {
    if (m_link)
        m_link->readPending();
}

void OlePlot::endEdit() {
    m_server.reset();
    if (m_link) {
        m_link->close();
        m_link->deleteLater();
        m_link = nullptr;
    }
}

bool OlePlot::isLinked() const {
    return m_link && m_link->isOpen();
}

QStringList OlePlot::editorArguments() const {
    if (!m_server)
        return {};
    return {QStringLiteral("--ole-edit"), m_server->serverName(), QStringLiteral("--ole-key"),
            m_key};
}

} // namespace feusz::ole
