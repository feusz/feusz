// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/renderer.h"

#include "core/document.h"
#include "core/error.h"
#include "core/expression.h"
#include "core/setting.h"
#include "core/widget.h"
#include "render/axis.h"
#include "render/barplot.h"
#include "render/boxplot.h"
#include "render/colorbar.h"
#include "render/contour.h"
#include "render/functionplot.h"
#include "render/histo.h"
#include "render/image.h"
#include "render/implicit.h"
#include "render/key.h"
#include "render/nonorth.h"
#include "render/palette.h"
#include "render/plotters.h"
#include "render/scene3d.h"
#include "render/shapes.h"
#include "render/style.h"
#include "render/textlabel.h"
#include "render/vectorfield.h"
#include "render/xyplot.h"

#include <QHash>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <set>

namespace feusz::render {

std::vector<const Widget*> pages(const Document& doc) {
    std::vector<const Widget*> out;
    for (const auto& c : doc.root()->children())
        if (c->typeName() == QLatin1String("page"))
            out.push_back(c.get());
    return out;
}

QSizeF pageSize(const Document& doc, const Widget& page) {
    // physical distances only (Veusz DistancePhysical): no page fraction
    auto dim = [&](const QString& name) {
        const auto v = distanceToPt(settingString(page.settings(), name), 0);
        if (v && *v > 0)
            return *v;
        const auto d = distanceToPt(settingString(doc.root()->settings(), name), 0);
        return d && *d > 0 ? *d : 15.0 * 720.0 / 25.4;
    };
    return {dim(QStringLiteral("width")), dim(QStringLiteral("height"))};
}

namespace {

using Bounds = QRectF;

// (thrown to stop a cancelled rendering)
struct Cancelled {};

class PageRenderer {
public:
    PageRenderer(const Document& doc, QSizeF size, const RenderOptions& options)
        : m_ctx(doc, size), m_out(size), m_layoutOnly(options.layoutOnly) {
        if (options.metrics)
            m_ctx.setMetrics(*options.metrics);
        for (const auto& [name, part] : doc.parts())
            m_operations = m_operations || std::holds_alternative<Analysis>(part);
    }

    RenderResult finish() {
        while (m_out.openClips() > 0)
            m_out.endClip();
        RenderResult r;
        r.list = std::move(m_out);
        r.skippedTypes = QStringList(m_skipped.begin(), m_skipped.end());
        r.warnings = m_ctx.warnings();
        r.marginBoxes = std::move(m_boxes);
        r.labelBoxes = std::move(m_labels);
        r.shapeBoxes = std::move(m_shapes);
        r.keyBoxes = std::move(m_keys);
        r.lineBoxes = std::move(m_lines);
        r.axisBoxes = std::move(m_axisBoxes);
        r.axisDataRanges = std::move(m_axisDataRanges);
        r.sceneBoxes = std::move(m_sceneBoxes);
        r.pickSets = std::move(m_pickSets);
        r.outOfDate = std::move(m_outOfDate);
        return r;
    }

    // Veusz Widget.draw(): the widget, then its children in reverse order
    // (the first child is drawn last, on top). `outer` is the space axes
    // may spread into.
    void draw(const Widget& w, const Bounds& parent, const Bounds& outer) {
        if (cancelRequested())
            throw Cancelled();
        if (settingBool(w.settings(), QStringLiteral("hide")))
            return;
        const OwnerScope owner(m_out, w);
        const QString type = w.typeName();
        // (what it uses, also what was read for the axes: kept values count)
        std::optional<OutOfDateWatch> watch;
        if (m_operations && w.children().empty())
            watch.emplace(m_ctx.document());
        const auto note = qScopeGuard([&] {
            if (watch)
                if (const QStringList names = watch->names(); !names.isEmpty())
                    m_outOfDate[w.path()] = names;
        });
        Bounds bounds = parent;
        // Veusz graph.py, grid.py, nonorthgraph.py, scene3d.py: margin boxes
        if (type == QLatin1String("graph") || type == QLatin1String("grid") ||
            type == QLatin1String("scene3d") || isNonOrthGraph(w))
            m_boxes.push_back({w.path(), withMargins(w.settings(), parent), parent});
        if (type == QLatin1String("page")) {
            findAxisRanges(w);
            bounds = drawPage(w);
            drawChildren(w, bounds, bounds);
            return;
        }
        if (type == QLatin1String("grid")) {
            drawGrid(w, parent);
            return;
        }
        if (type == QLatin1String("graph")) {
            drawGraph(w, parent, outer);
            return;
        }
        // (the layout only: what follows does not affect axes)
        if (m_layoutOnly && !isAxisWidget(w))
            return;
        if (type == QLatin1String("scene3d")) {
            SceneBox control;
            for (const QString& why :
                 drawScene3D(m_ctx, m_out, w, withMargins(w.settings(), parent), &control))
                m_skipped.insert(why);
            if (!control.path.isEmpty())
                m_sceneBoxes.push_back(std::move(control));
            return;
        }
        if (isNonOrthGraph(w)) {
            for (const QString& why :
                 drawNonOrthGraph(m_ctx, m_out, w, withMargins(w.settings(), parent), &m_pickSets))
                m_skipped.insert(why);
            return;
        }
        if (isAxisWidget(w)) {
            if (Axis* a = drawableAxis(w)) {
                a->draw(m_out, parent, outer);
                addAxisBox(*a, parent);
            }
            return;
        }
        if (type == QLatin1String("xy") || type == QLatin1String("function") ||
            type == QLatin1String("fit") || type == QLatin1String("boxplot") ||
            type == QLatin1String("histo") || type == QLatin1String("bar") ||
            type == QLatin1String("vectorfield") || type == QLatin1String("image") ||
            type == QLatin1String("contour") || type == QLatin1String("implicit")) {
            drawPlotter(w, parent);
            return;
        }
        if (type == QLatin1String("label") || isShapeType(type)) {
            drawFreePlotter(w, parent);
            return;
        }
        if (type == QLatin1String("key")) {
            drawKeyWidget(w, parent);
            return;
        }
        if (type == QLatin1String("colorbar")) {
            drawColorBarWidget(w, parent);
            return;
        }
        if (type == QLatin1String("binding"))
            return; // (Feusz: sets others' settings, draws nothing)
        m_skipped.insert(type);
        drawChildren(w, bounds, outer);
    }

private:
    static bool isAxis(const Widget& w) {
        const QString t = w.typeName();
        return t == QLatin1String("axis") || t == QLatin1String("axis-broken") ||
               t == QLatin1String("axis-function");
    }

    void drawChildren(const Widget& w, const Bounds& bounds, const Bounds& outer) {
        const auto& children = w.children();
        for (auto it = children.rbegin(); it != children.rend(); ++it)
            draw(**it, bounds, outer);
    }

    // Veusz Widget.computeBounds(): the parent's bounds less the margins
    Bounds withMargins(const SettingsGroup& s, const Bounds& parent) const {
        return Bounds(QPointF(parent.left() + m_ctx.distance(s, QStringLiteral("leftMargin")),
                              parent.top() + m_ctx.distance(s, QStringLiteral("topMargin"))),
                      QPointF(parent.right() - m_ctx.distance(s, QStringLiteral("rightMargin")),
                              parent.bottom() - m_ctx.distance(s, QStringLiteral("bottomMargin"))));
    }

    static std::vector<double> scalings(const SettingsGroup& s, const QString& name, int n) {
        std::vector<double> out;
        if (const Setting* st = s.setting(name))
            for (const QVariant& v : sequenceItems(st->value()))
                if (int(out.size()) < n)
                    out.push_back(v.toDouble());
        while (int(out.size()) < n)
            out.push_back(1.0);
        return out;
    }

    // Veusz Grid.draw(): children other than axes in cells, row by row
    void drawGrid(const Widget& grid, const Bounds& parent) {
        const SettingsGroup& s = grid.settings();
        const int columns = int(settingNumber(s, QStringLiteral("columns"), 2));
        std::vector<const Widget*> children;
        for (const auto& c : grid.children())
            if (!isAxis(*c))
                children.push_back(c.get());

        // Veusz _gridengine with 1x1 blocks
        std::vector<std::pair<int, int>> cells; // (column, row)
        int col = 0, row = 0, ncols = 0;
        for (size_t i = 0; i < children.size(); ++i) {
            if (col + 1 > columns && columns >= 1) {
                col = 0;
                ++row;
            }
            cells.emplace_back(col, row);
            ncols = std::max(ncols, col + 1);
            ++col;
        }
        const int nrows = cells.empty() ? 0 : cells.back().second + 1;
        if (ncols == 0 || nrows == 0)
            return;

        auto starts = [](const std::vector<double>& scale) {
            double total = 0;
            for (double v : scale)
                total += v;
            if (total == 0)
                total = 1;
            std::vector<double> out{0};
            double last = 0;
            for (double v : scale)
                out.push_back(last += v / total);
            return out;
        };
        const auto startcols = starts(scalings(s, QStringLiteral("scaleCols"), ncols));
        const auto startrows = starts(scalings(s, QStringLiteral("scaleRows"), nrows));

        const Bounds bounds = withMargins(s, parent);
        for (size_t i = 0; i < children.size(); ++i) {
            const auto [cx, cy] = cells[i];
            double intmargin = m_ctx.distance(s, QStringLiteral("internalMargin"));
            double dx = bounds.width(), dy = bounds.height();
            const double marx = intmargin * std::max(0, ncols - 1);
            const double mary = intmargin * std::max(0, nrows - 1);
            if (dx > marx && dy > mary) {
                dx -= marx;
                dy -= mary;
            } else {
                intmargin = 0;
            }
            const double x0 = bounds.left() + dx * startcols[size_t(cx)] + intmargin * cx;
            const double y0 = bounds.top() + dy * startrows[size_t(cy)] + intmargin * cy;
            const double x1 = bounds.left() + dx * startcols[size_t(cx) + 1] + intmargin * cx;
            const double y1 = bounds.top() + dy * startrows[size_t(cy) + 1] + intmargin * cy;
            const Bounds cell(QPointF(x0, y0), QPointF(x1, y1));
            double ox0 = x0, oy0 = y0, ox1 = x1, oy1 = y1;
            if (cx > 0)
                ox0 -= intmargin / 2;
            if (cy > 0)
                oy0 -= intmargin / 2;
            if (cx < ncols - 1)
                ox1 += intmargin / 2;
            if (cy < nrows - 1)
                oy1 += intmargin / 2;
            if (cx == 0)
                ox0 = parent.left();
            if (cy == 0)
                oy0 = parent.top();
            if (cx == ncols - 1)
                ox1 = parent.right();
            if (cy == nrows - 1)
                oy1 = parent.bottom();
            draw(*children[i], cell, Bounds(QPointF(ox0, oy0), QPointF(ox1, oy1)));
        }
    }

    // Veusz Page.draw()
    Bounds drawPage(const Widget& page) {
        const Bounds bounds(QPointF(0, 0), m_ctx.pageSize());
        if (const SettingsGroup* bg = page.settings().group(QStringLiteral("Background"))) {
            QPainterPath path;
            path.addRect(bounds);
            if (!settingBool(*bg, QStringLiteral("hide")))
                m_ctx.fillPath(m_out, *bg, path);
        }
        return bounds;
    }

    // Veusz AxisDependHelper (page.py): the automatic ranges of the axes
    // from the data of the plotters using them. Axes whose range depends
    // on a plotter Feusz cannot measure yet are not drawn.
    // Veusz AxisDependHelper: the automatic ranges of the axes from the
    // plotters, in the order of their dependencies (functions need the
    // range of their variable's axis first). Nodes are axes (no
    // dependency name) and plotters with a dependency name.
    struct Node {
        const Widget* w;
        QString dep;
        bool operator==(const Node& o) const { return w == o.w && dep == o.dep; }
        bool operator<(const Node& o) const { return w != o.w ? w < o.w : dep < o.dep; }
    };
    using Pair = std::pair<Node, Node>; // the first is needed by the second

    // Veusz topological_sort(): (ordered, cyclic)
    static std::pair<std::vector<Node>, std::vector<Node>>
    topologicalSort(const std::vector<Pair>& pairs) {
        std::vector<Node> tailKeys, headKeys;
        std::map<Node, std::vector<Node>> tails;
        std::map<Node, int> numHeads;
        for (const auto& [h, t] : pairs) {
            if (!numHeads.count(t))
                headKeys.push_back(t);
            ++numHeads[t];
            if (!tails.count(h))
                tailKeys.push_back(h);
            tails[h].push_back(t);
        }
        std::vector<Node> ordered;
        for (const Node& h : tailKeys)
            if (!numHeads.count(h))
                ordered.push_back(h);
        for (size_t i = 0; i < ordered.size(); ++i) {
            const auto it = tails.find(ordered[i]);
            if (it == tails.end())
                continue;
            for (const Node& t : it->second)
                if (--numHeads[t] == 0)
                    ordered.push_back(t);
        }
        std::vector<Node> cyclic;
        for (const Node& n : headKeys)
            if (numHeads[n] > 0)
                cyclic.push_back(n);
        return {ordered, cyclic};
    }

    static bool isLinkedAxis(const Widget& w) {
        return w.typeName() == QLatin1String("axis-function") &&
               settingBool(w.settings(), QStringLiteral("linked"));
    }
    // Veusz AxisFunction.getLinkedAxis()
    static const Widget* linkedAxis(const Widget& w) {
        if (!isLinkedAxis(w))
            return nullptr;
        const Widget* l = lookupAxis(w, settingString(w.settings(), QStringLiteral("linkedaxis")));
        return l == &w ? nullptr : l;
    }
    // Veusz Axis.computePlottedRange(): the axis named by "match"
    // (WidgetPath.getReferredWidget(): from the axis' parent, an axis),
    // if it is another and matches none itself
    const Widget* matchedAxis(const Widget& w) const {
        static const QStringList axisTypes{QStringLiteral("axis"), QStringLiteral("axis-broken"),
                                           QStringLiteral("axis-function"),
                                           QStringLiteral("colorbar")};
        const QString path = settingString(w.settings(), QStringLiteral("match"));
        if (path.isEmpty() || !axisTypes.contains(w.typeName()))
            return nullptr;
        const Widget* m = nullptr;
        try {
            m = m_ctx.document().resolveWidget(w.parent(), path);
        } catch (const feusz::Error&) {
            return nullptr;
        }
        if (!m || m == &w || !axisTypes.contains(m->typeName()) ||
            !settingString(m->settings(), QStringLiteral("match")).isEmpty())
            return nullptr;
        return m;
    }
    // Veusz _resolveLinkedAxis()
    static const Widget* resolveLinkedAxis(const Widget* axis) {
        std::set<const Widget*> seen;
        while (axis && isLinkedAxis(*axis)) {
            seen.insert(axis);
            axis = linkedAxis(*axis);
            if (seen.count(axis))
                return nullptr;
        }
        return axis;
    }

    void findAxisRanges(const Widget& page) {
        std::map<Node, std::vector<Node>> deps;
        std::vector<Pair> pairs;
        std::map<const Widget*, std::array<double, 2>> ranges;
        std::vector<const Widget*> rangeOrder;
        // axis -> the axis-functions linked to it (D23: Veusz keeps the last
        // of them, and leaves out the ranges of the plots on the others)
        std::map<const Widget*, std::vector<const Widget*>> toLinked;

        // Veusz recursivePlotterSearch()
        std::map<const Widget*, std::vector<const Widget*>> axisPlotters;
        std::function<void(const Widget&)> search = [&](const Widget& w) {
            if (isPlotter(w)) {
                for (const QString& name : plotterAxes(w))
                    if (const Widget* axis = lookupAxis(w, name))
                        axisPlotters[axis].push_back(&w);
                for (const auto& [axname, dep] : affectedAxes(w)) {
                    const Widget* axis = lookupAxis(w, axname);
                    const Widget* resolved = axis ? resolveLinkedAxis(axis) : nullptr;
                    if (resolved && axisFor(*resolved)->usesAutoRange()) {
                        deps[{axis, {}}].push_back({&w, dep});
                        pairs.push_back({{&w, dep}, {resolved, {}}});
                    }
                }
                for (const auto& [dep, axname] : requiredAxes(w)) {
                    const Widget* axis = lookupAxis(w, axname);
                    const Widget* resolved = axis ? resolveLinkedAxis(axis) : nullptr;
                    if (resolved && axisFor(*resolved)->usesAutoRange()) {
                        deps[{&w, dep}].push_back({axis, {}});
                        pairs.push_back({{resolved, {}}, {&w, dep}});
                    }
                }
            } else if (isAxisWidget(w)) {
                if (isLinkedAxis(w)) {
                    if (const Widget* l = linkedAxis(w))
                        toLinked[l].push_back(&w);
                } else {
                    axisFor(w);
                    ranges[&w] = kDefaultRange;
                    rangeOrder.push_back(&w);
                }
            }
            for (const auto& c : w.children())
                search(*c);
        };
        search(page);

        auto updateAxisAutoRange = [&](const Widget* axis) {
            const auto r = ranges.at(axis);
            axisFor(*axis)->setAutoRange(
                r == kDefaultRange ? std::nullopt : std::optional<std::array<double, 2>>(r));
            ranges.erase(axis);
        };
        // Veusz plotter.getRange(): false if Feusz cannot know it
        auto plotterRangeOf = [&](const Widget* axis, const Widget& plotter, const QString& dep,
                                  std::array<double, 2>& range) {
            // ((Feusz) its expressions and data scope, as when drawn)
            const ExpressionWidgetScope scope(plotter);
            bool known = true;
            if (isParametric(plotter)) {
                known = curveRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("function")) {
                const auto req = requiredAxes(plotter);
                const Widget* var = lookupAxis(plotter, req.front().second);
                if (var && (!isAxisWidget(*var) || m_unknownRange.count(var) ||
                            !axisFor(*var)->unsupported().isEmpty()))
                    known = false;
                else if (var)
                    known = functionRange(m_ctx.document(), plotter, *axisFor(*var),
                                          axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("bar")) {
                known = barRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("boxplot")) {
                known = boxPlotRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("histo")) {
                known = histoRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("vectorfield")) {
                known = vectorFieldRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else if (plotter.typeName() == QLatin1String("image") ||
                       plotter.typeName() == QLatin1String("contour")) {
                // (Veusz Contour.getRange() is a copy of Image's)
                known = imageRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            } else {
                known = plotterRange(m_ctx.document(), plotter, dep, axisFor(*axis)->log(), range);
            }
            return known;
        };
        // Veusz _updateRangeFromPlotter()
        auto rangeFromPlotter = [&](const Widget* axis, const Widget& plotter, const QString& dep) {
            if (isLinkedAxis(*axis)) {
                // the range through the inverse of the function(s), to the
                // real axis
                const Widget* real = resolveLinkedAxis(axis);
                if (!real)
                    return;
                std::array<double, 2> therange = kDefaultRange;
                if (!plotterRangeOf(axis, plotter, dep, therange) ||
                    !axisFor(*axis)->unsupported().isEmpty()) {
                    m_unknownRange[real] = plotter.typeName();
                    return;
                }
                if (therange == kDefaultRange)
                    return;
                std::optional<std::vector<double>> r =
                    std::vector<double>{therange[0], therange[1]};
                std::set<const Widget*> loopcheck;
                const Widget* a = axis;
                while (a && isLinkedAxis(*a)) {
                    loopcheck.insert(a);
                    if (r)
                        r = axisFor(*a)->invertFunctionVals(*r);
                    a = linkedAxis(*a);
                    if (loopcheck.count(a))
                        a = nullptr;
                }
                const auto it = a ? ranges.find(a) : ranges.end();
                if (it != ranges.end() && r) {
                    // numpy nanmin(), nanmax()
                    auto nanmin = [](double x, double y) {
                        return std::isnan(x) ? y : std::isnan(y) ? x : std::min(x, y);
                    };
                    auto nanmax = [](double x, double y) {
                        return std::isnan(x) ? y : std::isnan(y) ? x : std::max(x, y);
                    };
                    it->second = {nanmin(it->second[0], (*r)[0]), nanmax(it->second[1], (*r)[1])};
                }
                return;
            }
            const auto it = ranges.find(axis);
            if (it == ranges.end())
                return;
            if (!plotterRangeOf(axis, plotter, dep, it->second))
                m_unknownRange[axis] = plotter.typeName();
        };
        // Veusz processWidgetDeps()
        auto processWidgetDeps = [&](const Node& node) {
            for (const Node& d : deps[node]) {
                if (isPlotter(*d.w)) {
                    if (!settingBool(d.w->settings(), QStringLiteral("hide")))
                        rangeFromPlotter(node.w, *d.w, d.dep);
                } else if (isAxisWidget(*d.w)) {
                    const Widget* axis = resolveLinkedAxis(d.w);
                    if (axis && ranges.count(axis))
                        updateAxisAutoRange(axis);
                }
            }
        };

        // Veusz processDepends(), breakCycles()
        std::vector<Node> ordered;
        while (true) {
            auto [o, cyclic] = topologicalSort(pairs);
            if (cyclic.empty()) {
                ordered = std::move(o);
                break;
            }
            size_t numCyclic = cyclic.size();
            std::ptrdiff_t best = -1;
            for (size_t i = 0; i < pairs.size(); ++i) {
                if (isAxisWidget(*pairs[i].first.w) && pairs[i].first.dep.isEmpty())
                    continue;
                std::vector<Pair> p = pairs;
                p.erase(p.begin() + std::ptrdiff_t(i));
                const size_t n = topologicalSort(p).second.size();
                if (n <= numCyclic) {
                    numCyclic = n;
                    best = std::ptrdiff_t(i);
                }
            }
            const size_t idx = best < 0 ? pairs.size() - 1 : size_t(best);
            const Pair p = pairs[idx];
            pairs.erase(pairs.begin() + std::ptrdiff_t(idx));
            auto& list = deps[p.second];
            if (const auto it = std::find(list.begin(), list.end(), p.first); it != list.end())
                list.erase(it);
        }
        for (const Node& dep : ordered) {
            processWidgetDeps(dep);
            // (the axes linked to it, those linked to them, ...)
            std::vector<const Widget*> linked{dep.w};
            for (size_t i = 0; i < linked.size(); ++i) {
                const auto it = toLinked.find(linked[i]);
                if (it == toLinked.end())
                    continue;
                for (const Widget* l : it->second)
                    if (std::find(linked.begin(), linked.end(), l) == linked.end()) {
                        linked.push_back(l);
                        processWidgetDeps(Node{l, {}});
                    }
            }
        }
        // Veusz findAxisRanges()
        for (const Widget* axis : rangeOrder)
            if (ranges.count(axis))
                updateAxisAutoRange(axis);

        // Veusz generateLabelLabels()
        for (const auto& [axisWidget, plotters] : axisPlotters) {
            if (axisWidget->typeName() != QLatin1String("axis"))
                continue;
            Axis* axis = axisFor(*axisWidget);
            if (!axis->labelMode())
                continue;
            std::vector<std::pair<double, QString>> labels;
            for (const Widget* p : plotters) {
                bool known = true;
                if (p->typeName() == QLatin1String("bar"))
                    known = barAxisLabels(m_ctx, *p, axis->horizontal(), labels);
                else if (p->typeName() == QLatin1String("xy"))
                    known = xyAxisLabels(m_ctx, *p, axis->horizontal(), labels);
                else if (p->typeName() == QLatin1String("boxplot"))
                    known = boxPlotAxisLabels(m_ctx, *p, labels);
                else if (p->typeName() != QLatin1String("function") &&
                         p->typeName() != QLatin1String("fit"))
                    known = false;
                if (!known) {
                    m_unknownLabels[axisWidget] = p->typeName();
                    break;
                }
            }
            axis->setLabels(std::move(labels));
        }
    }

    Axis* axisFor(const Widget& w) {
        auto it = m_axes.find(&w);
        if (it == m_axes.end()) {
            it = m_axes.emplace(&w, std::make_unique<Axis>(m_ctx, w)).first;
            if (const Widget* l = linkedAxis(w))
                it->second->setLink(axisFor(*l));
            if (const Widget* m = matchedAxis(w))
                it->second->setMatch(axisFor(*m));
        }
        return it->second.get();
    }

    // The axis, if Feusz can draw it (otherwise it is reported)
    Axis* drawableAxis(const Widget& w) {
        Axis* a = axisFor(w);
        QString why = a->unsupported();
        if (why.isEmpty() && m_unknownRange.count(&w))
            why = QStringLiteral("axis (range from %1)").arg(m_unknownRange.at(&w));
        if (why.isEmpty() && m_unknownLabels.count(&w))
            why = QStringLiteral("axis (labels from %1)").arg(m_unknownLabels.at(&w));
        if (!why.isEmpty()) {
            m_skipped.insert(why);
            return nullptr;
        }
        return a;
    }

    // Veusz GenericPlotter.draw(): the plotter against its axes
    void drawPlotter(const Widget& w, const Bounds& posn) {
        if (settingBool(w.settings(), QStringLiteral("hide")))
            return;
        const QStringList names = plotterAxes(w);
        const Widget* xw = names.size() == 2 ? lookupAxis(w, names[0]) : nullptr;
        const Widget* yw = names.size() == 2 ? lookupAxis(w, names[1]) : nullptr;
        if (!xw || !yw)
            return;
        Axis* xa = axisFor(*xw);
        Axis* ya = axisFor(*yw);
        // Veusz fetchAxes(): drawn only against an x and a y axis
        if (!xa->horizontal() || ya->horizontal())
            return;
        if (!drawableAxis(*xw) || !drawableAxis(*yw)) {
            m_skipped.insert(w.typeName() + QStringLiteral(" (on an axis not drawn)"));
            return;
        }
        xa->computePlottedRange();
        ya->computePlottedRange();
        const QStringList autoNames = autoColorNames(w);
        m_ctx.setAutoColor(autoNames.value(0, QStringLiteral("foreground")), autoPlace(w));
        QString why;
        PickSet pick;
        if (w.typeName() == QLatin1String("function") || w.typeName() == QLatin1String("fit"))
            why = drawFunction(m_ctx, m_out, w, *xa, *ya, posn, &pick);
        else if (w.typeName() == QLatin1String("bar"))
            why = drawBar(m_ctx, m_out, w, *xa, *ya, posn, autoNames);
        else if (w.typeName() == QLatin1String("vectorfield"))
            why = drawVectorField(m_ctx, m_out, w, *xa, *ya, posn);
        else if (w.typeName() == QLatin1String("contour"))
            why = drawContour(m_ctx, m_out, w, *xa, *ya, posn);
        else if (w.typeName() == QLatin1String("image"))
            why = drawImage(m_ctx, m_out, w, *xa, *ya, posn);
        else if (w.typeName() == QLatin1String("boxplot"))
            why = drawBoxPlot(m_ctx, m_out, w, *xa, *ya, posn);
        else if (w.typeName() == QLatin1String("histo"))
            why = drawHisto(m_ctx, m_out, w, *xa, *ya, posn);
        else if (w.typeName() == QLatin1String("implicit"))
            why = drawImplicit(m_ctx, m_out, w, *xa, *ya, posn);
        else
            why = drawXY(m_ctx, m_out, w, *xa, *ya, posn, &pick);
        m_ctx.setAutoColor(QStringLiteral("foreground"));
        if (!why.isEmpty())
            m_skipped.insert(why);
        else if (!pick.path.isEmpty()) {
            pick.bounds = posn;
            m_pickSets.push_back(std::move(pick));
        }
    }

    // Veusz TextLabel.draw() and the shapes': with "axes" positioning,
    // against the axes its graph finds (Veusz Graph.getAxes(); a page has
    // none)
    void drawFreePlotter(const Widget& w, const QRectF& posn) {
        Axis* xa = nullptr;
        Axis* ya = nullptr;
        const SettingsGroup& s = w.settings();
        if (settingString(s, QStringLiteral("positioning"), QStringLiteral("relative")) ==
            QLatin1String("axes")) {
            if (!w.parent() || w.parent()->typeName() != QLatin1String("graph"))
                return;
            const Widget* xw =
                lookupAxis(w, settingString(s, QStringLiteral("xAxis"), QStringLiteral("x")));
            const Widget* yw =
                lookupAxis(w, settingString(s, QStringLiteral("yAxis"), QStringLiteral("y")));
            if (!xw || !yw)
                return;
            xa = drawableAxis(*xw);
            ya = drawableAxis(*yw);
            if (!xa || !ya) {
                m_skipped.insert(w.typeName() + QStringLiteral(" (on an axis not drawn)"));
                return;
            }
            xa->computePlottedRange();
            ya->computePlottedRange();
        }
        const QString why = w.typeName() == QLatin1String("label")
                                ? drawLabel(m_ctx, m_out, w, posn, xa, ya, &m_labels)
                                : drawShape(m_ctx, m_out, w, posn, xa, ya, &m_shapes, &m_lines);
        if (!why.isEmpty())
            m_skipped.insert(why);
    }

    // Veusz ColorBar.draw()
    void drawColorBarWidget(const Widget& w, const QRectF& parent) {
        Axis* a = axisFor(w);
        QString why = a->unsupported();
        if (why.isEmpty())
            why = drawColorBar(m_ctx, m_out, w, *a, parent);
        if (!why.isEmpty())
            m_skipped.insert(why);
    }

    // Veusz Key.draw(): the plotters' symbols in their automatic colours
    void drawKeyWidget(const Widget& w, const QRectF& posn) {
        auto symbol = [this](DisplayList& out, const Widget& p, int num, double x, double y,
                             double width, double height) -> QString {
            const QStringList autoNames = autoColorNames(p);
            if (p.typeName() == QLatin1String("bar")) {
                drawBarKeySymbol(m_ctx, out, p, num, x, y, width, height, autoNames);
                return {};
            }
            m_ctx.setAutoColor(autoNames.value(0, QStringLiteral("foreground")), autoPlace(p));
            QString why;
            if (p.typeName() == QLatin1String("function") || p.typeName() == QLatin1String("fit") ||
                p.typeName() == QLatin1String("implicit"))
                drawFunctionKeySymbol(m_ctx, out, p, x, y, width, height);
            else if (p.typeName() == QLatin1String("histo"))
                drawHistoKeySymbol(m_ctx, out, p, x, y, width, height);
            else if (p.typeName() == QLatin1String("vectorfield"))
                drawVectorFieldKeySymbol(m_ctx, out, p, x, y, width, height);
            else if (p.typeName() == QLatin1String("contour"))
                drawContourKeySymbol(m_ctx, out, p, num, x, y, width, height);
            else if (p.typeName() == QLatin1String("xy"))
                why = drawXYKeySymbol(m_ctx, out, p, x, y, width, height);
            // (others: no symbol, as Veusz GenericPlotter.drawKeySymbol())
            m_ctx.setAutoColor(QStringLiteral("foreground"));
            return why;
        };
        const QString why = drawKey(m_ctx, m_out, w, posn, symbol, &m_keys);
        if (!why.isEmpty())
            m_skipped.insert(why);
    }

    // Veusz Graph.draw() setupAutoColor(): plotters take the automatic
    // colours in order, starting again in each graph (Feusz: from their
    // palettes)
    void numberAutoColors(const Widget& graph) {
        std::vector<std::pair<const Widget*, int>> plotters;
        for (const auto& c : graph.children())
            if (isPlotter(*c) && !m_autoNames.count(c.get()))
                plotters.emplace_back(c.get(), c->typeName() == QLatin1String("bar")
                                                   ? barAutoColors(m_ctx.document(), *c)
                                                   : 1);
        const AutoColors colors(m_ctx, plotters);
        for (const auto& [w, n] : plotters)
            if (colors.contains(*w)) {
                m_autoNames[w] = colors.names(*w);
                m_autoPlaces[w] = colors.place(*w);
            }
    }

    std::optional<AutoPlace> autoPlace(const Widget& w) const {
        const auto it = m_autoPlaces.find(&w);
        return it == m_autoPlaces.end() ? std::nullopt : it->second;
    }

    QStringList autoColorNames(const Widget& w) const {
        const auto it = m_autoNames.find(&w);
        return it == m_autoNames.end() ? QStringList() : it->second;
    }

    // Veusz Graph.draw(): margins, aspect ratio, background and border;
    // grid lines, children, axes
    void drawGraph(const Widget& graph, const Bounds& parent, const Bounds& outer) {
        const SettingsGroup& s = graph.settings();
        const Bounds b = adjustForAspect(s, withMargins(s, parent));
        drawGraphFrame(s, b);

        // the axes of the plotters, and the graph's own axes, by name
        std::map<QString, const Widget*> axestodraw;
        for (const auto& c : graph.children()) {
            if (isPlotter(*c)) {
                for (const QString& name : plotterAxes(*c))
                    if (const Widget* a = lookupAxis(*c, name))
                        axestodraw[name] = a;
            } else if (isAxisWidget(*c)) {
                axestodraw[c->name()] = c.get();
            }
        }
        // in reverse order of name, as Veusz
        // (all of them count for the auto mirror, even those not drawn)
        std::vector<Axis*> axes, allAxes;
        for (auto it = axestodraw.rbegin(); it != axestodraw.rend(); ++it) {
            allAxes.push_back(axisFor(*it->second));
            if (Axis* a = drawableAxis(*it->second))
                axes.push_back(a);
        }
        // (Veusz places all of them first, in that order: a linked
        // function axis uses its link's place)
        for (Axis* a : allAxes) {
            a->updateLocation(b);
            a->computePlottedRange();
            if (std::find(axes.begin(), axes.end(), a) != axes.end()) {
                const OwnerScope owner(m_out, a->widget());
                a->drawGrid(m_out, b, false);
            }
        }

        numberAutoColors(graph);
        std::set<const Axis*> drawn;
        const auto& children = graph.children();
        // (Feusz, Veusz #84) grid lines on top are drawn over the plots
        // but under the keys, which then come after them
        const bool gridOnTop = std::any_of(axes.begin(), axes.end(), [](const Axis* a) {
            // (as Axis::drawGrid(): the major lines' onTop for both)
            const SettingsGroup& s = a->widget().settings();
            const SettingsGroup* g = s.group(QStringLiteral("GridLines"));
            const SettingsGroup* m = s.group(QStringLiteral("MinorGridLines"));
            const bool shown = (g && !settingBool(*g, QStringLiteral("hide"), true)) ||
                               (m && !settingBool(*m, QStringLiteral("hide"), true));
            return g && shown && settingBool(*g, QStringLiteral("onTop"));
        });
        std::vector<const Widget*> keys;
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            const Widget& c = **it;
            if (gridOnTop && c.typeName() == QLatin1String("key")) {
                keys.push_back(&c);
                continue;
            }
            if (isAxisWidget(c)) {
                if (Axis* a = drawableAxis(c)) {
                    const OwnerScope owner(m_out, c);
                    a->draw(m_out, b, outer);
                    addAxisBox(*a, b);
                    drawn.insert(a);
                    a->drawAutoMirror(m_out, b, allAxes);
                }
            } else {
                drawOnBrokenAxes(c, b, outer);
            }
        }
        for (Axis* a : axes) {
            const OwnerScope owner(m_out, a->widget());
            a->drawGrid(m_out, b, true);
        }
        for (const Widget* k : keys)
            drawOnBrokenAxes(*k, b, outer);
        for (Axis* a : axes) {
            if (!drawn.count(a)) {
                const OwnerScope owner(m_out, a->widget());
                a->draw(m_out, b, outer);
                addAxisBox(*a, b);
                a->drawAutoMirror(m_out, b, allAxes);
            }
        }
    }

    // Veusz Graph.draw(): a plotter on broken axes is drawn for each part
    // of them in turn (by name), the axes switched to it
    void drawOnBrokenAxes(const Widget& c, const Bounds& b, const Bounds& outer) {
        std::map<QString, Axis*> broken;
        if (isPlotter(c))
            for (const QString& name : plotterAxes(c))
                if (const Widget* aw = lookupAxis(c, name))
                    if (Axis* a = axisFor(*aw); a->isBroken() && drawableAxis(*aw)) {
                        a->computePlottedRange();
                        broken[aw->name()] = a;
                    }
        std::vector<Axis*> axes;
        for (const auto& [name, a] : broken)
            axes.push_back(a);
        std::function<void(size_t)> iterate = [&](size_t k) {
            if (k == axes.size()) {
                draw(c, b, outer);
                return;
            }
            for (size_t i = 0; i < axes[k]->breakCount(); ++i) {
                axes[k]->switchBreak(i, b);
                iterate(k + 1);
            }
            axes[k]->switchBreak(std::nullopt, b);
        };
        iterate(0);
    }

    void drawGraphFrame(const SettingsGroup& s, const Bounds& b) {
        QPainterPath path;
        path.addRect(b);
        const SettingsGroup* bg = s.group(QStringLiteral("Background"));
        const SettingsGroup* border = s.group(QStringLiteral("Border"));
        const std::optional<Stroke> outline = border ? m_ctx.stroke(*border) : std::nullopt;
        if (bg)
            m_ctx.fillPath(m_out, *bg, path, outline);
        else if (outline)
            m_out.strokePath(path, *outline);
    }

    // Veusz Graph.adjustBoundsForAspect()
    static Bounds adjustForAspect(const SettingsGroup& s, Bounds b) {
        const Setting* aspect = s.setting(QStringLiteral("aspect"));
        bool ok = false;
        const double want = aspect ? aspect->value().toDouble(&ok) : 0;
        if (!ok || aspect->value().typeId() == QMetaType::QString || b.height() == 0)
            return b;
        const double have = b.width() / b.height();
        if (want > have) {
            const double delta = (b.height() - b.width() / want) / 2;
            b.adjust(0, delta, 0, -delta);
        } else {
            const double delta = (b.width() - b.height() * want) / 2;
            b.adjust(delta, 0, -delta, 0);
        }
        return b;
    }

    Context m_ctx;
    DisplayList m_out;
    std::vector<MarginBox> m_boxes;
    std::vector<LabelBox> m_labels;
    std::vector<ShapeBox> m_shapes;
    std::vector<KeyBox> m_keys;
    std::vector<LineBox> m_lines;
    std::vector<AxisBox> m_axisBoxes;
    std::map<QString, std::array<double, 2>> m_axisDataRanges;
    std::vector<PickSet> m_pickSets;
    std::vector<SceneBox> m_sceneBoxes;
    // (an axis' box once: the first time it is drawn)
    void addAxisBox(Axis& a, const QRectF& bounds) {
        m_axisDataRanges.try_emplace(a.widget().path(), a.dataRange());
        if (auto box = a.controlBox(bounds))
            if (std::none_of(m_axisBoxes.begin(), m_axisBoxes.end(),
                             [&](const AxisBox& x) { return x.path == box->path; }))
                m_axisBoxes.push_back(std::move(*box));
    }
    std::set<QString> m_skipped;
    std::map<QString, QStringList> m_outOfDate;
    bool m_operations = false;
    bool m_layoutOnly = false;
    std::map<const Widget*, std::unique_ptr<Axis>> m_axes;
    std::map<const Widget*, QString> m_unknownRange;
    std::map<const Widget*, QString> m_unknownLabels; // label-mode axis -> plotter
    std::map<const Widget*, QStringList> m_autoNames;
    std::map<const Widget*, std::optional<AutoPlace>> m_autoPlaces;
};

} // namespace

RenderResult renderPage(const Document& doc, const Widget& page, const RenderOptions& options) {
    const CancelScope cancelScope(options.cancel);
    const EvaluationProblems problems;
    PageRenderer r(doc, pageSize(doc, page), options);
    const QRectF all(QPointF(0, 0), pageSize(doc, page));
    try {
        r.draw(page, all, all);
        if (cancelRequested())
            throw Cancelled();
    } catch (const Error& e) {
        RenderResult failed;
        failed.error = e.message();
        return failed;
    } catch (const Cancelled&) {
        RenderResult failed;
        failed.error = QStringLiteral("cancelled");
        failed.cancelled = true;
        return failed;
    } catch (const std::exception& e) {
        // (such as too little memory: reported, not the end of the program)
        RenderResult failed;
        failed.error = QStringLiteral("The page cannot be drawn: %1").arg(QLatin1String(e.what()));
        return failed;
    }
    RenderResult result = r.finish();
    result.warnings << problems.messages();
    QStringList old;
    for (const auto& [path, names] : result.outOfDate)
        for (const QString& n : names)
            if (!old.contains(n))
                old << n;
    for (const QString& n : std::as_const(old))
        result.warnings << QStringLiteral("Operation '%1' is out of date: what is shown is not "
                                          "calculated from the present data")
                               .arg(n);
    // the pick sets in the order of the tree (Veusz draws children in
    // reverse)
    QHash<QString, int> order;
    std::function<void(const Widget&)> visit = [&](const Widget& w) {
        order.insert(w.path(), int(order.size()));
        for (const auto& c : w.children())
            visit(*c);
    };
    visit(page);
    std::stable_sort(result.pickSets.begin(), result.pickSets.end(),
                     [&](const PickSet& a, const PickSet& b) {
                         return order.value(a.path) < order.value(b.path);
                     });
    return result;
}

} // namespace feusz::render
