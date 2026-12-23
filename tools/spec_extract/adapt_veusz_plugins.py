# SPDX-License-Identifier: GPL-3.0-or-later
"""Adapt Veusz' dataset plugins for Feusz' embedded Python.

Usage: adapt_veusz_plugins.py VEUSZ_SOURCE_DIR FEUSZ_SOURCE_DIR

Writes src/python/datasetplugin.py (from veusz/plugins/datasetplugin.py)
and src/python/plugin_formatting.py (from veusz/utils/formatting.py).

The plugin classes are kept as they are, but for corrected mistakes (step
6); the parts that touch Veusz' document (imports, the helper, the manager,
qtloops) are replaced.
"""
import re

import os
import sys

VEUSZ, FEUSZ = sys.argv[1:3]
SRC = os.path.join(VEUSZ, 'veusz', 'plugins', 'datasetplugin.py')
DST = os.path.join(FEUSZ, 'src', 'python', 'datasetplugin.py')

src = open(SRC, encoding='utf-8').read()
lines = src.split('\n')

# 1. header and imports
end_imports = lines.index('from ..helpers import qtloops')
header = lines[:19]  # Veusz copyright and licence
new_head = header + [
    '#',
    '#    Adapted for Feusz from Veusz 4.2.1 veusz/plugins/datasetplugin.py:',
    '#    the plugin classes are unchanged, but for Reverse of SortTextPlugin,',
    '#    which Veusz ignores; the helper giving plugins the',
    '#    document\'s datasets, the dataset manager and the numerical helpers',
    '#    (Veusz qtloops, C++) are Feusz\'s. Feusz is distributed under',
    '#    GPL-3.0-or-later.',
    '#',
    '##############################################################################',
    '',
    '"""Plugins for creating datasets."""',
    '',
    'import datetime',
    'import re',
    '',
    'import numpy as N',
    '',
    'import feusz_plugin_field as field',
    '',
    '',
    'class qtloops:',
    '    """numpy versions of the Veusz qtloops helpers used by plugins."""',
    '',
    '    @staticmethod',
    '    def binData(data, binning, average):',
    '        """Sum or average every `binning` values, ignoring non-finite',
    '        ones (nan if none); the last bin may be partial."""',
    '        data = N.asarray(data, dtype=N.float64)',
    '        size = -(-len(data) // binning)',
    '        padded = N.full(size * binning, N.nan)',
    '        padded[:len(data)] = data',
    '        padded = padded.reshape(size, binning)',
    '        finite = N.isfinite(padded)',
    '        sums = N.where(finite, padded, 0.).sum(axis=1)',
    '        cts = finite.sum(axis=1)',
    '        with N.errstate(invalid=\'ignore\', divide=\'ignore\'):',
    '            out = sums / cts if average else sums',
    '        return N.where(cts == 0, N.nan, out)',
    '',
    '    @staticmethod',
    '    def rollingAverage(data, weights, width):',
    '        """Average of the finite values within `width` of each point,',
    '        weighted if weights are given."""',
    '        data = N.asarray(data, dtype=N.float64)',
    '        size = len(data)',
    '        if weights is not None:',
    '            weights = N.asarray(weights, dtype=N.float64)',
    '            size = min(size, len(weights))',
    '        data = data[:size]',
    '        ct = N.zeros(size)',
    '        tot = N.zeros(size)',
    '        idx = N.arange(size)',
    '        for di in range(-width, width + 1):',
    '            ri = idx + di',
    '            ok = (ri >= 0) & (ri < size)',
    '            ri = N.clip(ri, 0, max(size - 1, 0))',
    '            vals = data[ri] if size else data',
    '            ok &= N.isfinite(vals)',
    '            if weights is not None:',
    '                w = weights[ri] if size else weights[:0]',
    '                ok &= N.isfinite(w)',
    '                ct += N.where(ok, w, 0.)',
    '                tot += N.where(ok, w * N.where(ok, vals, 0.), 0.)',
    '            else:',
    '                ct += ok',
    '                tot += N.where(ok, vals, 0.)',
    '        with N.errstate(invalid=\'ignore\', divide=\'ignore\'):',
    '            return N.where(ct != 0., tot / N.where(ct != 0., ct, 1.), N.nan)',
    '',
    '',
    '# Veusz dates are seconds from 2009-01-01 (utils/dates.py)',
    '_DATE_OFFSET = datetime.datetime(2009, 1, 1)',
    '',
    '',
]
lines = new_head + lines[end_imports + 1:]

# 2. Veusz-document conversions are done by Feusz instead
out = []
skipping = False
for line in lines:
    if re.match(r'    def _(makeVeuszDataset|unlinkedVeuszDataset)\(', line):
        skipping = True
        while out and out[-1].strip() == '':
            out.pop()
        out.append('')
        continue
    if skipping:
        if line.startswith('    def ') or (line and not line.startswith(' ')):
            skipping = False
        else:
            continue
    out.append(line)
text = '\n'.join(out)
text = re.sub(r'\n{3,}(?=    def )', '\n\n', text)

# 3. dates without Veusz utils
text = text.replace('        return utils.datetimeToFloat(datetimeval)',
                    '        return (datetimeval - _DATE_OFFSET).total_seconds()')
text = text.replace('        return utils.dateStringToDate(text)',
                    "        try:\n"
                    "            return DatasetDateTime.datetimeToFloat(\n"
                    "                datetime.datetime.fromisoformat(text.strip()))\n"
                    "        except ValueError:\n"
                    "            return N.nan")
text = text.replace('        return utils.floatToDateTime(val)',
                    '        return _DATE_OFFSET + datetime.timedelta(seconds=val)')

# 4. the helper and the manager
start = text.index('class DatasetPluginHelper')
stop = text.index('class DatasetPlugin:')
HELPER = '''class DatasetPluginHelper:
    """Helpers to get existing datasets for plugins.

    `doc` gives the document's datasets (Feusz runtime driver):
    datasets() -> [(name, dimensions, datatype, isdatetime)],
    part(name, part) -> numpy array, tuple, list or None, and
    evaluate(expr, part) -> numpy array or None.
    """

    def __init__(self, doc):
        """Construct helper object to pass to DatasetPlugins."""
        self._doc = doc

    def _names(self, test):
        return [d[0] for d in self._doc.datasets() if test(*d[1:])]

    @property
    def datasets1d(self):
        """Return list of existing 1D numeric datasets"""
        return self._names(lambda dims, dtype, isdate: dims == 1 and dtype == 'numeric')

    @property
    def datasets2d(self):
        """Return list of existing 2D numeric datasets"""
        return self._names(lambda dims, dtype, isdate: dims == 2 and dtype == 'numeric')

    @property
    def datasetstext(self):
        """Return list of existing 1D text datasets"""
        return self._names(lambda dims, dtype, isdate: dims == 1 and dtype == 'text')

    @property
    def datasetsdatetime(self):
        """Return list of existing date-time datesets"""
        return self._names(lambda dims, dtype, isdate: isdate)

    @property
    def locale(self):
        """Return the locale (Veusz: a QLocale; Feusz: None for now)."""
        return None

    def evaluateExpression(self, expr, part='data'):
        """Return results of evaluating a 1D dataset expression.
        part is 'data', 'serr', 'perr' or 'nerr' - these are the
        dataset parts which are evaluated by the expression

        Returns None if expression could not be evaluated.
        """
        return self._doc.evaluate(expr, part)

    def _info(self, name):
        for d in self._doc.datasets():
            if d[0] == name:
                return d[1:]
        raise DatasetPluginException(_("Unknown dataset '%s'") % name)

    def getDataset(self, name, dimensions=1):
        """Return numerical dataset object for name given.
        Please make sure that dataset data are not modified.

        name: name of dataset
        dimensions: number of dimensions dataset requires

        name not found: raise a DatasetPluginException
        dimensions not right: raise a DatasetPluginException
        """
        dims, datatype, isdate = self._info(name)
        if dims != dimensions and dimensions != 'all':
            raise DatasetPluginException(
                _("Dataset '%s' does not have %s dimensions") % (
                    name, dimensions))
        if datatype != 'numeric':
            raise DatasetPluginException(
                _("Dataset '%s' is not a numerical dataset") % name)

        part = lambda p: self._doc.part(name, p)
        if isdate:
            return DatasetDateTime(name, data=part('data'))
        elif dims == 1:
            return Dataset1D(
                name, data=part('data'), serr=part('serr'),
                perr=part('perr'), nerr=part('nerr'))
        elif dims == 2:
            return Dataset2D(
                name, part('data'),
                rangex=part('xrange'), rangey=part('yrange'),
                xedge=part('xedge'), yedge=part('yedge'),
                xcent=part('xcent'), ycent=part('ycent')
            )
        else:
            return DatasetND(name, part('data'))

    def getDatasets(self, names, dimensions=1):
        """Get a list of numerical datasets (of the dimension given)."""
        return [ self.getDataset(n, dimensions=dimensions) for n in names ]

    def getTextDataset(self, name):
        """Return a text dataset with name given.
        Do not modify this dataset.

        name not found: raise a DatasetPluginException
        """
        dims, datatype, isdate = self._info(name)
        if datatype == 'text':
            return DatasetText(name, self._doc.part(name, 'data'))
        raise DatasetPluginException(_("Dataset '%s' is not a text datset") % name)

'''
text = text[:start] + HELPER + text[stop:]

# 5. no Qt translation yet
text = text.replace(
    '    return qt.QCoreApplication.translate(context, text, disambiguation)',
    '    return text')

text = text.replace('import feusz_plugin_field as field\n',
                    'import feusz_plugin_field as field\n'
                    'import feusz_plugin_formatting as utils  # formatNumber\n')
# 6. mistakes of Veusz (decision D23)
def correct(old, new):
    global text
    if text.count(old) != 1:
        raise SystemExit('not found once: %r' % old)
    text = text.replace(old, new)

correct('            dout = dout[::1]\n', '            dout = dout[::-1]\n')

for bad in ('qt.', 'datasets.Dataset', 'DatasetPluginManager'):
    for i, line in enumerate(text.split('\n')):
        if bad in line and not line.lstrip().startswith(('#', '"', "'")):
            raise SystemExit('left: line %d: %s' % (i + 1, line))
open(DST, 'w', encoding='utf-8', newline='\n').write(text)
print('written', text.count('\n'), 'lines')


# --- veusz/utils/formatting.py (ConvertNumbersToText) ---
SRC = os.path.join(VEUSZ, 'veusz', 'utils', 'formatting.py')
DST = os.path.join(FEUSZ, 'src', 'python', 'plugin_formatting.py')
lines=open(SRC,encoding='utf-8').read().split('\n')
head=lines[:18]
body='\n'.join(lines[18:])
body=body.replace('from . import dates\n','''import datetime


class dates:
    """Veusz utils/dates.py: dates are seconds from 2009-01-01."""

    @staticmethod
    def floatToDateTime(val):
        return datetime.datetime(2009, 1, 1) + datetime.timedelta(seconds=val)
''')
assert 'class dates' in body
text='\n'.join(head)+'\n#\n#    Copied into Feusz from Veusz 4.2.1 veusz/utils/formatting.py for the\n#    dataset plugins; Feusz is distributed under GPL-3.0-or-later.\n#'+body
open(DST,'w',encoding='utf-8',newline='\n').write(text)
