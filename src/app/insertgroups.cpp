// SPDX-License-Identifier: GPL-3.0-or-later
#include "insertgroups.h"

#include <QCoreApplication>
#include <QLabel>
#include <QMenu>
#include <QWidgetAction>

namespace feusz::app {

namespace {

QStringList list(std::initializer_list<const char*> types) {
    QStringList out;
    for (const char* t : types)
        out << QLatin1String(t);
    return out;
}

} // namespace

const QList<InsertGroup>& insertGroups() {
    static const QList<InsertGroup> groups = {
        {"InsertPage", QT_TRANSLATE_NOOP("InsertGroups", "Page"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add a page to the document"), "feusz-page",
         {{nullptr, list({"page"})}}},
        {"InsertGraphMenu", QT_TRANSLATE_NOOP("InsertGroups", "Graph"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add a graph, or a grid to put graphs in"),
         "feusz-graphs",
         {{QT_TRANSLATE_NOOP("InsertGroups", "2D"), list({"graph", "polar", "ternary", "grid"})},
          {QT_TRANSLATE_NOOP("InsertGroups", "3D"), list({"scene3d", "graph3d"})}}},
        {"InsertAxisMenu", QT_TRANSLATE_NOOP("InsertGroups", "Axis"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add an axis to the graph chosen"), "feusz-axes",
         {{nullptr, list({"axis", "axis-broken", "axis-function", "axis3d"})}}},
        // (fits are operations: InsertFit, plan §7.6, D27)
        {"InsertPlotMenu", QT_TRANSLATE_NOOP("InsertGroups", "Plot"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add a plot to the graph chosen"), "feusz-plots",
         {{nullptr, list({"xy", "nonorthpoint", "point3d", "function", "implicit", "nonorthfunc",
                          "function3d"})},
          {nullptr, list({"bar", "histo", "boxplot"})},
          {nullptr, list({"image", "contour", "vectorfield", "covariance", "surface3d",
                          "volume3d"})}}},
        {"InsertNoteMenu", QT_TRANSLATE_NOOP("InsertGroups", "Annotate"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add a text, a key or a color bar"), "feusz-annotate",
         {{nullptr, list({"label", "key", "colorbar"})}}},
        {"InsertShapeMenu", QT_TRANSLATE_NOOP("InsertGroups", "Shape"),
         QT_TRANSLATE_NOOP("InsertGroups", "Draw a line, a box or another shape"), "feusz-shapes",
         {{nullptr, list({"line", "rect", "ellipse", "polygon"})}}},
        {"InsertPictureMenu", QT_TRANSLATE_NOOP("InsertGroups", "Picture"),
         QT_TRANSLATE_NOOP("InsertGroups", "Add a picture from a file"), "feusz-picture",
         {{nullptr, list({"imagefile", "svgfile"})}}},
        // (nothing that is seen: a rule for the widgets beside it)
        {nullptr, QT_TRANSLATE_NOOP("InsertGroups", "Rule for several widgets"), "", "",
         {{nullptr, list({"binding"})}}},
    };
    return groups;
}

QString insertText(const char* text) { return QCoreApplication::translate("InsertGroups", text); }

QAction* addMenuHeading(QMenu* menu, const QString& text) {
    auto* label = new QLabel(text);
    QFont f = menu->font();
    f.setBold(true);
    label->setFont(f);
    label->setContentsMargins(8, 5, 8, 2);
    auto* a = new QWidgetAction(menu);
    a->setDefaultWidget(label);
    a->setText(text);
    a->setEnabled(false);
    menu->addAction(a);
    return a;
}

} // namespace feusz::app
