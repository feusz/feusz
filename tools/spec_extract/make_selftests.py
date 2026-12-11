# SPDX-License-Identifier: GPL-3.0-or-later
"""Render Veusz documents as Veusz' self-test does (tests/runselftest.py).

Veusz ships reference renderings (tests/comparison/*.selftest) for most
of its examples, but not for the ones its self-test excludes (the 3D
examples, mathml.vsz). This renders such documents with a Veusz source
tree whose C++ helpers are built (python setup.py build_ext --inplace),
with the same fixed font metrics and settings as runselftest.py.

Usage:
    python make_selftests.py <veusz-source-dir> --check
        render every document that has a reference and compare (checks
        that this Veusz build reproduces Veusz' references)
    python make_selftests.py <veusz-source-dir> <out-dir> <document>...
        write <out-dir>/<name>.selftest for each document (a path, or an
        example name such as 3d_points); documents Veusz cannot load are
        reported and skipped
"""

import os
import sys
import tempfile


def setup(veuszdir):
    """Import Veusz and runselftest.py, and apply runselftest's settings."""
    sys.path.insert(0, veuszdir)
    sys.path.insert(0, os.path.join(veuszdir, 'tests'))
    os.environ['VEUSZ_INPLACE_TEST'] = '1'
    import runselftest as rst
    rst.app = rst.qt.QApplication([])
    rst.setting.transient_settings['unsafe_mode'] = True
    rst.utils.textrender.FontMetrics = rst.StupidFontMetrics
    rst.utils.FontMetrics = rst.StupidFontMetrics
    rst.utils.textrender.PartText = rst.PartTextAscii
    del rst.utils.textrender.part_commands[r'\underline']
    rst.svg_export.fltStr = rst.fltStr
    return rst


def document(veuszdir, name):
    if os.path.exists(name):
        return name
    for d in (os.path.join(veuszdir, 'examples'), os.path.join(veuszdir, 'tests', 'selftests')):
        for ext in ('.vsz', '.vszh5'):
            p = os.path.join(d, name + ext)
            if os.path.exists(p):
                return p
    raise SystemExit('No document %s' % name)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    veuszdir = os.path.abspath(sys.argv[1])
    rst = setup(veuszdir)
    if sys.argv[2] == '--check':
        comparison = os.path.join(veuszdir, 'tests', 'comparison')
        passed, failed = 0, []
        for ref in sorted(os.listdir(comparison)):
            base = ref[:-len('.selftest')]
            if os.path.splitext(base)[1] not in ('.vsz', '.vszh5'):
                continue
            src = document(veuszdir, os.path.splitext(base)[0])
            os.chdir(os.path.dirname(src))
            with tempfile.TemporaryDirectory() as tmp:
                out = os.path.join(tmp, 'out.selftest')
                rst.renderVszTest(src, out)
                with open(out) as f1, open(os.path.join(comparison, ref)) as f2:
                    same = f1.read() == f2.read()
            if same:
                passed += 1
            else:
                failed.append(base)
        print('%d same, %d different: %s' % (passed, len(failed), ', '.join(failed)))
        return
    outdir = os.path.abspath(sys.argv[2])
    for name in sys.argv[3:]:
        src = document(veuszdir, name)
        os.chdir(os.path.dirname(src))
        base = os.path.splitext(os.path.basename(src))[0]
        try:
            rst.renderVszTest(src, os.path.join(outdir, base + '.selftest'))
        except Exception as e:  # (a missing data file, say): go on with the others
            print('%s: not rendered: %s' % (base, ' '.join(str(e).split())))
            continue
        print(base)


if __name__ == '__main__':
    main()
