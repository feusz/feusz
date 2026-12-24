// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/error.h"
#include "core/pyrepr.h"
#include "core/spec.h"

#include <QTest>

#include <functional>

using namespace feusz;

class TestSpec : public QObject {
    Q_OBJECT

private slots:
    void bundledSpecLoads() {
        auto spec = Spec::veusz();
        QCOMPARE(spec->veuszVersion(), QStringLiteral("4.2.1"));
        // counts come from the extraction, not hard-coded expectations
        // elsewhere; check a few well-known types exist
        for (const char* t : {"document", "page", "graph", "axis", "xy", "function", "label", "key",
                              "grid", "scene3d", "graph3d", "point3d"})
            QVERIFY2(spec->widgetType(QString::fromLatin1(t)), t);
        QVERIFY(spec->commands().contains(QStringLiteral("Add")));
        QVERIFY(spec->commands().contains(QStringLiteral("SetToReference")));
    }

    void parentRules() {
        auto spec = Spec::veusz();
        QVERIFY(spec->isAllowedParent(QStringLiteral("page"), QStringLiteral("document")));
        QVERIFY(spec->isAllowedParent(QStringLiteral("graph"), QStringLiteral("page")));
        QVERIFY(spec->isAllowedParent(QStringLiteral("graph"), QStringLiteral("grid")));
        QVERIFY(spec->isAllowedParent(QStringLiteral("xy"), QStringLiteral("graph")));
        QVERIFY(!spec->isAllowedParent(QStringLiteral("xy"), QStringLiteral("page")));
        QVERIFY(!spec->isAllowedParent(QStringLiteral("page"), QStringLiteral("page")));
    }

    void defaultChildren() {
        auto spec = Spec::veusz();
        const WidgetTypeSpec* g = spec->widgetType(QStringLiteral("graph"));
        QCOMPARE(g->defaultChildren.size(), size_t(2));
        QCOMPARE(g->defaultChildren[0].name, QStringLiteral("x"));
        QCOMPARE(g->defaultChildren[0].type, QStringLiteral("axis"));
        QCOMPARE(spec->widgetType(QStringLiteral("graph3d"))->defaultChildren.size(), size_t(3));
    }

    // Feusz' settings (spec/feusz-extensions.json), also inside groups
    void extensionsInGroups() {
        auto spec = Spec::veusz();
        const WidgetTypeSpec* xy = spec->widgetType(QStringLiteral("xy"));
        const SpecNode* line = nullptr;
        for (const SpecNode& n : xy->settings.children)
            if (n.isGroup && n.groupName == QLatin1String("PlotLine"))
                line = &n;
        QVERIFY(line);
        QStringList names;
        for (const SpecNode& n : line->children)
            names << n.name();
        QCOMPARE(names.mid(names.indexOf(QStringLiteral("bezierJoin"))),
                 QStringList({QStringLiteral("bezierJoin"), QStringLiteral("colorMap"),
                              QStringLiteral("colorMapInvert")}));
        const SettingSpec& cmap =
            line->children[size_t(names.indexOf(QStringLiteral("colorMap")))].setting;
        QVERIFY(cmap.feuszOnly);
        QCOMPARE(cmap.defaultValue.toString(), QStringLiteral("none"));

        Spec bad = *spec;
        QVERIFY_THROWS_EXCEPTION(Error,
                                 bad.addExtensions(R"({"format": "feusz-spec-extensions", "widgets":
                {"xy": [{"after": "NoGroup/x", "items": []}]}})"));
    }

    // Feusz' widget settings sit among those of their panel: a property
    // after a property, a formatting setting after a formatting one (an
    // xy's markers after a formatting setting came first among its
    // properties)
    void extensionsBesideTheirKind() {
        auto spec = Spec::veusz();
        QStringList bad;
        for (const QString& type : spec->widgetTypeNames()) {
            const SpecNode* anchor = nullptr;
            for (const SpecNode& n : spec->widgetType(type)->settings.children) {
                if (n.isGroup)
                    continue;
                if (!n.setting.feuszOnly) {
                    anchor = &n;
                } else if (anchor && anchor->setting.formatting != n.setting.formatting) {
                    bad << QStringLiteral("%1/%2 after %3").arg(type, n.name(), anchor->name());
                }
            }
        }
        QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral(", "))));
        // (an xy's markers between its labels and scale markers)
        QStringList xy;
        for (const SpecNode& n : spec->widgetType(QStringLiteral("xy"))->settings.children)
            if (!n.isGroup && !n.setting.formatting)
                xy << n.name();
        QCOMPARE(xy.mid(xy.indexOf(QStringLiteral("labels")), 3),
                 QStringList({QStringLiteral("labels"), QStringLiteral("markers"),
                              QStringLiteral("scalePoints")}));
    }

    // (plan §8.4) a group added to a widget: the fit's Band, all of its
    // settings Feusz' own, with the gradient settings of its class
    void extensionGroup() {
        auto spec = Spec::veusz();
        const WidgetTypeSpec* fit = spec->widgetType(QStringLiteral("fit"));
        QStringList top;
        const SpecNode* band = nullptr;
        for (const SpecNode& n : fit->settings.children) {
            top << n.name();
            if (n.isGroup && n.groupName == QLatin1String("Band"))
                band = &n;
        }
        QVERIFY(band);
        QCOMPARE(top.indexOf(QStringLiteral("Band")), top.indexOf(QStringLiteral("FillAbove")) + 1);
        QVERIFY(top.contains(QStringLiteral("fitter")));
        QStringList names;
        for (const SpecNode& n : band->children) {
            names << n.name();
            QVERIFY2(n.setting.feuszOnly, qPrintable(n.name()));
        }
        for (const char* n : {"hide", "kind", "sigma", "color", "gradient"})
            QVERIFY2(names.contains(QLatin1String(n)), n);
    }

    // (plan §8.4, D20) a widget type of Feusz' own
    void extensionWidgetType() {
        auto spec = Spec::veusz();
        const WidgetTypeSpec* implicit = spec->widgetType(QStringLiteral("implicit"));
        QVERIFY(implicit);
        QVERIFY(implicit->feuszOnly);
        QVERIFY(implicit->isPlotter);
        QVERIFY(implicit->allowUserCreation);
        QCOMPARE(implicit->allowedParents, QStringList{QStringLiteral("graph")});
        QVERIFY(!spec->widgetType(QStringLiteral("function"))->feuszOnly);
        // a choice value of Feusz' own (the bar's relative stacking)
        const WidgetTypeSpec* bar = spec->widgetType(QStringLiteral("bar"));
        for (const SpecNode& n : bar->settings.children)
            if (n.name() == QLatin1String("mode")) {
                QVERIFY(n.setting.choices.contains(QStringLiteral("stacked-relative")));
                QVERIFY(n.setting.choices.contains(QStringLiteral("stacked")));
                QCOMPARE(n.setting.feuszChoices, QStringList{QStringLiteral("stacked-relative")});
            }
        Spec bad = *spec;
        QVERIFY_THROWS_EXCEPTION(
            Error, bad.addExtensions(R"({"format": "feusz-spec-extensions", "newWidgets":
                {"xy": {"settings": {"name": "x", "items": []}}}})"));
    }

    void settingDefaultsKeepPythonTypes() {
        auto spec = Spec::veusz();
        const WidgetTypeSpec* xy = spec->widgetType(QStringLiteral("xy"));
        const SettingSpec* marker = nullptr;
        const SettingSpec* markerSize = nullptr;
        for (const SpecNode& n : xy->settings.children) {
            if (!n.isGroup && n.setting.name == QLatin1String("marker"))
                marker = &n.setting;
            if (!n.isGroup && n.setting.name == QLatin1String("markerSize"))
                markerSize = &n.setting;
        }
        QVERIFY(marker && markerSize);
        QCOMPARE(marker->defaultValue.toString(), QStringLiteral("circle"));
        QVERIFY(marker->choices.contains(QStringLiteral("square")));
        QCOMPARE(markerSize->cls, QStringLiteral("DistancePt"));
        QCOMPARE(pyRepr(markerSize->defaultValue), QStringLiteral("'3pt'"));
    }

    void rejectsGarbage() {
        QVERIFY_THROWS_EXCEPTION(Error, Spec::fromJson("not json"));
        QVERIFY_THROWS_EXCEPTION(Error, Spec::fromJson("{\"format\": \"other\"}"));
    }

    // Feusz' settings in the groups of a class: first ("after": ""), and
    // groups with settings in them
    void extensionGroupsOfClass() {
        Spec spec = *Spec::veusz();
        spec.addExtensions(R"({"format": "feusz-spec-extensions", "groups": {"ShapeFill": [
            {"after": "", "items": [{"kind": "settings", "class": "Settings", "name": "Extra",
              "items": [{"kind": "setting", "class": "Bool", "typename": "bool",
                         "name": "deep", "default": false}]}]}]}})");
        int found = 0;
        std::function<void(const std::vector<SpecNode>&)> walk =
            [&](const std::vector<SpecNode>& nodes) {
                for (const SpecNode& n : nodes) {
                    if (n.isGroup && n.groupClass == QLatin1String("ShapeFill")) {
                        const SpecNode& first = n.children.front();
                        QCOMPARE(first.name(), QStringLiteral("Extra"));
                        QCOMPARE(first.children.size(), size_t(1));
                        QVERIFY(first.children[0].setting.feuszOnly);
                        ++found;
                    }
                    if (n.isGroup)
                        walk(n.children);
                }
            };
        walk(spec.widgetType(QStringLiteral("bar"))->settings.children);
        walk(spec.widgetType(QStringLiteral("rect"))->settings.children);
        QVERIFY(found > 0);
    }
};

QTEST_GUILESS_MAIN(TestSpec)
#include "test_spec.moc"
