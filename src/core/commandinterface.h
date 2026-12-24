// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Veusz-compatible command interface (veusz/document/commandinterface.py).
//
// This is the compatibility contract shared by .vsz/.fsz files, the
// console, the Python API and the embedding API. Method names
// intentionally keep Veusz' CamelCase spelling.

#include "core/operations.h"
#include "core/readcsv.h"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace feusz {

class Dataset;
class DerivedDataset;
class Document;
class Operation;
class Widget;

// A widget action that needs more than the core (the fit's, done by the
// renderer, which registers it): run on the widget at `path`, adding
// messages for the user (Veusz prints them) to `log`. Throws feusz::Error.
using WidgetAction = std::function<void(Document& doc, const QString& path, QStringList& log)>;
void registerWidgetAction(const QString& widgetType, const QString& action, WidgetAction fn);

// (Feusz, review 9eb892f #12) A widget action that only reads the document
// and gives the operation that does it (the fit's): it can run on another
// thread, on a snapshot of the document (Document::snapshot()), and the
// operation then be applied to the document itself. Action() applies it at
// once. Throws feusz::Error.
using WidgetActionOperation = std::function<std::unique_ptr<Operation>(
    const Document& doc, const QString& path, QStringList& log)>;
void registerWidgetActionOperation(const QString& widgetType, const QString& action,
                                   WidgetActionOperation fn);
// The registered operation of an action, or nullptr
const WidgetActionOperation* widgetActionOperation(const QString& widgetType,
                                                   const QString& action);

class CommandInterface {
public:
    explicit CommandInterface(Document& doc);

    Document& document() const { return m_doc; }

    // Current widget (Veusz keeps a "current directory" in the tree).
    // Stored as a path so that undo cannot leave a dangling pointer;
    // falls back to the root if the widget no longer exists.
    Widget* currentWidget() const;

    // Add(widgettype, name=None, autoadd=True, widget=None, index=-1, **settings)
    // Keyword args: "name", "autoadd", "widget", "index" are options; the
    // rest are setting paths ("__" separates groups, e.g. Label__color).
    QString Add(const QString& widgetType, const KwArgs& kwargs = {});
    void To(const QString& where);
    QString CurrentPath() const;
    void Set(const QString& settingPath, const QVariant& value);
    void SetToReference(const QString& settingPath, const QString& reference);
    // (Feusz, plan §7.6, D33) the setting follows an expression of variables
    // and datasets
    void SetToExpression(const QString& settingPath, const QString& expression);
    QVariant Get(const QString& path) const;
    void Remove(const QString& path);
    // Action(action, widget='.'): run a widget action: the grid's
    // zeroMargins and the registered ones (registerWidgetAction()). Its
    // messages are in lastActionLog().
    void Action(const QString& action, const QString& widget = QStringLiteral("."));
    const QStringList& lastActionLog() const { return m_actionLog; }
    // (Feusz) Problems of commands that were carried out all the same, such
    // as an expression that failed and left its dataset empty (Veusz logs
    // them): for the user. Taking them clears them.
    void warn(const QString& message) { m_warnings << message; }
    QStringList takeWarnings() { return std::exchange(m_warnings, {}); }
    void Rename(const QString& path, const QString& newName);
    // Move widget (MoveWidget in later Veusz versions); index -1 = append.
    void MoveWidget(const QString& path, const QString& newParent, int index = -1);

    QString WidgetType(const QString& path) const;
    QString NodeType(const QString& path) const;
    // NodeChildren(path, types='all'): types is "all", "widget",
    // "setting" or "settinggroup" (also "settings").
    QStringList NodeChildren(const QString& path, const QString& types = QStringLiteral("all")) const;
    QStringList GetChildren(const QString& where = QStringLiteral(".")) const;
    // Veusz SettingType(): the setting's type name ("color", "str", ...)
    QString SettingType(const QString& settingPath) const;
    // Veusz ResolveReference(): the path of the setting a reference (or a
    // link to the stylesheet) leads to, following a chain; None (invalid)
    // if the setting has its own value
    QVariant ResolveReference(const QString& settingPath) const;
    // Veusz CloneWidget(): a copy of the widget and its children added to
    // `newParent`, named `newName` if given and free; the new path
    QString CloneWidget(const QString& path, const QString& newParent,
                        const QString& newName = {});
    // Veusz GetColormap(): `nvals` (red, green, blue, alpha) rows of 0..255
    // along the colour map. Needs the provider set by the program (the
    // maps are drawing code); see setColormapProvider().
    QVariant GetColormap(const QString& name, bool invert = false, int nvals = 256) const;
    using ColormapProvider =
        std::function<QVariantList(const Document&, const QString&, bool, int)>;
    static void setColormapProvider(ColormapProvider provider);

    // ---- datasets
    // SetData(name, val, symerr=None, negerr=None, poserr=None): values
    // are sequences of numbers; None (invalid QVariant) omits a column.
    void SetData(const QString& name, const QVariant& val, const QVariant& symerr = {},
                 const QVariant& negerr = {}, const QVariant& poserr = {});
    void SetDataText(const QString& name, const QVariant& val);
    // SetDataExpression(name, val, symerr, negerr, poserr, linked,
    // parametric): a dataset computed from expressions of other datasets.
    // Unless linked, the values are computed now and stored. parametric
    // is None or (min, max, steps) for the variable t.
    void SetDataExpression(const QString& name, const QString& val, const QString& symerr = {},
                           const QString& negerr = {}, const QString& poserr = {},
                           bool linked = false, const QVariant& parametric = {});

    // CreateHistogram(inexpr, outbinsds, outvalsds, binparams=None,
    // binmanual=None, method='counts', cumulative='none', errors=False):
    // bin positions and values of a histogram of an expression. An empty
    // output name makes no dataset.
    void CreateHistogram(const QString& inexpr, const QString& outbinsds,
                         const QString& outvalsds, const QVariant& binparams = {},
                         const QVariant& binmanual = {},
                         const QString& method = QStringLiteral("counts"),
                         const QString& cumulative = QStringLiteral("none"), bool errors = false);
    // FilterDatasets(filterexpr, dataset_list, prefix='', suffix='',
    // invert=False, replaceblanks=False): the datasets filtered by an
    // expression, named prefix + name + suffix.
    void FilterDatasets(const QString& filterexpr, const QStringList& datasets,
                        const QString& prefix = {}, const QString& suffix = {},
                        bool invert = false, bool replaceblanks = false);

    // DatasetPlugin(pluginname, fields, datasetnames={}): datasets made by
    // a dataset plugin. `datasetnames` renames outputs (None: not made).
    // Needs the embedded Python.
    void DatasetPlugin(const QString& pluginname, const QVariantMap& fields,
                       const QVariantMap& datasetnames = {});

    // SetData2DXYFunc(name, xstep, ystep, expr, linked=False): z = expr
    // of x and y, with (min, max, step) for x and y.
    void SetData2DXYFunc(const QString& name, const QVariant& xstep, const QVariant& ystep,
                         const QString& expr, bool linked = false);
    // SetData2DExpression(name, expr, linked=False): an expression of 2D
    // datasets.
    void SetData2DExpression(const QString& name, const QString& expr, bool linked = false);
    // SetData2DExpressionXYZ(name, xexpr, yexpr, zexpr, linked=False)
    void SetData2DExpressionXYZ(const QString& name, const QString& xexpr, const QString& yexpr,
                                const QString& zexpr, bool linked = false);

    // AddCustom(ctype, name, val, mode='appendalways'): ctype is
    // "definition" (or "function", "constant"), "import", "color" or
    // "colormap"; mode is "appendalways", "append" or "replace".
    void AddCustom(const QString& ctype, const QString& name, const QVariant& val,
                   const QString& mode = QStringLiteral("appendalways"));
    void RemoveCustom(const QString& name);
    // SetDataRange(name, numsteps, val, symerr, negerr, poserr, linked)
    // with (start, stop) ranges; linked keeps it as a range when saved.
    void SetDataRange(const QString& name, int numsteps, const QVariant& val,
                      const QVariant& symerr = {}, const QVariant& negerr = {},
                      const QVariant& poserr = {}, bool linked = false);
    // ImportString(descriptor, dstring, useblocks=False); returns the
    // names of the datasets read.
    QStringList ImportString(const QString& descriptor, const QString& dstring,
                             bool useblocks = false);
    // SetData2D(name, data, xrange, yrange, xedge, yedge, xcent, ycent):
    // data is a sequence of rows, the first with the lowest y.
    void SetDataND(const QString& name, const QVariant& val);
    // `vals`: seconds from the start of 2009, as Veusz stores dates (the
    // Python package takes datetime objects)
    void SetDataDateTime(const QString& name, const QVariant& vals);
    void SetData2D(const QString& name, const QVariant& data, const QVariant& xrange = {},
                   const QVariant& yrange = {}, const QVariant& xedge = {},
                   const QVariant& yedge = {}, const QVariant& xcent = {},
                   const QVariant& ycent = {});
    // ImportString2D(datasetnames, dstring, xrange=None, yrange=None,
    // invertrows=None, invertcols=None, transpose=None)
    QStringList ImportString2D(const QVariant& datasetnames, const QString& dstring,
                               const QVariant& xrange = {}, const QVariant& yrange = {},
                               bool invertrows = false, bool invertcols = false,
                               bool transpose = false);
    // ImportFile(filename, descriptor, useblocks=False, linked=False,
    // prefix='', suffix='', ignoretext=False, encoding='utf_8',
    // renames=None); the file is looked up on the import path.
    // (Feusz, dataset hierarchy H2) blockfolders=True: each block's
    // datasets in a folder "block1", ..., not named "x_1", ...
    QStringList ImportFile(const QString& filename, const QString& descriptor,
                           bool useblocks = false, bool linked = false,
                           const QString& prefix = {}, const QString& suffix = {},
                           bool ignoretext = false,
                           const QString& encoding = QStringLiteral("utf_8"),
                           const QVariantMap& renames = {}, bool blockfolders = false);
    // ImportFileCSV(filename, readrows, delimiter, skipwhitespace,
    // textdelimiter, encoding, headerignore, rowsignore, blanksaredata,
    // numericlocale, dateformat, headermode, dsprefix, dssuffix, prefix,
    // renames, linked); `csv.prefix`/`csv.suffix` are dsprefix/dssuffix.
    struct CsvImport {
        CsvOptions csv;
        QString encoding = QStringLiteral("utf_8");
        QVariantMap renames;
        bool linked = false;
    };
    QStringList ImportFileCSV(const QString& filename, const CsvImport& args);
    // ImportStringND(dataset, dstring, shape=None, transpose=False)
    QStringList ImportStringND(const QString& dataset, const QString& dstring,
                               const QVariant& shape = {}, bool transpose = false);

    // Options shared by ImportFile2D and ImportFileND.
    struct FileMatrixImport {
        bool transpose = false;
        QString mode = QStringLiteral("text"); // or "csv"
        QString csvdelimiter = QStringLiteral(",");
        QString csvtextdelimiter = QStringLiteral("\"");
        QString csvlocale = QStringLiteral("en_US");
        QString prefix, suffix;
        QString encoding = QStringLiteral("utf_8");
        bool linked = false;
    };
    // ImportFile2D(filename, datasetnames, xrange, yrange, invertrows,
    // invertcols, transpose, gridatedge, mode, csvdelimiter,
    // csvtextdelimiter, csvlocale, prefix, suffix, encoding, renames, linked)
    struct File2DImport : FileMatrixImport {
        QVariant xrange, yrange; // None or (min, max)
        bool invertrows = false, invertcols = false, gridatedge = false;
        QVariantMap renames;
    };
    QStringList ImportFile2D(const QString& filename, const QVariant& datasetnames,
                             const File2DImport& args);
    // ImportFileND(filename, dataset, shape, transpose, mode, csvdelimiter,
    // csvtextdelimiter, csvlocale, prefix, suffix, encoding, linked).
    // (Veusz' command does not use shape and encoding, though its import
    // dialog, dialog_nd.py, does and saves them.)
    struct FileNDImport : FileMatrixImport {
        QVariant shape; // None or a sequence of sizes
    };
    QStringList ImportFileND(const QString& filename, const QString& dataset,
                             const FileNDImport& args);

    // ImportFilePlugin(plugin, filename, linked, encoding, prefix, suffix,
    // renames, **fields) for the plugins Feusz reads (importplugins.h)
    struct FilePluginImport {
        QString prefix, suffix;
        QString encoding = QStringLiteral("utf_8");
        bool linked = false;
        QVariantMap renames;
        QVariantMap fields; // the plugin's own, as given
    };
    QStringList ImportFilePlugin(const QString& plugin, const QString& filename,
                                 const FilePluginImport& args);

    // ImportFileFITS(filename, items, namemap, slices, twodranges,
    // twod_as_oned, wcsmodes, prefix, suffix, renames, linked)
    struct FitsImport {
        QVariant items, namemap, slices, twodranges, twodAsOned, wcsmodes; // as given
        QString prefix, suffix;
        QVariantMap renames;
        bool linked = false;
    };
    QStringList ImportFileFITS(const QString& filename, const FitsImport& args);
    // Veusz' old ImportFITSFile(dsname, filename, hdu, datacol, symerrcol,
    // poserrcol, negerrcol, wcsmode, renames, linked), as ImportFileFITS
    QStringList ImportFITSFile(const QString& dsname, const QString& filename,
                               const QVariant& hdu, const QVariantMap& args);

    // ImportFileHDF5(filename, items, namemap, slices, twodranges,
    // twod_as_oned, convert_datetime, prefix, suffix, renames, linked)
    struct Hdf5Import {
        QVariant items, namemap, slices, twodranges, twodAsOned, convertDatetime; // as given
        QString prefix, suffix;
        QVariantMap renames;
        bool linked = false;
        // (Feusz, dataset hierarchy H2) groupfolders=True: groups as
        // folders, "grp/x"
        bool groupFolders = false;
    };
    QStringList ImportFileHDF5(const QString& filename, const Hdf5Import& args);

    void TagDatasets(const QString& tag, const QVariant& datasets);

    // Directories searched for files to import (Veusz importpath); the
    // directory of a loaded document comes first.
    void AddImportPath(const QString& directory) { m_importPath << directory; }
    const QStringList& importPath() const { return m_importPath; }
    // Veusz findFileOnImportPath(): the first readable file
    // <dir>/<filename>, or `filename` unchanged.
    QString findFileOnImportPath(const QString& filename) const;
    // (Feusz, dataset hierarchy H5) the datasets in `folder` ("" the top
    // level; all, as Veusz, by default), in its subfolders too if
    // `recursive`; their full names
    QStringList GetDatasets(const QString& folder = {}, bool recursive = true) const;
    // (Feusz, dataset hierarchy H5) the folders in `folder`, sorted; their
    // full names
    QStringList GetFolders(const QString& folder = {}, bool recursive = true) const;
    // (Feusz, dataset hierarchy H5) folder `oldname` renamed (moved)
    // `newname`, datasets `names` moved into `folder`, the datasets of
    // `folder` deleted: one undo step each; references and data scopes
    // follow
    void RenameFolder(const QString& oldname, const QString& newname);
    void MoveDatasets(const QStringList& names, const QString& folder);
    void DeleteFolder(const QString& folder);
    // (Feusz, dataset hierarchy H5) dataset `name` (from the top level) as
    // written in the data scope of widget `widget`: for plugins writing
    // names into settings
    QString DatasetReference(const QString& name, const QString& widget = QStringLiteral(".")) const;

    // (Feusz, plan §7.6) variable `name` set to `value`: a number, or the
    // text of an expression, a text or a date (`kind` "number", "text" or
    // "date"); `error` as `value`; `format` how it is shown
    void SetVariable(const QString& name, const QVariant& value, const QVariant& error = {},
                     const QString& kind = QStringLiteral("number"), const QString& format = {});
    // its value now: a number, or a text for a text or a date; `part`
    // "error" its error (None without one), "text" as a label shows it
    QVariant GetVariable(const QString& name, const QString& part = QStringLiteral("value")) const;
    // function `name`: `expr` is its expression, or a list of two or three
    // for the coordinates of its points; `over` the variables that run;
    // `params` the values of its parameters by name; `domain` where it is
    // drawn, {'x': [min, max]} (None: as the plot); `implicit` for
    // F(x, y) = 0; `format` how EQ() writes it ("y = {a}x + {b}")
    void SetFunction(const QString& name, const QVariant& expr, const QVariant& over = {},
                     const QVariantMap& params = {}, const QVariantMap& domain = {},
                     bool implicit = false, const QString& format = {});
    // the names of the variables or functions ("variable", "function"; all
    // the parts but datasets)
    QStringList GetParts(const QString& kind = {}) const;
    // a part deleted, or renamed with what refers to it
    void RemovePart(const QString& name);
    void RenamePart(const QString& oldname, const QString& newname);
    // AddOperation(name, kind, settings={}, update='', formats={},
    // results=None, inputs={}): an operation (core/analysis.h) made or
    // changed. `update`: 'auto', 'manual' or as its kind usually is.
    // `formats` of the variables it makes. `results` and `inputs`, of a
    // saved document: what its last run gave (its datasets are those there
    // with their names), and what that used.
    void AddOperation(const QString& name, const QString& kind, const QVariantMap& settings = {},
                      const QString& update = {}, const QVariantMap& formats = {},
                      const std::optional<QVariantMap>& results = std::nullopt,
                      const QVariantMap& inputs = {});
    // RunOperation(name=''): calculates a manual operation, or all that
    // are out of date; those calculated
    QStringList RunOperation(const QString& name = {});

    // For the import dialog (not commands): tags the datasets imported
    // from files get (Veusz ImportParamsBase tags), and the values the
    // last ImportFile() could not convert, by descriptor name (Veusz
    // OperationDataImport.outinvalids)
    void setImportTags(const QStringList& tags) { m_importTags = tags; }
    const QHash<QString, int>& lastInvalidConversions() const { return m_invalids; }

private:
    // (Feusz) An older file's Color/palette or paletteInvert, just set:
    // as the colours "auto:<palette>" instead
    void convertOldColorSetting(Setting& s);
    // (Feusz) An older binding's dataset or list, just set: as Values
    void convertOldBindingSetting(Setting& s);
    Document& m_doc;
    QString m_currentPath = QStringLiteral("/");
    QStringList m_importPath;
    QStringList m_importTags;
    QHash<QString, int> m_invalids;
    // (the values of `ds` now, warning of problems)
    std::shared_ptr<const Dataset> computed(const QString& name, const DerivedDataset& ds);
    // Veusz OperationDataset2DBase.do(): unless linked, a copy of the values
    std::shared_ptr<const Dataset> link2D(const QString& name,
                                          std::shared_ptr<const DerivedDataset> ds, bool linked);
    QStringList m_actionLog;
    QStringList m_warnings;
};

} // namespace feusz
