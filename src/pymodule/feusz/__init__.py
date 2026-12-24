# SPDX-License-Identifier: GPL-3.0-or-later
"""Feusz from Python (plan D4: ``pip install feusz``; a Phase B prototype).

A document is built with Veusz' commands, as in a Veusz document or
Veusz' embedding API, and drawn without a screen::

    import feusz
    doc = feusz.Document()
    doc.Add('page')
    doc.To('page1')
    doc.Add('graph')
    doc.SetData('x', [1, 2, 3])
    doc.Export('plot.png')

In Jupyter a document shows itself (its first page), as SVG or PNG.

To draw on other threads, call feusz.init_drawing() on the main thread
first.
"""

import atexit
import datetime
import math
import os
import posixpath
import sys

if sys.platform == "win32":
    # Python finds the DLLs an extension needs only in the folders it is
    # given (not on PATH): Qt's, as recorded by a development build
    try:
        from . import _paths
    except ImportError:
        _paths = None
    # (and, while wheels do not bundle Qt yet, those in FEUSZ_DLL_DIRS)
    _extra = os.environ.get("FEUSZ_DLL_DIRS", "").split(os.pathsep)
    for _dir in getattr(_paths, "dll_dirs", []) + _extra:
        if _dir and os.path.isdir(_dir):
            os.add_dll_directory(_dir)

from . import _core

# (the Qt application Feusz made, before Qt's own data at exit)
atexit.register(_core._shutdown)

# Qt's plugins, in a wheel (only for this Qt: not through QT_PLUGIN_PATH,
# which a PyQt or PySide in the same process would read too)
_plugins = os.path.join(os.path.dirname(__file__), "plugins")
if os.path.isdir(_plugins):
    _core._add_library_path(_plugins)

__all__ = ["Document", "embed", "init_drawing"]

__version__ = _core.__version__


# (Veusz' dates are counted from here)
_DATE_ZERO = datetime.datetime(2009, 1, 1)


def init_drawing():
    """Prepare Qt for drawing. Call it on the main thread before documents
    are drawn or exported on other threads, as in a web server or a thread
    pool. Otherwise it is not needed: the first drawing on the main thread
    does the same. Calling it again does nothing."""
    _core._init_drawing()


class Document:
    """A Feusz document. Veusz' commands are its methods (Add, Set, Get,
    To, SetData, ImportFile, ...); Export, Save and Load act on files.

    A document made here is trusted: its expressions may use all of Python,
    as the program making it may. One read from a file is not, unless
    trusted=True is given (see Load)."""

    def __init__(self, filename=None, *, trusted=False):
        self._doc = _core.Document()
        if filename is not None:
            self.Load(filename, trusted=trusted)

    def __getattr__(self, name):
        # Veusz' commands start with a capital letter
        if name[:1].isupper():
            def command(*args, **kwargs):
                return self._doc.call(name, args, kwargs)
            command.__name__ = name
            return command
        raise AttributeError(name)

    def Export(self, filename, color=True, page=0, dpi=100, antialias=True, quality=85,
               backcolor="#ffffff00", pdfdpi=150, svgdpi=96, svgtextastext=False, strict=False):
        """Write page `page` (from 0), or the pages in a list, to
        `filename`; the format follows its extension (pdf, svg, emf, png,
        jpg, tiff, webp, ...). Several pages go to one PDF file, or with %PAGE% (or
        %PAGE00%, %PAGE000%, %PAGENAME%) in the name to one file each.
        Characters of a page's name that file names cannot have, such as
        ":" and "?", become "_".

        With strict=True, unresolved series prevent export.

        `quality` (0 to 100) is for JPEG and WebP. `backcolor` is a colour's
        name or "#RRGGBBAA", as in Veusz: transparent unless given, where
        the format can be.

        As Veusz' Export, except that PDF and SVG files have exact
        coordinates and text, whatever `pdfdpi`, `svgdpi` and
        `svgtextastext` are, and that color=False (grey) is not supported
        yet: it raises NotImplementedError. Nor are EPS and PostScript
        files written."""
        if not color:
            raise NotImplementedError("Feusz does not export in grey yet")
        for name, value in (("pdfdpi", pdfdpi), ("svgdpi", svgdpi)):
            if not value > 0:
                raise ValueError("%s must be a positive number, not %r" % (name, value))
        if int(quality) != quality or not 0 <= quality <= 100:
            raise ValueError("quality must be a whole number from 0 to 100, not %r" % (quality,))
        try:
            pages = [int(p) for p in page]
        except TypeError:
            pages = [int(page)]
        self._doc.export(os.fspath(filename), pages, float(dpi), bool(antialias), int(quality),
                         backcolor, bool(strict))

    def Save(self, filename, mode=None):
        """Save HDF5 for .fszh5 or .vszh5, otherwise a command script; or
        with mode='hdf5' or mode='vsz' (a script), that, whatever the name.
        Files are read by what they contain, so Load needs no mode."""
        if mode not in (None, "vsz", "hdf5"):
            raise ValueError("mode must be 'vsz' or 'hdf5', not %r" % (mode,))
        self._doc.save(os.fspath(filename), mode or "")

    def Print(self):
        raise NotImplementedError("Feusz does not print from Python. Export a PDF file and "
                                  "print that")

    def List(self, where="."):
        """Print the names and types of the widgets in `where`."""
        names = self.GetChildren(where)
        if not names:
            print("%30s" % "No children found")
        for name in names:
            print("%10s %10s" % (name, self.WidgetType(posixpath.join(where, name))))

    def Load(self, filename, *, trusted=False):
        """Replace the document by the one in `filename`.

        Expressions in the document, also those added later, may only
        compute with functions Feusz allows, unless trusted=True: then
        they may use all of Python (methods, comprehensions, imports).

        A file that is a Python program, not only commands, is run with
        trusted=True and refused (RuntimeError) without it. Veusz always
        runs it."""
        self._doc.load(os.fspath(filename), bool(trusted))

    @property
    def trusted(self):
        """Whether the document's expressions may use all of Python."""
        return self._doc.trusted

    def SetDataDateTime(self, name, vals):
        """Set a dataset of dates and times: datetime.datetime objects, or
        a numpy array of datetime64."""
        if hasattr(vals, "astype"):
            vals = vals.astype("datetime64[us]").tolist()
        self._doc.call("SetDataDateTime",
                       (name, [(v - _DATE_ZERO).total_seconds() for v in vals]), {})

    def GetData(self, name):
        """The data of a dataset, as Veusz returns them, in lists: (data,
        serr, nerr, perr), or for a 2D dataset (data, xrange, yrange); the
        values alone for n-dimensional data, text and dates (datetime
        objects)."""
        data = self._doc.call("GetData", (name,), {})
        if self.GetDataType(name) == "datetime":
            data = [_DATE_ZERO + datetime.timedelta(seconds=v) if math.isfinite(v) else None
                    for v in data]
        return data

    def GetColormap(self, name, invert=False, nvals=256):
        """The colour map `name` as a numpy array of `nvals` rows of red,
        green, blue and alpha, from 0 to 255 (uint8, as in Veusz)."""
        import numpy
        values = self._doc.call("GetColormap", (name, invert, nvals), {})
        return numpy.array(values, dtype=numpy.uint8).reshape((-1, 4))

    def _widget_path(self, widget):
        if widget.startswith('/'):
            return widget
        return posixpath.normpath(posixpath.join(self.CurrentPath(), widget))

    def FitStatistics(self, widget='.'):
        """(Feusz) The statistics of the fit widget at its current values,
        as lmfit's ModelResult names them: params (value, stderr),
        var_names, covar, correl, ndata, nvarys, nfree, chisqr, redchi,
        rsquared, aic, bic, x, data, weights, best_fit, residual. They are
        computed when asked, not saved in the document; covar is scaled by
        redchi (lmfit's scale_covar)."""
        return self._doc.fit_statistics(self._widget_path(widget))

    def FitBand(self, widget, x, sigma=1.0, prediction=False):
        """(Feusz) lmfit's eval_uncertainty(): the half-widths at `x` of the
        fit's confidence band (or with prediction=True, of new data's)."""
        return self._doc.fit_band(self._widget_path(widget), [float(v) for v in x],
                                  float(sigma), bool(prediction))

    @property
    def page_count(self):
        return self._doc.page_count()

    def svg(self, page=0):
        return self._doc.svg(page)

    def png(self, page=0, dpi=100):
        return self._doc.png(page, float(dpi))

    def _repr_svg_(self):
        return self._doc.svg(0) if self._doc.page_count() else None

    # (where SVG is not shown: nbconvert to PDF, some viewers)
    def _repr_png_(self):
        return self.png() if self._doc.page_count() else None


from . import embed  # noqa: E402 (it uses Document)
