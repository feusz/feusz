#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy Veusz' self-test documents and their reference renderings.

Usage:
    python copy_selftests.py <veusz-source-dir> <out-dir>

Veusz' self test (<veusz>/tests/runselftest.py) renders the documents in
<veusz>/tests/selftests (besides the bundled examples, which
make_golden.py covers) with fixed font metrics. This copies to <out-dir>:

  <name>.vsz        each self-test document
  <name>.selftest   Veusz' rendering of its first page
                    (<veusz>/tests/comparison), up to 300 KB
  the data files the documents import (up to 100 KB each)

tests/render/test_render.cpp compares Feusz' rendering with these. Only
Veusz' own test files are used, so the data can be published (see
docs/plan, D19). Nothing is run: Veusz is not needed.
"""

import glob
import os
import shutil
import sys

MAX_DATA_FILE_SIZE = 100 * 1024
MAX_SELFTEST_SIZE = 300 * 1024


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    veuszdir, outdir = sys.argv[1:]
    os.makedirs(outdir, exist_ok=True)
    for old in glob.glob(os.path.join(outdir, '*')):
        os.remove(old)
    done, skipped = [], []
    for fname in sorted(glob.glob(os.path.join(veuszdir, 'tests', 'selftests', '*'))):
        base = os.path.basename(fname)
        name, ext = os.path.splitext(base)
        if ext in ('.vsz', '.vszh5'):  # documents (.vszh5: saved as HDF5)
            selftest = os.path.join(veuszdir, 'tests', 'comparison', base + '.selftest')
            if (not os.path.isfile(selftest) or
                    os.path.getsize(selftest) > MAX_SELFTEST_SIZE):
                skipped.append(name)
                continue
            shutil.copyfile(fname, os.path.join(outdir, base))
            shutil.copyfile(selftest, os.path.join(outdir, name + '.selftest'))
            done.append(name)
        elif ext != '.py' and os.path.getsize(fname) <= MAX_DATA_FILE_SIZE:
            shutil.copyfile(fname, os.path.join(outdir, base))
    print('self-test data for %d documents, skipped %d: %s' % (
        len(done), len(skipped), ', '.join(skipped)))


if __name__ == '__main__':
    main()
