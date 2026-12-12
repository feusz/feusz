// SPDX-License-Identifier: GPL-3.0-or-later
// The part of a document that a copy puts in an OLE container (plan
// §7.5): a document of one page that looks as the copied part does, with
// the data it uses in it, so it can be edited without the original.
#pragma once

#include <QRectF>

#include <memory>
#include <vector>

namespace feusz {
class Document;
class Widget;
} // namespace feusz

namespace feusz::render {

// The copied widgets of `doc` as a document of one page:
// - a page copied: that page as it is;
// - widgets of one page: the page cut to what they draw, the rest of it
//   hidden (not removed, so grids and shared axes stay as they were).
//   A widget is taken with the box it is placed by: its own if it has
//   one (a graph, a grid), otherwise the nearest one around it (a plot
//   with its graph), or itself if it is on the page (a label).
// Data read from files is held as values, and pictures from files are
// embedded. Distances given as fractions of the page ("5%") are given in
// points, as they are measured on the larger page.
// Null if the widgets are on different pages, are not on a page, draw
// nothing, or the document cannot be copied so (it is read again as
// commands only). `area`, if given, is set to the part of the page it is
// (in points).
std::unique_ptr<Document> excerptDocument(const Document& doc,
                                          const std::vector<const Widget*>& widgets,
                                          QRectF* area = nullptr);

} // namespace feusz::render
