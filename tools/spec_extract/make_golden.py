#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate golden compatibility data from the Veusz reference implementation.

Usage:
    QT_QPA_PLATFORM=offscreen python make_golden.py <veusz-source-dir> <out-dir>

For every example document bundled with Veusz (<veusz>/examples/*.vsz)
this loads the document with Veusz itself and writes to <out-dir>:

  <name>.vsz          a copy of the example document
  <name>.save.txt     Veusz' Widget.getSaveText() of the widget tree
  <name>.values.txt   "path<TAB>repr(value)" for every setting of every
                      widget, resolved through references and stylesheets
  <name>.data.txt     the data part of Veusz' Document.saveToFile(): linked
                      files, datasets, dataset tags and custom definitions
  <name>.datasets.txt the contents of every dataset, linked or not, as
                      "=== <name><TAB><class>" followed by Veusz'
                      saveDataDumpToText() (empty for derived datasets);
                      left out when larger than 300 KB
  <name>.evaluated.txt the values of derived datasets (expressions,
                      functions, ...), whose dump above is empty, as
                      "=== <name><TAB><class>" followed by lines
                      "<part> <repr(value)> ..." (1D: data, serr, perr,
                      nerr; 2D: shape, xrange, yrange, data row by row)
  <name>.selftest     Veusz' self-test rendering of the first page
                      (<veusz>/tests/comparison), up to 300 KB

The data files the examples import are copied as well (up to 100 KB).

Examples that Veusz cannot load without running unsafe code are skipped.
Feusz' tests (tests/core/test_golden.cpp) load each copy, save it and
resolve its settings, and compare the results with these files.

Only Veusz' own bundled examples are used, so the data can be published
(see docs/plan, D19).
"""

import glob
import io
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from extract_veusz_spec import _install_stubs  # noqa: E402


MAX_DATA_FILE_SIZE = 100 * 1024


def setting_values(widget, out):
    from veusz import utils

    def walk(settings, prefix):
        for item in settings.getList():
            if getattr(item, 'issettings', False):
                # the stylesheet is checked through the widgets using it
                if item.name != 'StyleSheet':
                    walk(item, prefix + item.name + '/')
                continue
            if item.hidden or type(item).__name__ == 'SettingBackwardCompat':
                continue
            try:
                val = utils.rrepr(item.val)
            except Exception as e:  # unresolvable reference etc.
                val = '<error %s>' % type(e).__name__
            out.append('%s\t%s' % (prefix + item.name, val))

    path = widget.path
    walk(widget.settings, (path if path != '/' else '') + '/')
    for c in widget.children:
        setting_values(c, out)


class _NamedStringIO(io.StringIO):
    """A stream that Veusz treats as a file, so that linked files are
    saved relative to its directory (no local absolute paths)."""

    def __init__(self, name):
        super().__init__()
        self.name = name


def datasets_text(doc):
    out = []
    for name, ds in sorted(doc.data.items()):
        buf = io.StringIO()
        try:
            ds.saveDataDumpToText(buf, name)
        except Exception:  # datasets that cannot be evaluated
            buf = io.StringIO()
        out.append('=== %s\t%s\n%s' % (name, type(ds).__name__, buf.getvalue()))
    return ''.join(out)


def _floats(vals):
    import numpy as N
    return ' '.join(repr(float(v)) for v in N.ravel(vals))


def evaluated_text(doc):
    out = []
    for name, ds in sorted(doc.data.items()):
        buf = io.StringIO()
        try:
            ds.saveDataDumpToText(buf, name)
        except Exception:
            pass
        if buf.getvalue():
            continue  # not derived: in <name>.datasets.txt
        lines = ['=== %s\t%s' % (name, type(ds).__name__)]
        try:
            if ds.dimensions == 1 and ds.datatype == 'numeric':
                for part in ('data', 'serr', 'perr', 'nerr'):
                    vals = getattr(ds, part)
                    if vals is not None:
                        lines.append(('%s %s' % (part, _floats(vals))).rstrip())
            elif ds.dimensions == 2:
                lines.append('shape %d %d' % ds.data.shape)
                for part in ('xrange', 'yrange'):
                    lines.append('%s %s' % (part, _floats(getattr(ds, part))))
                lines.append('data %s' % _floats(ds.data))
        except Exception as e:  # cannot be evaluated by Veusz either
            lines.append('error %s' % type(e).__name__)
        out.append('\n'.join(lines) + '\n')
    return ''.join(out)


def data_text(doc, filename):
    # saveToFile() without the header, SetCompatLevel(), AddImportPath()
    # (a local absolute path) and the widget tree
    buf = _NamedStringIO(filename)
    doc.saveToFile(buf)
    text = buf.getvalue()
    tree = doc.basewidget.getSaveText()
    assert text.endswith(tree)
    text = text[:len(text) - len(tree)]
    marker = 'SetCompatLevel(%s)\n' % doc.compatlevel
    text = text[text.index(marker) + len(marker):]
    lines = text.splitlines(keepends=True)
    if lines and lines[0].startswith('AddImportPath('):
        lines = lines[1:]
    return ''.join(lines)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    veuszdir, outdir = (os.path.abspath(a) for a in sys.argv[1:])
    sys.path.insert(0, veuszdir)
    _install_stubs()

    import veusz.qtall as qt
    app = qt.QApplication.instance() or qt.QApplication([])  # noqa: F841
    import veusz.widgets  # noqa: F401
    import veusz.dataimport  # noqa: F401  (registers Import* commands)
    from veusz import document
    from veusz.document import loader

    os.makedirs(outdir, exist_ok=True)
    for old in glob.glob(os.path.join(outdir, '*')):
        os.remove(old)

    # data files the examples import, so that Feusz can read them too
    # (large files are left out to keep the repository small)
    for fname in sorted(glob.glob(os.path.join(veuszdir, 'examples', '*'))):
        ext = os.path.splitext(fname)[1].lower()
        if (ext not in ('.vsz', '.py') and os.path.isfile(fname) and
                os.path.getsize(fname) <= MAX_DATA_FILE_SIZE):
            shutil.copyfile(fname, os.path.join(outdir, os.path.basename(fname)))

    done, skipped = [], []
    for fname in sorted(glob.glob(os.path.join(veuszdir, 'examples', '*.vsz'))):
        name = os.path.splitext(os.path.basename(fname))[0]
        doc = document.Document()
        cwd = os.getcwd()
        os.chdir(os.path.dirname(fname))
        try:
            loader.loadDocument(doc, fname, mode='vsz',
                                callbackunsafe=lambda: False,
                                callbackimporterror=lambda *a: False)
        except Exception as e:
            skipped.append('%s (%s)' % (name, type(e).__name__))
            continue
        finally:
            os.chdir(cwd)

        shutil.copyfile(fname, os.path.join(outdir, name + '.vsz'))
        with open(os.path.join(outdir, name + '.save.txt'), 'w',
                  encoding='utf-8', newline='\n') as f:
            f.write('SetCompatLevel(%d)\n' % doc.compatlevel)
            f.write(doc.basewidget.getSaveText())
        with open(os.path.join(outdir, name + '.data.txt'), 'w',
                  encoding='utf-8', newline='\n') as f:
            f.write(data_text(doc, fname))
        dstext = datasets_text(doc)
        if len(dstext) <= 3 * MAX_DATA_FILE_SIZE:  # keep the repository small
            with open(os.path.join(outdir, name + '.datasets.txt'), 'w',
                      encoding='utf-8', newline='\n') as f:
                f.write(dstext)
        evaltext = evaluated_text(doc)
        if evaltext and len(evaltext) <= 3 * MAX_DATA_FILE_SIZE:
            with open(os.path.join(outdir, name + '.evaluated.txt'), 'w',
                      encoding='utf-8', newline='\n') as f:
                f.write(evaltext)
        values = []
        setting_values(doc.basewidget, values)
        with open(os.path.join(outdir, name + '.values.txt'), 'w',
                  encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(values) + '\n')
        # Veusz' own rendering of the first page with the fixed font
        # metrics of its self test (tests/comparison), compared by
        # tests/render/test_render.cpp
        selftest = os.path.join(veuszdir, 'tests', 'comparison', name + '.vsz.selftest')
        if (os.path.isfile(selftest) and
                os.path.getsize(selftest) <= 3 * MAX_DATA_FILE_SIZE):
            shutil.copyfile(selftest, os.path.join(outdir, name + '.selftest'))
        done.append(name)

    print('golden data for %d examples, skipped %d: %s' % (
        len(done), len(skipped), ', '.join(skipped)))


if __name__ == '__main__':
    main()
