// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/excerpt.h"

#include "core/document.h"
#include "core/error.h"
#include "core/operations.h"
#include "core/setting.h"
#include "core/spec.h"
#include "core/vszreader.h"
#include "core/vszwriter.h"
#include "core/widget.h"
#include "render/painter.h"
#include "render/plotters.h"
#include "render/renderer.h"
#include "render/style.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <climits>
#include <optional>

namespace feusz::render {

namespace {

// settings to set: (path, value)
using Values = std::vector<std::pair<QString, QVariant>>;

const Widget* pageOf(const Widget* w) {
    for (; w; w = w->parent())
        if (w->typeName() == QLatin1String("page"))
            return w;
    return nullptr;
}

bool isWithin(const Widget* w, const Widget* ancestor) {
    for (w = w->parent(); w; w = w->parent())
        if (w == ancestor)
            return true;
    return false;
}

// Veusz _idistval(): points as a distance ("12.5pt")
QString inPoints(double pt) {
    QString text = QString::number(pt, 'f', 3);
    while (text.endsWith(QLatin1Char('0')))
        text.chop(1);
    if (text.endsWith(QLatin1Char('.')))
        text.chop(1);
    return text + QStringLiteral("pt");
}

// Settings measured as fractions of the page (Veusz Distance:
// "5%", "1/20", "0.05" of PaintHelper.maxdim), given in points
void fixFractions(const Widget& w, double maxdim, bool withChildren, Values& out) {
    w.settings().forEachSetting([&](const Setting* s) {
        const QString& cls = s->spec().cls;
        if (cls != QLatin1String("Distance") && cls != QLatin1String("DistanceOrAuto") &&
            cls != QLatin1String("DistancePt"))
            return;
        // (one following the stylesheet follows it as it is fixed)
        if (s->state().reference || (!s->state().value && !s->state().expression && s->stylesheetSetting()))
            return;
        const QString text = s->value().toString();
        const auto pt = distanceToPt(text, maxdim);
        const auto doubled = distanceToPt(text, 2 * maxdim);
        if (pt && doubled && *pt != *doubled)
            out.emplace_back(s->path(), inPoints(*pt));
    });
    if (withChildren)
        for (const auto& c : w.children())
            fixFractions(*c, maxdim, true, out);
}

// `value` (a number or a list of numbers) mapped by `f`; nullopt if it is
// not (a dataset or an expression)
std::optional<QVariant> mapped(const QVariant& value, double (*f)(double, const double*),
                               const double* k) {
    const auto number = [&](const QVariant& v) -> std::optional<QVariant> {
        bool ok = false;
        const double d = v.toDouble(&ok);
        if (!ok || v.typeId() == QMetaType::QString)
            return std::nullopt;
        return QVariant(f(d, k));
    };
    if (value.typeId() != QMetaType::QVariantList)
        return number(value);
    QVariantList list;
    for (const QVariant& v : value.toList()) {
        const auto n = number(v);
        if (!n)
            return std::nullopt;
        list << *n;
    }
    return list;
}

double moved(double v, const double* k) { // k: size, offset, new size
    return (v * k[0] - k[1]) / k[2];
}
double scaled(double v, const double* k) {
    return v * k[0] / k[2];
}

// A widget placed in fractions of the page (a label, a shape: Veusz
// positioning 'relative'), placed so in a page `crop` of `pageSize`
void movePlaced(const Widget& w, QSizeF pageSize, const QRectF& crop, Values& out) {
    const Setting* positioning = w.settings().setting(QStringLiteral("positioning"));
    if (positioning && positioning->value().toString() != QLatin1String("relative"))
        return;
    const double x[] = {pageSize.width(), crop.left(), crop.width()};
    // (Veusz _getPlotterCoords(): y from the bottom)
    const double y[] = {pageSize.height(), pageSize.height() - crop.bottom(), crop.height()};
    const struct {
        const char* name;
        double (*f)(double, const double*);
        const double* k;
    } positions[] = {{"xPos", moved, x},
                     {"xPos2", moved, x},
                     {"yPos", moved, y},
                     {"yPos2", moved, y},
                     {"width", scaled, x},
                     {"height", scaled, y},
                     // (Veusz Line: a fraction of the width)
                     {"length", scaled, x}};
    for (const auto& p : positions)
        if (const Setting* s = w.settings().setting(QString::fromLatin1(p.name));
            s && !s->state().reference)
            if (const auto v = mapped(s->value(), p.f, p.k))
                out.emplace_back(s->path(), *v);
}

// Pictures read from files (Veusz ImageFile, SVGFile), embedded
void embedPictures(const Widget& w, const QString& dir, Values& out) {
    const bool svg = w.typeName() == QLatin1String("svgfile");
    if (svg || w.typeName() == QLatin1String("imagefile")) {
        const Setting* name = w.settings().setting(QStringLiteral("filename"));
        const QString file = name ? name->value().toString() : QString();
        if (!file.isEmpty() && file != QLatin1String("{embedded}")) {
            QFile f(QFileInfo(file).isRelative() ? QDir(dir).filePath(file) : file);
            if (f.open(QIODevice::ReadOnly)) {
                const Setting* data = w.settings().setting(
                    svg ? QStringLiteral("embeddedSVGData") : QStringLiteral("embeddedImageData"));
                if (data) {
                    out.emplace_back(data->path(), QString::fromLatin1(f.readAll().toBase64()));
                    out.emplace_back(name->path(), QStringLiteral("{embedded}"));
                }
            }
        }
    }
    for (const auto& c : w.children())
        embedPictures(*c, dir, out);
}

void setAll(Document& doc, const Values& values) {
    for (const auto& [path, value] : values)
        doc.applyOperation(OperationSettingSet::value(path, value));
}

// The widgets on the way to the copied ones, placed where they were in
// a page cut to `crop` (in points of the original page)
class Cut {
public:
    Cut(const RenderResult& drawn, std::vector<const Widget*> units)
        : m_drawn(drawn), m_units(std::move(units)) {}

    const MarginBox* boxOf(const Widget* w) const {
        const QString path = w->path();
        for (const MarginBox& b : m_drawn.marginBoxes)
            if (b.path == path && !b.page)
                return &b;
        return nullptr;
    }

    // whether `w` is copied or holds a copied widget
    bool onTheWay(const Widget* w) const {
        return std::any_of(m_units.begin(), m_units.end(),
                           [&](const Widget* u) { return u == w || isWithin(u, w); });
    }
    bool isUnit(const Widget* w) const {
        return std::find(m_units.begin(), m_units.end(), w) != m_units.end();
    }

    // The box widget `w` gets: where it was, but a grid holding copied
    // widgets keeps only their columns and rows (the others' scales 0,
    // so the cells kept stay as they were). Settings to set go to `out`.
    QRectF place(const Widget* w, double maxdim, Values& out) const {
        const MarginBox* box = boxOf(w);
        if (!box)
            return {};
        if (w->typeName() != QLatin1String("grid") || isUnit(w))
            return box->bounds;
        // (as renderer.cpp drawGrid(), Veusz Grid._recalcPositions())
        const Setting* columnsSetting = w->settings().setting(QStringLiteral("columns"));
        const int columns = columnsSetting ? columnsSetting->value().toInt() : 2;
        int col = 0, row = 0, ncols = 0, nrows = 0;
        int keptCol[2] = {INT_MAX, -1}, keptRow[2] = {INT_MAX, -1};
        for (const auto& c : w->children()) {
            if (isAxisWidget(*c))
                continue;
            if (col + 1 > columns && columns >= 1) {
                col = 0;
                ++row;
            }
            if (onTheWay(c.get())) {
                keptCol[0] = std::min(keptCol[0], col);
                keptCol[1] = std::max(keptCol[1], col);
                keptRow[0] = std::min(keptRow[0], row);
                keptRow[1] = std::max(keptRow[1], row);
                // (a grid in it placed in its cell)
                if (const MarginBox* inner = boxOf(c.get())) {
                    const QRectF placed = place(c.get(), maxdim, out);
                    if (placed != inner->bounds)
                        setMargins(c.get(), placed, inner->maximum, out);
                }
            }
            ncols = std::max(ncols, col + 1);
            nrows = row + 1;
            ++col;
        }
        if (keptCol[1] < 0)
            return box->bounds;
        const Setting* internal = w->settings().setting(QStringLiteral("internalMargin"));
        double m = internal ? distanceToPt(internal->value().toString(), maxdim).value_or(0) : 0;
        const QRectF b = box->bounds;
        if (!(b.width() > m * std::max(0, ncols - 1) && b.height() > m * std::max(0, nrows - 1)))
            m = 0;
        double left = b.left(), width = b.width(), top = b.top(), height = b.height();
        const auto keep = [&](const char* name, int n, const int kept[2], double& start,
                              double& size) {
            const Setting* s = w->settings().setting(QString::fromLatin1(name));
            std::vector<double> scales;
            if (s)
                for (const QVariant& v : sequenceItems(s->value()))
                    if (int(scales.size()) < n)
                        scales.push_back(v.toDouble());
            scales.resize(size_t(n), 1.0);
            double total = 0, before = 0, keptTotal = 0;
            for (int i = 0; i < n; ++i) {
                total += scales[size_t(i)];
                if (i < kept[0])
                    before += scales[size_t(i)];
                else if (i <= kept[1])
                    keptTotal += scales[size_t(i)];
            }
            if (!s || total <= 0 || keptTotal <= 0 || keptTotal == total)
                return;
            const double cells = size - m * (n - 1);
            start += cells * before / total;
            size = cells * keptTotal / total + m * (n - 1);
            QVariantList trimmed;
            for (int i = 0; i < n; ++i)
                trimmed << (i >= kept[0] && i <= kept[1] ? scales[size_t(i)] : 0.0);
            out.emplace_back(s->path(), trimmed);
        };
        keep("scaleCols", ncols, keptCol, left, width);
        keep("scaleRows", nrows, keptRow, top, height);
        return QRectF(left, top, width, height);
    }

    // margins placing `w` at `placed` in `space`
    static void setMargins(const Widget* w, const QRectF& placed, const QRectF& space,
                           Values& out) {
        const std::pair<const char*, double> margins[] = {
            {"leftMargin", placed.left() - space.left()},
            {"rightMargin", space.right() - placed.right()},
            {"topMargin", placed.top() - space.top()},
            {"bottomMargin", space.bottom() - placed.bottom()}};
        for (const auto& [name, pt] : margins)
            if (const Setting* s = w->settings().setting(QString::fromLatin1(name)))
                out.emplace_back(s->path(), inPoints(std::max(0.0, pt)));
    }

private:
    const RenderResult& m_drawn;
    std::vector<const Widget*> m_units;
};

} // namespace

std::unique_ptr<Document> excerptDocument(const Document& doc,
                                          const std::vector<const Widget*>& widgets, QRectF* area) {
    if (widgets.empty())
        return nullptr;
    const Widget* page = pageOf(widgets.front());
    if (!page)
        return nullptr;
    bool wholePage = false;
    for (const Widget* w : widgets) {
        if (pageOf(w) != page)
            return nullptr;
        wholePage = wholePage || w == page;
    }
    const QSizeF pageSize = render::pageSize(doc, *page);
    const double maxdim = std::max(pageSize.width(), pageSize.height());
    const RenderResult drawn = renderPage(doc, *page);

    // What is copied: widgets on the page, or placed by a box of their own
    std::vector<const Widget*> units;
    if (!wholePage) {
        const Cut boxes(drawn, {});
        for (const Widget* w : widgets) {
            while (w->parent() != page && !boxes.boxOf(w))
                w = w->parent();
            if (std::find(units.begin(), units.end(), w) == units.end())
                units.push_back(w);
        }
        std::erase_if(units, [&](const Widget* u) {
            return std::any_of(units.begin(), units.end(),
                               [&](const Widget* v) { return isWithin(u, v); });
        });
    }
    const Cut cut(drawn, units);

    // where the page is cut: around what they draw and the boxes holding
    // them (so no margin is negative), and how they are placed in it
    QRectF crop(QPointF(), pageSize);
    Values placed;
    if (!wholePage) {
        QRectF around;
        for (const Widget* u : units)
            around = around.united(drawnBounds(drawn.list, u->path()));
        std::vector<std::pair<const Widget*, QRectF>> tops;
        for (const auto& c : page->children())
            if (cut.onTheWay(c.get()))
                if (const QRectF box = cut.place(c.get(), maxdim, placed); !box.isNull()) {
                    tops.emplace_back(c.get(), box);
                    around = around.united(box);
                }
        crop = crop.intersected(around);
        if (crop.isEmpty())
            return nullptr;
        for (const auto& [top, box] : tops)
            Cut::setMargins(top, box, crop, placed);
        for (const auto& c : page->children())
            if (cut.onTheWay(c.get()) && !cut.boxOf(c.get()))
                movePlaced(*c, pageSize, crop, placed);
        placed.emplace_back(page->path() + QStringLiteral("/width"), inPoints(crop.width()));
        placed.emplace_back(page->path() + QStringLiteral("/height"), inPoints(crop.height()));
    }

    // a copy of the document read as commands, its data held
    const QString dir =
        doc.fileName().isEmpty() ? QString() : QFileInfo(doc.fileName()).absolutePath();
    auto out = std::make_unique<Document>();
    if (!loadCommandScript(*out, documentSaveText(doc, dir, LinkedData::Embedded), dir).ok)
        return nullptr;
    out->setTrusted(doc.isTrusted());
    // (cutting it is not expected to fail)
    try {
        const QString pagePath = page->path();
        QStringList others;
        for (const auto& p : out->root()->children())
            if (p->path() != pagePath)
                others << p->path();
        for (const QString& p : others)
            out->applyOperation(std::make_unique<OperationWidgetDelete>(p));
        const Widget* outPage = out->resolveWidget(nullptr, pagePath);
        if (!outPage)
            return nullptr;
        Values values;
        embedPictures(*outPage, dir, values);
        setAll(*out, values);

        if (!wholePage) {
            // The rest is hidden, not removed: grids keep their cells for
            // it, and axes shared with it keep their ranges (Veusz Page
            // takes the ranges from the plotters of hidden graphs too).
            // Shared axes stay shown: the graphs using them draw them.
            values.clear();
            QStringList removed;
            const auto hideOthers = [&](const auto& self, const Widget* w) -> void {
                for (const auto& c : w->children()) {
                    if (cut.onTheWay(c.get())) {
                        if (!cut.isUnit(c.get()))
                            self(self, c.get());
                    } else if (!isAxisWidget(*c)) {
                        if (const Setting* hide = c->settings().setting(QStringLiteral("hide")))
                            values.emplace_back(hide->path(), true);
                        else
                            removed << c->path();
                    }
                }
            };
            hideOthers(hideOthers, page);
            // distances measured from the page size kept, before placing
            fixFractions(*out->root(), maxdim, false, values);
            fixFractions(*outPage, maxdim, true, values);
            values.insert(values.end(), placed.begin(), placed.end());
            setAll(*out, values);
            for (const QString& p : removed)
                out->applyOperation(std::make_unique<OperationWidgetDelete>(p));
        }
    } catch (const Error&) {
        return nullptr;
    }
    out->clearHistory();
    out->setModified(false);
    if (area)
        *area = crop;
    return out;
}

} // namespace feusz::render
