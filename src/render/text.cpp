// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/text.h"

#include "render/markers.h"
#include "render/style.h"

#include "core/expression.h"

#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QRegularExpression>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace feusz::render {

// --------------------------------------------------------------------------
// Fonts and metrics

namespace {

// The family to ask Qt for. macOS has no fonts named by the generic names
// fontconfig knows (Veusz' default "Serif", from Linux): Qt then searches
// every font's other names, slowly, and warns of it on stderr ("Populating
// font family aliases took ... ms"), before falling back to the family
// its style hint gives, which is used directly here.
QString platformFamily(const QString& family) {
#ifdef Q_OS_MACOS
    static const QHash<QString, QString> generic{
        {QStringLiteral("serif"), QStringLiteral("Times New Roman")},
        {QStringLiteral("sans"), QStringLiteral("Helvetica")},
        {QStringLiteral("sans serif"), QStringLiteral("Helvetica")},
        {QStringLiteral("sans-serif"), QStringLiteral("Helvetica")},
        {QStringLiteral("monospace"), QStringLiteral("Courier New")},
    };
    return generic.value(family.toLower(), family);
#else
    return family;
#endif
}

} // namespace

QFont toQFont(const Font& f) {
    QFont font(platformFamily(f.family));
    font.setPointSizeF(f.size);
    font.setBold(f.bold);
    font.setItalic(f.italic);
    font.setUnderline(f.underline);
    if (!f.style.isEmpty())
        font.setStyleName(f.style);
    else
        font.setStyleHint(QFont::Times); // as Veusz Text.makeQFont()
    // layouts are fixed in points; hinting would make them device
    // dependent
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setKerning(true);
    return font;
}

namespace {

// Measures at a large size on a 72 dpi device (1 px = 1 pt), so that
// rounding to device pixels does not show.
class QtMetrics final : public TextMetrics {
public:
    static constexpr double kScale = 16;

    QFontMetricsF metrics(const Font& f) const {
        static const QImage device = [] {
            QImage img(1, 1, QImage::Format_ARGB32);
            img.setDotsPerMeterX(2835); // 72 dpi
            img.setDotsPerMeterY(2835);
            return img;
        }();
        Font big = f;
        big.size = f.size * kScale;
        return QFontMetricsF(toQFont(big), &device);
    }
    double height(const Font& f) const override { return metrics(f).height() / kScale; }
    double ascent(const Font& f) const override { return metrics(f).ascent() / kScale; }
    double descent(const Font& f) const override { return metrics(f).descent() / kScale; }
    double leading(const Font& f) const override { return metrics(f).leading() / kScale; }
    double capHeight(const Font& f) const override { return metrics(f).capHeight() / kScale; }
    double advance(const Font& f, const QString& text) const override {
        return metrics(f).horizontalAdvance(text) / kScale;
    }
    double charHeight(const Font& f, QChar c) const override {
        return metrics(f).boundingRect(c).height() / kScale;
    }
};

// Veusz' self test writes text as ASCII with XML character references,
// and its metrics count those characters
qsizetype asciiRefLength(const QString& text) {
    qsizetype n = 0;
    for (const char32_t c : text.toUcs4())
        n += c < 128 ? 1 : QStringLiteral("&#%1;").arg(quint32(c)).size();
    return n;
}

class SelfTestMetrics final : public TextMetrics {
public:
    double height(const Font& f) const override { return f.size; }
    double ascent(const Font& f) const override { return 0.1 * f.size; }
    double descent(const Font& f) const override { return 0.1 * f.size; }
    double leading(const Font& f) const override { return 0.1 * f.size; }
    double lineSpacing(const Font& f) const override { return 0.1 * f.size; }
    double capHeight(const Font& f) const override { return 0.1 * f.size; }
    double advance(const Font& f, const QString& text) const override {
        return double(asciiRefLength(text)) * f.size * 0.5;
    }
    double charHeight(const Font& f, QChar) const override { return f.size; }
    bool selfTest() const override { return true; }
};

} // namespace

const TextMetrics& fontMetrics() {
    static const QtMetrics m;
    return m;
}

const TextMetrics& selfTestMetrics() {
    static const SelfTestMetrics m;
    return m;
}

// --------------------------------------------------------------------------
// Rotated rectangles (Veusz src/qtloops/polylineclip.cpp)

QPolygonF RotatedRect::polygon() const {
    const double c = std::cos(angle), s = std::sin(angle);
    const double xh = 0.5 * xw, yh = 0.5 * yw;
    return QPolygonF{{-xh * c + yh * s + cx, -xh * s - yh * c + cy},
                     {-xh * c - yh * s + cx, -xh * s + yh * c + cy},
                     {xh * c - yh * s + cx, xh * s + yh * c + cy},
                     {xh * c + yh * s + cx, xh * s - yh * c + cy}};
}

bool polygonsIntersect(const QPolygonF& a, const QPolygonF& b) {
    for (const QPolygonF* poly : {&a, &b}) {
        QPointF prev = poly->last();
        for (const QPointF& cur : *poly) {
            const double nx = cur.y() - prev.y(), ny = prev.x() - cur.x();
            double minA = std::numeric_limits<double>::max(), maxA = std::numeric_limits<double>::lowest();
            for (const QPointF& p : a) {
                const double proj = nx * p.x() + ny * p.y();
                minA = std::min(minA, proj);
                maxA = std::max(maxA, proj);
            }
            double minB = std::numeric_limits<double>::max(), maxB = std::numeric_limits<double>::lowest();
            for (const QPointF& p : b) {
                const double proj = nx * p.x() + ny * p.y();
                minB = std::min(minB, proj);
                maxB = std::max(maxB, proj);
            }
            if (maxA < minB || maxB < minA)
                return false;
            prev = cur;
        }
    }
    return true;
}

bool OverlapTester::willOverlap(const RotatedRect& r) const {
    const QPolygonF poly = r.polygon();
    for (const RotatedRect& other : m_rects)
        if (polygonsIntersect(poly, other.polygon()))
            return true;
    return false;
}

// --------------------------------------------------------------------------
// Parsing (Veusz makePartList, makePartTree)

namespace {
const QHash<QString, QString>& symbols();
} // namespace

QString textSymbol(const QString& name) { return symbols().value(name); }

namespace {

const QHash<QString, QString>& symbols() {
    struct Entry {
        const char16_t* name;
        const char16_t* text;
    };
    static const Entry entries[] = {
#include "render/textsymbols.inc"
    };
    static const QHash<QString, QString> table = [] {
        QHash<QString, QString> t;
        for (const Entry& e : entries)
            t.insert(QString::fromUtf16(e.name), QString::fromUtf16(e.text));
        // (Feusz) \phi as LaTeX draws it, the stroked phi U+03D5; Veusz
        // gives U+03C6, the looped form that is LaTeX's \varphi (Veusz #804)
        t.insert(QStringLiteral("\\phi"), QStringLiteral("\u03d5"));
        return t;
    }();
    return table;
}

enum class Kind {
    Group, // children one after the other (Veusz Part)
    Text,
    Lines,
    SuperScript,
    SubScript,
    MultiScript,
    Frac,
    Italic,
    Bold,
    Underline,
    FontName,
    Size,
    Bar,
    Hat,
    Dot,
    DDot,
    Tilde,
    Marker,
    Color,
};

struct CommandInfo {
    Kind kind;
    int args;
};

const QHash<QString, CommandInfo>& commands() {
    static const QHash<QString, CommandInfo> table = {
        {QStringLiteral("^"), {Kind::SuperScript, 1}},
        {QStringLiteral("_"), {Kind::SubScript, 1}},
        {QStringLiteral("\\italic"), {Kind::Italic, 1}},
        {QStringLiteral("\\emph"), {Kind::Italic, 1}},
        {QStringLiteral("\\bold"), {Kind::Bold, 1}},
        {QStringLiteral("\\underline"), {Kind::Underline, 1}},
        {QStringLiteral("\\textbf"), {Kind::Bold, 1}},
        {QStringLiteral("\\textit"), {Kind::Italic, 1}},
        {QStringLiteral("\\font"), {Kind::FontName, 2}},
        {QStringLiteral("\\size"), {Kind::Size, 2}},
        {QStringLiteral("\\frac"), {Kind::Frac, 2}},
        {QStringLiteral("\\bar"), {Kind::Bar, 1}},
        {QStringLiteral("\\overline"), {Kind::Bar, 1}},
        {QStringLiteral("\\hat"), {Kind::Hat, 1}},
        {QStringLiteral("\\dot"), {Kind::Dot, 1}},
        {QStringLiteral("\\ddot"), {Kind::DDot, 1}},
        {QStringLiteral("\\wtilde"), {Kind::Tilde, 1}},
        {QStringLiteral("\\marker"), {Kind::Marker, 1}},
        {QStringLiteral("\\color"), {Kind::Color, 2}},
    };
    return table;
}

// an item of Veusz' part list: a string or a nested list ({...})
struct Token {
    bool isList = false;
    QString text;
    std::vector<Token> list;
};

std::vector<Token> makePartList(const QString& text) {
    static const QRegularExpression splitter(
        QStringLiteral(R"((\\[A-Za-z]+[ ]*|\\[\[\]{}_^]|\\\\|\{|\}|\^|_))"));
    std::vector<Token> parts;
    std::vector<std::vector<Token>*> parents{&parts};
    // Groups deeper than this are not opened (their text joins the group
    // around them): the parts are built and drawn by recursion
    constexpr size_t maxDepth = 200;
    qsizetype unopened = 0;
    auto add = [&](Token t) -> Token& {
        parents.back()->push_back(std::move(t));
        return parents.back()->back();
    };
    auto handle = [&](const QString& p) {
        if (p.startsWith(QLatin1Char('\\'))) {
            // drop the spaces after a command, but keep them after a
            // symbol
            QString ps = p;
            while (ps.endsWith(QLatin1Char(' ')))
                ps.chop(1);
            if (symbols().contains(ps)) {
                add(Token{false, ps, {}});
                if (ps != p)
                    add(Token{false, p.mid(ps.size()), {}});
            } else {
                add(Token{false, ps, {}});
            }
        } else if (p == QLatin1String("{")) {
            if (parents.size() > maxDepth) {
                ++unopened;
                return;
            }
            Token& t = add(Token{true, {}, {}});
            parents.push_back(&t.list);
        } else if (p == QLatin1String("}")) {
            if (unopened > 0)
                --unopened;
            else if (parents.size() > 1)
                parents.pop_back();
        } else if (!p.isEmpty()) {
            add(Token{false, p, {}});
        }
    };
    qsizetype pos = 0;
    auto it = splitter.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        handle(text.mid(pos, m.capturedStart() - pos));
        handle(m.captured(1));
        pos = m.capturedEnd();
    }
    handle(text.mid(pos));
    return parts;
}

} // namespace

struct TextPart {
    Kind kind = Kind::Group;
    QString text;                  // Text; the argument of FontName, Size, Color, Marker
    std::vector<TextPart> children;
    // remembered between measuring and drawing, as Veusz does
    std::vector<double> widths;
};

namespace {

TextPart makePartTree(const std::vector<Token>& list, bool selfTest);

// an argument given as a plain string (Veusz iterates its characters,
// which merge into one text part)
TextPart treeOf(const Token& t, bool selfTest) {
    if (t.isList)
        return makePartTree(t.list, selfTest);
    return makePartTree({Token{false, t.text, {}}}, selfTest);
}

// Veusz PartFont, PartSize, PartColor: the first child names something
QString firstText(const TextPart& p) {
    return p.kind == Kind::Text ? p.text : QString();
}

TextPart makePartTree(const std::vector<Token>& list, bool selfTest) {
    std::vector<TextPart> lines;
    std::vector<TextPart> items;
    auto addText = [&](const QString& text) {
        if (!items.empty() && items.back().kind == Kind::Text)
            items.back().text += text;
        else
            items.push_back(TextPart{Kind::Text, text, {}, {}});
    };
    const qsizetype length = qsizetype(list.size());
    for (qsizetype i = 0; i < length; ++i) {
        const Token& p = list[size_t(i)];
        if (p.isList) {
            items.push_back(makePartTree(p.list, selfTest));
            continue;
        }
        if (p.text == QLatin1String("\\\\")) {
            lines.push_back(TextPart{Kind::Group, {}, std::move(items), {}});
            items.clear();
            continue;
        }
        if (const auto s = symbols().constFind(p.text); s != symbols().cend()) {
            addText(*s);
            continue;
        }
        const auto c = commands().constFind(p.text);
        if (c == commands().cend() ||
            (selfTest && p.text == QLatin1String("\\underline"))) {
            addText(p.text);
            continue;
        }
        const int numargs = c->args;
        std::vector<TextPart> args;
        if (numargs == 1 && i + 1 < length && !list[size_t(i + 1)].isList) {
            args.push_back(treeOf(list[size_t(i + 1)], selfTest));
        } else {
            for (qsizetype k = i + 1; k < std::min(length, i + numargs + 1); ++k)
                args.push_back(treeOf(list[size_t(k)], selfTest));
        }
        TextPart part{c->kind, {}, std::move(args), {}};
        if (part.kind == Kind::FontName || part.kind == Kind::Size || part.kind == Kind::Color ||
            part.kind == Kind::Marker) {
            if (!part.children.empty()) {
                part.text = firstText(part.children.front());
                part.children.erase(part.children.begin());
            }
        }
        if ((part.kind == Kind::SuperScript || part.kind == Kind::SubScript) && !items.empty() &&
            (items.back().kind == Kind::SuperScript || items.back().kind == Kind::SubScript ||
             items.back().kind == Kind::MultiScript)) {
            // x^{a}_{b}: both start at the same place
            if (items.back().kind == Kind::MultiScript) {
                items.push_back(std::move(part)); // as Veusz (not merged)
            } else {
                TextPart multi{Kind::MultiScript, {}, {}, {}};
                multi.children.push_back(std::move(items.back()));
                multi.children.push_back(std::move(part));
                items.back() = std::move(multi);
            }
        } else {
            items.push_back(std::move(part));
        }
        i += numargs;
    }
    lines.push_back(TextPart{Kind::Group, {}, std::move(items), {}});
    if (lines.size() == 1) {
        TextPart& line = lines.front();
        if (line.children.size() == 1)
            return std::move(line.children.front());
        return std::move(line);
    }
    return TextPart{Kind::Lines, {}, std::move(lines), {}};
}

// --------------------------------------------------------------------------
// Rendering (Veusz Part*.render)

struct State {
    const Context& ctx;
    const TextMetrics& m;
    Font font;
    QColor color;
    double x = 0, y = 0;
    int alignH = -1;
    bool draw = true;
    int maxLines = 1;
    DisplayList* out = nullptr;

    void text(const QString& t) {
        if (draw && !t.isEmpty()) {
            TextItem item;
            item.text = t;
            item.family = font.family;
            item.size = font.size;
            item.bold = font.bold;
            item.italic = font.italic;
            item.underline = font.underline;
            item.style = font.style;
            item.color = color;
            item.origin = QPointF(x, y);
            out->drawText(std::move(item));
        }
    }
    void line(QPointF a, QPointF b, double width) {
        if (!draw)
            return;
        Stroke s;
        s.color = color;
        s.width = width;
        QPainterPath p;
        p.moveTo(a);
        p.lineTo(b);
        out->strokePath(p, s);
    }
    void dot(QPointF c, double r) {
        if (!draw)
            return;
        QPainterPath p;
        p.addEllipse(c, r, r);
        out->fillPath(p, color);
    }
};

void renderPart(TextPart& part, State& st);

void renderChildren(TextPart& part, State& st) {
    for (TextPart& c : part.children)
        renderPart(c, st);
}

void renderLines(TextPart& part, State& st) {
    if (!st.draw)
        part.widths.clear();
    const double height = st.m.height(st.font);
    const double inity = st.y, initx = st.x;
    st.y -= height * double(part.children.size() - 1);
    for (size_t i = 0; i < part.children.size(); ++i) {
        if (st.draw && !part.widths.empty()) {
            const double xwidth = *std::max_element(part.widths.begin(), part.widths.end());
            const double w = i < part.widths.size() ? part.widths[i] : 0;
            if (st.alignH < 0)
                st.x = initx;
            else if (st.alignH == 0)
                st.x = initx + (xwidth - w) * 0.5;
            else
                st.x = initx + (xwidth - w);
        } else {
            st.x = initx;
        }
        renderPart(part.children[i], st);
        if (!st.draw)
            part.widths.push_back(st.x - initx);
        st.y += height;
    }
    st.x = part.widths.empty() ? initx
                               : initx + *std::max_element(part.widths.begin(), part.widths.end());
    st.y = inity;
    st.maxLines = std::max(st.maxLines, int(part.children.size()));
}

void renderFrac(TextPart& part, State& st) {
    if (part.children.size() != 2)
        return;
    const double size = st.font.size;
    st.font.size = size * 0.5;
    if (!st.draw)
        part.widths.clear();
    const double initx = st.x, inity = st.y;
    auto maxw = [&] { return *std::max_element(part.widths.begin(), part.widths.end()); };

    if (st.draw && part.widths.size() == 2)
        st.x = initx + (maxw() - part.widths[0]) * 0.5;
    renderPart(part.children[1], st);
    if (!st.draw)
        part.widths.push_back(st.x - initx);

    st.y -= st.m.ascent(st.font) + st.m.descent(st.font);
    if (st.draw && part.widths.size() == 2)
        st.x = initx + (maxw() - part.widths[1]) * 0.5;
    else
        st.x = initx;
    renderPart(part.children[0], st);
    if (!st.draw)
        part.widths.push_back(st.x - initx);

    st.x = initx + maxw();
    st.y = inity;
    st.font.size = size;
    const double height = st.m.ascent(st.font);
    // Veusz draws this with the text pen (one device pixel wide); 0.5pt is
    // what its code intends
    st.line(QPointF(initx, inity - height / 2), QPointF(initx + maxw(), inity - height / 2), 0.5);
}

void renderPart(TextPart& part, State& st) {
    switch (part.kind) {
    case Kind::Group:
        renderChildren(part, st);
        break;
    case Kind::Text:
        st.text(part.text);
        st.x += st.m.advance(st.font, part.text);
        break;
    case Kind::Lines:
        renderLines(part, st);
        break;
    case Kind::SuperScript: {
        const double oldheight = st.m.height(st.font);
        const double size = st.font.size;
        st.font.size = size * 0.6;
        const double oldy = st.y;
        st.y -= oldheight * 0.4;
        renderChildren(part, st);
        st.y = oldy;
        st.font.size = size;
        break;
    }
    case Kind::SubScript: {
        const double size = st.font.size;
        st.font.size = size * 0.6;
        const double oldy = st.y;
        st.y += st.m.descent(st.font);
        renderChildren(part, st);
        st.y = oldy;
        st.font.size = size;
        break;
    }
    case Kind::MultiScript: {
        const double oldx = st.x;
        double newx = oldx;
        for (TextPart& c : part.children) {
            st.x = oldx;
            renderPart(c, st);
            newx = std::max(st.x, newx);
        }
        st.x = newx;
        break;
    }
    case Kind::Frac:
        renderFrac(part, st);
        break;
    case Kind::Italic:
        st.font.italic = !st.font.italic;
        renderChildren(part, st);
        st.font.italic = !st.font.italic;
        break;
    case Kind::Bold:
        st.font.bold = !st.font.bold;
        renderChildren(part, st);
        st.font.bold = !st.font.bold;
        break;
    case Kind::Underline:
        st.font.underline = !st.font.underline;
        renderChildren(part, st);
        st.font.underline = !st.font.underline;
        break;
    case Kind::FontName: {
        const QString old = st.font.family;
        st.font.family = part.text;
        renderChildren(part, st);
        st.font.family = old;
        break;
    }
    case Kind::Size: {
        const double old = st.font.size;
        QString s = part.text;
        s.remove(QStringLiteral("pt"));
        bool ok = false;
        const double v = s.toDouble(&ok);
        if (ok && (s.startsWith(QLatin1Char('+')) || s.startsWith(QLatin1Char('-')))) {
            if (v != 0)
                st.font.size = std::max(old + v, 0.1);
        } else if (ok && v != 0) {
            st.font.size = v;
        }
        renderChildren(part, st);
        st.font.size = old;
        break;
    }
    case Kind::Bar:
    case Kind::Hat: {
        const double initx = st.x;
        renderChildren(part, st);
        const double height = st.m.ascent(st.font);
        const double penw = 0.5;
        const double y = st.y - height + penw;
        if (part.kind == Kind::Bar) {
            st.line(QPointF(initx, y), QPointF(st.x, y), penw);
        } else {
            const double hat = std::min((st.x - initx) / 2, height / 3);
            const QPointF top((initx + st.x) / 2, y - hat);
            st.line(QPointF(initx, y), top, penw);
            st.line(top, QPointF(st.x, y), penw);
        }
        break;
    }
    case Kind::Dot:
    case Kind::DDot: {
        const double initx = st.x;
        renderChildren(part, st);
        const double height = st.m.ascent(st.font);
        const double r = 1; // pt
        const double y = st.y - height + r;
        if (part.kind == Kind::Dot) {
            st.dot(QPointF(0.5 * (initx + st.x), y), r);
        } else {
            st.dot(QPointF(initx + 0.25 * (st.x - initx), y), r);
            st.dot(QPointF(initx + 0.75 * (st.x - initx), y), r);
        }
        break;
    }
    case Kind::Tilde: {
        const double initx = st.x;
        renderChildren(part, st);
        const double size = st.font.size;
        const double height = st.m.capHeight(st.font);
        st.font.size = size * 0.7;
        const double tildew = st.m.advance(st.font, QStringLiteral("~"));
        const double over = (!st.font.italic || (st.x - initx) >= 2 * tildew)
                                ? st.x - (st.x - initx) * 0.5 - tildew * 0.5
                                : st.x - tildew;
        const double oldx = st.x, oldy = st.y;
        st.x = over;
        st.y = oldy - height;
        st.text(QStringLiteral("~"));
        st.x = oldx;
        st.y = oldy;
        st.font.size = size;
        break;
    }
    case Kind::Marker: {
        // Veusz PartMarker: its outline, as large as the letters (for an
        // unknown name the space only)
        const double size = st.m.ascent(st.font);
        constexpr double penw = 0.5;
        if (st.draw)
            if (const auto shape = markerShape(part.text, size * 0.3, penw)) {
                Stroke pen;
                pen.color = st.color;
                pen.width = penw;
                st.out->strokePath(shape->path.translated(st.x + size / 2, st.y - size / 2), pen);
            }
        st.x += size;
        break;
    }
    case Kind::Color: {
        const QColor old = st.color;
        st.color = st.ctx.color(part.text);
        renderChildren(part, st);
        st.color = old;
        break;
    }
    }
}

} // namespace

QString latexEscape(const QString& text) {
    QString t = text;
    t.replace(QLatin1Char('\\'), QChar(0xe000));
    static const QRegularExpression special(QStringLiteral(R"(([_\^\[\]\{\}]))"));
    t.replace(special, QStringLiteral("\\\\1"));
    t.replace(QChar(0xe000), QStringLiteral("{\\backslash}"));
    return t;
}

// --------------------------------------------------------------------------
// TextRenderer (Veusz _Renderer, _StdRenderer)

TextRenderer::TextRenderer(const Context& ctx, const Font& font, const QColor& color, double x,
                           double y, const QString& text, int alignH, int alignV, double angle,
                           bool useFullHeight)
    : m_ctx(ctx), m_font(font), m_color(color), m_alignH(alignH), m_alignV(alignV),
      m_lineAlign(alignH),
      m_angle(angle), m_fullHeight(useFullHeight), m_x(x), m_y(y), m_xi(x), m_yi(y) {
    // MathML is not drawn yet (Veusz _MmlRenderer, with qtmml): nothing,
    // rather than the markup
    const QString shown =
        isMathML(text) ? QString() : expandTextExpressions(ctx.document(), text);
    m_tree = std::make_unique<TextPart>(
        makePartTree(makePartList(shown), ctx.metrics().selfTest()));
}

bool isMathML(const QString& text) {
    // Veusz mml_re
    static const QRegularExpression re(QStringLiteral("^\\s*<math.*</math\\s*>\\s*$"),
                                       QRegularExpression::DotMatchesEverythingOption);
    return re.match(text).hasMatch();
}

QString expandTextExpressions(const Document& doc, const QString& text) {
    if (!text.contains(QLatin1String("%{{")))
        return text;
    static const QRegularExpression expr(QStringLiteral("%\\{\\{(.+?)\\}\\}%"));
    ExpressionEvaluator* evaluator = expressionEvaluator();
    QString out;
    qsizetype last = 0;
    for (auto it = expr.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart() - last);
        out += evaluator ? evaluator->evaluateText(doc, m.captured(1))
                         : QStringLiteral("* Evaluation not supported here *");
        last = m.capturedEnd();
    }
    return out + text.mid(last);
}

bool canExpandTextExpressions() {
    return expressionEvaluator() != nullptr;
}

TextRenderer::~TextRenderer() = default;
TextRenderer::TextRenderer(TextRenderer&&) noexcept = default;

TextRenderer::Size TextRenderer::measure() {
    const TextMetrics& m = m_ctx.metrics();
    State st{m_ctx, m, m_font, m_color};
    st.alignH = m_lineAlign;
    st.draw = false;
    double height, dy = 0;
    if (m_fullHeight) {
        height = m.ascent(m_font);
        dy = m.descent(m_font);
    } else if (m_alignV == 0) {
        // centre on the middle of a typical letter
        height = m.charHeight(m_font, QLatin1Char('0'));
    } else {
        height = m.ascent(m_font);
    }
    renderPart(*m_tree, st);
    height += m.height(m_font) * (st.maxLines - 1);
    return {st.x, height, dy};
}

std::array<double, 4> TextRenderer::bounds() {
    if (m_bounds)
        return *m_bounds;
    const Size sz = measure();
    const double tw = sz.width / 2, th = sz.height / 2;
    const double cx[6] = {-tw, tw, tw, -tw, -tw, tw};
    const double cy[6] = {th, th, -th, -th, th + sz.dy, th + sz.dy};
    const double theta = -m_angle * (std::numbers::pi / 180.0);
    const double c = std::cos(theta), s = std::sin(theta);
    double nx[6], ny[6];
    for (int i = 0; i < 6; ++i) {
        nx[i] = cx[i] * c + cy[i] * s;
        ny[i] = cy[i] * c - cx[i] * s;
    }
    const double minx = *std::min_element(nx, nx + 6), maxx = *std::max_element(nx, nx + 6);
    const double miny = *std::min_element(ny, ny + 6), maxy = *std::max_element(ny, ny + 6);
    double xr0, xr1, yr0, yr1;
    if (m_alignH < 0) {
        xr0 = m_x;
        xr1 = m_x + (maxx - minx);
        m_xi += nx[0] - minx;
    } else if (m_alignH > 0) {
        xr0 = m_x - (maxx - minx);
        xr1 = m_x;
        m_xi += nx[0] - maxx;
    } else {
        xr0 = m_x + minx;
        xr1 = m_x + maxx;
        m_xi += nx[0];
    }
    if (m_alignV < 0) {
        yr0 = m_y + (miny - maxy);
        yr1 = m_y;
        m_yi += ny[0] - maxy;
    } else if (m_alignV > 0) {
        yr0 = m_y;
        yr1 = m_y + (maxy - miny);
        m_yi += ny[0] - miny;
    } else {
        yr0 = m_y + miny;
        yr1 = m_y + maxy;
        m_yi += ny[0];
    }
    m_bounds = std::array<double, 4>{xr0, yr0, xr1, yr1};
    return *m_bounds;
}

void TextRenderer::ensureInBox(double minx, double maxx, double miny, double maxy,
                               bool extraSpace) {
    bounds();
    auto& cb = *m_bounds;
    if (extraSpace)
        miny += m_ctx.metrics().height(m_font) * 0.2;
    if (cb[2] > maxx) {
        const double dx = cb[2] - maxx;
        m_xi -= dx;
        cb[2] -= dx;
        cb[0] -= dx;
    }
    if (cb[0] < minx) {
        const double dx = minx - cb[0];
        m_xi += dx;
        cb[2] += dx;
        cb[0] += dx;
    }
    if (cb[3] > maxy) {
        const double dy = cb[3] - maxy;
        m_yi -= dy;
        cb[3] -= dy;
        cb[1] -= dy;
    }
    if (cb[1] < miny) {
        const double dy = miny - cb[1];
        m_yi += dy;
        cb[3] += dy;
        cb[1] += dy;
    }
}

QSizeF TextRenderer::dimensions() {
    const auto cb = bounds();
    return {cb[2] - cb[0] + 1, cb[3] - cb[1] + 1};
}

RotatedRect TextRenderer::tightBounds() {
    const auto b = bounds();
    const Size sz = measure();
    return {0.5 * (b[0] + b[2]), 0.5 * (b[1] + b[3]), sz.width, sz.height + sz.dy,
            m_angle * std::numbers::pi / 180.0};
}

void TextRenderer::alignLinesAlongText() {
    // (the text's direction on the page: right, down, left or up)
    const int quarter = int(std::lround(m_angle / 90.0));
    if (std::abs(m_angle - quarter * 90.0) > 1e-9)
        return;
    switch (((quarter % 4) + 4) % 4) {
    case 0: m_lineAlign = m_alignH; break;
    case 1: m_lineAlign = -m_alignV; break;
    case 2: m_lineAlign = -m_alignH; break;
    default: m_lineAlign = m_alignV; break;
    }
}

std::array<double, 4> TextRenderer::render(DisplayList& out) {
    const auto b = bounds();
    // drawn at the origin, then moved (and rotated) into place
    DisplayList local(out.pageSize());
    State st{m_ctx, m_ctx.metrics(), m_font, m_color};
    st.alignH = m_lineAlign;
    st.out = &local;
    feusz::render::renderPart(*m_tree, st);
    QTransform t;
    t.translate(m_xi, m_yi);
    t.rotate(m_angle);
    // (markers as a path each, transformed one by one)
    const DisplayList flat = local.expanded();
    for (const Item& item : flat.items()) {
        if (const auto* text = std::get_if<TextItem>(&item)) {
            TextItem moved = *text;
            moved.origin = t.map(text->origin);
            moved.angle = text->angle + m_angle;
            out.drawText(std::move(moved));
        } else if (const auto* path = std::get_if<PathItem>(&item)) {
            out.drawPath(t.map(path->path), path->fill, path->stroke);
        }
    }
    return b;
}

} // namespace feusz::render
