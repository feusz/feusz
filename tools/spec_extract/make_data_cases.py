#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record how Veusz reads and saves data commands (edge cases).

Usage:
    QT_QPA_PLATFORM=offscreen python make_data_cases.py <veusz-source-dir> <out-file>

Each case runs data commands (ImportString, SetData, ...) in Veusz and
records the data part of the saved document. tests/core/test_datasets.cpp
runs the same commands in Feusz and compares the saved text.

Cases may read data files, which are written to a temporary directory.

Output format, per case:
    === <name>
    <commands, one per line>
    +++ <data file name>        (for each data file)
    <content of the file>       (followed by one extra newline)
    ---
    <saved text>
    ### contents
    === <dataset><TAB><Veusz class>   (for each dataset)
    <Veusz saveDataDumpToText()>
"""

import io
import os
import sys

CASES = [
    ('errs', r"""ImportString('x,+- y,+,- z(text)', '1 0.1 2 0.2 -0.3 hello\n2 -0.2 3 0.1 0.4 "quoted str"\n3 0.3 4 0.1 0.1 abc')"""),
    ('auto', r"""ImportString('', '1 2 3\n4 5 6\n7 8')"""),
    ('skip', r"""ImportString('a,,b', '1 2 3\n4 5 6')"""),
    ('range', r"""ImportString('a[1:3]', '1 2 3\n4 5 6')"""),
    ('backtick', r"""ImportString('`my data` b', '1 2\n3 4')"""),
    ('bad', r"""ImportString('x', '1\nfoo\n3e400\n-inf\nnan\n1_000')"""),
    ('dates', r"""ImportString('d(date)', '2020-01-02T03:04:05.5\n2009-01-01\n12:30:00\nbad\n01/02/03')"""),
    ('guessdate', r"""ImportString('d', '2021-06-01 10:00:00\n2021-06-02 11:30:15.25')"""),
    ('blocks', r"""ImportString('x y', '1 2\n3 4\n\n5 6\nno\n7 8', useblocks=True)"""),
    ('descr', r"""ImportString('x', '1\n2\ndescriptor a b\n3 4\n5 6')"""),
    ('comments', r"""ImportString('x y', '# comment\n1 2 ; tail\n3 \\\n4\n! x\n')"""),
    ('textguess', r"""ImportString('t', 'abc\n1\n\'x y\'')"""),
    ('setdata', r"""SetData('s', [1, 2.5, 3], symerr=[0.1, -0.2, 0.3])
SetData('n', [1, 2], negerr=[0.1, 0.2], poserr=[-0.3, 0.4])"""),
    ('settext', r"""SetDataText('t', ['a', "it's", 'unié'])"""),
    ('rangeds', r"""SetDataRange('r', 5, (0, 1), symerr=(0.1, 0.2), linked=True)
SetDataRange('r2', 3, (1, 2))
SetDataRange('r1', 1, (4, 5), linked=True)"""),
    ('tags', r"""SetData('a', [1])
SetData('b', [2])
TagDatasets('t1', ['b', 'a'])
TagDatasets('t0', ['a'])"""),
    ('small', r"""SetData('v', [1e-310, 123456789.0, -0.0, 1.5e300])"""),
    ('replace', r"""ImportString('x y', '1 2')
SetDataText('x', ['a'])
TagDatasets('t', ['x', 'y'])
ImportString('y', '5')"""),
    ('set2d', r"""SetData2D('a', [[1, 2, 3], [4, 5, 6]])
SetData2D('b', [[1, 2], [3, 4]], xrange=(0, 1), yrange=[-1, 1.5])
SetData2D('c', [[1, 2], [3, 4]], xedge=[0, 1, 3], ycent=[1, 2])
SetData2D('d', [[1, 2], [3, 4]], xcent=[0.5, 1.5], yedge=[0, 0.25, 1])"""),
    ('import2d', r"""ImportString2D('m', 'xrange 1 2\nyrange 3 4\n1 2 3\n4 5 6\n')
ImportString2D(['p', 'q'], '1 2\n3 4\n\n# second\n5 6 7\n')
ImportString2D('r', 'xedge 0 1 5\nycent 2 1\n1 2\n3 4\n', invertrows=True)
ImportString2D('s', '1 2 3\n4 5 6', transpose=True, xrange=(0, 3))
ImportString2D('t', 'invertcols\n1 2 3\n4 5 6\n')"""),
    ('gridatedge', r"""ImportString2D('g', 'gridatedge\n1 2 4\n10 1 2 3\n20 4 5 6\n')"""),
]

# Cases reading files: (name, commands, {filename: content})
FILE_CASES = [
    ('file_std', r"""ImportFile('d.dat', 'x y', linked=True, prefix='a', suffix='b')
ImportFile('e.dat', '', ignoretext=True)""",
     {'d.dat': '1 2\n3 4\n', 'e.dat': 'title line\n1 2 3\n4 5 6\n'}),
    ('csv_basic', r"""ImportFileCSV('a.csv', linked=True)""",
     {'a.csv': '"x","y","+-"\n1,0.1,0.03\n2,0.5,0.12\n3,,0.05\n'}),
    ('csv_types', r"""ImportFileCSV('a.csv')""",
     {'a.csv': 'x,+,-,t(text),d(date)\n1,0.1,0.2,abc,2020-01-02\n'
               '2,0.3,-0.4,"q,uoted",2021-03-04T05:06:07\n'}),
    ('csv_multi', r"""ImportFileCSV('a.csv', linked=True)""",
     {'a.csv': 'a\n1\n2\nb\n3\n4\n'}),
    ('csv_none', r"""ImportFileCSV('a.csv', headermode='none', dsprefix='p_', dssuffix='_s', linked=True)""",
     {'a.csv': '1,2\n3,4\n'}),
    ('csv_1st', r"""ImportFileCSV('a.csv', headermode='1st')""",
     {'a.csv': 'h1,h2\n1,x\n2,3\n'}),
    ('csv_blanks', r"""ImportFileCSV('a.csv', blanksaredata=True, dsprefix='b')
ImportFileCSV('a.csv', dsprefix='n')""",
     {'a.csv': 'a,b,c\n1,,\n,2,\n3,4,5\n'}),
    ('csv_locale', r"""ImportFileCSV('a.csv', delimiter=';', numericlocale='de_DE', linked=True)""",
     {'a.csv': 'x;y\n1,5;2,5\n3,25;1.000,5\n'}),
    ('csv_rows', r"""ImportFileCSV('a.csv', readrows=True)
ImportFileCSV('b.csv', readrows=True, headermode='none')""",
     {'a.csv': 'x,1,2,3\ny,4,5\n', 'b.csv': '1,2\n3\n'}),
    ('csv_ignore', r"""ImportFileCSV('a.csv', rowsignore=1, headerignore=1, linked=True)""",
     {'a.csv': 'junk\nx\nunits\n1\n2\n'}),
    ('csv_quotes', r"""ImportFileCSV('a.csv')""",
     {'a.csv': 'name,v\n"he said ""hi""",1\n"multi\nline",2\nlast,3'}),
    ('csv_dates', r"""ImportFileCSV('a.csv', dateformat='MM/DD/YYYY| |hh:mm', linked=True)""",
     {'a.csv': 'when,v\n03/04/2020 10:11,1\n12/31/1999 23:59,2\n13/45/2000 00:00,3\n'}),
    ('csv_errfirst', r"""ImportFileCSV('a.csv', dsprefix='p')""",
     {'a.csv': '+-,x,+\n1,2,3\n'}),
    ('csv_unknownblank', r"""ImportFileCSV('a.csv', blanksaredata=True)""",
     {'a.csv': 'a,b\n,1\n,2\n5,3\n'}),
    ('csv_skipws', r"""ImportFileCSV('a.csv', skipwhitespace=True)
ImportFileCSV('a.csv', dsprefix='k')""",
     {'a.csv': 'a, b\n1, 2\n'}),
    ('csv_renames', r"""ImportFileCSV('a.csv', renames={'old_x': 'z'}, linked=True, prefix='old')""",
     {'a.csv': 'x,y\n1,2\n'}),
    ('csv_tab', r"""ImportFileCSV('a.tsv', delimiter='\t', textdelimiter="'", linked=True)""",
     {'a.tsv': "x\ty\n1\t'2'\n"}),
    ('csv_textinfloat', r"""ImportFileCSV('a.csv', dsprefix='m')
ImportFileCSV('a.csv', headermode='1st', dsprefix='f')""",
     {'a.csv': 'x\n1\nabc\n2\n'}),
    ('nd_string', r"""ImportStringND('a', '1 2 3\n4 5 6\n')
ImportStringND('b', '1 2\n3 4\n\n5 6\n7 8\n')
ImportStringND('c', '1 2 3')
ImportStringND('d', '1 2 3 4 5 6', shape=(2, 3))
ImportStringND('e', '1 2\n3 4\n5 6\n', transpose=True)
ImportStringND('f', '1\n\n2\n\n\n3\n\n4\n')
ImportStringND('g', 'shape 1 3\n1 2 3\n')
ImportStringND('h', '1 2\n3 4\n\n5 6\n7 8\n', transpose=True)""", {}),
    ('nd_file', r"""ImportFileND('n.csv', 'nd', mode='csv', csvdelimiter=';', csvlocale='de_DE', linked=True)
ImportFileND('n.dat', 'nt', prefix='p')""",
     {'n.csv': '1,5;2\n3;4\n\n5;6\n7;8,25\n', 'n.dat': '# comment\n1 2\n3 4\n'}),
    ('file2d', r"""ImportFile2D('m.dat', ['p', 'q'], linked=True, invertrows=True, xrange=(0, 2))""",
     {'m.dat': '1 2\n3 4\n\n5 6\n'}),
    ('file2d_csv', r"""ImportFile2D('g.csv', 'g', gridatedge=True, mode='csv', linked=True)
ImportFile2D('l.csv', 'l', mode='csv', csvlocale='de_DE', csvdelimiter=';', prefix='p', renames={'pl': 'z'}, linked=True)""",
     {'g.csv': ',1,2\n10,1,2\n20,3,4\n', 'l.csv': '1,5;2\n3;4,25\n'}),
]


def datasets_text(doc):
    out = []
    for name, ds in sorted(doc.data.items()):
        buf = io.StringIO()
        ds.saveDataDumpToText(buf, name)
        out.append('=== %s\t%s\n%s' % (name, type(ds).__name__, buf.getvalue()))
    return ''.join(out)


class _NamedStringIO(io.StringIO):
    def __init__(self, name):
        super().__init__()
        self.name = name


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.path.insert(0, os.path.abspath(sys.argv[1]))
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from extract_veusz_spec import _install_stubs
    _install_stubs()
    import veusz.qtall as qt
    app = qt.QApplication.instance() or qt.QApplication([])  # noqa: F841
    import veusz.widgets  # noqa: F401
    import veusz.dataimport  # noqa: F401
    from veusz import document

    import tempfile
    with open(sys.argv[2], 'w', encoding='utf-8', newline='\n') as f:
        for name, cmds, files in [c + ({},) for c in CASES] + FILE_CASES:
            with tempfile.TemporaryDirectory() as tmp:
                for fname, content in files.items():
                    with open(os.path.join(tmp, fname), 'w', encoding='utf-8',
                              newline='') as df:
                        df.write(content)
                doc = document.Document()
                ci = document.CommandInterface(doc)
                ci.AddImportPath(tmp)
                env = {k: getattr(ci, k) for k in (
                    'ImportString', 'SetData', 'SetDataText', 'SetDataRange',
                    'TagDatasets', 'SetData2D', 'ImportString2D',
                    'ImportFile', 'ImportFileCSV', 'ImportStringND',
                    'ImportFileND', 'ImportFile2D')}
                exec(cmds, env)
                # saved relative to the data directory, without the
                # AddImportPath() line (a local path)
                buf = _NamedStringIO(os.path.join(tmp, 'doc.vsz'))
                doc.saveToFile(buf)
                text = buf.getvalue()
                text = text[text.index('SetCompatLevel'):]
                text = text[text.index('\n') + 1:]
                text = text[:len(text) - len(doc.basewidget.getSaveText())]
                if text.startswith('AddImportPath('):
                    text = text[text.index('\n') + 1:]
                f.write('=== %s\n%s\n' % (name, cmds))
                for fname, content in files.items():
                    f.write('+++ %s\n%s\n' % (fname, content))
                f.write('---\n%s### contents\n%s' % (text, datasets_text(doc)))


if __name__ == '__main__':
    main()
