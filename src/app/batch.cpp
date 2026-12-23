// SPDX-License-Identifier: GPL-3.0-or-later
#include "batch.h"

#include "core/document.h"
#include "core/pngembed.h"
#include "core/pyrepr.h"
#include "core/vszreader.h"
#include "mainwindow.h"
#include "render/colormap.h"
#include "render/fit.h"
#include "render/renderer.h"
#include "render/style.h"

#ifdef FEUSZ_WITH_PYTHON
#include "python/runtime.h"
#endif

#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QMetaType>

#include <array>
#include <cmath>
#include <memory>

namespace feusz::app {

void installDrawing() {
    static bool done = false;
    if (done)
        return;
    done = true;
#ifdef FEUSZ_WITH_PYTHON
    python::installExpressionEvaluator();
    // (Qt's QColor for the tools plugins)
    python::setColorFunctions(
        {[](const QString& text) -> std::optional<std::array<int, 7>> {
             const QColor c = QColor::fromString(text);
             if (!c.isValid())
                 return std::nullopt;
             return std::array<int, 7>{c.red(),    c.green(),         c.blue(), c.alpha(),
                                       c.hsvHue(), c.hsvSaturation(), c.value()};
         },
         [](int h, int s, int v) { return QColor::fromHsv(h, s, v).name(); }});
#endif
    render::installColormapProvider();
    render::registerWidgetActions();
}

namespace {

// Python's bool and int (bool is an int there)
bool isInteger(const QVariant& v) {
    const int t = v.typeId();
    return t == QMetaType::LongLong || t == QMetaType::Bool;
}

bool isNumber(const QVariant& v) {
    return isInteger(v) || v.typeId() == QMetaType::Double;
}

// Python's truth of a literal, or nullopt if it is not a bool or number
std::optional<bool> truth(const QVariant& v) {
    if (!isNumber(v))
        return std::nullopt;
    return v.toDouble() != 0;
}

} // namespace

std::optional<BatchExport> parseExportOptions(const QStringList& options, QString& error) {
    BatchExport out;
    if (options.isEmpty())
        return out;
    // Veusz export(): Export(filename, <the options joined by ", ">)
    const QString call = QStringLiteral("Export('', %1)").arg(options.join(QStringLiteral(", ")));
    std::vector<ScriptStatement> statements;
    try {
        statements = parseCommandScript(call);
    } catch (const ScriptSyntaxError& e) {
        error = QStringLiteral("Invalid export options: %1").arg(e.message());
        return std::nullopt;
    }
    if (statements.size() != 1 || !statements.front().isLiteralCall) {
        error = QStringLiteral("Invalid export options: %1 (only names given values, such as "
                               "dpi=300, are allowed)")
                    .arg(options.join(QStringLiteral(", ")));
        return std::nullopt;
    }
    // Veusz CommandInterface.Export()'s arguments after the file name
    static const std::array<const char*, 9> names = {"color",     "page",    "dpi",
                                                     "antialias", "quality", "backcolor",
                                                     "pdfdpi",    "svgdpi",  "svgtextastext"};
    QStringList given;
    bool named = false;
    const std::vector<ScriptArg>& args = statements.front().args;
    for (size_t i = 1; i < args.size(); ++i) {
        const ScriptArg& a = args[i];
        QString name = a.keyword;
        named = named || !name.isEmpty();
        if (name.isEmpty()) {
            // (as Python)
            if (named) {
                error = QStringLiteral("Invalid export options: a value without a name "
                                       "follows a named one");
                return std::nullopt;
            }
            if (i - 1 >= names.size()) {
                error = QStringLiteral("Invalid export options: too many values");
                return std::nullopt;
            }
            name = QString::fromLatin1(names[i - 1]);
        }
        if (given.contains(name)) {
            error = QStringLiteral("Invalid export options: %1 is given twice").arg(name);
            return std::nullopt;
        }
        given << name;
        const QVariant& v = a.value;
        const auto wrong = [&](const char* what) {
            error = QStringLiteral("Invalid export option %1=%2: %3")
                        .arg(name, pyRepr(v), QString::fromLatin1(what));
            return std::nullopt;
        };
        if (name == QLatin1String("color")) {
            const auto t = truth(v);
            if (!t)
                return wrong("not True or False");
            // (Veusz: grey scale output)
            if (!*t)
                return wrong("Feusz does not write grey scale files");
        } else if (name == QLatin1String("page")) {
            // (Veusz: a list of pages, or one page)
            QVariantList items;
            if (isInteger(v))
                items = {v};
            else if (!pySequence(v, &items))
                return wrong("not a page number or a list of them");
            out.pages.clear();
            for (const QVariant& p : items) {
                if (!isInteger(p))
                    return wrong("not a page number or a list of them");
                const auto page = scriptInt(p);
                if (!page || *page < 0)
                    return wrong("page number out of range");
                out.pages.push_back(*page);
            }
        } else if (name == QLatin1String("dpi")) {
            if (!isNumber(v) || !std::isfinite(v.toDouble()) || v.toDouble() <= 0)
                return wrong("not a positive number");
            out.dpi = v.toDouble();
        } else if (name == QLatin1String("strict")) {
            const auto t = truth(v);
            if (!t)
                return wrong("not True or False");
            out.strict = *t;
        } else if (name == QLatin1String("antialias")) {
            const auto t = truth(v);
            if (!t)
                return wrong("not True or False");
            out.antialias = *t;
        } else if (name == QLatin1String("quality")) {
            if (!isInteger(v) || v.toLongLong() < 0 || v.toLongLong() > 100)
                return wrong("not a whole number from 0 to 100");
            out.quality = int(v.toLongLong());
        } else if (name == QLatin1String("backcolor")) {
            if (v.typeId() != QMetaType::QString)
                return wrong("not a colour name");
            out.backcolor = v.toString();
        } else if (name == QLatin1String("pdfdpi") || name == QLatin1String("svgdpi")) {
            // (Veusz: the resolution of its PDF and SVG painters; Feusz
            // writes their coordinates exactly, whatever it is)
            if (!isNumber(v) || v.toDouble() <= 0)
                return wrong("not a positive number");
        } else if (name == QLatin1String("svgtextastext")) {
            // (Feusz always writes text in SVG files as text)
            if (!truth(v))
                return wrong("not True or False");
        } else {
            error = QStringLiteral("Unknown export option %1").arg(name);
            return std::nullopt;
        }
    }
    return out;
}

QString exportDocument(const QString& document, const QString& output, const BatchExport& how,
                       bool unsafeMode) {
    installDrawing();
    // as MainWindow::openFile(): a document from an image is never trusted
    // by its folder (plan §7.4)
    bool fromImage = false;
    if (QFile f(document); f.open(QIODevice::ReadOnly))
        fromImage = isPng(f.read(8));
    const bool trusted = unsafeMode || (!fromImage && MainWindow::isTrustedLocation(document));
    auto doc = std::make_unique<Document>();
    LoadOptions options;
    options.trusted = trusted;
    LoadResult r = loadDocumentFile(*doc, document, options);
#ifdef FEUSZ_WITH_PYTHON
    // (plan §6) a Python program is run only if trusted; Veusz' export
    // runs any document as Python
    if (!r.ok && r.needsTrustedPython && trusted)
        r = loadDocumentFile(*doc, document, python::loadOptions());
#endif
    if (!r.ok) {
        QString why = r.error;
        if (r.needsTrustedPython) {
#ifdef FEUSZ_WITH_PYTHON
            why += QStringLiteral(" (it is a Python program: it is run only with --unsafe-mode, "
                                  "or from a trusted folder)");
#else
            why += QStringLiteral(" (this build of Feusz cannot run documents that contain "
                                  "Python code)");
#endif
        }
        return QStringLiteral("Could not open %1: %2").arg(document, why);
    }
    for (const QString& w : r.warnings)
        qWarning().noquote() << QStringLiteral("%1: %2").arg(document, w);

    const std::vector<const Widget*> pages = render::pages(*doc);
    for (int page : how.pages) {
        if (page < 0 || size_t(page) >= pages.size())
            return QStringLiteral("Could not export %1: it has no page %2 (pages are counted "
                                  "from 0, and it has %3)")
                .arg(document)
                .arg(page)
                .arg(pages.size());
    }
    const auto plan = render::planExport(output, how.pages, pages, render::ExportNaming::Literal);
    if (!plan.error.isEmpty())
        return QStringLiteral("Could not export %1 to %2: %3").arg(document, output, plan.error);
    std::vector<render::DisplayList> lists;
    lists.reserve(how.pages.size());
    for (int page : plan.targets.front().pages) {
        auto result = render::renderPage(*doc, *pages[size_t(page)]);
        if (!result.error.isEmpty())
            return result.error;
        if (!result.skippedTypes.isEmpty()) {
            const QString reason = QStringLiteral("%1 page %2: %3")
                                       .arg(document).arg(page)
                                       .arg(result.skippedTypes.join(QStringLiteral("; ")));
            if (how.strict)
                return reason;
            qWarning().noquote() << reason;
        }
        // (drawn, with a problem in the data: not an error, even when strict)
        for (const QString& w : result.warnings)
            qWarning().noquote() << QStringLiteral("%1 page %2: %3").arg(document).arg(page).arg(w);
        lists.push_back(std::move(result.list));
    }
    render::ExportOptions o;
    o.dpi = how.dpi;
    o.antialias = how.antialias;
    o.quality = how.quality;
    o.background = render::DocColors(*doc).get(how.backcolor);
    if (!o.background.isValid())
        return QStringLiteral("Could not export %1: %2 is not a colour")
            .arg(document, how.backcolor);
    // (as the export dialog)
    o.title = QFileInfo(document).completeBaseName();
    std::vector<const render::DisplayList*> pointers;
    for (const render::DisplayList& l : lists)
        pointers.push_back(&l);
    if (const QString error = render::exportLists(pointers, output, o); !error.isEmpty())
        return QStringLiteral("Could not export %1 to %2: %3").arg(document, output, error);
    return {};
}

} // namespace feusz::app
