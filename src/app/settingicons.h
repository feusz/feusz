// SPDX-License-Identifier: GPL-3.0-or-later
// Icons for the values of style settings, as Veusz setting/controls.py
// draws them for its drop-down lists (LineStyle, Marker, Arrow, FillStyle,
// FillStyleExtended, Colormap, Color).
#pragma once

#include <QIcon>
#include <QSize>
#include <QString>

namespace feusz {
class Document;
namespace render {
class DocColors;
}
} // namespace feusz

namespace feusz::app {

// The icon for `value` of a setting of Veusz class `cls`; null if the
// class has none (or the value is unknown).
QIcon settingIcon(const Document& doc, const QString& cls, const QString& value);

// The size of those icons (Veusz LineStyle.size: wide for lines,
// Colormap.size: wide for colour maps)
QSize settingIconSize(const QString& cls);

// Veusz ColorModel.makeIcon(): a swatch of colour `name`
QIcon colorIcon(const render::DocColors& colors, const QString& name);

// (Feusz) A gradient between two colours, in the way of the setting's value
QIcon gradientIcon(const render::DocColors& colors, const QString& way, const QString& first,
                   const QString& second);

} // namespace feusz::app
