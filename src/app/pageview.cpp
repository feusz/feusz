// SPDX-License-Identifier: GPL-3.0-or-later
#include "pageview.h"

#include "core/clipboard.h"
#include "core/dates.h"
#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/operations.h"
#include "core/preferences.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/controls.h"
#include "render/painter.h"
#include "render/renderer.h"
#include "render/style.h"
#include "uicolors.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QScrollBar>
#include <QStyle>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

namespace feusz::app {

PageView::PageView(Document* doc, QWidget* parent) : QWidget(parent), m_doc(doc) {
    setAutoFillBackground(true);
    setBackgroundRole(QPalette::Mid);
    setMouseTracking(true);         // (for the cursors over handles)
    setFocusPolicy(Qt::ClickFocus); // (keys move the data picker)
    m_scrollTimer = new QTimer(this);
    m_scrollTimer->setSingleShot(true);
    connect(m_scrollTimer, &QTimer::timeout, this, [this] {
        // Veusz slotBecomeScrollClick()
        if (!m_clickPending)
            return;
        m_clickPending = false;
        m_scrolling = true;
        QApplication::setOverrideCursor(Qt::SizeAllCursor);
    });
    // Veusz slotDocModified() and checkPlotUpdate(): drawn again at once,
    // or when the timer next fires, or not until forced
    m_updateTimer = new QTimer(this);
    // (Feusz: not while another mode's editor is shown in its place)
    connect(m_updateTimer, &QTimer::timeout, this, [this] {
        if (m_stale && !isCovered())
            refresh();
    });
    connect(doc, &Document::changed, this, [this] {
        m_stale = true;
        if (m_busy)
            m_busyTimer->isActive() ? void() : m_busyTimer->start();
        else if (m_updateInterval == -1 && !isCovered())
            refresh(); // (the page size may have changed too)
    });
    m_busyTimer = new QTimer(this);
    m_busyTimer->setSingleShot(true);
    m_busyTimer->setInterval(250);
    connect(m_busyTimer, &QTimer::timeout, this, [this] {
        if (m_stale && m_updateInterval == -1 && !isCovered())
            refresh();
    });
    setUpdateInterval(Preferences::instance().value(QStringLiteral("plot_updatepolicy")).toInt());
}

const std::vector<PageView::UpdateInterval>& PageView::updateIntervals() {
    static const std::vector<UpdateInterval> intervals = {
        {0, QT_TR_NOOP("Disable")},       {-1, QT_TR_NOOP("On document change")},
        {100, QT_TR_NOOP("Every 0.1s")},  {250, QT_TR_NOOP("Every 0.25s")},
        {500, QT_TR_NOOP("Every 0.5s")},  {1000, QT_TR_NOOP("Every 1s")},
        {2000, QT_TR_NOOP("Every 2s")},   {5000, QT_TR_NOOP("Every 5s")},
        {10000, QT_TR_NOOP("Every 10s")},
    };
    return intervals;
}

void PageView::setUpdateInterval(int ms) {
    m_updateInterval = ms;
    if (ms <= 0) {
        m_updateTimer->stop();
        if (ms == -1 && m_stale)
            refresh();
    } else {
        m_updateTimer->start(ms);
    }
}

namespace {
constexpr double kMargin = 24.0; // around the page, in view pixels
// handleAt()'s numbers: a scene's rotation controls; a shape's corners,
// edges, rotator and edges' middles
bool sceneHandle(int h) {
    return h >= 21 && h <= 24;
}
bool edgeHandle(int h) {
    return h >= 25 && h <= 28;
}
bool shapeHandle(int h) {
    return (h >= 6 && h <= 11) || edgeHandle(h);
}
} // namespace

QAbstractScrollArea* PageView::scrollArea() const {
    // a scroll area's widget is a child of its viewport
    return parentWidget() ? qobject_cast<QAbstractScrollArea*>(parentWidget()->parentWidget())
                          : nullptr;
}

void PageView::setFit(Fit fit) {
    m_fit = fit;
    updateSize();
    update();
}

double PageView::zoomFactor() const {
    return scale() / (logicalDpiX() / 72.0);
}

void PageView::setZoomFactor(double factor) {
    m_zoom = std::clamp(factor, 0.05, 20.0);
    setFit(Fit::None);
}

void PageView::zoomIn() {
    setZoomFactor(zoomFactor() * std::sqrt(2.0));
}

void PageView::zoomOut() {
    setZoomFactor(zoomFactor() / std::sqrt(2.0));
}

void PageView::updateSize() {
    QSize min(0, 0);
    const QSizeF pt = m_list.pageSize();
    if (m_hasPage && !pt.isEmpty()) {
        const double s = scale();
        const QSize content(int(std::ceil(pt.width() * s + 2 * kMargin)),
                            int(std::ceil(pt.height() * s + 2 * kMargin)));
        // (fitted sides follow the view; the others may scroll)
        if (m_fit == Fit::None || m_fit == Fit::Height)
            min.setWidth(content.width());
        if (m_fit == Fit::None || m_fit == Fit::Width)
            min.setHeight(content.height());
    }
    if (minimumSize() != min)
        setMinimumSize(min);
    const double zoom = m_hasPage ? zoomFactor() : 0;
    if (zoom != m_lastZoom) {
        m_lastZoom = zoom;
        emit zoomChanged(zoom);
    }
}

void PageView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateSize();
}

void PageView::wheelEvent(QWheelEvent* event) {
    if (m_preview)
        return QWidget::wheelEvent(event);
    // plan §8.2: over the selected scene, the wheel zooms it
    if (const render::SceneBox* s = selectedScene();
        s && !(event->modifiers() & Qt::ControlModifier) && m_clickMode == ClickMode::Select &&
        QRectF(viewPos(s->bounds.topLeft()), viewPos(s->bounds.bottomRight()))
            .normalized()
            .contains(event->position())) {
        const QPoint d = event->angleDelta();
        const int delta = d.y() != 0 ? d.y() : d.x();
        if (delta != 0)
            zoomScene(std::pow(1.1, delta / 120.0));
        event->accept();
        return;
    }
    // Veusz PlotWindow.wheelEvent(): Ctrl zooms, by a step every 120
    if (!(event->modifiers() & Qt::ControlModifier))
        return QWidget::wheelEvent(event); // (the scroll area scrolls)
    const QPoint d = event->angleDelta();
    m_wheelDelta += d.x() != 0 ? d.x() : d.y();
    for (; m_wheelDelta <= -120; m_wheelDelta += 120)
        zoomOut();
    for (; m_wheelDelta >= 120; m_wheelDelta -= 120)
        zoomIn();
    event->accept();
}

void PageView::setPagePath(const QString& path) {
    // (Veusz setPageNumber(): another page is drawn unless updates are
    // disabled; the same one as the update policy says)
    const bool other = path != m_pagePath;
    if (!other && !m_stale)
        return;
    m_pagePath = path;
    if (!isCovered() && (other ? m_updateInterval != 0 : m_updateInterval == -1))
        refresh();
    else
        m_stale = true;
}

namespace {
int g_renderWait = 150; // ms (setRenderWait())
} // namespace

void PageView::setRenderWait(int ms) { g_renderWait = ms; }

struct PageView::RenderJob {
    std::unique_ptr<Document> doc; // the snapshot drawn (null: no page)
    QString pagePath;
    std::atomic<bool> cancel{false};
    render::RenderResult result;
};

void PageView::rebuild() {
    // (a newer page replaces the one being drawn)
    if (m_job) {
        m_job->cancel = true;
        m_job.reset();
    }
    const Widget* page = nullptr;
    try {
        if (!m_pagePath.isEmpty())
            page = m_doc->resolveWidget(nullptr, m_pagePath);
    } catch (const Error&) {
        page = nullptr;
    }
    auto job = std::make_shared<RenderJob>();
    job->pagePath = m_pagePath;
    if (!page || page->typeName() != QLatin1String("page")) {
        showDrawn(*job);
        return;
    }
    // Review 9eb892f #12: drawn on a worker, from a copy of the document
    // (the document may change meanwhile), so a slow page does not hold
    // the window and a newer change cancels it
    job->doc = m_doc->snapshot();
    QThread* worker = QThread::create([job] {
        render::RenderOptions options;
        options.cancel = &job->cancel;
        try {
            const Widget* p = job->doc->resolveWidget(nullptr, job->pagePath);
            job->result = render::renderPage(*job->doc, *p, options);
        } catch (const Error& e) {
            job->result.error = e.message();
        }
    });
    m_workers.push_back(worker);
    m_job = job;
    m_jobWorker = worker;
    connect(worker, &QThread::finished, this, [this, worker, job] {
        m_workers.erase(std::remove(m_workers.begin(), m_workers.end(), worker), m_workers.end());
        worker->deleteLater();
        if (job == m_job) {
            m_job.reset();
            showDrawn(*job);
        }
    });
    worker->start();
    if (g_renderWait == 0) {
        update(); // (marked as being drawn)
        return;
    }
    bool done = false;
    const auto wait = [&] {
        done = worker->wait(g_renderWait < 0 ? QDeadlineTimer(QDeadlineTimer::Forever)
                                             : QDeadlineTimer(g_renderWait));
    };
    // (the console may hold Python, which the worker may need)
    if (ExpressionEvaluator* e = expressionEvaluator())
        e->allowingOtherThreads(wait);
    else
        wait();
    if (done) {
        m_job.reset(); // (the worker's finished() then only tidies up)
        showDrawn(*job);
    } else {
        update();
    }
}

void PageView::setBusy(bool busy) {
    m_busy = busy;
    if (!busy && m_stale && m_updateInterval == -1 && !isCovered())
        refresh();
}

bool PageView::isCovered() const { return !isVisible() && window()->isVisible(); }

void PageView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (m_stale && m_updateInterval != 0)
        refresh();
}

void PageView::setPreview(const QStringList& marked, const QString& target) {
    if (m_preview && marked == m_marked && target == m_target)
        return;
    m_preview = true;
    m_marked = marked;
    m_target = target;
    setFocusPolicy(Qt::NoFocus);
    update();
}

void PageView::finishDrawing() {
    if (m_stale && !m_job && !isVisible() && m_updateInterval != 0)
        refresh(); // (put off while it was not shown)
    if (!m_job)
        return;
    const std::shared_ptr<RenderJob> job = m_job;
    QThread* worker = m_jobWorker;
    if (ExpressionEvaluator* e = expressionEvaluator())
        e->allowingOtherThreads([worker] { worker->wait(); });
    else
        worker->wait();
    m_job.reset(); // (the worker's finished() then only tidies up)
    showDrawn(*job);
}

void PageView::showDrawn(RenderJob& job) {
    if (job.result.cancelled)
        return;
    // the values derived for the page kept for the next (if still valid)
    if (job.doc)
        m_doc->adoptEvaluations(*job.doc);
    m_hasPage = job.doc != nullptr;
    render::RenderResult r = std::move(job.result);
    if (!r.error.isEmpty())
        emit renderProblem(r.error);
    m_list = std::move(r.list);
    m_boxes = std::move(r.marginBoxes);
    if (m_hasPage) {
        // the page and the document (Veusz Page and Root: their size,
        // from the top left; anywhere)
        const QRectF anywhere(-10000, -10000, 20000, 20000);
        m_boxes.push_back({m_pagePath, QRectF(QPointF(0, 0), m_list.pageSize()), anywhere, true});
        try {
            const auto size = [&](const char* name) {
                return render::distanceToPt(
                    job.doc->resolveSetting(nullptr, QLatin1String(name))->toUIText(), 0);
            };
            if (const auto w = size("/width"), h = size("/height"); w && h)
                m_boxes.push_back({QStringLiteral("/"), QRectF(0, 0, *w, *h), anywhere, true});
        } catch (const Error&) {
        }
    }
    m_outOfDate = std::move(r.outOfDate);
    m_labels = std::move(r.labelBoxes);
    m_shapes = std::move(r.shapeBoxes);
    m_keys = std::move(r.keyBoxes);
    m_lines = std::move(r.lineBoxes);
    m_axes = std::move(r.axisBoxes);
    m_scenes = std::move(r.sceneBoxes);
    m_picks = std::move(r.pickSets);
    cancelDrag();
    // the point picked, where its plotter's point is now (Veusz leaves
    // the cross where it was)
    if (m_pick) {
        const auto it = std::find_if(m_picks.begin(), m_picks.end(), [&](const render::PickSet& s) {
            return s.path == m_pickPath;
        });
        const size_t i = size_t(m_pick.index);
        if (it == m_picks.end() || i >= it->px.size()) {
            m_pick = {};
        } else {
            m_pick.set = int(it - m_picks.begin());
            m_pick.pos = QPointF(it->px[i], it->py[i]);
            m_pick.x = it->x[i];
            m_pick.y = it->y[i];
        }
    }
    updateSize();
    update();
    emit drawn();
}

void PageView::cancelDrag() {
    if (m_drag < 0)
        return;
    m_drag = -1;
    m_bodyPress = false;
    m_cropEdge = -1;
    m_guides.clear();
    unsetCursor();
}

void PageView::setSelectedPath(const QString& path) {
    if (path == m_selected)
        return;
    cancelDrag(); // (it is of what was selected)
    m_selected = path;
    update();
}

void PageView::setSelectedPaths(const QStringList& paths) {
    if (paths == m_selection)
        return;
    m_selection = paths;
    update();
}

bool PageView::isSelected(const QString& path) const {
    return !path.isEmpty() && (path == m_selected || m_selection.contains(path));
}

double PageView::scale() const {
    const QSizeF pt = m_list.pageSize();
    if (pt.isEmpty())
        return 1;
    if (m_fit == Fit::None)
        return m_zoom * logicalDpiX() / 72.0;
    // Veusz slotViewZoomPage(), slotViewZoomWidth(), slotViewZoomHeight():
    // the space without scroll bars, less one where the other side scrolls
    const QAbstractScrollArea* area = scrollArea();
    const QSizeF space = area ? QSizeF(area->maximumViewportSize()) : QSizeF(size());
    const double bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    const double w = space.width() - 2 * kMargin, h = space.height() - 2 * kMargin;
    double s = std::min(w / pt.width(), h / pt.height());
    if (m_fit == Fit::Width) {
        s = w / pt.width();
        if (area && pt.height() * s > h)
            s = (w - bar) / pt.width();
    } else if (m_fit == Fit::Height) {
        s = h / pt.height();
        if (area && pt.width() * s > w)
            s = (h - bar) / pt.height();
    }
    return std::max(0.01, s);
}

QRectF PageView::pageRect() const {
    const QSizeF pt = m_list.pageSize();
    const double s = scale();
    const QSizeF size(pt.width() * s, pt.height() * s);
    return QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
}

QString PageView::widgetAtPos(QPointF pos) const {
    if (!m_hasPage || !pageRect().contains(pos))
        return QString();
    const QStringList all = widgetsAtPos(pos);
    return all.isEmpty() ? m_pagePath : all.front();
}

QStringList PageView::widgetsAtPos(QPointF pos) const {
    if (!m_hasPage || !pageRect().contains(pos))
        return {};
    const double s = scale();
    const QPointF point = (pos - pageRect().topLeft()) / s;
    // (shapes are chosen inside their outlines too)
    const Document* doc = m_doc;
    const auto isShape = [doc](const QString& path) {
        static const QStringList shapes{QStringLiteral("rect"), QStringLiteral("ellipse"),
                                        QStringLiteral("polygon"), QStringLiteral("imagefile"),
                                        QStringLiteral("svgfile")};
        try {
            return shapes.contains(doc->resolveWidget(nullptr, path)->typeName());
        } catch (const Error&) {
            return false;
        }
    };
    QStringList all = render::widgetsAt(m_list, point, s * devicePixelRatioF(), isShape);
    std::reverse(all.begin(), all.end());
    return all;
}

QString PageView::widgetBelowSelected(QPointF pos) const {
    QStringList all = widgetsAtPos(pos);
    if (all.isEmpty())
        return widgetAtPos(pos);
    all << m_pagePath;
    const qsizetype i = all.indexOf(m_selected);
    return i < 0 ? all.front() : all[(i + 1) % all.size()];
}

const render::MarginBox* PageView::selectedBox() const {
    for (const render::MarginBox& b : m_boxes)
        if (b.path == m_selected)
            return &b;
    return nullptr;
}

std::vector<QRectF> PageView::labelBoxes() const {
    // (those moving with the one dragged, where they will be)
    const std::optional<GroupMove> g = groupMove();
    const QStringList with = g ? movedWith(g->path) : QStringList();
    std::vector<QRectF> out;
    for (size_t i = 0; i < m_labels.size(); ++i)
        if (isSelected(m_labels[i].path))
            out.push_back(m_drag == 5 && m_dragItem == int(i) ? m_dragBox
                          : with.contains(m_labels[i].path)   ? m_labels[i].bounds.translated(g->by)
                                                              : m_labels[i].bounds);
    return out;
}

std::vector<render::ShapeBox> PageView::shapeBoxes() const {
    const std::optional<GroupMove> g = groupMove();
    const QStringList with = g ? movedWith(g->path) : QStringList();
    const std::vector<std::pair<size_t, render::ShapeBox>> companions = companionShapes();
    std::vector<render::ShapeBox> out;
    for (size_t i = 0; i < m_shapes.size(); ++i)
        if (isSelected(m_shapes[i].path)) {
            const bool dragged = shapeHandle(m_drag) && m_dragItem == int(i);
            render::ShapeBox s = dragged ? m_dragShape : m_shapes[i];
            for (const auto& [index, c] : companions)
                if (index == i)
                    s = c;
            if (with.contains(s.path) && !dragged)
                s.center += g->by;
            out.push_back(s);
        }
    return out;
}

std::vector<std::pair<size_t, render::ShapeBox>> PageView::companionShapes() const {
    const bool resize = (m_drag >= 6 && m_drag <= 9) || edgeHandle(m_drag);
    if ((!resize && m_drag != 11) || m_dragItem < 0 || size_t(m_dragItem) >= m_shapes.size())
        return {};
    const render::ShapeBox& s = m_shapes[size_t(m_dragItem)];
    // (what stays: the corner or edge opposite the one dragged)
    static constexpr double opposite[8][2] = {{1, 1}, {-1, 1}, {1, -1}, {-1, -1}, // corners
                                              {0, 1}, {-1, 0}, {0, -1}, {1, 0}};  // edges
    QPointF anchor;
    if (resize && !(m_dragModifiers & Qt::ControlModifier)) {
        const int k = m_drag <= 9 ? m_drag - 6 : 4 + m_drag - 25;
        anchor = QPointF(opposite[k][0], opposite[k][1]);
    }
    const double fw = s.size.width() > 0 ? m_dragShape.size.width() / s.size.width() : 1;
    const double fh = s.size.height() > 0 ? m_dragShape.size.height() / s.size.height() : 1;
    std::vector<std::pair<size_t, render::ShapeBox>> out;
    for (size_t i = 0; i < m_shapes.size(); ++i) {
        if (int(i) == m_dragItem || !isSelected(m_shapes[i].path))
            continue;
        render::ShapeBox b = m_shapes[i];
        if (resize) {
            b.scaleAbout(anchor, fw, fh);
        } else {
            const double a = std::fmod(b.angle + m_dragShape.angle - s.angle + 720, 360.0);
            b.angle = std::round(a * 100) / 100;
        }
        out.emplace_back(i, b);
    }
    return out;
}

const render::KeyBox* PageView::selectedKey() const {
    for (const render::KeyBox& k : m_keys)
        if (k.path == m_selected)
            return &k;
    return nullptr;
}

std::vector<render::LineBox> PageView::lineBoxes() const {
    const std::optional<GroupMove> g = groupMove();
    const QStringList with = g ? movedWith(g->path) : QStringList();
    std::vector<render::LineBox> out;
    for (size_t i = 0; i < m_lines.size(); ++i)
        if (isSelected(m_lines[i].path)) {
            const bool dragged = m_drag >= 13 && m_drag <= 15 && m_dragItem == int(i);
            render::LineBox l = dragged ? m_dragLine : m_lines[i];
            if (!dragged && with.contains(l.path)) {
                l.p1 += g->by;
                l.p2 += g->by;
            }
            out.push_back(l);
        }
    return out;
}

const render::AxisBox* PageView::selectedAxis() const {
    for (const render::AxisBox& a : m_axes)
        if (a.path == m_selected)
            return &a;
    return nullptr;
}

std::optional<render::AxisBox> PageView::axisBox() const {
    if (m_drag >= 16 && m_drag <= 20)
        return m_dragAxis;
    if (const render::AxisBox* a = selectedAxis())
        return *a;
    return std::nullopt;
}

QPointF PageView::axisHandle(const render::AxisBox& b, int i) const {
    const double along[4] = {b.minpos, b.maxpos, b.minzoom, b.maxzoom};
    const double off = i >= 2 ? 15 / scale() : 0;
    return b.horizontal ? QPointF(along[i], b.axispos - off) : QPointF(b.axispos + off, along[i]);
}

const render::SceneBox* PageView::selectedScene() const {
    for (const render::SceneBox& s : m_scenes)
        if (s.path == m_selected)
            return &s;
    return nullptr;
}

void PageView::setSceneRotation(const std::array<double, 3>& angles, const QString& description) {
    const render::SceneBox* s = selectedScene();
    if (!s)
        return;
    try {
        auto op = std::make_unique<OperationMultiple>(description);
        const char* names[3] = {"xRotation", "yRotation", "zRotation"};
        for (int i = 0; i < 3; ++i)
            op->add(OperationSettingSet::value(s->path + QLatin1Char('/') + QLatin1String(names[i]),
                                               angles[size_t(i)]));
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

const std::vector<PageView::SceneView>& PageView::sceneViews() {
    // (the scene's x, y and z: right, up and away from the viewer before
    // rotating; Veusz' default first)
    static const std::vector<SceneView> views = {
        {QT_TR_NOOP("Default"), {0, 35, 0}},
        {QT_TR_NOOP("Front"), {0, 0, 0}},
        {QT_TR_NOOP("Back"), {0, 180, 0}},
        {QT_TR_NOOP("Left"), {0, -90, 0}},
        {QT_TR_NOOP("Right"), {0, 90, 0}},
        {QT_TR_NOOP("Top"), {-90, 0, 0}},
        {QT_TR_NOOP("Bottom"), {90, 0, 0}},
        // (from the front, right and top: the angles act in another order
        // than alone, hence x's sign)
        {QT_TR_NOOP("Isometric"), {35.3, 45, 0}},
    };
    return views;
}

void PageView::zoomScene(double factor) {
    const render::SceneBox* s = selectedScene();
    if (!s)
        return;
    // (from Auto: the size drawn, Veusz makeScreenMFixed() backwards)
    const double half = 0.5 * std::min(s->bounds.width(), s->bounds.height());
    if (half <= 0 || s->screenM[0] <= 0)
        return;
    const double size = s->screenM[0] / half * factor;
    try {
        m_doc->applyOperation(OperationSettingSet::value(s->path + QStringLiteral("/size"),
                                                         render::roundNear(size, size * 1.001)));
    } catch (const Error&) {
    }
}

std::optional<render::SceneBox> PageView::sceneBox() const {
    if (sceneHandle(m_drag))
        return m_dragScene;
    if (const render::SceneBox* s = selectedScene())
        return *s;
    return std::nullopt;
}

QRectF PageView::sceneControl(int mode) const {
    // (Veusz places its icons 0, 20, 40 and 68 pixels along)
    const render::SceneBox* s = selectedScene();
    if (!s)
        return {};
    static constexpr int along[4] = {0, 20, 40, 68};
    return QRectF(viewPos(s->bounds.topLeft()) + QPointF(along[mode], 0), QSizeF(16, 16));
}

std::optional<QRectF> PageView::keyBox() const {
    if (m_drag == 12)
        return m_dragBox;
    if (const render::KeyBox* k = selectedKey())
        return k->bounds;
    return std::nullopt;
}

std::optional<QRectF> PageView::marginBox() const {
    if (m_drag >= 0 && m_drag <= 4)
        return m_dragBox;
    if (const render::MarginBox* b = selectedBox())
        return b->bounds;
    return std::nullopt;
}

namespace {

// Veusz _GraphMarginBox.mapcornertoposn: top left, top right, bottom
// left, bottom right
QPointF corner(const QRectF& r, int i) {
    return QPointF(i % 2 ? r.right() : r.left(), i / 2 ? r.bottom() : r.top());
}

double distanceToSegment(QPointF p, QPointF a, QPointF b) {
    const QPointF d = b - a;
    const double len2 = QPointF::dotProduct(d, d);
    const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(p - a, d) / len2, 0.0, 1.0) : 0.0;
    const QPointF n = a + t * d - p;
    return std::sqrt(QPointF::dotProduct(n, n));
}

} // namespace

int PageView::handleAt(QPointF pos, int* item) const {
    constexpr double near = kHandleHalf + 2; // view pixels
    const auto atView = [&](QPointF view) {
        const QPointF d = view - pos;
        return std::abs(d.x()) <= near && std::abs(d.y()) <= near;
    };
    const auto at = [&](QPointF point) { return atView(viewPos(point)); };
    // a scene's rotation controls (above its margin box's corner)
    if (selectedScene() && m_hasPage)
        for (int i = 0; i < 4; ++i)
            if (sceneControl(i).contains(pos))
                return 21 + i;
    // an axis' handles, or its line (Veusz _GraphAxisLine)
    if (const render::AxisBox* a = selectedAxis(); a && m_hasPage) {
        for (int i = 0; i < (a->zoomable ? 4 : 2); ++i)
            if (at(axisHandle(*a, i)))
                return 16 + i;
        const QPointF from =
            a->horizontal ? QPointF(a->minpos, a->axispos) : QPointF(a->axispos, a->minpos);
        const QPointF to =
            a->horizontal ? QPointF(a->maxpos, a->axispos) : QPointF(a->axispos, a->maxpos);
        if (distanceToSegment(pos, viewPos(from), viewPos(to)) <= 3)
            return 20;
    }
    // a line's ends, or the line (Veusz _GraphLine)
    for (size_t i = m_lines.size(); i-- > 0;) {
        const render::LineBox& l = m_lines[i];
        if (!isSelected(l.path) || !m_hasPage)
            continue;
        const int h = at(l.p1)                                                    ? 14
                      : at(l.p2)                                                  ? 15
                      : distanceToSegment(pos, viewPos(l.p1), viewPos(l.p2)) <= 3 ? 13
                                                                                  : -1;
        if (h >= 0) {
            if (item)
                *item = int(i);
            return h;
        }
    }
    // a key's box, anywhere in it (Veusz _GraphControlKey)
    for (size_t i = 0; i < m_keys.size(); ++i) {
        const render::KeyBox& k = m_keys[i];
        if (k.path == m_selected && m_hasPage &&
            QRectF(viewPos(k.bounds.topLeft()), viewPos(k.bounds.bottomRight())).contains(pos)) {
            if (item)
                *item = int(i);
            return 12;
        }
    }
    // a shape's rotator, corners and edges (Veusz _GraphResizableBox)
    for (size_t i = m_shapes.size(); i-- > 0;) {
        const render::ShapeBox& s = m_shapes[i];
        if (!isSelected(s.path) || !m_hasPage)
            continue;
        int h = -1;
        if (atView(rotatorPos(s)))
            h = 11;
        for (int c = 0; c < 4 && h < 0; ++c)
            if (at(s.corner(c)))
                h = 6 + c;
        for (int e = 0; e < 4 && h < 0; ++e)
            if (at(s.edgeMiddle(e)))
                h = 25 + e;
        static const int edges[4][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}};
        for (int e = 0; e < 4; ++e)
            if (h < 0 && distanceToSegment(pos, viewPos(s.corner(edges[e][0])),
                                           viewPos(s.corner(edges[e][1]))) <= 3) {
                h = 10;
                m_hitEdge = e;
            }
        if (h >= 0) {
            if (item)
                *item = int(i);
            return h;
        }
    }
    // a label's box, or its position (Veusz _GraphMovableBox.cross)
    for (size_t i = m_labels.size(); i-- > 0;) {
        const render::LabelBox& l = m_labels[i];
        if (!isSelected(l.path) || !m_hasPage)
            continue;
        const QRectF view = QRectF(viewPos(l.bounds.topLeft()), viewPos(l.bounds.bottomRight()))
                                .normalized()
                                .adjusted(-3, -3, 3, 3);
        const QPointF c = viewPos(l.cross) - pos;
        if (view.contains(pos) ||
            (std::abs(c.x()) <= kHandleHalf + 2 && std::abs(c.y()) <= kHandleHalf + 2)) {
            if (item)
                *item = int(i);
            return 5;
        }
    }
    // (plan §8.2, as PowerPoint) inside a selected shape, where it is the
    // widget on top: moved as by its edges
    if (m_hasPage) {
        QString top;
        bool looked = false;
        for (size_t i = m_shapes.size(); i-- > 0;) {
            const render::ShapeBox& s = m_shapes[i];
            if (!isSelected(s.path))
                continue;
            const QPolygonF outline{viewPos(s.corner(0)), viewPos(s.corner(1)),
                                    viewPos(s.corner(3)), viewPos(s.corner(2))};
            if (!outline.containsPoint(pos, Qt::OddEvenFill))
                continue;
            if (!std::exchange(looked, true))
                top = widgetAtPos(pos);
            if (top != s.path)
                continue;
            if (item)
                *item = int(i);
            m_hitEdge = -1;
            return 10;
        }
    }
    const render::MarginBox* b = selectedBox();
    if (!b || !m_hasPage)
        return -1;
    for (int i = 0; i < 4; ++i)
        if (at(corner(b->bounds, i)))
            return i;
    static const int edges[4][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}};
    for (const auto& e : edges)
        if (!b->page && distanceToSegment(pos, viewPos(corner(b->bounds, e[0])),
                                          viewPos(corner(b->bounds, e[1]))) <= 3)
            return 4;
    // (plan §8.2) inside a scene: rotated freely, as by its first control
    if (const render::SceneBox* s = selectedScene();
        s && QRectF(viewPos(s->bounds.topLeft()), viewPos(s->bounds.bottomRight()))
                 .normalized()
                 .contains(pos))
        return 21;
    return -1;
}

std::optional<QPointF> PageView::handleViewPos(int h, int item) const {
    const bool shape = item >= 0 && size_t(item) < m_shapes.size();
    const bool line = item >= 0 && size_t(item) < m_lines.size();
    if (h >= 0 && h <= 3)
        if (const render::MarginBox* b = selectedBox())
            return viewPos(corner(b->bounds, h));
    if (h >= 6 && h <= 9 && shape)
        return viewPos(m_shapes[size_t(item)].corner(h - 6));
    if (h == 11 && shape)
        return rotatorPos(m_shapes[size_t(item)]);
    if (edgeHandle(h) && shape)
        return viewPos(m_shapes[size_t(item)].edgeMiddle(h - 25));
    if ((h == 14 || h == 15) && line)
        return viewPos(h == 14 ? m_lines[size_t(item)].p1 : m_lines[size_t(item)].p2);
    if (h >= 16 && h <= 19)
        if (const render::AxisBox* a = selectedAxis())
            return viewPos(axisHandle(*a, h - 16));
    return std::nullopt;
}

void PageView::mousePressEvent(QMouseEvent* event) {
    if (m_preview) {
        if (const QString path = widgetAtPos(event->position());
            event->button() == Qt::LeftButton && !path.isEmpty())
            emit widgetClicked(path);
        return;
    }
    if (event->button() != Qt::LeftButton)
        return QWidget::mousePressEvent(event);
    if (m_clickMode == ClickMode::Pick) {
        // Veusz: the picker shown, with the focus, and dragged about
        m_picking = true;
        setFocus(Qt::MouseFocusReason);
        pick(event->position());
        return;
    }
    if (m_clickMode != ClickMode::Select) {
        // (Veusz grabpos: where the click or rectangle starts)
        m_zoomStart = m_zoomEnd = event->position();
        if (m_clickMode != ClickMode::GraphZoom)
            m_zoomStart.reset();
        m_dragStart = event->position();
        return;
    }
    int item = -1;
    int h = handleAt(event->position(), &item);
    // (inside a shape with Alt: the widget below chosen, as elsewhere)
    if (h == 10 && m_hitEdge < 0 && (event->modifiers() & Qt::AltModifier))
        h = -1;
    if (h < 0 && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        // (plan §8.2, as PowerPoint) pressed on a shape, line, label or key
        // not selected: chosen at once (added with Shift) and dragged
        const QString top = widgetAtPos(event->position());
        const auto has = [&top](const auto& items) {
            return std::any_of(items.begin(), items.end(),
                               [&top](const auto& b) { return b.path == top; });
        };
        if (!top.isEmpty() && !isSelected(top) &&
            (has(m_shapes) || has(m_lines) || has(m_labels) || has(m_keys))) {
            emit widgetClicked(top, event->modifiers() & Qt::ShiftModifier);
            h = handleAt(event->position(), &item);
        }
    }
    if (h >= 0) {
        m_drag = h;
        m_bodyPress = h == 10 && m_hitEdge < 0;
        m_pressPos = event->position();
        m_dragItem = item;
        m_dragStart = pagePos(event->position());
        m_lastPos = event->position();
        m_sceneInterior = h == 21 && !sceneControl(0).contains(event->position());
        m_scenePan = m_sceneInterior && (event->modifiers() & Qt::ShiftModifier);
        m_panBy = QPointF();
        m_clickModifiers = m_dragModifiers = event->modifiers();
        if (sceneHandle(h))
            m_dragScene = *selectedScene();
        else if (h >= 16 && h <= 20)
            m_dragAxis = *selectedAxis();
        else if (h >= 13 && h <= 15)
            m_dragLine = m_lines[size_t(item)];
        else if (h == 12)
            m_dragBox = m_keys[size_t(item)].bounds;
        else if (shapeHandle(h))
            m_dragShape = m_shapes[size_t(item)];
        else
            m_dragBox = h == 5 ? m_labels[size_t(item)].bounds : selectedBox()->bounds;
        // (plan §8.2) a picture's edge with Ctrl: cropped there
        m_cropEdge = -1;
        if (h == 10 && m_hitEdge >= 0 && (event->modifiers() & Qt::ControlModifier)) {
            try {
                const Widget* w = m_doc->resolveWidget(nullptr, m_dragShape.path);
                if (w->typeName() == QLatin1String("imagefile") ||
                    w->typeName() == QLatin1String("svgfile"))
                    m_cropEdge = m_hitEdge;
            } catch (const Error&) {
            }
        }
        return;
    }
    // Veusz: the widget chosen when the button is let go, or the page
    // scrolled if it is held down
    m_clickPending = true;
    m_clickModifiers = event->modifiers();
    m_pressPos = event->position();
    m_scrollLast = event->globalPosition().toPoint();
    m_scrollTimer->start(kScrollHoldMs);
}

PageView::~PageView() {
    // (the cursor not left as the scrolling one)
    if (m_scrolling)
        QApplication::restoreOverrideCursor();
    // (pages being drawn: stopped, and waited for)
    if (m_job)
        m_job->cancel = true;
    for (QThread* worker : m_workers) {
        if (ExpressionEvaluator* e = expressionEvaluator())
            e->allowingOtherThreads([worker] { worker->wait(); });
        else
            worker->wait();
        delete worker;
    }
}

void PageView::endScrolling() {
    m_scrollTimer->stop();
    m_clickPending = false;
    if (std::exchange(m_scrolling, false))
        QApplication::restoreOverrideCursor();
}

std::vector<std::pair<QString, double>> PageView::axisValuesAt(QPointF pos) const {
    const QPointF pt = pagePos(pos);
    std::map<QString, double> byName; // (Veusz: a dict by name)
    for (const render::AxisBox& a : m_axes)
        if (a.contains(pt))
            byName[a.path.section(QLatin1Char('/'), -1)] =
                a.inverse(a.horizontal ? pt.x() : pt.y());
    return {byName.begin(), byName.end()};
}

QSet<QString> PageView::dateAxesAt(QPointF pos) const {
    const QPointF pt = pagePos(pos);
    QSet<QString> dates;
    for (const render::AxisBox& a : m_axes) {
        if (!a.contains(pt))
            continue;
        const Widget* w = m_doc ? m_doc->findWidget(a.path) : nullptr;
        const Setting* mode = w ? w->settings().setting(QStringLiteral("mode")) : nullptr;
        if (mode && mode->value().toString() == QLatin1String("datetime"))
            dates.insert(a.path.section(QLatin1Char('/'), -1));
    }
    return dates;
}

QString PageView::axisValuesText(const std::vector<std::pair<QString, double>>& values,
                                 const QSet<QString>& dates) {
    // Veusz slotUpdateAxisValues(): '%s=%#.4g'; (Feusz) dates as dates,
    // to the second (Veusz shows their numbers: Veusz #170, #818)
    QStringList items;
    for (const auto& [name, v] : values)
        items << name + QLatin1Char('=') +
                     (dates.contains(name) && std::isfinite(v)
                          ? dateFloatToString(std::round(v)).left(19)
                          : QString::asprintf("%#.4g", v));
    return items.join(QStringLiteral(", "));
}

void PageView::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    emit axisValuesChanged({});
    if (std::exchange(m_hover, std::nullopt))
        update();
}

void PageView::mouseMoveEvent(QMouseEvent* event) {
    if (m_preview)
        return;
    emit axisValuesChanged(
        axisValuesText(axisValuesAt(event->position()), dateAxesAt(event->position())));
    if (m_scrolling) {
        // Veusz mouseMoveEvent() 'scroll': the scroll bars moved by as much
        // as the mouse
        const QPoint global = event->globalPosition().toPoint();
        const QPoint d = m_scrollLast - global;
        m_scrollLast = global;
        if (QAbstractScrollArea* area = scrollArea()) {
            area->horizontalScrollBar()->setValue(area->horizontalScrollBar()->value() + d.x());
            area->verticalScrollBar()->setValue(area->verticalScrollBar()->value() + d.y());
        }
        return;
    }
    if (m_picking) {
        pick(event->position());
        return;
    }
    if (m_clickPending &&
        (event->position() - m_pressPos).manhattanLength() >= QApplication::startDragDistance()) {
        // moved before being held down: a rectangle to select in (plan
        // §8.2; Veusz takes this as a click)
        endScrolling();
        m_band = QRectF(m_pressPos, event->position());
    }
    if (m_band) {
        m_band = QRectF(m_band->topLeft(), event->position());
        update();
        return;
    }
    if (m_zoomStart) {
        m_zoomEnd = event->position();
        update();
        return;
    }
    if (m_drag == 4 || m_drag == 5 || m_drag == 12 || m_drag == 13 ||
        (m_drag == 10 && m_cropEdge < 0)) {
        if (m_bodyPress) {
            // (a click until it moves as far as a drag starts)
            if ((event->position() - m_pressPos).manhattanLength() <
                QApplication::startDragDistance())
                return;
            m_bodyPress = false;
        }
        // (plan §8.2) let go with Ctrl, a copy is moved instead
        setCursor(event->modifiers() & Qt::ControlModifier ? Qt::DragCopyCursor
                                                           : Qt::SizeAllCursor);
    }
    if (sceneHandle(m_drag) && m_scenePan) {
        // (its box drawn where the scene goes)
        const QPointF d = pagePos(event->position()) - m_dragStart - m_panBy;
        m_panBy += d;
        m_dragScene.screenM[2] += d.x();
        m_dragScene.screenM[5] += d.y();
        update();
        return;
    }
    if (sceneHandle(m_drag)) {
        m_dragScene.rotate(event->position() - m_lastPos, m_drag - 21,
                           event->modifiers() & Qt::ControlModifier);
        m_lastPos = event->position();
        update();
        return;
    }
    if (m_drag >= 16 && m_drag <= 20) {
        // (from the axis as it was, each time)
        const render::AxisBox& a = *selectedAxis();
        const QPointF d = pagePos(event->position()) - m_dragStart;
        m_dragAxis = a;
        if (m_drag == 20) {
            m_dragAxis.dragLine(a.axispos + (a.horizontal ? d.y() : d.x()));
        } else {
            const QPointF h = axisHandle(a, m_drag - 16);
            m_dragAxis.dragHandle(m_drag - 16, a.horizontal ? h.x() + d.x() : h.y() + d.y());
        }
        update();
        return;
    }
    if (m_drag >= 13 && m_drag <= 15) {
        const render::LineBox& l = m_lines[size_t(m_dragItem)];
        QPointF d = pagePos(event->position()) - m_dragStart;
        // (snapped: the line moved, or the end dragged)
        if (m_drag == 13) {
            d = snapMove(QRectF(l.p1, l.p2).normalized(), d, event->modifiers());
        } else {
            const QPointF end = m_drag == 14 ? l.p1 : l.p2, other = m_drag == 14 ? l.p2 : l.p1;
            QPointF to = snapPoint(end + d, event->modifiers());
            if (event->modifiers() & Qt::ShiftModifier) {
                // (plan §8.2, as PowerPoint) with Shift, at a multiple of
                // 45 degrees from the other end
                m_guides.clear();
                constexpr double step = 3.14159265358979323846 / 4;
                const QPointF r = to - other;
                const double a = std::round(std::atan2(r.y(), r.x()) / step) * step;
                const double len = r.x() * std::cos(a) + r.y() * std::sin(a);
                to = other + len * QPointF(std::cos(a), std::sin(a));
            }
            d = to - end;
        }
        m_dragLine.p1 = l.p1 + (m_drag != 15 ? d : QPointF());
        m_dragLine.p2 = l.p2 + (m_drag != 14 ? d : QPointF());
        update();
        return;
    }
    if (m_drag == 12) {
        // (anywhere: Veusz does not keep it within the graph)
        const QRectF& k = m_keys[size_t(m_dragItem)].bounds;
        m_dragBox =
            k.translated(snapMove(k, pagePos(event->position()) - m_dragStart, event->modifiers()));
        update();
        return;
    }
    if (shapeHandle(m_drag)) {
        const QPointF p = pagePos(event->position());
        m_dragShape = m_shapes[size_t(m_dragItem)];
        // (plan §8.2) the modifiers as in PowerPoint: Veusz resizes about
        // the centre with Shift
        const Qt::KeyboardModifiers mods = event->modifiers();
        m_dragModifiers = mods;
        if (m_drag == 10 && m_cropEdge >= 0) {
            cropDrag(p);
        } else if (m_drag == 10) { // Veusz updateFromLine(): moved
            const QPolygonF corners{m_dragShape.corner(0), m_dragShape.corner(1),
                                    m_dragShape.corner(3), m_dragShape.corner(2)};
            m_dragShape.center += snapMove(corners.boundingRect(), p - m_dragStart, mods);
        } else if (m_drag == 11) {
            m_guides.clear();
            m_dragShape.dragRotator(p, mods & Qt::ShiftModifier ? 15 : 0);
        } else if (edgeHandle(m_drag)) {
            // (snapped across that edge only, if the box is not turned)
            const int e = m_drag - 25;
            QPointF to = m_dragShape.edgeMiddle(e) + (p - m_dragStart);
            m_guides.clear();
            if (std::fmod(m_dragShape.angle, 360.0) == 0) {
                QPointF off = snapOffset(QRectF(to, QSizeF(0, 0)), mods);
                const bool across = e == 1 || e == 3;
                (across ? off.ry() : off.rx()) = 0;
                keepGuides(across);
                to += off;
            }
            m_dragShape.dragEdge(e, to, mods & Qt::ControlModifier);
        } else { // (where the corner was, moved as the mouse)
            m_dragShape.dragCorner(
                snapPoint(m_dragShape.corner(m_drag - 6) + (p - m_dragStart), mods),
                mods & Qt::ControlModifier, mods & Qt::ShiftModifier);
        }
        update();
        return;
    }
    if (m_drag == 5) {
        // Veusz ControlMovableBox: anywhere (its maximum is far away)
        const QPointF p = pagePos(event->position());
        const QRectF& l = m_labels[size_t(m_dragItem)].bounds;
        m_dragBox = l.translated(snapMove(l, p - m_dragStart, event->modifiers()));
        update();
        return;
    }
    const render::MarginBox* b = selectedBox();
    if (m_drag < 0 || !b) {
        // the handles' cursors (Veusz _GraphMarginBox.updateCornerPosns())
        // (and _GraphResizableBox's)
        int item = -1;
        const int h = handleAt(event->position(), &item);
        // (plan §8.2) the handle under the mouse shown
        const std::optional<QPointF> hover =
            h >= 0 ? std::optional<QPointF>(event->position()) : std::nullopt;
        if (hover.has_value() != m_hover.has_value() || h != m_hoverHandle || item != m_hoverItem) {
            m_hover = hover;
            m_hoverHandle = h;
            m_hoverItem = item;
            update();
        } else {
            m_hover = hover;
        }
        if (edgeHandle(h)) {
            // (across the edge, as the box is turned)
            const double a = std::fmod(
                m_shapes[size_t(item)].angle + (h == 26 || h == 28 ? 0 : 90) + 720, 180.0);
            setCursor(a < 22.5 || a >= 157.5 ? Qt::SizeHorCursor
                      : a < 67.5             ? Qt::SizeFDiagCursor
                      : a < 112.5            ? Qt::SizeVerCursor
                                             : Qt::SizeBDiagCursor);
        } else if (h == 0 || h == 3 || h == 6 || h == 9)
            setCursor(Qt::SizeFDiagCursor);
        else if (h == 1 || h == 2 || h == 7 || h == 8)
            setCursor(Qt::SizeBDiagCursor);
        else if (h == 4 || h == 5 || h == 10 || h == 12)
            setCursor(Qt::SizeAllCursor);
        else if (h == 11 || h == 14 || h == 15)
            setCursor(Qt::CrossCursor);
        else if (sceneHandle(h)) {
            // (Veusz's for its icons)
            static const Qt::CursorShape shapes[4] = {Qt::SizeAllCursor, Qt::SizeVerCursor,
                                                      Qt::SizeHorCursor, Qt::SizeBDiagCursor};
            setCursor(shapes[h - 21]);
        } else if (h >= 16) {
            // (Veusz _GraphAxisLine.curs, curs_zoom)
            const bool horz = selectedAxis()->horizontal;
            if (h == 20)
                setCursor(horz ? Qt::SizeVerCursor : Qt::SizeHorCursor);
            else if (h <= 17)
                setCursor(horz ? Qt::SizeHorCursor : Qt::SizeVerCursor);
            else
                setCursor(horz ? Qt::SplitHCursor : Qt::SplitVCursor);
        } else if (h == 13)
            setCursor(Qt::SizeAllCursor);
        else
            unsetCursor();
        return;
    }
    const QPointF p = pagePos(event->position());
    const QRectF& max = b->maximum;
    if (m_drag == 4) {
        // Veusz updateFromLine(): moved, not out of the parent's space
        QPointF d = constrained(p - m_dragStart, event->modifiers());
        if (!b->page)
            d = snapMove(b->bounds, d, event->modifiers());
        const double dx =
            std::clamp(d.x(), max.left() - b->bounds.left(), max.right() - b->bounds.right());
        const double dy =
            std::clamp(d.y(), max.top() - b->bounds.top(), max.bottom() - b->bounds.bottom());
        m_dragBox = b->bounds.translated(dx, dy);
    } else {
        // Veusz updateFromCorner(): the corner follows (corners may cross),
        // the box trimmed to the parent's space
        const QPointF opposite = corner(b->bounds, 3 - m_drag);
        const QPointF to = b->page ? p : snapPoint(p, event->modifiers());
        m_dragBox = QRectF(opposite, to).normalized().intersected(max);
    }
    update();
}

void PageView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_preview)
        return;
    if (event->button() == Qt::LeftButton && m_band) {
        // the widgets within the rectangle dragged
        const QRectF band = *std::exchange(m_band, std::nullopt);
        const double s = scale();
        const QRectF points((band.topLeft() - pageRect().topLeft()) / s, band.size() / s);
        const QStringList paths = render::widgetsWithin(m_list, points, m_pagePath);
        update();
        if (!paths.isEmpty())
            emit widgetsBanded(paths, m_clickModifiers);
        return;
    }
    if (event->button() == Qt::LeftButton && (m_clickPending || m_scrolling)) {
        const bool click = m_clickPending;
        endScrolling();
        if (click) {
            // Veusz identifyAndClickWidget(); with Alt the next one below
            // (plan §8.2)
            const bool below = m_clickModifiers & Qt::AltModifier;
            const QString path =
                below ? widgetBelowSelected(event->position()) : widgetAtPos(event->position());
            if (!path.isEmpty())
                emit widgetClicked(path, m_clickModifiers & ~Qt::AltModifier);
        }
        return;
    }
    if (m_picking && event->button() == Qt::LeftButton) {
        m_picking = false;
        return;
    }
    if (m_clickMode != ClickMode::Select && event->button() == Qt::LeftButton) {
        m_zoomStart.reset();
        graphClick(m_dragStart, event->position());
        update();
        return;
    }
    if (event->button() != Qt::LeftButton || m_drag < 0)
        return QWidget::mouseReleaseEvent(event);
    if (std::exchange(m_bodyPress, false)) {
        // (plan §8.2, as PowerPoint) a click inside a selected shape: that
        // one chosen (alone, or toggled with Ctrl)
        const QString path = m_shapes[size_t(m_dragItem)].path;
        m_drag = -1;
        m_guides.clear();
        unsetCursor();
        update();
        emit widgetClicked(path, m_clickModifiers & ~Qt::AltModifier);
        return;
    }
    if (const std::optional<GroupMove> moved = moveDrag();
        moved && !moved->by.isNull() && (event->modifiers() & Qt::ControlModifier)) {
        // (plan §8.2, as PowerPoint) let go with Ctrl: copies moved there,
        // the widgets themselves staying
        const QStringList paths = QStringList{moved->path} + movedWith(moved->path);
        m_drag = -1;
        m_guides.clear();
        unsetCursor();
        duplicate(paths, moved->by);
        update();
        return;
    }
    // (plan §8.2) the other selected widgets moved as far, or resized or
    // turned, in the same step
    const std::optional<GroupMove> group = groupMove();
    const std::vector<std::pair<size_t, render::ShapeBox>> companions = companionShapes();
    const QStringList movedTogether = group ? movedWith(group->path) : QStringList();
    if (group)
        m_doc->beginBatch(tr("move widgets"));
    const int drag = std::exchange(m_drag, -1);
    m_guides.clear();
    if (sceneHandle(drag) && m_scenePan && !m_panBy.isNull()) {
        // (plan §8.2) panned: the scene's offsets, as fractions of its box
        const render::SceneBox& s = m_dragScene;
        try {
            auto op = std::make_unique<OperationMultiple>(tr("pan scene"));
            const auto offset = [&](const char* name, double by, double size) {
                const QString path = s.path + QLatin1Char('/') + QLatin1String(name);
                const double now = m_doc->resolveSetting(nullptr, path)->value().toDouble();
                // (to what a pixel changes)
                const double v = now + by / size;
                op->add(OperationSettingSet::value(path,
                                                   render::roundNear(v, v + 1.0 / scale() / size)));
            };
            offset("xOffset", m_panBy.x(), s.bounds.width());
            offset("yOffset", m_panBy.y(), s.bounds.height());
            m_doc->applyOperation(std::move(op));
        } catch (const Error&) {
        }
    } else if (sceneHandle(drag)) {
        if (m_dragScene.rotM == selectedScene()->rotM) {
            // not rotated: a click inside the scene chooses as elsewhere
            if (m_sceneInterior) {
                // (where nothing is drawn, the scene stays chosen)
                QString path = widgetAtPos(event->position());
                if (path == m_pagePath)
                    path = m_selected;
                if (!path.isEmpty())
                    emit widgetClicked(path, m_clickModifiers & ~Qt::AltModifier);
            }
        } else {
            // Veusz _SceneRotationItem.updateWidget()
            const std::array<double, 3> a = m_dragScene.angles();
            try {
                auto op = std::make_unique<OperationMultiple>(tr("rotate scene"));
                const char* names[3] = {"xRotation", "yRotation", "zRotation"};
                for (int i = 0; i < 3; ++i)
                    op->add(OperationSettingSet::value(m_dragScene.path + QLatin1Char('/') +
                                                           QLatin1String(names[i]),
                                                       a[size_t(i)]));
                m_doc->applyOperation(std::move(op));
            } catch (const Error&) {
            }
        }
    } else if (drag >= 16 && drag <= 20) {
        applyAxis(m_dragAxis);
    } else if (drag >= 13 && drag <= 15) {
        const render::LineBox& l = m_lines[size_t(m_dragItem)];
        if (m_dragLine.p1 != l.p1 || m_dragLine.p2 != l.p2)
            applyLine(m_dragLine);
    } else if (drag == 12) {
        const render::KeyBox& k = m_keys[size_t(m_dragItem)];
        if (m_dragBox != k.bounds)
            applyKey(k, m_dragBox);
    } else if (shapeHandle(drag)) {
        const render::ShapeBox& s = m_shapes[size_t(m_dragItem)];
        if (m_cropEdge >= 0 && m_dragShape.size != s.size) {
            // the box and the crop as one step
            static const char* names[4] = {"cropTop", "cropRight", "cropBottom", "cropLeft"};
            const render::ShapeBox moved = m_dragShape;
            const QString path = moved.path + QLatin1Char('/') + QLatin1String(names[m_cropEdge]);
            const double value = m_cropValue;
            m_doc->beginBatch(tr("crop picture"));
            applyShape(moved);
            try {
                m_doc->applyOperation(OperationSettingSet::value(path, value));
            } catch (const Error&) {
            }
            m_doc->endBatch();
        } else if (m_cropEdge < 0 && (m_dragShape.center != s.center ||
                                      m_dragShape.size != s.size || m_dragShape.angle != s.angle)) {
            if (!companions.empty())
                m_doc->beginBatch(tr("adjust shapes"));
            applyShape(m_dragShape);
            if (!companions.empty()) {
                for (const auto& [index, c] : companions)
                    applyShape(c);
                m_doc->endBatch();
            }
        }
        m_cropEdge = -1;
    } else if (drag == 5) {
        const render::LabelBox& l = m_labels[size_t(m_dragItem)];
        if (m_dragBox != l.bounds)
            applyLabel(l, l.cross + (m_dragBox.topLeft() - l.bounds.topLeft()));
    } else if (const render::MarginBox* b = selectedBox(); b && m_dragBox != b->bounds) {
        applyMargins(*b, m_dragBox); // (the document's change redraws)
    }
    if (group) {
        if (!group->by.isNull())
            for (const QString& p : movedTogether)
                moveWidget(p, group->by);
        m_doc->endBatch();
    }
    update();
}

void PageView::applyLabel(const render::LabelBox& box, QPointF cross) {
    // Veusz updateControlItem(): the position, rounded to the digits a
    // pixel further changes
    const QPointF pos = box.position(cross);
    const double pixel = 1 / scale();
    const QPointF next = box.position(cross + QPointF(pixel, pixel));
    try {
        auto op = std::make_unique<OperationMultiple>(tr("move label"));
        const std::pair<const char*, double> values[] = {
            {"xPos", render::roundNear(pos.x(), next.x())},
            {"yPos", render::roundNear(pos.y(), next.y())}};
        for (const auto& [name, v] : values) {
            const QString path = box.path + QLatin1Char('/') + QLatin1String(name);
            QVariantList list = m_doc->resolveSetting(nullptr, path)->value().toList();
            if (box.index >= list.size())
                return;
            list[box.index] = v;
            op->add(OperationSettingSet::value(path, list));
        }
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

void PageView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (m_preview)
        return;
    // (in the graph modes, a second click)
    if (m_clickMode != ClickMode::Select)
        return mousePressEvent(event);
    // Veusz _AxisRange.mouseDoubleClickEvent(): a range's end to Auto
    const int h = event->button() == Qt::LeftButton ? handleAt(event->position()) : -1;
    if (h == 18 || h == 19) {
        m_drag = -1;
        resetAxis(*selectedAxis(), h - 16);
        return;
    }
    if (h == 5 && editLabelAt(event->position()))
        return;
    QWidget::mouseDoubleClickEvent(event);
}

bool PageView::editLabelAt(QPointF pos) {
    int item = -1;
    if (handleAt(pos, &item) != 5 || item < 0)
        return false;
    finishLabelEdit(true);
    // (a drag begun by the first click let go)
    m_drag = -1;
    m_bodyPress = false;
    const render::LabelBox& box = m_labels[size_t(item)];
    QString text;
    try {
        text =
            m_doc->resolveSetting(nullptr, box.path + QStringLiteral("/label"))->value().toString();
    } catch (const Error&) {
        return false;
    }
    m_labelEditPath = box.path;
    m_labelEdit = new QLineEdit(text, this);
    m_labelEdit->setObjectName(QStringLiteral("LabelEditor"));
    // (over the text, wide enough to type in)
    QRectF r = QRectF(viewPos(box.bounds.topLeft()), viewPos(box.bounds.bottomRight()))
                   .normalized()
                   .adjusted(-4, 0, 4, 0);
    const QSize hint = m_labelEdit->sizeHint();
    r.setWidth(std::max(r.width(), 160.0));
    r.moveTop(r.center().y() - hint.height() / 2.0);
    r.setHeight(hint.height());
    m_labelEdit->setGeometry(r.toAlignedRect());
    m_labelEdit->selectAll();
    m_labelEdit->show();
    m_labelEdit->setFocus(Qt::MouseFocusReason);
    connect(m_labelEdit, &QLineEdit::editingFinished, this, [this] { finishLabelEdit(true); });
    return true;
}

void PageView::finishLabelEdit(bool accept) {
    QLineEdit* editor = std::exchange(m_labelEdit, nullptr);
    if (!editor)
        return;
    editor->disconnect(this);
    const QString text = editor->text();
    // (the focus back here first: hidden, the editor would pass it on to
    // the next widget, such as the tree, which may choose another one)
    if (editor->hasFocus())
        setFocus(Qt::OtherFocusReason);
    editor->hide();
    editor->deleteLater();
    if (accept) {
        try {
            const QString path = m_labelEditPath + QStringLiteral("/label");
            if (m_doc->resolveSetting(nullptr, path)->value().toString() != text)
                m_doc->applyOperation(OperationSettingSet::value(path, text));
        } catch (const Error&) {
            // (gone meanwhile)
        }
    }
}

void PageView::resetAxis(const render::AxisBox& box, int handle) {
    const char* name = box.resetSetting(handle) == 0 ? "min" : "max";
    try {
        auto op = std::make_unique<OperationMultiple>(tr("reset axis"));
        op->add(OperationSettingSet::value(box.path + QLatin1Char('/') + QLatin1String(name),
                                           QStringLiteral("Auto")));
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

void PageView::applyAxis(const render::AxisBox& moved) {
    try {
        const auto path = [&](const char* name) {
            return moved.path + QLatin1Char('/') + QLatin1String(name);
        };
        const auto value = [&](const char* name) {
            return m_doc->resolveSetting(nullptr, path(name))->value();
        };
        if (moved.zoomed()) {
            // the range's ends; only those that moved (Veusz allclose(),
            // rtol 1e-8) or were Auto
            const render::AxisBox::Range r = moved.range(1 / scale());
            auto op = std::make_unique<OperationMultiple>(tr("zoom axis"));
            const std::tuple<const char*, double, double> ends[] = {{"min", r.min, r.minRounded},
                                                                    {"max", r.max, r.maxRounded}};
            for (const auto& [name, exact, rounded] : ends) {
                const QVariant cur = value(name);
                const bool isAuto = cur.typeId() == QMetaType::QString;
                const double c = cur.toDouble();
                if ((isAuto || !(std::abs(exact - c) <= 1e-8 + 1e-8 * std::abs(c))) &&
                    std::isfinite(rounded))
                    op->add(OperationSettingSet::value(path(name), rounded));
            }
            m_doc->applyOperation(std::move(op));
        } else if (moved.moved()) {
            // the ends and line as fractions, to 3 decimals
            const render::AxisBox::Fractions f = moved.fractions();
            auto op = std::make_unique<OperationMultiple>(tr("adjust axis"));
            const std::pair<const char*, double> values[] = {
                {"lowerPosition", f.lower}, {"upperPosition", f.upper}, {"otherPosition", f.other}};
            for (const auto& [name, v] : values)
                if (value(name).toDouble() != v)
                    op->add(OperationSettingSet::value(path(name), std::round(v * 1000) / 1000));
            m_doc->applyOperation(std::move(op));
        }
    } catch (const Error&) {
    }
}

void PageView::applyLine(const render::LineBox& moved) {
    try {
        auto op = std::make_unique<OperationMultiple>(tr("adjust lines"));
        for (const render::LineBox::Value& v : moved.values(moved.p1, moved.p2, 1 / scale())) {
            if (!std::isfinite(v.exact))
                return;
            const QString path = moved.path + QLatin1Char('/') + v.name;
            const QVariant value = m_doc->resolveSetting(nullptr, path)->value();
            QVariantList list =
                value.typeId() == QMetaType::QVariantList ? value.toList() : QVariantList{value};
            if (list.isEmpty())
                return;
            const qsizetype i = std::min(qsizetype(moved.index), list.size() - 1);
            if (render::LineBox::changes(list[i].toDouble(), v))
                list[i] = v.rounded;
            op->add(OperationSettingSet::value(path, list));
        }
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

void PageView::applyKey(const render::KeyBox& key, const QRectF& moved) {
    const render::KeyBox::Settings s = key.settings(moved, keySnap());
    const std::pair<const char*, QVariant> values[] = {{"horzPosn", s.horzPosn},
                                                       {"vertPosn", s.vertPosn},
                                                       {"horzManual", s.horzManual},
                                                       {"vertManual", s.vertManual}};
    try {
        auto op = std::make_unique<OperationMultiple>(tr("move key"));
        for (const auto& [name, v] : values)
            op->add(
                OperationSettingSet::value(key.path + QLatin1Char('/') + QLatin1String(name), v));
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

double PageView::gridStep() const {
    const Preferences& prefs = Preferences::instance();
    if (!prefs.value(QStringLiteral("snap_grid")).toBool())
        return 0;
    return prefs.value(QStringLiteral("snap_grid_mm")).toInt() * 72 / 25.4;
}

std::vector<QRectF> PageView::snapTargets(const QRectF& moving) const {
    // the page, and the other widgets but those dragged (and their parts)
    std::vector<QRectF> t{QRectF(QPointF(0, 0), m_list.pageSize())};
    // (the one dragged, which need not be the current one, and those
    // moving with it)
    const QString dragged = draggedPath();
    QStringList movingPaths = {dragged};
    if (m_drag == 4 || m_drag == 5 || m_drag == 10 || m_drag == 12 || m_drag == 13)
        movingPaths << movedWith(dragged);
    const auto other = [&](const QString& path) {
        return std::none_of(movingPaths.begin(), movingPaths.end(), [&](const QString& m) {
            return path == m || path.startsWith(m + QLatin1Char('/'));
        });
    };
    // the major ticks of the axes of graphs `moving` is over, each a
    // point on its axis line (not those moving with it)
    const QPointF centre = moving.center();
    for (const render::AxisBox& a : m_axes)
        if (a.maxposn.contains(centre) && other(a.path))
            for (double c : a.ticks)
                t.emplace_back(a.horizontal ? QPointF(c, a.axispos) : QPointF(a.axispos, c),
                               QSizeF(0, 0));
    for (const render::MarginBox& b : m_boxes)
        if (!b.page && other(b.path))
            t.push_back(b.bounds);
    for (const render::ShapeBox& b : m_shapes)
        if (other(b.path))
            t.push_back(
                QPolygonF{b.corner(0), b.corner(1), b.corner(3), b.corner(2)}.boundingRect());
    for (const render::LabelBox& b : m_labels)
        if (other(b.path))
            t.push_back(b.bounds);
    for (const render::KeyBox& b : m_keys)
        if (other(b.path))
            t.push_back(b.bounds);
    for (const render::LineBox& b : m_lines)
        if (other(b.path))
            t.push_back(QRectF(b.p1, b.p2).normalized());
    return t;
}

QPointF PageView::snapOffset(const QRectF& moving, Qt::KeyboardModifiers modifiers) {
    m_guides.clear();
    if (modifiers & Qt::AltModifier)
        return {};
    render::Snap s =
        render::snapRect(moving, snapTargets(moving), kSnapPixels / scale(), gridStep());
    m_guides = std::move(s.guides);
    return s.offset;
}

QPointF PageView::snapPoint(QPointF point, Qt::KeyboardModifiers modifiers) {
    return point + snapOffset(QRectF(point, QSizeF(0, 0)), modifiers);
}

std::optional<QRectF> PageView::movableBounds(const QString& path) const {
    if (path.isEmpty())
        return std::nullopt;
    QRectF r;
    for (const render::ShapeBox& b : m_shapes)
        if (b.path == path)
            r |= QPolygonF{b.corner(0), b.corner(1), b.corner(3), b.corner(2)}.boundingRect();
    for (const render::LineBox& b : m_lines)
        if (b.path == path)
            r |= QRectF(b.p1, b.p2).normalized().adjusted(-1e-9, -1e-9, 1e-9, 1e-9);
    for (const render::LabelBox& b : m_labels)
        if (b.path == path)
            r |= b.bounds;
    for (const render::KeyBox& b : m_keys)
        if (b.path == path)
            r |= b.bounds;
    if (!r.isNull())
        return r;
    for (const render::MarginBox& b : m_boxes)
        if (b.path == path && !b.page)
            return b.bounds;
    return std::nullopt;
}

void PageView::moveWidget(const QString& path, QPointF d, const QString& as) {
    // (copies: the document's changes rebuild the boxes)
    std::vector<render::ShapeBox> shapes;
    std::vector<render::LineBox> lines;
    std::vector<render::LabelBox> labels;
    std::optional<render::KeyBox> key;
    std::optional<render::MarginBox> margins;
    for (const render::ShapeBox& b : m_shapes)
        if (b.path == path)
            shapes.push_back(b);
    for (const render::LineBox& b : m_lines)
        if (b.path == path)
            lines.push_back(b);
    for (const render::LabelBox& b : m_labels)
        if (b.path == path)
            labels.push_back(b);
    for (const render::KeyBox& b : m_keys)
        if (b.path == path)
            key = b;
    for (const render::MarginBox& b : m_boxes)
        if (b.path == path && !b.page)
            margins = b;
    // (a copy: in the same parent, set as the widget is)
    const auto rename = [&as](auto& items) {
        if (!as.isEmpty())
            for (auto& b : items)
                b.path = as;
    };
    rename(shapes);
    rename(lines);
    rename(labels);
    if (key && !as.isEmpty())
        key->path = as;
    if (margins && !as.isEmpty())
        margins->path = as;
    for (render::ShapeBox s : shapes) {
        s.center += d;
        applyShape(s);
    }
    for (render::LineBox l : lines) {
        l.p1 += d;
        l.p2 += d;
        applyLine(l);
    }
    for (const render::LabelBox& l : labels)
        applyLabel(l, l.cross + d);
    if (key)
        applyKey(*key, key->bounds.translated(d));
    if (shapes.empty() && lines.empty() && labels.empty() && !key && margins)
        applyMargins(*margins, margins->bounds.translated(d));
}

QStringList PageView::movedWith(const QString& path) const {
    const auto inside = [](const QString& p, const QString& outer) {
        return p.startsWith(outer + QLatin1Char('/'));
    };
    QStringList moved;
    for (const QString& p : m_selection)
        if (p != path && p != m_pagePath && !moved.contains(p) && !inside(path, p) &&
            movableBounds(p))
            moved << p;
    // (a widget inside another moved moves with it)
    QStringList out;
    for (const QString& p : moved)
        if (!inside(p, path) && std::none_of(moved.begin(), moved.end(),
                                             [&](const QString& o) { return inside(p, o); }))
            out << p;
    return out;
}

QString PageView::draggedPath() const {
    const auto at = [this](const auto& items) {
        return m_dragItem >= 0 && size_t(m_dragItem) < items.size() ? items[size_t(m_dragItem)].path
                                                                    : m_selected;
    };
    if (m_drag >= 13 && m_drag <= 15)
        return at(m_lines);
    if (m_drag == 12)
        return at(m_keys);
    if (shapeHandle(m_drag))
        return at(m_shapes);
    if (m_drag == 5)
        return at(m_labels);
    return m_selected; // (margin boxes, axes and scenes: the current one's)
}

std::optional<PageView::GroupMove> PageView::moveDrag() const {
    GroupMove g;
    if (m_drag == 10 && m_cropEdge < 0) {
        const render::ShapeBox& s = m_shapes[size_t(m_dragItem)];
        g = {s.path, m_dragShape.center - s.center};
    } else if (m_drag == 13) {
        const render::LineBox& l = m_lines[size_t(m_dragItem)];
        g = {l.path, m_dragLine.p1 - l.p1};
    } else if (m_drag == 5) {
        const render::LabelBox& l = m_labels[size_t(m_dragItem)];
        g = {l.path, m_dragBox.topLeft() - l.bounds.topLeft()};
    } else if (m_drag == 12) {
        const render::KeyBox& k = m_keys[size_t(m_dragItem)];
        g = {k.path, m_dragBox.topLeft() - k.bounds.topLeft()};
    } else if (const render::MarginBox* b = selectedBox(); m_drag == 4 && b) {
        g = {b->path, m_dragBox.topLeft() - b->bounds.topLeft()};
    } else {
        return std::nullopt;
    }
    return g;
}

std::optional<PageView::GroupMove> PageView::groupMove() const {
    std::optional<GroupMove> g = moveDrag();
    if (g && movedWith(g->path).isEmpty())
        return std::nullopt;
    return g;
}

QPointF PageView::constrained(QPointF d, Qt::KeyboardModifiers modifiers) {
    if (!(modifiers & Qt::ShiftModifier))
        return d;
    return std::abs(d.x()) >= std::abs(d.y()) ? QPointF(d.x(), 0) : QPointF(0, d.y());
}

void PageView::keepGuides(bool vertical) {
    std::erase_if(m_guides, [vertical](const QLineF& g) { return (g.dx() == 0) != vertical; });
}

QPointF PageView::snapMove(const QRectF& moving, QPointF d, Qt::KeyboardModifiers modifiers) {
    d = constrained(d, modifiers);
    QPointF off = snapOffset(moving.translated(d), modifiers);
    if (modifiers & Qt::ShiftModifier) {
        // (kept across or down: snapped that way only)
        const bool across = d.y() == 0;
        (across ? off.ry() : off.rx()) = 0;
        keepGuides(across);
    }
    return d + off;
}

QPointF PageView::rotatorPos(const render::ShapeBox& s) const {
    // (PowerPoint's place for it: Veusz's is on the top edge, which here
    // has a handle resizing the box)
    const double a = s.angle * 3.14159265358979323846 / 180;
    return viewPos(s.rotator()) + kRotatorPixels * QPointF(std::sin(a), -std::cos(a));
}

QStringList PageView::pageWidgets() const {
    if (!m_hasPage)
        return {};
    const QSizeF size = m_list.pageSize();
    // (and those reaching out of the page)
    return render::widgetsWithin(m_list,
                                 QRectF(QPointF(), size)
                                     .adjusted(-10 * size.width(), -10 * size.height(),
                                               10 * size.width(), 10 * size.height()),
                                 m_pagePath);
}

QStringList PageView::duplicate(const QStringList& paths, QPointF by) {
    // (a widget inside another copied goes with it)
    QStringList outer;
    for (const QString& p : paths)
        if (!outer.contains(p) && std::none_of(paths.begin(), paths.end(), [&p](const QString& q) {
                return p.startsWith(q + QLatin1Char('/'));
            }))
            outer << p;
    QStringList created;
    m_doc->beginBatch(outer.size() == 1 ? tr("duplicate widget") : tr("duplicate widgets"));
    try {
        for (const QString& p : outer) {
            const Widget* w = m_doc->resolveWidget(nullptr, p);
            if (w->isRoot())
                continue;
            const QString text = widgetsMimeText({w});
            const QString parent = w->parent()->path();
            const QStringList made = pasteWidgets(*m_doc, parent, text);
            if (made.isEmpty())
                continue;
            created << made.first();
            // (placed as the widget would be, moved)
            if (!by.isNull())
                moveWidget(p, by, made.first());
        }
    } catch (const Error&) {
        m_doc->abortBatch();
        return {};
    }
    if (created.isEmpty()) {
        m_doc->abortBatch();
        return {};
    }
    m_doc->endBatch();
    emit widgetsCreated(created);
    return created;
}

void PageView::cropDrag(QPointF p) {
    // the edge moved in by the mouse's move across it (in the box's own
    // turned frame), the far edge staying; the picture cut by as much of
    // what was shown (plan §8.2)
    const render::ShapeBox& s = m_shapes[size_t(m_dragItem)];
    QTransform toBox;
    toBox.rotate(-s.angle);
    const QPointF local = toBox.map(p - m_dragStart);
    const bool across = m_cropEdge == 1 || m_cropEdge == 3;
    const double extent = across ? s.size.width() : s.size.height();
    double in = m_cropEdge == 3   ? local.x()
                : m_cropEdge == 1 ? -local.x()
                : m_cropEdge == 0 ? local.y()
                                  : -local.y();
    static const char* names[4] = {"cropTop", "cropRight", "cropBottom", "cropLeft"};
    const auto crop = [&](int edge) {
        try {
            return m_doc
                ->resolveSetting(nullptr, s.path + QLatin1Char('/') + QLatin1String(names[edge]))
                ->value()
                .toDouble();
        } catch (const Error&) {
            return 0.0;
        }
    };
    const double here = crop(m_cropEdge), there = crop((m_cropEdge + 2) % 4);
    const double shown = 1 - here - there;
    if (extent <= 0 || shown <= 0)
        return;
    // (not past the picture's own edge, nor all of it)
    in = std::clamp(in, -here / shown * extent, extent * (1 - 0.01 / shown));
    m_cropValue = std::clamp(here + in / extent * shown, 0.0, 0.99 - there);
    m_dragShape = s;
    QTransform fromBox;
    fromBox.rotate(s.angle);
    const QPointF shift = across ? QPointF(m_cropEdge == 3 ? in / 2 : -in / 2, 0)
                                 : QPointF(0, m_cropEdge == 0 ? in / 2 : -in / 2);
    m_dragShape.center += fromBox.map(shift);
    if (across)
        m_dragShape.size.rwidth() = extent - in;
    else
        m_dragShape.size.rheight() = extent - in;
}

bool PageView::nudgeSelected(QPointF d) {
    // (with the other selected widgets)
    const bool current = movableBounds(m_selected).has_value();
    const QStringList others = movedWith(m_selected);
    if (!current && others.isEmpty())
        return false;
    m_doc->applyBatch(others.isEmpty() ? tr("move widget") : tr("move widgets"), [&] {
        if (current)
            moveWidget(m_selected, d);
        for (const QString& p : others)
            moveWidget(p, d);
    });
    return true;
}

int PageView::movableCount(const QStringList& paths) const {
    return int(std::count_if(paths.begin(), paths.end(),
                             [&](const QString& p) { return movableBounds(p).has_value(); }));
}

void PageView::arrange(const QStringList& paths, Arrange how) {
    std::vector<std::pair<QString, QRectF>> items;
    QRectF all;
    for (const QString& p : paths)
        if (const std::optional<QRectF> b = movableBounds(p)) {
            items.emplace_back(p, *b);
            all |= *b;
        }
    const bool distribute = how == Arrange::DistributeAcross || how == Arrange::DistributeDown;
    if (items.size() < (distribute ? 3u : 2u))
        return;
    // the moves first: each applied rebuilds the boxes
    std::vector<QPointF> moves(items.size());
    if (distribute) {
        // (in order of their centres; the gaps between them made equal)
        const bool across = how == Arrange::DistributeAcross;
        const auto lo = [&](const QRectF& r) { return across ? r.left() : r.top(); };
        const auto len = [&](const QRectF& r) { return across ? r.width() : r.height(); };
        std::vector<size_t> order(items.size());
        for (size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return lo(items[a].second) + len(items[a].second) / 2 <
                   lo(items[b].second) + len(items[b].second) / 2;
        });
        const QRectF& first = items[order.front()].second;
        const QRectF& last = items[order.back()].second;
        double total = 0;
        for (const auto& it : items)
            total += len(it.second);
        const double gap = (lo(last) + len(last) - lo(first) - total) / double(items.size() - 1);
        double at = lo(first);
        for (size_t i : order) {
            const double d = at - lo(items[i].second);
            moves[i] = across ? QPointF(d, 0) : QPointF(0, d);
            at += len(items[i].second) + gap;
        }
    } else {
        for (size_t i = 0; i < items.size(); ++i) {
            const QRectF& r = items[i].second;
            switch (how) {
            case Arrange::Left:
                moves[i] = QPointF(all.left() - r.left(), 0);
                break;
            case Arrange::Center:
                moves[i] = QPointF(all.center().x() - r.center().x(), 0);
                break;
            case Arrange::Right:
                moves[i] = QPointF(all.right() - r.right(), 0);
                break;
            case Arrange::Top:
                moves[i] = QPointF(0, all.top() - r.top());
                break;
            case Arrange::Middle:
                moves[i] = QPointF(0, all.center().y() - r.center().y());
                break;
            default:
                moves[i] = QPointF(0, all.bottom() - r.bottom());
                break;
            }
        }
    }
    m_doc->applyBatch(distribute ? tr("distribute widgets") : tr("align widgets"), [&] {
        for (size_t i = 0; i < items.size(); ++i)
            if (std::abs(moves[i].x()) > 1e-9 || std::abs(moves[i].y()) > 1e-9)
                moveWidget(items[i].first, moves[i]);
    });
}

void PageView::applyShape(const render::ShapeBox& moved) {
    // Veusz updateControlItem(): the position, size as fractions of the
    // parent's, and angle (not rounded); in lists cycled when drawing, the
    // last value stands for later positions
    // (Feusz sizeMode axes: the size as spans of the axes)
    const std::array<double, 4> box = moved.values();
    const std::pair<const char*, double> values[] = {{"xPos", box[0]},
                                                     {"yPos", box[1]},
                                                     {"width", box[2]},
                                                     {"height", box[3]},
                                                     {"rotate", moved.angle}};
    try {
        auto op = std::make_unique<OperationMultiple>(tr("adjust shape"));
        for (const auto& [name, v] : values) {
            if (!std::isfinite(v))
                return;
            const QString path = moved.path + QLatin1Char('/') + QLatin1String(name);
            const QVariant value = m_doc->resolveSetting(nullptr, path)->value();
            QVariantList list =
                value.typeId() == QMetaType::QVariantList ? value.toList() : QVariantList{value};
            if (list.isEmpty())
                return;
            list[std::min(qsizetype(moved.index), list.size() - 1)] = v;
            op->add(OperationSettingSet::value(path, list));
        }
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

void PageView::applyMargins(const render::MarginBox& box, const QRectF& moved) {
    if (box.page) {
        // Veusz ControlMarginBox.setPageSize(): its width and height, in
        // the units they are in
        if (moved.width() <= 0 || moved.height() <= 0)
            return;
        try {
            auto op = std::make_unique<OperationMultiple>(tr("change page size"));
            const std::pair<const char*, double> sizes[] = {{"width", moved.width()},
                                                            {"height", moved.height()}};
            for (const auto& [name, pt] : sizes) {
                const QString path =
                    (box.path == QLatin1String("/") ? box.path : box.path + QLatin1Char('/')) +
                    QLatin1String(name);
                const Setting* s = m_doc->resolveSetting(nullptr, path);
                const QString text = render::distanceFromPt(pt, s->toUIText(), 0);
                op->add(OperationSettingSet::value(path, s->fromUIText(text)));
            }
            m_doc->applyOperation(std::move(op));
        } catch (const Error&) {
        }
        return;
    }
    const QSizeF page = m_list.pageSize();
    const double maxdim = std::max(page.width(), page.height());
    const std::pair<const char*, double> margins[] = {
        {"leftMargin", moved.left() - box.maximum.left()},
        {"rightMargin", box.maximum.right() - moved.right()},
        {"topMargin", moved.top() - box.maximum.top()},
        {"bottomMargin", box.maximum.bottom() - moved.bottom()}};
    try {
        auto op = std::make_unique<OperationMultiple>(tr("resize margins"));
        for (const auto& [name, pt] : margins) {
            const QString path = box.path + QLatin1Char('/') + QLatin1String(name);
            const Setting* s = m_doc->resolveSetting(nullptr, path);
            const QString text = render::distanceFromPt(pt, s->toUIText(), maxdim);
            op->add(OperationSettingSet::value(path, s->fromUIText(text)));
        }
        m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
        // (a setting that is not a distance: left as it was)
    }
}

void PageView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    if (!m_hasPage) {
        p.drawText(rect(), Qt::AlignCenter, tr("No page"));
        return;
    }
    const QSizeF pt = m_list.pageSize();
    const double scale = this->scale();
    const QRectF pageRect = this->pageRect();

    // paper: a shadow, and where the page's own background is hidden the
    // page colour (Veusz color_page)
    p.fillRect(pageRect.translated(3, 3), QColor(0, 0, 0, 60));
    p.fillRect(pageRect, uiColor(QStringLiteral("page")));

    p.save();
    p.translate(pageRect.topLeft());
    p.scale(scale, scale);
    p.setClipRect(QRectF(QPointF(0, 0), pt));
    // (Veusz plot_antialias)
    render::replay(m_list, p,
                   Preferences::instance().value(QStringLiteral("plot_antialias")).toBool());
    p.restore();
    // (a newer page is being drawn: this one is out of date)
    if (m_job) {
        const QString text = tr("Drawing…");
        const QRectF box = QRectF(p.fontMetrics().boundingRect(text)).adjusted(-8, -4, 8, 4);
        const QRectF at(pageRect.topRight() + QPointF(-box.width() - 6, 6), box.size());
        p.fillRect(at, QColor(0, 0, 0, 150));
        p.setPen(Qt::white);
        p.drawText(at, Qt::AlignCenter, text);
    }
    // the grid widgets snap to (if its lines are not too close to see)
    if (const double step = gridStep(); step > 0 && step * scale >= 4) {
        QPen pen(QColor(128, 128, 128, 70), 1);
        pen.setCosmetic(true);
        p.setPen(pen);
        for (double x = step; x < pt.width(); x += step)
            p.drawLine(QLineF(viewPos(QPointF(x, 0)), viewPos(QPointF(x, pt.height()))));
        for (double y = step; y < pt.height(); y += step)
            p.drawLine(QLineF(viewPos(QPointF(0, y)), viewPos(QPointF(pt.width(), y))));
    }

    p.setPen(QPen(Qt::darkGray, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(pageRect);

    // (Feusz, plan §7.6) results out of date: a frame around what shows
    // them, and their operations named
    if (!m_outOfDate.empty()) {
        QStringList names;
        p.save();
        p.setPen(QPen(QColor(220, 120, 0), 1.5, Qt::DashLine));
        for (const auto& [path, operations] : m_outOfDate) {
            if (const auto box = movableBounds(path))
                p.drawRect(QRectF(viewPos(box->topLeft()), viewPos(box->bottomRight()))
                               .normalized()
                               .adjusted(-3, -3, 3, 3));
            names += operations;
        }
        names.removeDuplicates();
        const QString text = tr("Out of date: %1").arg(names.join(QStringLiteral(", ")));
        const QRectF box = QRectF(p.fontMetrics().boundingRect(text)).adjusted(-8, -4, 8, 4);
        const QRectF at(pageRect.topLeft() + QPointF(6, 6), box.size());
        p.fillRect(at, QColor(220, 120, 0));
        p.setPen(Qt::white);
        p.drawText(at, Qt::AlignCenter, text);
        p.restore();
    }

    if (m_preview) {
        const auto frame = [&](const QString& path, const QPen& pen, double by) {
            if (path == m_pagePath)
                return;
            QRectF drawn = render::drawnBounds(m_list, path);
            if (drawn.isNull())
                if (const auto box = movableBounds(path))
                    drawn = *box;
            if (drawn.isNull())
                return;
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(viewPos(drawn.topLeft()), viewPos(drawn.bottomRight()))
                           .normalized()
                           .adjusted(-by, -by, by, by));
        };
        const QColor c = palette().color(QPalette::Highlight);
        if (!m_target.isEmpty())
            frame(m_target, QPen(c, 1, Qt::DashLine), 5);
        for (const QString& path : m_marked)
            frame(path, QPen(c, 2), 2);
        return;
    }

    // a scene's box and rotation controls (Veusz _SceneRotationItem)
    if (const std::optional<render::SceneBox> scene = sceneBox()) {
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        const std::array<QPointF, 8> pts = scene->corners();
        static constexpr int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {0, 2}, {4, 5}, {5, 7},
                                             {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (int i = 0; i < 12; ++i) {
            // (the axes' edges wider, named at their ends)
            const char* name = i == 0 ? "x" : i == 3 ? "y" : i == 8 ? "z" : nullptr;
            p.setPen(QPen(c, name ? 3 : 1));
            const QPointF b = viewPos(pts[size_t(edges[i][1])]);
            p.drawLine(viewPos(pts[size_t(edges[i][0])]), b);
            if (name)
                p.drawText(b + QPointF(3, -3), QLatin1String(name));
        }
        // arrows: all ways, up and down, left and right, round
        static constexpr char16_t glyphs[4] = {0x2725, 0x2195, 0x2194, 0x21bb};
        for (int i = 0; i < 4; ++i) {
            const QRectF r = sceneControl(i);
            p.setPen(QPen(c, 1));
            p.setBrush(palette().color(QPalette::Base));
            p.drawRoundedRect(r, 3, 3);
            p.drawText(r, Qt::AlignCenter, QString(QChar(glyphs[i])));
        }
    }
    // The selected widgets' controls (Veusz PlotWindow.updateControlGraphs():
    // those of each selected widget). The widget chosen last shows its
    // margin box, axis or key; every selected line, shape and label its own.
    bool controlled = sceneBox().has_value();
    // a margin box: its edges and corners (Veusz _GraphMarginBox)
    if (const std::optional<QRectF> box = marginBox()) {
        controlled = true;
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        p.setPen(QPen(c, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(viewPos(box->topLeft()), viewPos(box->bottomRight())));
        p.setPen(QPen(c, 1));
        p.setBrush(uiColor(QStringLiteral("cntrlcorner")));
        for (int i = 0; i < 4; ++i)
            p.drawRect(QRectF(viewPos(corner(*box, i)) - QPointF(kHandleHalf, kHandleHalf),
                              QSizeF(2 * kHandleHalf, 2 * kHandleHalf)));
    } else if (const std::optional<render::AxisBox> axis = axisBox()) {
        controlled = true;
        // an axis' line (as zoomed), ends and range's ends (Veusz
        // _GraphAxisLine)
        const render::AxisBox& a = *axis;
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        const double lo = a.zoomed() ? a.minzoom : a.minpos;
        const double hi = a.zoomed() ? a.maxzoom : a.maxpos;
        p.setPen(QPen(c, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawLine(viewPos(a.horizontal ? QPointF(lo, a.axispos) : QPointF(a.axispos, lo)),
                   viewPos(a.horizontal ? QPointF(hi, a.axispos) : QPointF(a.axispos, hi)));
        p.setPen(QPen(c, 1));
        for (int i = 0; i < (a.zoomable ? 4 : 2); ++i) {
            p.setBrush(i < 2 ? uiColor(QStringLiteral("cntrlcorner")) : c);
            p.drawRect(QRectF(viewPos(axisHandle(a, i)) - QPointF(kHandleHalf, kHandleHalf),
                              QSizeF(2 * kHandleHalf, 2 * kHandleHalf)));
        }
    } else if (const std::optional<QRectF> key = keyBox()) {
        controlled = true;
        // a key's box: red and dotted where it would snap (Veusz
        // _GraphControlKey.updatePen())
        const render::KeyBox* k = selectedKey();
        const bool snapped = m_drag == 12 && k && k->snap(*key, keySnap());
        p.setPen(snapped ? QPen(Qt::red, 2, Qt::DotLine)
                         : QPen(palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(viewPos(key->topLeft()), viewPos(key->bottomRight())));
    }
    if (const std::vector<render::LineBox> lines = lineBoxes(); !lines.empty()) {
        // a line and its ends (Veusz _GraphLine)
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        for (const render::LineBox& l : lines) {
            p.setPen(QPen(c, 1, Qt::DashLine));
            p.drawLine(viewPos(l.p1), viewPos(l.p2));
            p.setPen(QPen(c, 1));
            p.setBrush(uiColor(QStringLiteral("cntrlcorner")));
            p.drawEllipse(viewPos(l.p1), kHandleHalf + 0.5, kHandleHalf + 0.5);
            p.drawEllipse(viewPos(l.p2), kHandleHalf + 0.5, kHandleHalf + 0.5);
        }
    }
    if (const std::vector<render::ShapeBox> shapes = shapeBoxes(); !shapes.empty()) {
        // a shape's outline, corners and rotator (Veusz _GraphResizableBox)
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        for (const render::ShapeBox& s : shapes) {
            QPolygonF outline;
            for (int i : {0, 1, 3, 2, 0})
                outline << viewPos(s.corner(i));
            p.setPen(QPen(c, 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawPolyline(outline);
            p.setPen(QPen(c, 1));
            p.setBrush(uiColor(QStringLiteral("cntrlcorner")));
            for (int i = 0; i < 4; ++i)
                p.drawRect(QRectF(viewPos(s.corner(i)) - QPointF(kHandleHalf, kHandleHalf),
                                  QSizeF(2 * kHandleHalf, 2 * kHandleHalf)));
            // (plan §8.2) the edges' middles, and the rotator above
            for (int e = 0; e < 4; ++e)
                p.drawRect(QRectF(viewPos(s.edgeMiddle(e)) - QPointF(kHandleHalf, kHandleHalf),
                                  QSizeF(2 * kHandleHalf, 2 * kHandleHalf)));
            p.drawLine(viewPos(s.rotator()), rotatorPos(s));
            p.drawEllipse(rotatorPos(s), kHandleHalf + 0.5, kHandleHalf + 0.5);
        }
    }
    if (const std::vector<QRectF> labels = labelBoxes(); !labels.empty()) {
        // a label's boxes and positions (Veusz _GraphMovableBox)
        const QColor c = uiColor(QStringLiteral("cntrlline"));
        for (size_t i = 0, k = 0; i < m_labels.size(); ++i) {
            if (!isSelected(m_labels[i].path))
                continue;
            const QRectF& r = labels[k++];
            p.setPen(QPen(c, 1, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(viewPos(r.topLeft()), viewPos(r.bottomRight())));
            p.setPen(QPen(c, 1));
            p.setBrush(uiColor(QStringLiteral("cntrlcorner")));
            const QPointF cross =
                viewPos(m_labels[i].cross + (r.topLeft() - m_labels[i].bounds.topLeft()));
            p.drawRect(QRectF(cross - QPointF(kHandleHalf, kHandleHalf),
                              QSizeF(2 * kHandleHalf, 2 * kHandleHalf)));
        }
    }
    // (plan §8.2) the handle under the mouse, highlighted
    if (m_hover && m_drag < 0)
        if (const std::optional<QPointF> at = handleViewPos(m_hoverHandle, m_hoverItem)) {
            p.setPen(QPen(palette().color(QPalette::Highlight), 1));
            p.setBrush(palette().color(QPalette::Highlight));
            p.drawRect(QRectF(*at - QPointF(kHandleHalf + 1, kHandleHalf + 1),
                              QSizeF(2 * kHandleHalf + 2, 2 * kHandleHalf + 2)));
        }
    // the other selected widgets (not the page itself): their outlines
    {
        QStringList others = m_selection;
        if (!controlled && !others.contains(m_selected))
            others << m_selected;
        if (controlled)
            others.removeAll(m_selected);
        const auto hasControls = [this](const QString& path) {
            const auto is = [&path](const auto& item) { return item.path == path; };
            return std::any_of(m_lines.begin(), m_lines.end(), is) ||
                   std::any_of(m_shapes.begin(), m_shapes.end(), is) ||
                   std::any_of(m_labels.begin(), m_labels.end(), is);
        };
        p.setPen(QPen(palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        const std::optional<GroupMove> g = groupMove();
        const QStringList with = g ? movedWith(g->path) : QStringList();
        for (const QString& path : others) {
            if (path.isEmpty() || path == m_pagePath || hasControls(path))
                continue;
            QRectF drawn = render::drawnBounds(m_list, path);
            if (!drawn.isNull() && with.contains(path))
                drawn.translate(g->by);
            if (!drawn.isNull()) {
                const QRectF view(pageRect.topLeft() + drawn.topLeft() * scale,
                                  drawn.size() * scale);
                p.drawRect(view.adjusted(-2, -2, 2, 2));
            }
        }
    }
    // the rectangle being dragged to select in
    if (m_band) {
        p.setPen(QPen(palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(m_band->normalized());
    }
    // where a dragged widget snapped
    if (!m_guides.empty()) {
        QPen pen(QColor(255, 0, 255), 1);
        pen.setCosmetic(true);
        p.setPen(pen);
        for (const QLineF& g : m_guides)
            p.drawLine(QLineF(viewPos(g.p1()), viewPos(g.p2())));
    }
    // Veusz zoomrect: the rectangle being drawn to zoom into
    if (m_zoomStart) {
        p.setPen(QPen(palette().color(QPalette::Highlight), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(*m_zoomStart, m_zoomEnd).normalized());
    }
    if (m_pick) {
        // Veusz PickerCrosshairItem: a black square ring and cross, the
        // same size at any zoom
        const QPointF c = viewPos(m_pick.pos);
        QPainterPath cross;
        cross.addRect(QRectF(c - QPointF(4, 4), QSizeF(8, 8)));
        cross.addRect(QRectF(c - QPointF(5, 5), QSizeF(10, 10)));
        cross.moveTo(c - QPointF(8, 0));
        cross.lineTo(c + QPointF(8, 0));
        cross.moveTo(c - QPointF(0, 8));
        cross.lineTo(c + QPointF(0, 8));
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::black);
        p.drawPath(cross);
    }
}

void PageView::pick(QPointF pos) {
    // Veusz doPick(): hidden if there is nothing to pick
    const render::PickInfo info = render::pickNearest(m_picks, pagePos(pos));
    if (!info) {
        m_pick = {};
        update();
        return;
    }
    setPicked(info);
    m_pickX = info.pos.x();
}

void PageView::setPicked(const render::PickInfo& info) {
    m_pick = info;
    const render::PickSet& set = m_picks[size_t(info.set)];
    m_pickPath = set.path;
    update();
    const QString name = set.path.section(QLatin1Char('/'), -1);
    const int sigFigs = Preferences::instance().value(QStringLiteral("picker_sig_figs")).toInt();
    emit pointPicked(render::pickText(set, info, name, sigFigs));
}

void PageView::keyPressEvent(QKeyEvent* event) {
    const int k = event->key();
    if (m_labelEdit && k == Qt::Key_Escape) {
        // (from the label's editor: not set)
        finishLabelEdit(false);
        event->accept();
        return;
    }
    if (m_clickMode != ClickMode::Select && k == Qt::Key_Escape) {
        event->accept();
        emit clickModeLeft();
        return;
    }
    if (m_clickMode == ClickMode::Select && !m_pick) {
        // (plan §8.2, as PowerPoint) Esc stops a drag, or chooses nothing
        // but the page; Ctrl+A chooses all on it
        if (k == Qt::Key_Escape && (m_drag >= 0 || m_band)) {
            cancelDrag();
            m_band.reset();
            update();
            event->accept();
            return;
        }
        if (k == Qt::Key_Escape && m_hasPage && m_selected != m_pagePath) {
            emit widgetClicked(m_pagePath);
            event->accept();
            return;
        }
        if (event->matches(QKeySequence::SelectAll) && m_drag < 0) {
            if (const QStringList all = pageWidgets(); !all.isEmpty())
                emit widgetsBanded(all);
            event->accept();
            return;
        }
    }
    // Veusz keyPressEvent(): the arrow keys move the picker, if shown
    const bool arrow =
        k == Qt::Key_Left || k == Qt::Key_Right || k == Qt::Key_Up || k == Qt::Key_Down;
    if (arrow && !m_pick && m_clickMode == ClickMode::Select && m_drag < 0) {
        // otherwise (plan §8.2) they move what is selected: a pixel, or
        // ten with Shift
        const double step = (event->modifiers() & Qt::ShiftModifier ? 10.0 : 1.0) / scale();
        const QPointF d = k == Qt::Key_Left    ? QPointF(-step, 0)
                          : k == Qt::Key_Right ? QPointF(step, 0)
                          : k == Qt::Key_Up    ? QPointF(0, -step)
                                               : QPointF(0, step);
        if (nudgeSelected(d)) {
            event->accept();
            return;
        }
    }
    if (!m_pick || !arrow)
        return QWidget::keyPressEvent(event);
    event->accept();
    if (k == Qt::Key_Left || k == Qt::Key_Right) {
        // the previous or next point of the plotter
        if (const render::PickInfo next = render::pickNext(m_picks, m_pick, k == Qt::Key_Right)) {
            setPicked(next);
            m_pickX = next.pos.x();
        }
    } else if (const render::PickInfo next =
                   render::pickVertical(m_picks, m_pick, m_pickX, k == Qt::Key_Up)) {
        // the plotter above or below; where to look from stays, so going
        // up and down is repeatable
        setPicked(next);
    }
}

bool PageView::focusNextPrevChild(bool next) {
    if (m_clickMode != ClickMode::Select || m_drag >= 0)
        return QWidget::focusNextPrevChild(next);
    const QStringList all = pageWidgets();
    if (all.isEmpty())
        return QWidget::focusNextPrevChild(next);
    const qsizetype n = all.size(), i = all.indexOf(m_selected);
    const qsizetype to = next ? (i + 1) % n : (i <= 0 ? n - 1 : i - 1);
    emit widgetClicked(all[to]);
    return true;
}

void PageView::focusOutEvent(QFocusEvent* event) {
    // Veusz PickerCrosshairItem.focusOutEvent(): hidden
    QWidget::focusOutEvent(event);
    m_picking = false;
    endScrolling();
    if (m_pick) {
        m_pick = {};
        update();
    }
}

void PageView::setClickMode(ClickMode mode) {
    // Veusz slotSelectMode(): the picker closed
    m_clickMode = mode;
    m_zoomStart.reset();
    m_pick = {};
    m_picking = false;
    if (mode == ClickMode::Select)
        unsetCursor();
    else
        setCursor(Qt::CrossCursor);
    update();
}

void PageView::graphClick(QPointF from, QPointF to) {
    // Veusz mouseReleaseEvent() for the graph modes
    const QPointF pt = pagePos(to);
    std::vector<const render::AxisBox*> axes;
    for (const render::AxisBox& a : m_axes)
        if (a.contains(m_clickMode == ClickMode::GraphZoom ? pagePos(from) : pt))
            axes.push_back(&a);
    if (axes.empty())
        return;

    QString descr;
    std::vector<std::pair<QString, QVariant>> values;
    auto setRange = [&](const render::AxisBox& a, const QVariant& lo, const QVariant& hi) {
        values.emplace_back(a.path + QStringLiteral("/min"), lo);
        values.emplace_back(a.path + QStringLiteral("/max"), hi);
    };
    auto zoomOnPoint = [&](double factor) {
        // Veusz doGraphZoomOnPoint()
        for (const render::AxisBox* a : axes) {
            const auto [lo, hi] = a->zoomOnPoint(pt, factor);
            setRange(*a, lo, hi);
        }
    };
    switch (m_clickMode) {
    case ClickMode::GraphZoom:
        // Veusz doGraphZoomRect(): a click (under 10 pixels drawn) zooms in
        if (std::abs(to.x() - from.x()) < 10 || std::abs(to.y() - from.y()) < 10) {
            descr = tr("zoom into axes");
            zoomOnPoint(1 / 0.8);
        } else {
            descr = tr("zoom axes");
            for (const render::AxisBox* a : axes) {
                const auto [lo, hi] = a->zoomRect(pagePos(from), pt, 1 / scale());
                setRange(*a, lo, hi);
            }
        }
        break;
    case ClickMode::GraphZoomOut:
        descr = tr("zoom out of axes");
        zoomOnPoint(0.8);
        break;
    case ClickMode::GraphRecenter:
        descr = tr("recenter graph");
        zoomOnPoint(1);
        break;
    case ClickMode::GraphReset:
        // Veusz doGraphReset()
        descr = tr("reset axes");
        for (const render::AxisBox* a : axes)
            setRange(*a, QStringLiteral("Auto"), QStringLiteral("Auto"));
        break;
    case ClickMode::Select:
    case ClickMode::Pick:
        return;
    }
    try {
        auto op = std::make_unique<OperationMultiple>(descr);
        for (const auto& [path, value] : values) {
            // (Veusz doGraphZoomRect() leaves ends already there)
            if (m_clickMode == ClickMode::GraphZoom &&
                m_doc->resolveSetting(nullptr, path)->value() == value)
                continue;
            op->add(OperationSettingSet::value(path, value));
        }
        if (!op->isEmpty())
            m_doc->applyOperation(std::move(op));
    } catch (const Error&) {
    }
}

} // namespace feusz::app
