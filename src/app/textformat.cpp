// SPDX-License-Identifier: GPL-3.0-or-later
#include "textformat.h"

#include "render/text.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>
#include <QWidgetAction>

namespace feusz::app {

const QStringList& TextFormatBar::greekLetters() {
    static const QStringList names = {
        QStringLiteral("\\alpha"),   QStringLiteral("\\beta"),    QStringLiteral("\\gamma"),
        QStringLiteral("\\delta"),   QStringLiteral("\\epsilon"), QStringLiteral("\\zeta"),
        QStringLiteral("\\eta"),     QStringLiteral("\\theta"),   QStringLiteral("\\iota"),
        QStringLiteral("\\kappa"),   QStringLiteral("\\lambda"),  QStringLiteral("\\mu"),
        QStringLiteral("\\nu"),      QStringLiteral("\\xi"),      QStringLiteral("\\pi"),
        QStringLiteral("\\rho"),     QStringLiteral("\\sigma"),   QStringLiteral("\\tau"),
        QStringLiteral("\\upsilon"), QStringLiteral("\\phi"),     QStringLiteral("\\chi"),
        QStringLiteral("\\psi"),     QStringLiteral("\\omega"),   QStringLiteral("\\Gamma"),
        QStringLiteral("\\Delta"),   QStringLiteral("\\Theta"),   QStringLiteral("\\Lambda"),
        QStringLiteral("\\Xi"),      QStringLiteral("\\Pi"),      QStringLiteral("\\Sigma"),
        QStringLiteral("\\Phi"),     QStringLiteral("\\Psi"),     QStringLiteral("\\Omega")};
    return names;
}

const QStringList& TextFormatBar::symbols() {
    // (PR #840's, less those Veusz does not know)
    static const QStringList names = {
        QStringLiteral("\\pm"),         QStringLiteral("\\mp"),
        QStringLiteral("\\times"),      QStringLiteral("\\cdot"),
        QStringLiteral("\\div"),        QStringLiteral("\\deg"),
        QStringLiteral("\\AA"),         QStringLiteral("\\le"),
        QStringLiteral("\\ge"),         QStringLiteral("\\neq"),
        QStringLiteral("\\approx"),     QStringLiteral("\\sim"),
        QStringLiteral("\\equiv"),      QStringLiteral("\\propto"),
        QStringLiteral("\\infty"),      QStringLiteral("\\sqrt"),
        QStringLiteral("\\partial"),    QStringLiteral("\\nabla"),
        QStringLiteral("\\int"),        QStringLiteral("\\sum"),
        QStringLiteral("\\prod"),       QStringLiteral("\\to"),
        QStringLiteral("\\leftarrow"),  QStringLiteral("\\leftrightarrow"),
        QStringLiteral("\\uparrow"),    QStringLiteral("\\downarrow"),
        QStringLiteral("\\Rightarrow"), QStringLiteral("\\circ"),
        QStringLiteral("\\bullet"),     QStringLiteral("\\star"),
        QStringLiteral("\\dagger"),     QStringLiteral("\\ell")};
    return names;
}

const QList<int>& TextFormatBar::sizes() {
    static const QList<int> s = {6, 8, 10, 12, 14, 16, 20, 24, 32};
    return s;
}

const QStringList& TextFormatBar::colors() {
    // (names Veusz' colours take)
    static const QStringList c = {
        QStringLiteral("black"),     QStringLiteral("red"),      QStringLiteral("green"),
        QStringLiteral("blue"),      QStringLiteral("cyan"),     QStringLiteral("magenta"),
        QStringLiteral("yellow"),    QStringLiteral("grey"),     QStringLiteral("darkred"),
        QStringLiteral("darkgreen"), QStringLiteral("darkblue"), QStringLiteral("orange"),
        QStringLiteral("purple"),    QStringLiteral("brown"),    QStringLiteral("white")};
    return c;
}

void TextFormatBar::wrap(QWidget* target, const QString& prefix, const QString& suffix) {
    if (auto* t = qobject_cast<QTextEdit*>(target)) {
        if (t->isReadOnly())
            return;
        // (one edit block: undone at once)
        QTextCursor c = t->textCursor();
        const QString selected = c.selectedText();
        c.beginEditBlock();
        c.insertText(prefix + selected + suffix);
        c.endEditBlock();
        if (selected.isEmpty())
            c.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, int(suffix.size()));
        t->setTextCursor(c);
        t->setFocus();
    } else if (auto* l = qobject_cast<QLineEdit*>(target)) {
        if (l->isReadOnly())
            return;
        // (insert(): kept in the line's undo)
        const QString selected = l->selectedText();
        l->insert(prefix + selected + suffix);
        if (selected.isEmpty())
            l->setCursorPosition(l->cursorPosition() - int(suffix.size()));
        l->setModified(true);
        l->setFocus();
    }
}

bool TextFormatBar::formatKey(QWidget* target, QKeyEvent* event) {
    if (event->modifiers() != Qt::ControlModifier)
        return false;
    const char* command = event->key() == Qt::Key_B   ? "\\bold{"
                          : event->key() == Qt::Key_I ? "\\italic{"
                          : event->key() == Qt::Key_U ? "\\underline{"
                                                      : nullptr;
    if (!command)
        return false;
    wrap(target, QLatin1String(command), QStringLiteral("}"));
    return true;
}

QMenu* TextFormatBar::palette(const QStringList& names, const QString& objectName) {
    // PR #840 GridPaletteMenu: the characters in a grid of 8 across
    auto* menu = new QMenu(this);
    menu->setObjectName(objectName);
    auto* grid = new QWidget(menu);
    auto* layout = new QGridLayout(grid);
    layout->setSpacing(1);
    layout->setContentsMargins(2, 2, 2, 2);
    for (qsizetype i = 0; i < names.size(); ++i) {
        const QString name = names[i];
        auto* b = new QToolButton(grid);
        b->setText(render::textSymbol(name));
        b->setToolTip(name);
        b->setObjectName(QStringLiteral("Symbol") + name);
        b->setAutoRaise(true);
        b->setMinimumWidth(b->sizeHint().height());
        connect(b, &QToolButton::clicked, this, [this, menu, name] {
            menu->close();
            // (a space after a name followed by a letter would join them:
            // Veusz takes "\alpha" up to the next non-letter)
            wrap(m_target, name, QString());
        });
        layout->addWidget(b, int(i / 8), int(i % 8));
    }
    auto* action = new QWidgetAction(menu);
    action->setDefaultWidget(grid);
    menu->addAction(action);
    return menu;
}

TextFormatBar::TextFormatBar(QWidget* target, QWidget* parent) : QWidget(parent), m_target(target) {
    setObjectName(QStringLiteral("TextFormatBar"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    const auto button = [&](const QString& text, const QString& tip, const char* name) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setObjectName(QLatin1String(name));
        b->setAutoRaise(true);
        layout->addWidget(b);
        return b;
    };
    const struct {
        QString text, tip;
        const char* name;
        const char *prefix, *suffix;
    } wraps[] = {
        {QStringLiteral("B"), tr("Bold (Ctrl+B)"), "FormatBold", "\\bold{", "}"},
        {QStringLiteral("I"), tr("Italic (Ctrl+I)"), "FormatItalic", "\\italic{", "}"},
        {QStringLiteral("U"), tr("Underline (Ctrl+U)"), "FormatUnderline", "\\underline{", "}"},
        {QStringLiteral("x²"), tr("Superscript"), "FormatSuperscript", "^{", "}"},
        {QStringLiteral("x₂"), tr("Subscript"), "FormatSubscript", "_{", "}"},
        {QStringLiteral("a/b"), tr("Fraction: the selection over what follows"), "FormatFrac",
         "\\frac{", "}{}"},
    };
    for (const auto& w : wraps) {
        QToolButton* b = button(w.text, w.tip, w.name);
        QFont f = b->font();
        f.setBold(w.text == QLatin1String("B"));
        f.setItalic(w.text == QLatin1String("I"));
        f.setUnderline(w.text == QLatin1String("U"));
        b->setFont(f);
        const QString prefix = QLatin1String(w.prefix), suffix = QLatin1String(w.suffix);
        connect(b, &QToolButton::clicked, this,
                [this, prefix, suffix] { wrap(m_target, prefix, suffix); });
    }
    // (PR #840 names size and colour buttons but has none)
    QToolButton* size = button(QStringLiteral("pt"), tr("Font size"), "FormatSize");
    size->setPopupMode(QToolButton::InstantPopup);
    auto* sizes = new QMenu(size);
    sizes->setObjectName(QStringLiteral("FormatSizeMenu"));
    for (int pt : TextFormatBar::sizes())
        sizes->addAction(tr("%1 pt").arg(pt), this, [this, pt] {
            wrap(m_target, QStringLiteral("\\size{%1pt}{").arg(pt), QStringLiteral("}"));
        });
    size->setMenu(sizes);
    QToolButton* color = button(QStringLiteral("A"), tr("Text colour"), "FormatColor");
    color->setPopupMode(QToolButton::InstantPopup);
    auto* colorsMenu = new QMenu(color);
    colorsMenu->setObjectName(QStringLiteral("FormatColorMenu"));
    for (const QString& c : TextFormatBar::colors()) {
        QPixmap swatch(12, 12);
        swatch.fill(QColor(c == QLatin1String("grey") ? QStringLiteral("gray") : c));
        colorsMenu->addAction(QIcon(swatch), c, this, [this, c] {
            wrap(m_target, QStringLiteral("\\color{%1}{").arg(c), QStringLiteral("}"));
        });
    }
    color->setMenu(colorsMenu);
    QToolButton* greek = button(QStringLiteral("α▾"), tr("Greek letters"), "FormatGreek");
    greek->setPopupMode(QToolButton::InstantPopup);
    greek->setMenu(palette(greekLetters(), QStringLiteral("FormatGreekMenu")));
    QToolButton* sym = button(QStringLiteral("±▾"), tr("Symbols"), "FormatSymbols");
    sym->setPopupMode(QToolButton::InstantPopup);
    sym->setMenu(palette(symbols(), QStringLiteral("FormatSymbolsMenu")));
    layout->addStretch();
}

} // namespace feusz::app
