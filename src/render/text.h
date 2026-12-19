// SPDX-License-Identifier: GPL-3.0-or-later
// Veusz' rich text (utils/textrender.py): LaTeX-like markup such as
// "x^{2}", "\alpha", "\frac{a}{b}", "\bold{...}", "\\" for new lines, laid
// out with font metrics and drawn into a display list.
#pragma once

#include "render/displaylist.h"

#include <QColor>
#include <QFont>
#include <QPolygonF>
#include <QString>

#include <array>
#include <memory>
#include <optional>

namespace feusz {
class Document;
} // namespace feusz

namespace feusz::render {

class Context;

struct Font {
    QString family = QStringLiteral("Serif");
    double size = 14; // pt
    bool bold = false;
    bool italic = false;
    bool underline = false;
    QString style; // e.g. "Light"; empty for the default
};

// Font metrics in points. Layout never depends on the output device.
class TextMetrics {
public:
    virtual ~TextMetrics() = default;
    virtual double height(const Font& f) const = 0;
    virtual double ascent(const Font& f) const = 0;
    virtual double descent(const Font& f) const = 0;
    virtual double leading(const Font& f) const = 0;
    virtual double capHeight(const Font& f) const = 0;
    virtual double advance(const Font& f, const QString& text) const = 0;
    // QFontMetricsF.boundingRectChar(c).height()
    virtual double charHeight(const Font& f, QChar c) const = 0;
    // QFontMetricsF.lineSpacing()
    virtual double lineSpacing(const Font& f) const { return leading(f) + height(f); }
    // Veusz' self test removes \underline from the markup
    virtual bool selfTest() const { return false; }
};

// Metrics of the real fonts (QFontMetricsF, unhinted).
const TextMetrics& fontMetrics();
// The fixed metrics of Veusz' self test (tests/runselftest.py
// StupidFontMetrics): the same on every system, so layouts can be
// compared with Veusz' comparison files.
const TextMetrics& selfTestMetrics();

// QFont for a Font (sizes are points; the caller sets the resolution).
QFont toQFont(const Font& f);

// Veusz helpers.qtloops.RotatedRectangle: centre, size, angle (radians).
struct RotatedRect {
    double cx = 0, cy = 0, xw = 0, yw = 0, angle = 0;
    bool isValid() const { return xw > 0 && yw > 0; }
    QPolygonF polygon() const;
};
bool polygonsIntersect(const QPolygonF& a, const QPolygonF& b);

// Veusz RectangleOverlapTester
class OverlapTester {
public:
    bool willOverlap(const RotatedRect& r) const;
    void add(const RotatedRect& r) { m_rects.push_back(r); }

private:
    std::vector<RotatedRect> m_rects;
};

struct TextPart; // the parsed markup

// Veusz _StdRenderer._initText(): "%{{ expr }}%" in `text` replaced by the
// value of expr, evaluated in the document's context
QString expandTextExpressions(const Document& doc, const QString& text);
// Whether text expressions can be evaluated (not without Python): callers
// that cannot draw them report it instead
bool canExpandTextExpressions();
// Veusz mml_re: is the text a MathML document (<math>...</math>)? Such
// text is not drawn yet (Veusz draws it with its qtmml library).
bool isMathML(const QString& text);
// Veusz textrender symbols: the character(s) markup `name` (as "\\alpha")
// stands for; empty if it is none
QString textSymbol(const QString& name);

// Veusz utils.Renderer (_StdRenderer): text at (x, y) aligned by
// alignH/alignV (-1 left/bottom, 0 centre, 1 right/top) and rotated by
// `angle` degrees.
class TextRenderer {
public:
    TextRenderer(const Context& ctx, const Font& font, const QColor& color, double x, double y,
                 const QString& text, int alignH = -1, int alignV = -1, double angle = 0,
                 bool useFullHeight = false);
    ~TextRenderer();
    TextRenderer(TextRenderer&&) noexcept;

    // [x0, y0, x1, y1] of the text, as Veusz getBounds()
    std::array<double, 4> bounds();
    // Moves the text into the box (Veusz ensureInBox)
    void ensureInBox(double minx = -32767, double maxx = 32767, double miny = -32767,
                     double maxy = 32767, bool extraSpace = false);
    QSizeF dimensions(); // Veusz getDimensions(): width + 1, height + 1
    RotatedRect tightBounds();
    // Draws the text; returns bounds()
    std::array<double, 4> render(DisplayList& out);
    // (Feusz, Veusz #496) the lines of a text of several aligned along
    // its own direction as the whole is on the page, also when turned by
    // a multiple of 90 degrees (Veusz aligns them by alignH alone, so a
    // vertical axis' label has them flush right)
    void alignLinesAlongText();

private:
    struct Size {
        double width, height, dy;
    };
    Size measure();

    const Context& m_ctx;
    Font m_font;
    QColor m_color;
    int m_alignH, m_alignV;
    int m_lineAlign; // (how the lines are aligned: alignH, unless changed)
    double m_angle;
    bool m_fullHeight;
    double m_x, m_y, m_xi, m_yi;
    std::optional<std::array<double, 4>> m_bounds;
    std::unique_ptr<TextPart> m_tree;
};

// Veusz latexEscape(): text shown literally.
QString latexEscape(const QString& text);

} // namespace feusz::render
