// SPDX-License-Identifier: GPL-3.0-or-later
// feusz._core, the extension module of `import feusz` (plan D4 ②, §11
// PyPI; a Phase B prototype): documents built with Veusz' commands, saved,
// loaded, and drawn without a screen.
#include "python/module.h"

#include "python/runtime.h"
#include "render/colormap.h"
#include "render/export.h"
#include "render/fit.h"
#include "render/renderer.h"
#include "render/style.h"
#include "render/svgwriter.h"

#include <QBuffer>
#include <QColor>
#include <QGuiApplication>

#include <cmath>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

namespace nb = nanobind;
using namespace nb::literals;

namespace feusz {

namespace {

// Qt's GUI part, for fonts and drawing: made once, unless the program
// already has it (plan §11: without a screen where there is none)
// The application ensureGui() made, if it did (not one of the program's)
QGuiApplication* g_ownApp = nullptr;
// Python is about to exit (see _shutdown)
bool g_exiting = false;

// Whether this is Python's main thread (called with the GIL held)
bool onMainThread() {
    const nb::module_ threading = nb::module_::import_("threading");
    return threading.attr("main_thread")().attr("ident").equal(threading.attr("get_ident")());
}

void ensureGui() {
    if (g_exiting)
        throw std::runtime_error("Feusz cannot draw any more: Python is about to exit");
    if (QCoreApplication* app = QCoreApplication::instance()) {
        if (!qobject_cast<QGuiApplication*>(app))
            throw std::runtime_error("Feusz needs a QGuiApplication, but this program made a "
                                     "QCoreApplication");
        return;
    }
    // Qt needs its application made on the main thread: made on another,
    // the process crashed in the first drawing, or at exit. (Not made on
    // import: it takes much longer than the import, and a program that
    // draws nothing needs no display.) Once made, any thread may draw.
    if (!onMainThread())
        throw std::runtime_error("The first drawing cannot be made on this thread: call "
                                 "feusz.init_drawing() on the main thread before drawing on "
                                 "others");
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD)
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && qEnvironmentVariableIsEmpty("DISPLAY") &&
        qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    static int argc = 1;
    static char name[] = "feusz";
    static char* argv[] = {name, nullptr};
    // (until the interpreter exits: see _shutdown)
    g_ownApp = new QGuiApplication(argc, argv);
}

const Widget& pageOf(const Document& doc, int index) {
    const std::vector<const Widget*> all = render::pages(doc);
    if (index < 0 || size_t(index) >= all.size())
        throw std::out_of_range("there is no page " + std::to_string(index));
    return *all[size_t(index)];
}

void checkDpi(double dpi) {
    if (!std::isfinite(dpi) || dpi <= 0)
        throw nb::value_error(
            ("dpi must be a positive number, not " + nb::cast<std::string>(nb::str(nb::float_(dpi))))
                .c_str());
}

render::DisplayList drawn(const Document& doc, int page, bool strict = false) {
    ensureGui();
    // (warnings are for the line that calls feusz.Document's method)
    auto result = render::renderPage(doc, pageOf(doc, page));
    if (!result.error.isEmpty())
        throw std::runtime_error(result.error.toStdString());
    if (!result.skippedTypes.isEmpty()) {
        const auto message = result.skippedTypes.join(QStringLiteral("; ")).toStdString();
        if (strict)
            throw std::runtime_error(message);
        if (PyErr_WarnEx(PyExc_RuntimeWarning, message.c_str(), 2) < 0)
            throw nb::python_error();
    }
    // (drawn, with a problem in the data: a warning, even when strict)
    for (const QString& w : result.warnings)
        if (PyErr_WarnEx(PyExc_RuntimeWarning, w.toUtf8().constData(), 2) < 0)
            throw nb::python_error();
    return std::move(result.list);
}

} // namespace

} // namespace feusz

NB_MODULE(_core, m) {
    using namespace feusz;
    QString error;
    if (!python::initializeInProcess(&error))
        throw nb::import_error(error.toUtf8().constData());
    python::installExpressionEvaluator();
    render::installColormapProvider();
    render::registerWidgetActions();
    python::setColorFunctions(
        {[](const QString& text) -> std::optional<std::array<int, 7>> {
             const QColor c = QColor::fromString(text);
             if (!c.isValid())
                 return std::nullopt;
             return std::array<int, 7>{c.red(),    c.green(),         c.blue(), c.alpha(),
                                       c.hsvHue(), c.hsvSaturation(), c.value()};
         },
         [](int h, int s, int v) { return QColor::fromHsv(h, s, v).name(); }});
    // At interpreter exit (atexit): the application ensureGui() made goes
    // before Qt's static data, which otherwise is destroyed first and
    // complains ("QThreadStorage: entry destroyed before end of thread")
    m.def("_shutdown", [] {
        g_exiting = true;
        delete g_ownApp;
        g_ownApp = nullptr;
    });
    m.def("_init_drawing", &ensureGui);
    m.attr("__version__") = FEUSZ_VERSION;
    m.def("_add_library_path", [](const std::string& path) {
        QCoreApplication::addLibraryPath(QString::fromStdString(path));
    });
    python::bindDocument(m)
        .def("page_count", [](python::ScriptedDocument& d) { return render::pages(*d.doc).size(); })
        .def(
            "export",
            // Veusz CommandInterface.Export() and ExportDialog: pages to
            // one file (PDF), or with %PAGE% in the name one file each
            [](python::ScriptedDocument& d, const std::string& filename,
               const std::vector<int>& pages, double dpi, bool antialias, int quality,
               const std::string& background, bool strict) {
                if (pages.empty())
                    throw std::invalid_argument("no page to export");
                checkDpi(dpi);
                render::ExportOptions o;
                o.dpi = dpi;
                o.antialias = antialias;
                o.quality = quality;
                // (Veusz' #rrggbbaa, not Qt's #aarrggbb, and the document's names)
                o.background =
                    render::DocColors(*d.doc).get(QString::fromStdString(background));
                if (!o.background.isValid())
                    throw std::invalid_argument("not a colour: " + background);
                const QString name = QString::fromStdString(filename);
                const auto all = render::pages(*d.doc);
                for (int page : pages)
                    if (page < 0 || size_t(page) >= all.size())
                        throw std::out_of_range("there is no page " + std::to_string(page));
                const auto naming = render::hasPagePlaceholder(name)
                                        ? render::ExportNaming::PerPage
                                        : render::ExportNaming::Literal;
                const auto plan = render::planExport(name, pages, all, naming);
                if (!plan.error.isEmpty())
                    throw std::runtime_error(plan.error.toStdString());
                // Render every page before writing the first, including in strict mode.
                std::vector<render::DisplayList> lists;
                lists.reserve(pages.size());
                for (int page : pages)
                    lists.push_back(drawn(*d.doc, page, strict));
                QString err;
                if (naming == render::ExportNaming::PerPage) {
                    for (size_t i = 0; i < lists.size() && err.isEmpty(); ++i)
                        err = render::exportList(lists[i], plan.targets[i].files.front(), o);
                } else {
                    std::vector<const render::DisplayList*> ptrs;
                    for (const render::DisplayList& l : lists)
                        ptrs.push_back(&l);
                    err = render::exportLists(ptrs, name, o);
                }
                if (!err.isEmpty())
                    throw std::runtime_error(err.toStdString());
            },
            "filename"_a, "pages"_a, "dpi"_a = 100.0, "antialias"_a = true, "quality"_a = 85,
            "background"_a = "#ffffff00", "strict"_a = false)
        .def(
            "fit_statistics",
            // (Feusz, plan §8.4) render::fitStatistics() named as lmfit's
            // ModelResult
            [](python::ScriptedDocument& d, const std::string& path) {
                const render::FitStatistics st =
                    render::fitStatistics(*d.doc, QString::fromStdString(path));
                const auto list = [](const std::vector<double>& v) {
                    nb::list l;
                    for (double x : v)
                        l.append(x);
                    return l;
                };
                nb::dict params, correl;
                nb::list names, covar;
                for (qsizetype i = 0; i < st.names.size(); ++i) {
                    nb::dict p;
                    p["value"] = st.values[size_t(i)];
                    // (lmfit: None for fixed ones)
                    if (st.vary[size_t(i)])
                        p["stderr"] = st.stderrs[size_t(i)];
                    else
                        p["stderr"] = nb::none();
                    p["vary"] = bool(st.vary[size_t(i)]);
                    params[st.names[i].toStdString().c_str()] = p;
                }
                const size_t n = size_t(st.varNames.size());
                for (size_t i = 0; i < n; ++i) {
                    const std::string name = st.varNames[qsizetype(i)].toStdString();
                    names.append(name);
                    nb::dict c;
                    nb::list row;
                    for (size_t j = 0; j < n; ++j) {
                        row.append(st.covar.empty() ? std::nan("") : st.covar[i * n + j]);
                        if (j != i && !st.correl.empty())
                            c[st.varNames[qsizetype(j)].toStdString().c_str()] =
                                st.correl[i * n + j];
                    }
                    covar.append(row);
                    correl[name.c_str()] = c;
                }
                nb::dict out;
                out["params"] = params;
                out["var_names"] = names;
                out["covar"] = covar;
                out["correl"] = correl;
                out["ndata"] = st.ndata;
                out["nvarys"] = st.nvarys;
                out["nfree"] = st.nfree;
                out["chisqr"] = st.chisqr;
                out["redchi"] = st.redchi;
                out["rsquared"] = st.rsquared;
                out["aic"] = st.aic;
                out["bic"] = st.bic;
                out["x"] = list(st.x);
                out["data"] = list(st.data);
                out["weights"] = list(st.weights);
                out["best_fit"] = list(st.best_fit);
                out["residual"] = list(st.residual);
                return out;
            },
            "path"_a)
        .def(
            "fit_band",
            [](python::ScriptedDocument& d, const std::string& path, const std::vector<double>& x,
               double sigma, bool prediction) {
                return render::fitBand(render::fitStatistics(*d.doc, QString::fromStdString(path)),
                                       x, sigma, prediction);
            },
            "path"_a, "x"_a, "sigma"_a = 1.0, "prediction"_a = false)
        .def(
            "svg",
            [](python::ScriptedDocument& d, int page) {
                const QByteArray svg = render::writeSvg(drawn(*d.doc, page));
                return nb::str(svg.constData(), size_t(svg.size()));
            },
            "page"_a = 0)
        .def(
            "png",
            [](python::ScriptedDocument& d, int page, double dpi) {
                checkDpi(dpi);
                const QImage image = render::renderImage(drawn(*d.doc, page), dpi, Qt::white, true);
                if (image.isNull())
                    throw std::runtime_error("Cannot allocate bitmap (512 MiB limit). "
                                             "Check the page size and DPI.");
                QByteArray png;
                QBuffer buffer(&png);
                if (!render::writePng(image, buffer))
                    throw std::runtime_error("Cannot encode PNG");
                return nb::bytes(png.constData(), size_t(png.size()));
            },
            "page"_a = 0, "dpi"_a = 100.0);
}
