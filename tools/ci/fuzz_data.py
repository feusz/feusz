#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Mutation fuzzing of the data readers.

Takes the data files of the tests (FITS, HDF5, NPY, NPZ, QDP, CSV, text and
raw binary), changes a few bytes of copies, and has Feusz import them. A
document imports several files; if it fails, each file is tried alone.
Before that, fixed cases with deep nesting and extreme sizes are run. A
crash, a sanitizer's report, a run past the time limit or one using too
much memory is a failure, and the document and its file are kept in the
output folder. Errors Feusz reports are fine.

    fuzz_data.py --feusz build/src/app/feusz --cases 100 --seed 1 --out fuzz-data

With h5py installed, HDF5 files with cycles and deep groups are tried too.
"""

import argparse, concurrent.futures, io, os, random, re, shutil, struct, sys, zipfile

from fuzz_run import run_feusz

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(ROOT, 'tests', 'data', 'selftests')

BINARY = ("ImportFilePlugin('Binary import', FILE, name='b', datatype='%s', endian='%s', "
          "offset=%d, length=%d)")
# a file and the commands that import it (FILE is its name)
SOURCES = {
    'fits_test.fits': ["ImportFileFITS(FILE, ['/'], linked=True)",
                       "ImportFileFITS(FILE, ['/primary', '/hdu1', '/wcstest42'])",
                       "ImportFileFITS(FILE, ['/'], slices={'/primary': ((None, None, None), 2)})",
                       "ImportFITSFile('d', FILE, 1, datacol='v_mag')"],
    'hdftest.hdf5': ["ImportFileHDF5(FILE, ['/'], linked=True)",
                     "ImportFileHDF5(FILE, ['/compound'], "
                     "slices={'/compound/xval': ((None, None, -1),)})",
                     "ImportFileHDF5(FILE, ['/twod_as_1d'], "
                     "twod_as_oned=['/twod_as_1d/grp/twod_as_1d_2'])",
                     "ImportFileHDF5(FILE, ['dategrp'], "
                     "convert_datetime={'/dategrp/numdate': 'veusz'})"],
    'testdat.npy': ["ImportFilePlugin('Numpy NPY import', FILE, name='c')",
                    "ImportFilePlugin('Numpy NPY import', FILE, name='c', errorsin2d=False)",
                    BINARY % ('float64', 'little', 80, -1), BINARY % ('uint8', 'big', 3, 40)],
    'testdat.npz': ["ImportFilePlugin('Numpy NPZ import', FILE, linked=True)",
                    "ImportFilePlugin('Numpy NPZ import', FILE, errorsin2d=False)"],
    'qdp_1d_1.qdp': ["ImportFilePlugin('QDP import', FILE)"],
    'qdp_1d_2.qdp': ["ImportFilePlugin('QDP import', FILE, linked=True)"],
    'qdp_2d.qdp': ["ImportFilePlugin('QDP import', FILE)"],
    'gnuplot_2d.dat': ["ImportFilePlugin('Gnuplot 2D data import plugin', FILE, name='g')"],
    'irregular_data.dat': ["ImportFile2D(FILE, ['a', 'b'], linked=True)",
                           "ImportFileND(FILE, 'n')"],
    'blockeddata.dat': ["ImportFile(FILE, 'x y', useblocks=True, ignoretext=True)",
                        "ImportFile(FILE, 'x,+- y,+,-')", "ImportFile(FILE, 'x[:]')",
                        "ImportFileND(FILE, 'n', shape=(-1, 2))"],
    'autodetect.csv': ["ImportFileCSV(FILE, linked=True, blanksaredata=True, headermode='1st', "
                       "dateformat='DD/MM/YY| |hh:mm:ss')",
                       "ImportFileCSV(FILE, readrows=True)"],
    'csv_locale.csv': ["ImportFileCSV(FILE, delimiter='\\t', numericlocale='de_DE')",
                       "ImportFile2D(FILE, ['a'], mode='csv')"],
    'testcsverr.csv': ["ImportFileCSV(FILE, linked=True, blanksaredata=True)",
                       "ImportFileND(FILE, 'n', mode='csv')"],
}
TEXT = ('.qdp', '.dat', '.csv')
TOKENS = [b'\n', b'\n\n\n', b'"', b"'", b',', b'\t', b' ', b'nan', b'inf', b'1e999', b'-', b'+-',
          b'no', b'!', b'@', b'\0', b'\xff', b'\xef\xbb\xbf', b'read serr 1 2', b'dg 0', b'(',
          b'/', b'31/02/99 25:61:61', b'xrange -1 1', b'shape -1 -4', b'\r', b'#']
NUMBERS = [b'0', b'-1', b'1', b'255', b'2147483647', b'-2147483648', b'4294967296',
           b'9223372036854775807', b'-9223372036854775808', b'99999999999999999999']
WORDS = [0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff,
         0x7fffffffffffffff, 0x8000000000000000, 0xffffffffffffffff]


def mutate(rng, data, text):
    data = bytearray(data)
    for _ in range(rng.randint(1, 4)):
        if not data:
            break
        # (headers matter more than the numbers after them)
        end = len(data) if rng.random() < 0.6 else min(len(data), 400)
        p = rng.randrange(end)
        r = rng.random()
        if r < 0.3:
            # another number in place of one, in a text or a header; the
            # length is kept if it fits, as FITS cards need it
            m = re.compile(rb'-?\d+').search(data, p, p + 2000)
            if m:
                new = rng.choice(NUMBERS)
                data[m.start():m.end()] = new.rjust(m.end() - m.start())
        elif text and r < 0.75:
            data[p:p + rng.randint(0, 3)] = rng.choice(TOKENS)
        elif r < 0.55:
            data[p] = rng.randrange(256)
        elif r < 0.75:
            size, order = rng.choice([1, 2, 4, 8]), rng.choice(['little', 'big'])
            data[p:p + size] = (rng.choice(WORDS) % (1 << 8 * size)).to_bytes(size, order)
        elif r < 0.85:
            del data[p:p + rng.choice([1, 2, 8, 80, 2880])]
        elif r < 0.93:
            data[p:p] = data[p:p + rng.choice([1, 8, 80, 512])] * rng.randint(1, 5)
        else:
            del data[p:]
    return bytes(data)


def mutate_file(rng, name, data):
    if name.endswith('.npz') and rng.random() < 0.7:
        # (inside the archive: otherwise its checksums refuse nearly all)
        out = io.BytesIO()
        with zipfile.ZipFile(io.BytesIO(data)) as old, zipfile.ZipFile(out, 'w') as new:
            for m in old.namelist():
                part = old.read(m)
                new.writestr(m, mutate(rng, part, False) if rng.random() < 0.5 else part,
                             rng.choice([zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED]))
        return out.getvalue()
    return mutate(rng, data, name.endswith(TEXT))


def npy(shape, dtype='<f8', data=b''):
    header = ("{'descr': '%s', 'fortran_order': False, 'shape': %s, }" % (dtype, shape)).encode()
    header = header.ljust(117) + b'\n'
    return b'\x93NUMPY\x01\x00' + struct.pack('<H', len(header)) + header + data


def fixed_cases():
    """Name, commands (FILE is the data file) and data file of cases with
    deep nesting and extreme sizes."""
    deep = 100000
    numpy = "ImportFilePlugin('Numpy NPY import', FILE, name='c')"
    yield 'brackets', "SetData('x', %s1%s)" % ('[' * deep, ']' * deep), b''
    yield 'signs', "SetData('x', [%s1])" % ('-' * deep), b''
    yield 'expression', "SetDataExpression('x', '%s1%s')" % ('(' * deep, ')' * deep), b''
    yield 'label', ("Add('page')\nTo('page1')\nAdd('label', label='%s')"
                    % ('{\\\\bf' * deep)), b''
    yield 'widgets', "Add('page')\nTo('page1')\n" + "Add('grid')\nTo('grid1')\n" * 2000, b''
    for mode in ('text', 'csv'):
        yield 'blank_lines_' + mode, "ImportFileND(FILE, 'n', mode='%s')" % mode, (
            b'1 2\n' + b'\n' * deep + b'3 4\n')
    yield 'dimensions', "ImportFileND(FILE, 'n')", b'1 2\n' + b'\n' * 60 + b'3 4\n'
    yield 'levels', "ImportFileND(FILE, 'n')", b''.join(
        b'1 2\n' + b'\n' * n for n in range(1, 400))
    yield 'columns', "ImportFileCSV(FILE)", b','.join(b'%d' % n for n in range(20000)) + b'\n1'
    yield 'quote', "ImportFileCSV(FILE)", b'a,b\n"' + b'1,2\n' * deep
    yield 'descriptor', "ImportFile(FILE, 'x[%d:%d]')" % (1, 10**9), b'1 2 3\n' * 10
    for n, shape in enumerate(((10**18,), (2**62, 4), (0, 10**12), (-1,), (1,) * 1000)):
        yield 'npy_shape_%d' % n, numpy, npy(shape, data=b'\0' * 64)
    for dtype in ('<U100000000', '<f0', '|S0', '<M8[as]', '<f16'):
        yield 'npy_type_' + re.sub(r'\W', '', dtype), numpy, npy((4,), dtype, b'\0' * 64)
    npz = "ImportFilePlugin('Numpy NPZ import', FILE)"
    for name, dtype, size in (('npz_zeros', '<f8', 600 * 2**20), ('npz_text', '|S1', 10**8)):
        out = io.BytesIO()
        with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
            with z.open('a.npy', 'w') as f:
                f.write(npy((size // int(dtype[2:]),), dtype))
                for at in range(0, size, 10**7):
                    f.write(bytes(min(10**7, size - at)))
        yield name, npz, out.getvalue()
    # (all the names lead to the same data)
    out = io.BytesIO()
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('a.npy', npy((10**6,), data=bytes(8 * 10**6)))
        first = z.infolist()[0]
        for n in range(1000):
            info = zipfile.ZipInfo('a%d.npy' % n)
            for key in ('compress_type', 'CRC', 'compress_size', 'file_size', 'header_offset'):
                setattr(info, key, getattr(first, key))
            z.filelist.append(info)
    yield 'npz_shared', npz, out.getvalue()
    try:
        import h5py
    except ImportError:
        print('(no h5py: HDF5 cycles and deep groups are not tried)')
        return
    for name in ('cycle', 'deep', 'huge'):
        out = io.BytesIO()
        with h5py.File(out, 'w') as f:
            if name == 'cycle':
                f['a/x'] = [1.0, 2.0]
                f['a/b/up'] = f['a']
                f['a/b/self'] = h5py.SoftLink('/a/b/self')
            elif name == 'deep':
                g = f
                for _ in range(3000):
                    g = g.create_group('g')
                g['x'] = [1.0]
            else:
                # (nothing is stored of it)
                f.create_dataset('x', shape=(2**40,), dtype='f8', chunks=(2**16,))
        yield 'hdf5_' + name, "ImportFileHDF5(FILE, ['/'], linked=True)", out.getvalue()


def write_case(folder, imports, add_page=True):
    """A document importing each (name, commands, data); returns its path."""
    os.makedirs(folder, exist_ok=True)
    lines = []
    for name, commands, data in imports:
        with open(os.path.join(folder, name), 'wb') as f:
            f.write(data)
        lines.append(commands.replace('FILE', repr(name)))
    if add_page:
        lines.append("To('/')\nAdd('page')")
    path = os.path.join(folder, 'case.vsz')
    with open(path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    return path


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--feusz', required=True, help='the feusz executable')
    ap.add_argument('--cases', type=int, default=100, help='documents to try')
    ap.add_argument('--files', type=int, default=8, help='changed data files in each')
    ap.add_argument('--seed', type=int, default=None)
    ap.add_argument('--timeout', type=float, default=60, help='seconds a case may take')
    ap.add_argument('--memory', type=int, default=3000, help='MiB of memory a case may use')
    ap.add_argument('--jobs', type=int, default=min(4, os.cpu_count() or 1))
    ap.add_argument('--out', default='fuzz-data', help='folder for failing cases')
    args = ap.parse_args()
    seed = args.seed if args.seed is not None else random.randrange(1 << 30)
    rng = random.Random(seed)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    sources = {}
    for name in list(SOURCES) + ['hdf5_doc.vszh5']:
        with open(os.path.join(DATA, name), 'rb') as f:
            sources[name] = f.read()
    print('seed', seed, '-', len(sources), 'data files', flush=True)

    def attempt(path):
        return run_feusz(args.feusz, path, args.timeout, args.memory, os.path.dirname(path))

    def fixed(case):
        name, commands, data = case
        folder = os.path.join(out, 'fixed_' + name)
        path = write_case(folder, [('data.bin', commands, data)])
        problem, stderr = attempt(path)
        if not problem:
            shutil.rmtree(folder)
            return []
        return [(path, problem, stderr)]

    def changed(n, imports):
        folder = os.path.join(out, 'case_%d_%d' % (seed, n))
        if len(imports) == 1:
            # (an HDF5 document, opened itself)
            os.makedirs(folder, exist_ok=True)
            path = os.path.join(folder, imports[0][0])
            with open(path, 'wb') as f:
                f.write(imports[0][2])
        else:
            path = write_case(folder, imports)
        problem, stderr = attempt(path)
        failures = []
        if problem and len(imports) > 1:
            for k, one in enumerate(imports):
                single = write_case(folder + '_%d' % k, [one])
                p, e = attempt(single)
                if p:
                    failures.append((single, p, e))
                else:
                    shutil.rmtree(os.path.dirname(single))
        if problem and not failures:
            return [(path, problem, stderr)]
        shutil.rmtree(folder)
        return failures

    def cases():
        for n in range(args.cases):
            if rng.random() < 0.1:
                yield n, [('doc.vszh5', '', mutate(rng, sources['hdf5_doc.vszh5'], False))]
                continue
            imports = []
            for k in range(args.files):
                name = rng.choice(list(SOURCES))
                imports.append(('%d_%s' % (k, name), rng.choice(SOURCES[name]),
                                mutate_file(rng, name, sources[name])))
            yield n, imports

    failures = 0
    with concurrent.futures.ThreadPoolExecutor(max(1, args.jobs)) as pool:
        runs = [pool.submit(fixed, c) for c in fixed_cases()]
        print(len(runs), 'fixed cases,', args.cases, 'changed', flush=True)
        runs += [pool.submit(changed, *c) for c in cases()]
        for r in concurrent.futures.as_completed(runs):
            for path, problem, stderr in r.result():
                failures += 1
                print('FAIL %s: %s\n%s' % (path, problem, stderr[-2000:]), flush=True)
    print('%d failures (seed %d)' % (failures, seed))
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
