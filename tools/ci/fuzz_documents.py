#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Mutation fuzzing of document loading and export (review 9eb892f #15).

Takes the test documents, changes a few bytes of each copy (tokens that
parse badly, numbers at the limits, deletions) and exports it with
`feusz --export`. Each must end with an exit code (an error is fine): a
crash (a signal, or a sanitizer's report) or a run past the time limit is a
failure, and the document is kept in the output folder to reproduce it.

    fuzz_documents.py --feusz build/src/app/feusz --cases 300 --seed 1 --out fuzz-out
"""

import argparse, glob, os, random, subprocess, sys

TOKENS = [b"(", b")", b"[", b"]", b"'", b'"', b",", b"\\", b"1e308", b"-1", b"nan",
          b"inf", b"0", b"999999999", b"\n", b"None", b"=", b"u'", b"b'", b"#",
          b"\xff", b"`", b"-0", b"1e-320", b"10**18", b"range(10**12)", b"'a'*10**9"]

def mutate(rng, data):
    data = bytearray(data)
    for _ in range(rng.randint(1, 4)):
        if not data:
            break
        p = rng.randrange(len(data))
        r = rng.random()
        if r < 0.4:
            data[p:p + rng.randint(0, 3)] = rng.choice(TOKENS)
        elif r < 0.7:
            del data[p:p + rng.randint(1, 20)]
        else:
            data[p:p] = rng.choice(TOKENS)
    return bytes(data)

def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--feusz', required=True, help='the feusz executable')
    ap.add_argument('--cases', type=int, default=200)
    ap.add_argument('--seed', type=int, default=None)
    ap.add_argument('--timeout', type=float, default=60,
                    help='seconds a case may take (untrusted evaluations stop at 10)')
    ap.add_argument('--out', default='fuzz-out', help='folder for failing cases')
    args = ap.parse_args()

    seed = args.seed if args.seed is not None else random.randrange(1 << 30)
    rng = random.Random(seed)
    sources = sorted(glob.glob(os.path.join(root, 'tests', 'data', '**', '*.vsz'),
                               recursive=True))
    if not sources:
        sys.exit('no test documents found')
    os.makedirs(args.out, exist_ok=True)
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    failures = 0
    print('seed', seed, '-', len(sources), 'documents')
    for n in range(args.cases):
        source = rng.choice(sources)
        with open(source, 'rb') as f:
            data = mutate(rng, f.read())
        case = os.path.join(os.path.abspath(args.out), 'case_%d_%d.vsz' % (seed, n))
        with open(case, 'wb') as f:
            f.write(data)
        problem = None
        try:
            # (from the source's folder: the data files it imports)
            r = subprocess.run([os.path.abspath(args.feusz), '--export', case + '.svg', case],
                               env=env, capture_output=True, timeout=args.timeout,
                               cwd=os.path.dirname(source))
            stderr = r.stderr.decode('utf-8', 'replace')
            if r.returncode < 0 or r.returncode > 128:
                problem = 'crash (exit %d)' % r.returncode
            elif 'ERROR: AddressSanitizer' in stderr or 'runtime error:' in stderr:
                problem = 'sanitizer report'
        except subprocess.TimeoutExpired:
            stderr = ''
            problem = 'no result after %g s' % args.timeout
        if os.path.exists(case + '.svg'):
            os.remove(case + '.svg')
        if problem:
            failures += 1
            print('FAIL %s: %s (from %s)\n%s' % (case, problem, os.path.relpath(source, root),
                                                stderr[-2000:]))
        else:
            os.remove(case)
    print('%d cases, %d failures (seed %d)' % (args.cases, failures, seed))
    sys.exit(1 if failures else 0)

if __name__ == '__main__':
    main()
