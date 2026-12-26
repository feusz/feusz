// SPDX-License-Identifier: GPL-3.0-or-later
#include "settingicons.h"

#include "render/colormap.h"
#include "render/palette.h"
#include "render/displaylist.h"
#include "render/markers.h"
#include "render/painter.h"
#include "render/style.h"

#include <QCoreApplication>
#include <QHash>
#include <QImage>
#include <QPainter>
#include <QPixmap>

namespace feusz::app {

namespace {

// Veusz setting.FillStyle._fillcnvt
Qt::BrushStyle qtBrushStyle(const QString& name, bool& known) {
    static const QHash<QString, Qt::BrushStyle> styles{
        {QStringLiteral("solid"), Qt::SolidPattern},
        {QStringLiteral("horizontal"), Qt::HorPattern},
        {QStringLiteral("vertical"), Qt::VerPattern},
        {QStringLiteral("cross"), Qt::CrossPattern},
        {QStringLiteral("forward diagonals"), Qt::FDiagPattern},
        {QStringLiteral("backward diagonals"), Qt::BDiagPattern},
        {QStringLiteral("diagonal cross"), Qt::DiagCrossPattern},
        {QStringLiteral("94% dense"), Qt::Dense1Pattern},
        {QStringLiteral("88% dense"), Qt::Dense2Pattern},
        {QStringLiteral("63% dense"), Qt::Dense3Pattern},
        {QStringLiteral("50% dense"), Qt::Dense4Pattern},
        {QStringLiteral("37% dense"), Qt::Dense5Pattern},
        {QStringLiteral("12% dense"), Qt::Dense6Pattern},
        {QStringLiteral("6% dense"), Qt::Dense7Pattern}};
    known = styles.contains(name);
    return styles.value(name, Qt::NoBrush);
}

// a white pixmap with a display list drawn on it (points as pixels)
QIcon listIcon(const render::DisplayList& list, QSize size) {
    QPixmap pix(size);
    pix.fill(Qt::white);
    QPainter p(&pix);
    render::replay(list, p);
    p.end();
    return QIcon(pix);
}

QIcon makeIcon(const Document& doc, const QString& cls, const QString& value) {
    const QSize size = settingIconSize(cls);
    if (cls == QLatin1String("LineStyle")) {
        // Veusz LineStyle._generateIcons(): a black line 1pt wide
        if (value != QLatin1String("solid") && render::dashPattern(value).empty())
            return {};
        render::DisplayList list(size);
        QPainterPath line;
        line.moveTo(int(size.width() * 0.1), size.height() / 2);
        line.lineTo(int(size.width() * 0.9), size.height() / 2);
        render::Stroke s;
        s.cap = render::Cap::Flat;
        s.dashes = render::dashPattern(value); // (in units of the 1pt width)
        list.strokePath(line, s);
        return listIcon(list, size);
    }
    if (cls == QLatin1String("Marker")) {
        // Veusz Marker._generateIcons(): dark grey, a black outline
        const auto shape = render::markerShape(value, size.width() * 0.33, 1);
        if (!shape)
            return {};
        QPixmap pix(size);
        pix.fill(Qt::white);
        QPainter p(&pix);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(shape->fill ? QBrush(QColor(QStringLiteral("darkgrey"))) : Qt::NoBrush);
        p.translate(size.width() * 0.5, size.height() * 0.5);
        p.drawPath(shape->path);
        p.end();
        return QIcon(pix);
    }
    if (cls == QLatin1String("Arrow")) {
        // Veusz Arrow._generateIcons(): from 0.4 of the width to beyond it
        // (the values are the setting's choices, Veusz ArrowCodes)
        render::DisplayList list(size);
        render::Stroke s;
        render::plotLineArrow(list, size.width() * 0.4, size.height() * 0.5, size.width() * 2, 0,
                              size.width() * 0.2, value, value, s, render::Fill{Qt::black});
        return listIcon(list, size);
    }
    if (cls == QLatin1String("FillStyle")) {
        // Veusz FillStyle._generateIcons(): Qt's pattern in grey
        bool known = false;
        const Qt::BrushStyle style = qtBrushStyle(value, known);
        if (!known)
            return {};
        QPixmap pix(size);
        pix.fill(Qt::white);
        QPainter p(&pix);
        p.fillRect(QRect(QPoint(0, 0), size), QBrush(QColor(QStringLiteral("grey")), style));
        p.end();
        return QIcon(pix);
    }
    if (cls == QLatin1String("FillStyleExtended")) {
        // Veusz FillStyleExtended._generateIcons(): black, lines 0.5pt
        // apart 5pt (the values are the setting's choices)
        const render::Context ctx(doc, size);
        render::DisplayList list(size);
        render::BrushStyle brush;
        brush.style = value;
        brush.color = QStringLiteral("black");
        brush.patternspacing = 5;
        brush.linewidth = 0.5;
        QPainterPath path;
        path.addRect(0, 0, size.width(), size.height());
        ctx.fillPath(list, brush, path);
        return listIcon(list, size);
    }
    return {};
}

} // namespace

QSize settingIconSize(const QString& cls) {
    if (cls == QLatin1String("LineStyle"))
        return {24, 8};
    if (cls == QLatin1String("Colormap") || cls == QLatin1String("Palette"))
        return {32, 12};
    if (cls == QLatin1String("Marker") || cls == QLatin1String("Arrow"))
        return {16, 16};
    return {12, 12};
}

QIcon settingIcon(const Document& doc, const QString& cls, const QString& value) {
    if (cls == QLatin1String("Colormap")) {
        // Veusz Colormap._generateIcons(): the map along the icon (not
        // kept: the document's own maps can change)
        const QSize size = settingIconSize(cls);
        QImage image(size, QImage::Format_ARGB32);
        const render::ColorMap cmap = render::colorMap(doc, value, false);
        for (int x = 0; x < size.width(); ++x) {
            const QColor c = render::colorOfFraction(double(x) / (size.width() - 1), cmap);
            for (int y = 0; y < size.height(); ++y)
                image.setPixelColor(x, y, c);
        }
        return QIcon(QPixmap::fromImage(image));
    }
    if (cls == QLatin1String("Palette")) {
        // (Feusz) the palette along the icon, its steps if discrete
        const QSize size = settingIconSize(cls);
        QImage image(size, QImage::Format_ARGB32);
        const render::DocColors colors(doc);
        const render::Palette palette(doc, colors, value, false);
        for (int x = 0; x < size.width(); ++x) {
            const QColor c =
                colors.get(palette.fractionName((double(x) + 0.5) / double(size.width())));
            for (int y = 0; y < size.height(); ++y)
                image.setPixelColor(x, y, c);
        }
        return QIcon(QPixmap::fromImage(image));
    }
    // (drawn once each; FillStyleExtended's do not depend on the document)
    static QHash<QString, QIcon> cache;
    // (pictures must not outlive the application)
    static const bool cleared = (qAddPostRoutine([] { cache.clear(); }), true);
    Q_UNUSED(cleared);
    const QString key = cls + QLatin1Char('\n') + value;
    if (const auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    const QIcon icon = makeIcon(doc, cls, value);
    cache.insert(key, icon);
    return icon;
}

// Veusz ColorModel.makeIcon(): a swatch; checks for "auto" and
// "transparent"
QIcon colorIcon(const render::DocColors& colors, const QString& name) {
    constexpr int xw = 16, yw = 12;
    QImage image(xw, yw, QImage::Format_ARGB32);
    const QString lower = name.toLower();
    if (lower == QLatin1String("auto") || lower == QLatin1String("transparent")) {
        const QList<QColor> cols =
            lower == QLatin1String("auto")
                ? QList<QColor>{QColor(QStringLiteral("orange")), QColor(QStringLiteral("skyblue")),
                                QColor(QStringLiteral("green"))}
                : QList<QColor>{QColor(QStringLiteral("lightgrey")),
                                QColor(QStringLiteral("darkgrey"))};
        for (int x = 0; x < xw; ++x)
            for (int y = 0; y < yw; ++y)
                image.setPixelColor(x, y, cols[(x / 4 + y / 4) % cols.size()]);
    } else {
        image.fill(colors.get(name));
    }
    return QIcon(QPixmap::fromImage(image));
}

QIcon gradientIcon(const render::DocColors& colors, const QString& way, const QString& first,
                   const QString& second) {
    using Kind = render::Gradient::Kind;
    const QSize size(32, 16);
    render::Fill fill{colors.get(first == QLatin1String("auto") ? QStringLiteral("theme1") : first)};
    render::Gradient g;
    g.kind = way == QLatin1String("vertical")        ? Kind::Vertical
             : way == QLatin1String("diagonal down") ? Kind::DiagonalDown
             : way == QLatin1String("diagonal up")   ? Kind::DiagonalUp
             : way == QLatin1String("radial")        ? Kind::Radial
                                                     : Kind::Horizontal;
    g.color2 = colors.get(second);
    g.box = QRectF(QPointF(0, 0), size);
    fill.gradient = g;
    QPixmap pix(size);
    pix.fill(Qt::white);
    QPainter p(&pix);
    p.fillRect(pix.rect(), render::toQBrush(fill));
    p.setPen(Qt::gray);
    p.drawRect(pix.rect().adjusted(0, 0, -1, -1));
    p.end();
    return QIcon(pix);
}

} // namespace feusz::app
