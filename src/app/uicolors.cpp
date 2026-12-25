// SPDX-License-Identifier: GPL-3.0-or-later
#include "uicolors.h"

#include "core/preferences.h"

#include <QApplication>
#include <QGuiApplication>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyle>
#include <QStyleOption>
#include <QStyleFactory>
#include <QStyleHints>

#include <array>

namespace feusz::app {

const std::vector<QString>& uiColorNames() {
    static const std::vector<QString> names = {
        QStringLiteral("page"), QStringLiteral("error"), QStringLiteral("command"),
        QStringLiteral("cntrlline"), QStringLiteral("cntrlcorner")};
    return names;
}

QColor defaultUiColor(const QString& name) {
    // Veusz color_defaults; the controls (Veusz blue and black) take the
    // palette's highlight, as Feusz has drawn them
    if (name == QLatin1String("page")) {
        // (Veusz LightBase: the palette's base, unless dark)
        const QColor base = QGuiApplication::palette().color(QPalette::Base);
        return base.value() < 127 ? QColor(Qt::white) : base;
    }
    // (Feusz: lighter on a dark scheme, where Veusz' red and blue are
    // hard to read)
    if (name == QLatin1String("error"))
        return darkScheme() ? QColor(0xff, 0x80, 0x80) : QColor(Qt::red);
    if (name == QLatin1String("command"))
        return darkScheme() ? QColor(0x7a, 0xb8, 0xff) : QColor(Qt::blue);
    const QColor highlight = QGuiApplication::palette().color(QPalette::Highlight);
    return name == QLatin1String("cntrlcorner") ? highlight.lighter(150) : highlight;
}

QColor errorTextColor() {
    return darkScheme() ? QColor(0xff, 0x80, 0x80) : QColor(0xc0, 0, 0);
}

bool darkScheme() {
    const QPalette pal = QGuiApplication::palette();
    return pal.color(QPalette::Window).lightness() < pal.color(QPalette::WindowText).lightness();
}

QColor uiColor(const QString& name) {
    const QColor c(Preferences::instance().value(QStringLiteral("color_") + name).toString());
    return c.isValid() ? c : defaultUiColor(name);
}

const std::vector<std::pair<QString, QString>>& colorSchemes() {
    static const std::vector<std::pair<QString, QString>> schemes = {
        {QStringLiteral("default"), QApplication::tr("System default")},
        {QStringLiteral("system-light"), QApplication::tr("System light mode")},
        {QStringLiteral("system-dark"), QApplication::tr("System dark mode")},
        {QStringLiteral("breeze-light"), QApplication::tr("Breeze light")},
        {QStringLiteral("breeze-dark"), QApplication::tr("Breeze dark")},
    };
    return schemes;
}

namespace {

struct RoleColors {
    int role;
    const char* disabled;
    const char* active;
    const char* inactive;
};

// Veusz utils.getPalette() (dumped from KDE Plasma 5.27.12)
const std::vector<RoleColors>* palette(const QString& name) {
    static const std::vector<RoleColors> light = {
        {10, "#fcfcfc", "#eff0f1", "#eff0f1"}, {0, "#7e7e7e", "#232629", "#232629"},
        {9, "#fcfcfc", "#ffffff", "#ffffff"},  {16, "#f7f7f7", "#f7f7f7", "#f7f7f7"},
        {18, "#f7f7f7", "#f7f7f7", "#f7f7f7"}, {19, "#232629", "#232629", "#232629"},
        {20, "#000000", "#000000", "#000000"}, {6, "#7e7e7e", "#232629", "#232629"},
        {1, "#fcfcfc", "#fcfcfc", "#fcfcfc"},  {8, "#7e7e7e", "#232629", "#232629"},
        {7, "#ffffff", "#ffffff", "#ffffff"},  {2, "#ffffff", "#ffffff", "#ffffff"},
        {3, "#ffffff", "#ffffff", "#ffffff"},  {4, "#7e7e7e", "#7e7e7e", "#7e7e7e"},
        {5, "#a8a8a8", "#a8a8a8", "#a8a8a8"},  {11, "#b1b1b1", "#767676", "#767676"},
        {12, "#a8a8a8", "#3daee9", "#3daee9"}, {13, "#ffffff", "#ffffff", "#ffffff"},
        {14, "#2980b9", "#2980b9", "#2980b9"}, {15, "#9b59b6", "#9b59b6", "#9b59b6"},
    };
    // (Feusz: the disabled, bright and selected texts and the links have
    // other colours than in Veusz, to be read more easily)
    static const std::vector<RoleColors> dark = {
        {10, "#31363b", "#2a2e32", "#2a2e32"}, {0, "#8b98a5", "#fcfcfc", "#fcfcfc"},
        {9, "#31363b", "#1b1e20", "#1b1e20"},  {16, "#232629", "#232629", "#232629"},
        {18, "#31363b", "#31363b", "#31363b"}, {19, "#fcfcfc", "#fcfcfc", "#fcfcfc"},
        {20, "#f0f0f0", "#f0f0f0", "#f0f0f0"}, {6, "#8b98a5", "#fcfcfc", "#fcfcfc"},
        {1, "#31363b", "#31363b", "#31363b"},  {8, "#8b98a5", "#fcfcfc", "#fcfcfc"},
        {7, "#ffffff", "#ffffff", "#ffffff"},  {2, "#181b1d", "#181b1d", "#181b1d"},
        {3, "#25292c", "#25292c", "#25292c"},  {4, "#626c76", "#626c76", "#626c76"},
        {5, "#41484e", "#41484e", "#41484e"},  {11, "#252525", "#191919", "#191919"},
        {12, "#41484e", "#3daee9", "#3daee9"}, {13, "#b0bac4", "#1b1e20", "#1b1e20"},
        {14, "#4dacf5", "#4dacf5", "#4dacf5"}, {15, "#c08bd4", "#c08bd4", "#c08bd4"},
    };
    if (name == QLatin1String("breeze-light"))
        return &light;
    if (name == QLatin1String("breeze-dark"))
        return &dark;
    return nullptr;
}

// (Feusz, Veusz #839) Fusion with the edges of check boxes and tabs
// drawn light on a dark palette: Fusion draws them darker than the
// window, unseen there
class DarkSchemeStyle final : public QProxyStyle {
public:
    DarkSchemeStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("fusion"))) {}

    void drawPrimitive(PrimitiveElement pe, const QStyleOption* opt, QPainter* p,
                       const QWidget* w) const override {
        QProxyStyle::drawPrimitive(pe, opt, p, w);
        if ((pe == PE_IndicatorCheckBox || pe == PE_IndicatorItemViewItemCheck) && darkScheme())
            edge(p, opt->rect.adjusted(0, 0, -1, -1), opt->palette, 150);
    }

    void drawControl(ControlElement ce, const QStyleOption* opt, QPainter* p,
                     const QWidget* w) const override {
        QProxyStyle::drawControl(ce, opt, p, w);
        if (ce == CE_TabBarTabShape && darkScheme()) {
            const bool selected = opt->state & State_Selected;
            edge(p, opt->rect.adjusted(1, 1, -2, selected ? 0 : -1), opt->palette,
                 selected ? 130 : 70);
        }
    }

private:
    static void edge(QPainter* p, const QRect& r, const QPalette& pal, int alpha) {
        QColor c = pal.color(QPalette::WindowText);
        c.setAlpha(alpha);
        p->save();
        p->setRenderHint(QPainter::Antialiasing, false);
        p->setPen(c);
        p->setBrush(Qt::NoBrush);
        p->drawRect(r);
        p->restore();
    }
};

} // namespace

void applyColorScheme() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app)
        return;
    // what the application started with, to go back to
    static const QString startStyle = QApplication::style()->name();
    static const QPalette startPalette = QApplication::palette();
    const QString scheme = Preferences::instance().value(QStringLiteral("color_scheme")).toString();
    QStyleHints* hints = QGuiApplication::styleHints();
    hints->setColorScheme(scheme == QLatin1String("system-light")  ? Qt::ColorScheme::Light
                          : scheme == QLatin1String("system-dark") ? Qt::ColorScheme::Dark
                                                                   : Qt::ColorScheme::Unknown);
    if (const std::vector<RoleColors>* roles = palette(scheme)) {
        // (palettes only work typically in the fusion style: Veusz)
        QPalette pal;
        for (const RoleColors& r : *roles) {
            const auto role = QPalette::ColorRole(r.role);
            pal.setColor(QPalette::Disabled, role, QColor(QLatin1String(r.disabled)));
            pal.setColor(QPalette::Active, role, QColor(QLatin1String(r.active)));
            pal.setColor(QPalette::Inactive, role, QColor(QLatin1String(r.inactive)));
        }
        // (Feusz: hints in empty fields told from what is entered)
        QColor hint = pal.color(QPalette::Active, QPalette::Text);
        hint.setAlpha(128);
        pal.setColor(QPalette::PlaceholderText, hint);
        QApplication::setStyle(new DarkSchemeStyle);
        QApplication::setPalette(pal);
    } else {
        if (QApplication::style()->name() != startStyle)
            QApplication::setStyle(QStyleFactory::create(startStyle));
        QApplication::setPalette(startPalette);
    }
}

} // namespace feusz::app
