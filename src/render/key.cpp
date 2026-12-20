// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/key.h"

#include "core/setting.h"
#include "core/widget.h"
#include "render/barplot.h"
#include "render/contour.h"
#include "render/plotters.h"
#include "render/style.h"
#include "render/text.h"

#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

namespace feusz::render {

namespace {

const SettingsGroup& group(const Widget& w, const QString& name) {
    const SettingsGroup* g = w.settings().group(name);
    return g ? *g : w.settings();
}

struct Entry {
    const Widget* plotter;
    int num;
    int lines;
};

struct Placed {
    const Widget* plotter;
    int num, col, row, lines;
};

struct Chunk {
    std::vector<Placed> layout;
    std::vector<int> colstats;
    int numrows;
};

// Veusz Key._layoutChunk(): the entries in columns of `numrows` rows
// from (row, col); an empty layout (and the rows needed) if they do not fit
Chunk layoutChunk(const std::vector<Entry>& entries, size_t first, int row, int col, int numrows,
                  int numcols) {
    Chunk c{{}, std::vector<int>(size_t(numcols), 0), numrows};
    for (size_t i = first; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        if (row + e.lines > numrows) {
            ++col;
            row = 0;
        }
        if (col >= numcols)
            return {{}, {}, numrows + 1};
        if (e.lines > numrows)
            return {{}, {}, e.lines};
        c.layout.push_back({e.plotter, e.num, col, row, e.lines});
        row += e.lines;
        ++c.colstats[size_t(col)];
    }
    return c;
}

// Veusz Key._layout(): as few rows as fill the columns
std::vector<Placed> layout(const std::vector<Entry>& entries, int totallines, int maxcols,
                           int& numrows, int& numcols) {
    numcols = std::min(maxcols, std::max(int(entries.size()), 1));
    numrows = 0;
    if (entries.empty()) {
        numcols = 0;
        return {};
    }
    numrows = totallines / numcols;
    Chunk c;
    while (true) {
        c = layoutChunk(entries, 0, 0, 0, numrows, numcols);
        if (!c.layout.empty())
            break;
        numrows = c.numrows;
    }
    std::vector<Placed> placed = c.layout;
    std::vector<int> colstats = c.colstats;
    int guard = 0;
    while (colstats.back() == 0 && ++guard < 10000) {
        int sum = 0;
        for (int v : colstats)
            sum += v;
        const double mean = std::max(1.0, double(sum) / numcols);
        int victimcol = numcols;
        while (++guard < 10000) {
            for (int i = victimcol - 1; i >= 0; --i)
                if (colstats[size_t(i)] > mean) {
                    victimcol = i;
                    break;
                }
            size_t victim = 0;
            for (size_t i = placed.size(); i-- > 0;)
                if (placed[i].col == victimcol) {
                    victim = i;
                    break;
                }
            const Chunk n = layoutChunk(entries, victim, 0, victimcol + 1, numrows, numcols);
            if (!n.layout.empty()) {
                placed.resize(victim);
                placed.insert(placed.end(), n.layout.begin(), n.layout.end());
                --colstats[size_t(victimcol)];
                colstats.resize(size_t(victimcol) + 1);
                colstats.insert(colstats.end(), n.colstats.begin() + victimcol + 1,
                                n.colstats.end());
                break;
            }
            if (victimcol == 0)
                return placed;
        }
    }
    return placed;
}

// (Feusz, Veusz #518) whether xy plot `w` has no point to plot: no data,
// or no row with both values finite (false if Feusz cannot tell)
bool xyEmpty(const Context& ctx, const Widget& w) {
    if (w.typeName() != QLatin1String("xy"))
        return false;
    bool unknown = false;
    const Setting* xs = w.settings().setting(QStringLiteral("xData"));
    const Setting* ys = w.settings().setting(QStringLiteral("yData"));
    const auto x = plotData(ctx.document(), xs, unknown);
    const auto y = plotData(ctx.document(), ys, unknown);
    if (unknown)
        return false;
    const auto finite = [](double v) { return std::isfinite(v); };
    if (!x || !y) {
        // (as xy: one plotted against its indexes when the other setting
        // is blank)
        const auto& one = x ? x : y;
        return !one || !settingEmpty(x ? ys : xs) ||
               std::none_of(one->data.begin(), one->data.end(), finite);
    }
    const size_t n = std::min(x->data.size(), y->data.size());
    for (size_t i = 0; i < n; ++i)
        if (std::isfinite(x->data[i]) && std::isfinite(y->data[i]))
            return false;
    return true;
}

// Veusz getNumberKeys() and getKeyText() of the plotters (-1 if Feusz
// cannot tell)
int numberKeys(const Context& ctx, const Widget& w) {
    if (!isPlotter(w))
        return 0;
    if (w.typeName() == QLatin1String("bar"))
        return barKeyCount(ctx.document(), w);
    if (w.typeName() == QLatin1String("contour")) {
        const auto texts = contourKeyTexts(ctx, w);
        return texts ? int(texts->size()) : -1;
    }
    return settingString(w.settings(), QStringLiteral("key")).isEmpty() ? 0 : 1;
}
QString keyText(const Context& ctx, const Widget& w, int number) {
    if (w.typeName() == QLatin1String("bar"))
        return barKeyTexts(w).value(number);
    if (w.typeName() == QLatin1String("contour"))
        return contourKeyTexts(ctx, w).value_or(QStringList{}).value(number);
    return settingString(w.settings(), QStringLiteral("key"));
}

} // namespace

QString drawKey(const Context& ctx, DisplayList& target, const Widget& key, const QRectF& posn,
                const KeySymbolDrawer& symbol, std::vector<KeyBox>* boxes) {
    DisplayList out(target.pageSize()); // added to `target` if all is drawn
    const SettingsGroup& s = key.settings();
    const Widget* graph = key.parent();
    if (!graph)
        return {};
    const SettingsGroup& text = group(key, QStringLiteral("Text"));
    const Font font = ctx.font(text);
    const QColor textColor = ctx.textColor(text);
    const double height = ctx.metrics().height(font);
    const double margin = settingNumber(s, QStringLiteral("marginSize"), 1) * height;
    const bool showtext = !settingBool(text, QStringLiteral("hide"));

    const QString title = settingString(s, QStringLiteral("title"));
    Font titleFont = font;
    double titlewidth = 0, titleheight = 0;
    if (!title.isEmpty()) {
        const double pt = std::round(font.size); // QFont.pointSize()
        titleFont.size = std::max(pt * 1.2, pt + 2);
        // (Feusz, Veusz #562) the title's own size and style
        if (settingString(s, QStringLiteral("titleSize"), QStringLiteral("Auto")) !=
            QLatin1String("Auto"))
            titleFont.size = std::max(1.0, std::trunc(ctx.distance(s, QStringLiteral("titleSize"))));
        titleFont.bold = titleFont.bold || settingBool(s, QStringLiteral("titleBold"));
        titleFont.italic = titleFont.italic || settingBool(s, QStringLiteral("titleItalic"));
        const QSizeF d = TextRenderer(ctx, titleFont, textColor, 0, 0, title).dimensions();
        titlewidth = d.width();
        titleheight = d.height() + 0.5 * margin;
    }

    // the plotters, in the order asked for
    std::vector<const Widget*> widgets;
    const QString order = settingString(s, QStringLiteral("order"));
    if (!order.isEmpty()) {
        std::map<QString, const Widget*> names;
        for (const auto& c : graph->children())
            names.emplace(c->name(), c.get());
        for (const QString& n : order.split(QLatin1Char(','))) {
            const auto it = names.find(n.trimmed());
            if (it != names.end())
                widgets.push_back(it->second);
        }
    } else {
        for (const auto& c : graph->children())
            widgets.push_back(c.get());
    }
    if (settingBool(s, QStringLiteral("orderswap")))
        std::reverse(widgets.begin(), widgets.end());
    std::set<QString> exclude;
    for (const QString& n : settingString(s, QStringLiteral("exclude")).split(QLatin1Char(',')))
        exclude.insert(n.trimmed());

    double maxwidth = 1;
    int totallines = 0;
    std::vector<Entry> entries;
    const bool hideEmpty = settingBool(s, QStringLiteral("hideEmpty"));
    for (const Widget* c : widgets) {
        if (exclude.count(c->name()) || settingBool(c->settings(), QStringLiteral("hide")))
            continue;
        if (hideEmpty && xyEmpty(ctx, *c))
            continue;
        const int num = numberKeys(ctx, *c);
        if (num < 0)
            return QStringLiteral("key (of %1, data need Python)").arg(c->typeName());
        // (Feusz) a bar's datasets reversed: the top of a stack first
        const bool reversed =
            c->typeName() == QLatin1String("bar") &&
            settingString(c->settings(), QStringLiteral("keyOrder"), QStringLiteral("datasets")) ==
                QLatin1String("reversed");
        for (int j = 0; j < num; ++j) {
            const int i = reversed ? num - 1 - j : j;
            int lines = 1;
            const QString t = keyText(ctx, *c, i);
            if (t.contains(QLatin1String("%{{")) && !canExpandTextExpressions())
                return QStringLiteral("key (with an expression)");
            if (showtext) {
                const QSizeF d = TextRenderer(ctx, font, textColor, 0, 0, t).dimensions();
                maxwidth = std::max(maxwidth, d.width());
                lines = std::max(1, int(std::ceil(d.height() / height)));
            }
            totallines += lines;
            entries.push_back({c, i, lines});
        }
    }
    int numrows = 0, numcols = 0;
    const std::vector<Placed> placed = layout(
        entries, totallines, int(settingNumber(s, QStringLiteral("columns"), 1)), numrows, numcols);

    const double symbolwidth = ctx.distance(s, QStringLiteral("keyLength"));
    // (Feusz, Veusz #275) the gap between columns, a text height in Veusz
    const double gap = height * std::max(0.0, settingNumber(s, QStringLiteral("columnGap"), 1));
    // (Feusz, Veusz #504) between a symbol and its text, a text height in
    // Veusz
    const double sgap = height * std::max(0.0, settingNumber(s, QStringLiteral("symbolGap"), 1));
    const double keyswidth = (maxwidth + sgap + symbolwidth) * numcols + gap * (numcols - 1);
    double totalwidth = std::max(keyswidth, titlewidth);
    double totalheight = numrows * height + titleheight;
    const SettingsGroup& border = group(key, QStringLiteral("Border"));
    const bool showBorder = !settingBool(border, QStringLiteral("hide"));
    if (showBorder) {
        totalwidth += 2 * margin;
        totalheight += margin;
    }

    double x = 0, y = 0;
    const QString h = settingString(s, QStringLiteral("horzPosn"), QStringLiteral("right"));
    if (h == QLatin1String("left"))
        x = posn.left() + height;
    else if (h == QLatin1String("right"))
        x = posn.right() - height - totalwidth;
    else if (h == QLatin1String("centre"))
        x = posn.left() + 0.5 * (posn.width() - totalwidth);
    // (Feusz, Veusz #29) beside the graph, in its margin
    else if (h == QLatin1String("outside-left"))
        x = posn.left() - height - totalwidth;
    else if (h == QLatin1String("outside-right"))
        x = posn.right() + height;
    else
        x = posn.left() + posn.width() * settingNumber(s, QStringLiteral("horzManual"), 0);
    const QString v = settingString(s, QStringLiteral("vertPosn"), QStringLiteral("bottom"));
    if (v == QLatin1String("top"))
        y = posn.top() + height;
    else if (v == QLatin1String("bottom"))
        y = posn.bottom() - totalheight - height;
    else if (v == QLatin1String("centre"))
        y = posn.top() + 0.5 * (posn.height() - totalheight);
    else if (v == QLatin1String("outside-top"))
        y = posn.top() - height - totalheight;
    else if (v == QLatin1String("outside-bottom"))
        y = posn.bottom() + height;
    else
        y = posn.bottom() - posn.height() * settingNumber(s, QStringLiteral("vertManual"), 0) -
            totalheight;

    QPainterPath box;
    box.addRect(QRectF(x, y, totalwidth, totalheight));
    const KeyBox control{key.path(), QRectF(x, y, totalwidth, totalheight), posn, height};
    const SettingsGroup& background = group(key, QStringLiteral("Background"));
    if (!settingBool(background, QStringLiteral("hide")))
        ctx.fillPath(out, background, box);
    if (showBorder) {
        if (const auto pen = ctx.stroke(border, true))
            out.strokePath(box, *pen);
        y += margin * 0.5;
    }
    if (!title.isEmpty()) {
        TextRenderer(ctx, titleFont, textColor, x + (totalwidth - titlewidth) / 2, y, title, -1, 1)
            .render(out);
        y += titleheight;
    }
    x += (totalwidth - keyswidth) / 2;
    const bool swap = settingBool(s, QStringLiteral("symbolswap"));
    const QString keyAlign = settingString(s, QStringLiteral("keyAlign"), QStringLiteral("top"));
    for (const Placed& p : placed) {
        const double xpos = x + p.col * (maxwidth + sgap + gap + symbolwidth);
        const double ypos = y + p.row * height;
        double keyoffset = 0;
        if (keyAlign == QLatin1String("centre"))
            keyoffset = (p.lines - 1) * height / 2.0;
        else if (keyAlign == QLatin1String("bottom"))
            keyoffset = (p.lines - 1) * height;
        const double sx = swap ? xpos + maxwidth + sgap : xpos;
        if (const QString why =
                symbol(out, *p.plotter, p.num, sx, ypos + keyoffset, symbolwidth, height);
            !why.isEmpty())
            return why;
        if (showtext) {
            const double lx = swap ? xpos + maxwidth : xpos + sgap + symbolwidth;
            TextRenderer(ctx, font, textColor, lx, ypos, keyText(ctx, *p.plotter, p.num),
                         swap ? 1 : -1, 1)
                .render(out);
        }
    }
    target.append(out);
    if (boxes)
        boxes->push_back(control);
    return {};
}

} // namespace feusz::render
