// SPDX-License-Identifier: GPL-3.0-or-later
// (Feusz, plan §7.6, D32) "Insert value": what a label can show of the
// document's variables and functions, which it then follows
#pragma once

#include <QString>

#include <functional>

class QMenu;

namespace feusz {
class Document;
class Setting;
} // namespace feusz

namespace feusz::app {

// Whether the text of `setting` is a label ("%{{ a }}%" shows a value in it)
bool isLabelSetting(const Setting& setting);

// `menu` filled with them, `insert` called with the markup of the one chosen
void fillValueMenu(QMenu* menu, const Document& doc,
                   const std::function<void(const QString&)>& insert);

} // namespace feusz::app
