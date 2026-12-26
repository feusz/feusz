// SPDX-License-Identifier: GPL-3.0-or-later
#include "icons.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPalette>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>

namespace feusz::app {

namespace {

// Feusz' own icons are lines of one colour ("currentColor"): the text's as
// the palette has it when they are drawn, so they follow the colour scheme
class LineIcon : public QIconEngine {
public:
    explicit LineIcon(QByteArray svg, QColor own = {}) : m_svg(std::move(svg)), m_own(own) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        const QPalette pal = QApplication::palette();
        const QPalette::ColorGroup group =
            mode == QIcon::Disabled ? QPalette::Disabled : QPalette::Active;
        const QColor color = m_own.isValid() && mode != QIcon::Disabled ? m_own
                             : mode == QIcon::Selected ? pal.color(group, QPalette::HighlightedText)
                             : state == QIcon::On && mode != QIcon::Disabled
                                 ? accentColor()
                                 : pal.color(group, QPalette::WindowText);
        QByteArray svg = m_svg;
        svg.replace("currentColor", color.name().toLatin1());
        // (a colour let through, as Windows' of what is disabled)
        painter->save();
        painter->setOpacity(painter->opacity() * color.alphaF());
        QSvgRenderer(svg).render(painter, QRectF(rect));
        painter->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        QPixmap out(size);
        out.fill(Qt::transparent);
        QPainter p(&out);
        paint(&p, QRect(QPoint(), size), mode, state);
        return out;
    }
    QIconEngine* clone() const override { return new LineIcon(m_svg, m_own); }

private:
    QByteArray m_svg;
    QColor m_own;
};

} // namespace

QColor accentColor() {
    // (the highlight, dark or light enough to be read on the window's
    // colour: 3 to 1 at least, as WCAG asks of parts of an interface)
    const QPalette pal = QApplication::palette();
    const auto luminance = [](const QColor& c) {
        const auto part = [](double v) {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF());
    };
    const double window = luminance(pal.color(QPalette::Active, QPalette::Window));
    const bool dark = window < 0.18;
    QColor c = pal.color(QPalette::Active, QPalette::Highlight);
    // (Windows gives the accent colour of the user, which may be a grey: a
    // button filled with it looked as if it could not be pressed. Not on
    // black, a contrast theme's)
    if (c.hsvSaturationF() < 0.5f && window > 0.0)
        c = QColor(0x1f, 0x6f, 0xb5);
    for (int i = 0; i < 12; ++i) {
        const double l = luminance(c);
        if ((std::max(l, window) + 0.05) / (std::min(l, window) + 0.05) >= 4.0)
            break;
        c = dark ? c.lighter(115).toRgb() : c.darker(115).toRgb();
        if (dark && c.value() > 250)
            c = c.toHsv(), c.setHsv(c.hsvHue(), c.hsvSaturation() * 4 / 5, 255), c = c.toRgb();
    }
    return c;
}

QIcon icon(const QString& name) {
    // (Veusz caches them too)
    static QHash<QString, QIcon> cache;
    // (pictures must not outlive the application)
    static const bool cleared = (qAddPostRoutine([] { cache.clear(); }), true);
    Q_UNUSED(cleared);
    if (const auto it = cache.constFind(name); it != cache.constEnd())
        return *it;
    const QString file = QStringLiteral(":/icons/") + name + QStringLiteral(".svg");
    QIcon icon;
    if (name.startsWith(QLatin1String("feusz-"))) {
        if (QFile f(file); f.open(QIODevice::ReadOnly))
            icon = QIcon(new LineIcon(f.readAll()));
    } else if (QFile::exists(file)) {
        icon = QIcon(file);
    }
    cache.insert(name, icon);
    return icon;
}

QIcon icon(const QString& name, const QColor& color) {
    QFile f(QStringLiteral(":/icons/") + name + QStringLiteral(".svg"));
    return f.open(QIODevice::ReadOnly) ? QIcon(new LineIcon(f.readAll(), color)) : QIcon();
}

QIcon appIcon() {
    return QIcon(QStringLiteral(":/appicon/feusz.svg"));
}

} // namespace feusz::app
