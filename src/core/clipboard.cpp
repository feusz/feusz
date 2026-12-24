// SPDX-License-Identifier: GPL-3.0-or-later
#include "clipboard.h"

#include "dataset.h"
#include "dates.h"
#include "datasetedit.h"
#include "document.h"
#include "error.h"
#include "operations.h"
#include "pyrepr.h"
#include "spec.h"
#include "vszreader.h"
#include "vszwriter.h"
#include "widget.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace feusz {

namespace {

// a Python string literal (the name and path lines), or nullopt
std::optional<QString> stringLiteral(const QString& text) {
    try {
        const std::vector<ScriptStatement> st =
            parseCommandScript(QStringLiteral("f(%1)").arg(text));
        if (st.size() != 1 || !st[0].isLiteralCall || st[0].args.size() != 1 ||
            st[0].args[0].value.metaType().id() != QMetaType::QString)
            return std::nullopt;
        return st[0].args[0].value.toString();
    } catch (const ScriptSyntaxError&) {
        return std::nullopt;
    }
}

struct Parsed {
    std::vector<MimeWidget> widgets;
    std::vector<int> lineCounts;
    QStringList lines;
    int firstBodyLine = 0;
};

std::optional<Parsed> parse(const QString& text) {
    Parsed p;
    p.lines = text.split(QLatin1Char('\n'));
    bool ok = false;
    const int count = p.lines.value(0).toInt(&ok);
    if (!ok || count < 0 || p.lines.size() < 1 + 4 * qsizetype(count))
        return std::nullopt;
    for (int i = 0; i < count; ++i) {
        MimeWidget w;
        w.type = p.lines[1 + 4 * i];
        const auto name = stringLiteral(p.lines[2 + 4 * i]);
        const auto path = stringLiteral(p.lines[3 + 4 * i]);
        const int n = p.lines[4 + 4 * i].toInt(&ok);
        if (!name || !path || !ok || n < 0)
            return std::nullopt;
        w.name = *name;
        w.path = *path;
        p.widgets.push_back(w);
        p.lineCounts.push_back(n);
    }
    p.firstBodyLine = 1 + 4 * count;
    return p;
}

} // namespace

QString widgetsMimeText(const std::vector<const Widget*>& widgets) {
    QStringList header{QString::number(widgets.size())};
    QString body;
    for (const Widget* w : widgets) {
        const QString save = widgetSaveText(*w);
        header << w->typeName() << pyReprString(w->name()) << pyReprString(w->path())
               << QString::number(save.count(QLatin1Char('\n')));
        body += save;
    }
    header << QString();
    return header.join(QLatin1Char('\n')) + body;
}

QString imageWidgetMimeText(const QByteArray& data, bool svg) {
    const QString type = svg ? QStringLiteral("svgfile") : QStringLiteral("imagefile");
    const QString key =
        svg ? QStringLiteral("embeddedSVGData") : QStringLiteral("embeddedImageData");
    const QString encoded = QString::fromLatin1(data.toBase64());
    return QStringLiteral("1\n%1\n'%2'\n'/page1/%2'\n2\n"
                          "Set('filename', '{embedded}')\nSet('%3', '%4')\n")
        .arg(type, type + QLatin1Char('1'), key, encoded);
}

std::optional<std::vector<MimeWidget>> mimeWidgets(const QString& text) {
    auto p = parse(text);
    if (!p)
        return std::nullopt;
    return p->widgets;
}

Widget* suitableParent(const Document& doc, const QString& type, Widget* initial) {
    for (Widget* w = initial; w; w = w->parent())
        if (doc.spec().isAllowedParent(type, w->typeName()))
            return w;
    return nullptr;
}

bool isWidgetMimePastable(const Document& doc, Widget* parent, const QString& text) {
    const auto widgets = mimeWidgets(text);
    if (!widgets || !parent)
        return false;
    for (const MimeWidget& w : *widgets)
        if (!doc.spec().widgetType(w.type) || !suitableParent(doc, w.type, parent))
            return false;
    return true;
}

QStringList pasteWidgets(Document& doc, const QString& parentPath, const QString& text, int index,
                         const QStringList& newNames) {
    const auto p = parse(text);
    if (!p)
        throw Error(QStringLiteral("The clipboard does not hold widgets"));
    QStringList created;
    const bool ownBatch = !doc.isBatching();
    if (ownBatch)
        doc.beginBatch(QStringLiteral("paste widget"));
    try {
        Widget* parent = doc.resolveWidget(nullptr, parentPath);
        ScriptRunner runner(doc, ScriptRunner::Live{});
        // (what widgetsMimeText() writes, and Veusz)
        runner.allowOnly({QStringLiteral("To"), QStringLiteral("Add"), QStringLiteral("Set"),
                          QStringLiteral("SetToReference"), QStringLiteral("SetToExpression")});
        int line = p->firstBodyLine;
        // (Feusz, Veusz #338) widgets going up to an ancestor of `parent`:
        // just after the branch holding it (the copied widget), not at
        // the ancestor's end
        std::map<const Widget*, int> after;
        for (size_t i = 0; i < p->widgets.size(); ++i) {
            const MimeWidget& mw = p->widgets[i];
            if (!doc.spec().widgetType(mw.type))
                throw Error(QStringLiteral("Unknown widget type '%1'").arg(mw.type));
            Widget* thisParent = suitableParent(doc, mw.type, parent);
            if (!thisParent)
                throw Error(QStringLiteral("Cannot find suitable parent for pasting"));
            // a name in use is replaced by a new one
            const QString wanted = i < size_t(newNames.size()) && !newNames[qsizetype(i)].isEmpty()
                                       ? newNames[qsizetype(i)]
                                       : mw.name;
            const QString name = thisParent->child(wanted) ? QString() : wanted;
            int at = index;
            if (at < 0 && thisParent != parent) {
                auto it = after.find(thisParent);
                if (it == after.end()) {
                    const Widget* branch = parent;
                    while (branch && branch->parent() != thisParent)
                        branch = branch->parent();
                    if (branch)
                        it = after.emplace(thisParent, thisParent->childIndex(branch) + 1).first;
                }
                if (it != after.end())
                    at = it->second++;
            }
            const QString added =
                doc.applyOperation(std::make_unique<OperationWidgetAdd>(thisParent->path(), mw.type,
                                                                        name, false, at))
                    .toString();
            const QString path = thisParent->child(added)->path();
            created << path;
            // the commands, run from the new widget
            const int n = p->lineCounts[i];
            const QString commands = QStringLiteral("To(%1)\n").arg(pyReprString(path)) +
                                     p->lines.mid(line, n).join(QLatin1Char('\n'));
            for (const ScriptStatement& st : parseCommandScript(commands)) {
                // (never Python: only calls with literal arguments)
                if (!st.isLiteralCall)
                    throw Error(QStringLiteral("Cannot paste: %1").arg(st.problem));
                runner.run(st);
            }
            if (index >= 0)
                ++index;
            line += n;
        }
    } catch (const Error&) {
        if (ownBatch)
            doc.abortBatch();
        throw;
    } catch (const ScriptSyntaxError& e) {
        if (ownBatch)
            doc.abortBatch();
        throw Error(e.message());
    }
    if (ownBatch)
        doc.endBatch();
    return created;
}

namespace {

// Veusz _recursiveBuildSlots(), as if `moving` were not in the tree
void buildSlots(const Widget* w, const Widget* moving,
                std::vector<std::pair<const Widget*, int>>& places) {
    places.emplace_back(w, 0);
    int index = 0;
    for (const auto& c : w->children()) {
        if (c.get() == moving)
            continue;
        buildSlots(c.get(), moving, places);
        places.emplace_back(w, ++index);
    }
}

} // namespace

std::unique_ptr<Operation> moveUpDownOperation(const Document& doc, const Widget& widget,
                                               int direction) {
    const Widget* parent = widget.parent();
    if (!parent)
        return nullptr;
    std::vector<std::pair<const Widget*, int>> places;
    buildSlots(doc.root(), &widget, places);
    const std::pair<const Widget*, int> ours(parent, parent->childIndex(&widget));
    qsizetype i = 0;
    while (i < qsizetype(places.size()) && places[size_t(i)] != ours)
        ++i;
    if (i == qsizetype(places.size()))
        return nullptr;
    i += direction;
    while (i >= 0 && i < qsizetype(places.size()) &&
           !doc.spec().isAllowedParent(widget.typeName(), places[size_t(i)].first->typeName()))
        i += direction;
    if (i < 0 || i >= qsizetype(places.size()))
        return nullptr;
    const auto [newParent, newIndex] = places[size_t(i)];
    // Veusz chooseName() on a clash (Feusz: a name free in both parents)
    QString newName;
    if (newParent != parent && newParent->child(widget.name())) {
        for (int n = 1;; ++n) {
            newName = widget.typeName() + QString::number(n);
            if (!newParent->child(newName) && !parent->child(newName))
                break;
        }
    }
    return std::make_unique<OperationWidgetMove>(widget.path(), newParent->path(), newIndex,
                                                 newName);
}

bool isWidgetMimeDropable(const Document& doc, const Widget* parent, const QString& text) {
    const auto widgets = mimeWidgets(text);
    if (!widgets || widgets->empty() || !parent)
        return false;
    for (const MimeWidget& w : *widgets)
        if (!doc.spec().widgetType(w.type) ||
            !doc.spec().isAllowedParent(w.type, parent->typeName()))
            return false;
    return true;
}

std::unique_ptr<Operation> dropMoveOperation(const Document& doc, const QStringList& paths,
                                             const QString& parentPath, int row) {
    Widget* newParent = doc.resolveWidget(nullptr, parentPath);
    std::vector<Widget*> moving;
    for (const QString& p : paths)
        if (Widget* w = doc.resolveWidget(nullptr, p); w && !w->isRoot())
            moving.push_back(w);
    // (one inside another moved goes with it)
    auto inside = [](const Widget* w, const Widget* ancestor) {
        for (const Widget* p = w->parent(); p; p = p->parent())
            if (p == ancestor)
                return true;
        return false;
    };
    std::erase_if(moving, [&](const Widget* w) {
        return std::any_of(moving.begin(), moving.end(),
                           [&](const Widget* other) { return inside(w, other); });
    });
    if (moving.empty())
        return nullptr;
    for (const Widget* w : moving)
        if (!doc.spec().isAllowedParent(w->typeName(), newParent->typeName()) || newParent == w ||
            inside(newParent, w))
            return nullptr;

    // the parent's children as each move leaves them (Veusz
    // OperationWidgetMove: an index past the widget's own counts it out)
    QStringList names;
    for (const auto& c : newParent->children())
        names << c->name();
    int r = row < 0 || row > names.size() ? int(names.size()) : row;
    auto op = std::make_unique<OperationMultiple>(QStringLiteral("move"));
    for (const Widget* w : moving) {
        QString newName;
        if (w->parent() == newParent) {
            const int old = int(names.indexOf(w->name()));
            names.removeAt(old);
            if (old < r)
                --r;
        } else if (names.contains(w->name())) {
            // Veusz chooseName() (a name free in both parents)
            for (int n = 1;; ++n) {
                newName = w->typeName() + QString::number(n);
                if (!names.contains(newName) && !w->parent()->child(newName))
                    break;
            }
        }
        names.insert(r, newName.isEmpty() ? w->name() : newName);
        op->add(std::make_unique<OperationWidgetMove>(w->path(), newParent->path(), r, newName));
        ++r;
    }
    return op;
}

QString datasetsMimeText(const Document& doc, const QStringList& names) {
    // (Veusz saveToFile() of returnCopy())
    QString out;
    for (const QString& n : names)
        if (const auto copy = datasetCopy(doc, n))
            out += copy->saveText(n);
    return out;
}

QString datasetsPlainText(const Document& doc, const QStringList& names) {
    QStringList out;
    for (const QString& n : names) {
        const auto ds = doc.evaluated(n);
        if (const auto* d1 = dynamic_cast<const Dataset1D*>(ds.get())) {
            // (Veusz: data, serr, perr, nerr, as '%g')
            std::vector<const Column*> cols{&d1->data()};
            for (const auto* c : {&d1->serr(), &d1->perr(), &d1->nerr()})
                if (*c)
                    cols.push_back(&**c);
            QString text;
            for (size_t row = 0; row < d1->data().size(); ++row) {
                QStringList cells;
                for (const Column* c : cols)
                    cells << QString::number(row < c->size() ? (*c)[row] : 0.0, 'g', 6);
                text += cells.join(QLatin1Char('\t')) + QLatin1Char('\n');
            }
            out << text;
        } else if (const auto* t = dynamic_cast<const DatasetText*>(ds.get())) {
            QString text;
            for (const QString& v : t->data())
                text += v + QLatin1Char('\n');
            out << text;
        }
    }
    return out.join(QLatin1Char('\n'));
}

QString datasetsCsv(const Document& doc, const QStringList& names) {
    const auto quote = [](const QString& v) {
        static const QRegularExpression special(QStringLiteral("[\",\r\n]"));
        return v.contains(special) || v != v.trimmed()
                   ? QLatin1Char('"') + QString(v).replace(QLatin1Char('"'), QLatin1String("\"\""))
                         + QLatin1Char('"')
                   : v;
    };
    const auto number = [](double v) {
        return std::isfinite(v) ? pyReprFloat(v) : QStringLiteral("nan");
    };
    QStringList header;
    std::vector<std::shared_ptr<const Dataset>> keep;
    std::vector<std::function<QString(qsizetype)>> cells;
    std::vector<qsizetype> sizes;
    const auto add = [&](const QString& head, qsizetype size, std::function<QString(qsizetype)> f) {
        header << quote(head);
        sizes.push_back(size);
        cells.push_back(std::move(f));
    };
    for (const QString& n : names) {
        const auto ds = doc.evaluated(n);
        if (const auto* d1 = dynamic_cast<const Dataset1D*>(ds.get())) {
            const Column& data = d1->data();
            add(n, qsizetype(data.size()), [&data, number](qsizetype i) { return number(data[size_t(i)]); });
            for (const auto& [suffix, col] : {std::pair{"+-", &d1->serr()}, std::pair{"+", &d1->perr()},
                                              std::pair{"-", &d1->nerr()}})
                if (*col) {
                    const Column& c = **col;
                    add(QLatin1String(suffix), qsizetype(c.size()),
                        [&c, number](qsizetype i) { return number(c[size_t(i)]); });
                }
        } else if (const auto* t = dynamic_cast<const DatasetText*>(ds.get())) {
            const QStringList& data = t->data();
            add(n + QStringLiteral("(text)"), data.size(),
                [&data, quote](qsizetype i) { return quote(data[i]); });
        } else if (const auto* d = dynamic_cast<const DatasetDateTime*>(ds.get())) {
            const Column& data = d->data();
            add(n + QStringLiteral("(date)"), qsizetype(data.size()), [&data](qsizetype i) {
                const double v = data[size_t(i)];
                return std::isfinite(v) ? dateFloatToString(v) : QString();
            });
        } else {
            continue;
        }
        keep.push_back(ds); // (alive while its columns are read)
    }
    if (header.isEmpty())
        return {};
    QString out = header.join(QLatin1Char(',')) + QLatin1Char('\n');
    const qsizetype rows = *std::max_element(sizes.begin(), sizes.end());
    for (qsizetype row = 0; row < rows; ++row) {
        QStringList line;
        for (size_t c = 0; c < cells.size(); ++c)
            line << (row < sizes[c] ? cells[c](row) : QString());
        out += line.join(QLatin1Char(',')) + QLatin1Char('\n');
    }
    return out;
}

QStringList pasteDatasets(Document& doc, const QString& text) {
    // Veusz OperationDataPaste: read into a document of its own first
    Document temp;
    // (what Dataset::saveText() writes, and Veusz)
    runCommandsOnDocument(
        temp, text, QStringLiteral("paste data"),
        {QStringLiteral("SetData"), QStringLiteral("SetDataText"), QStringLiteral("SetDataDateTime"),
         QStringLiteral("SetDataRange"), QStringLiteral("SetData2D"), QStringLiteral("SetDataND"),
         QStringLiteral("SetDataExpression"), QStringLiteral("SetData2DExpression"),
         QStringLiteral("SetData2DExpressionXYZ"), QStringLiteral("SetData2DXYFunc"),
         QStringLiteral("ImportString"), QStringLiteral("ImportString2D"),
         QStringLiteral("ImportStringND"), QStringLiteral("TagDatasets")});
    OperationDatasetsSet::Datasets sets;
    QStringList names;
    for (const auto& [name, entry] : temp.datasets()) {
        QString newName = name;
        for (int i = 2; doc.datasets().count(newName) || sets.count(newName); ++i)
            newName = QStringLiteral("%1_%2").arg(name).arg(i);
        sets[newName] = entry.dataset;
        names << newName;
    }
    if (!sets.empty())
        doc.applyOperation(
            std::make_unique<OperationDatasetsSet>(std::move(sets), QStringLiteral("paste data")));
    return names;
}

} // namespace feusz
