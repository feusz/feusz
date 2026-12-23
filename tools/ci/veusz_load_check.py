#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Veusz reads what Feusz saves (review 9eb892f #15).

Loads each test document with the feusz Python module, saves it as .vsz
(Veusz' format: what only Feusz has becomes "#feusz: " comments), and
exports the saved file with Veusz. Veusz must export it without errors.
Also saves a document that uses Feusz' own settings and widgets.

    PYTHONPATH=build/python veusz_load_check.py --veusz veusz
"""

import argparse, atexit, glob, os, shlex, shutil, subprocess, sys, tempfile, warnings

def feusz_only_document(feusz, folder):
    d = feusz.Document()
    d.SetData('x', [1, 2, 3, 4])
    d.SetData('y', [1.1, 3.9, 9.2, 15.8])
    d.Add('page')
    d.To('page1')
    d.Add('graph')
    d.To('graph1')
    d.Add('xy', xData='x', yData='y')
    d.Add('fit', xData='x', yData='y', function='a*x**2+b', fitter='lm')
    d.Add('implicit')
    d.Set('implicit1/function', 'x**2+y**2-4')
    # (values and an import argument that Veusz does not have)
    d.Add('bar', lengths=('x', 'y'), mode='stacked-relative')
    d.Add('key', horzPosn='outside-left')
    blocks = os.path.join(folder, 'feusz-blocks.dat')
    with open(blocks, 'w') as f:
        f.write('1 10\n2 20\n\n3 30\n4 40\n')
    d.ImportFile(blocks, 'a b', useblocks=True, linked=True, blockfolders=True)
    return d

def annotate(name, why, text):
    """On GitHub Actions, an error annotation (readable without the logs)."""
    if not os.environ.get('GITHUB_ACTIONS'):
        return
    tail = text.strip()[-1500:]
    # (workflow commands: %, CR and LF escaped)
    message = ('Veusz could not export %s (%s):\n%s' % (name, why, tail)).replace(
        '%', '%25').replace('\r', '%0D').replace('\n', '%0A')
    print('::error title=Veusz load check::' + message, flush=True)

def export(args, env, path):
    """Veusz exports `path`: '' and its output, or why not and its output."""
    out = path[:-4] + '.png'
    why = ''
    try:
        r = subprocess.run(shlex.split(args.veusz) + ['--export=' + out, path], env=env,
                           capture_output=True, timeout=args.timeout,
                           cwd=os.path.dirname(path))
        text = (r.stdout + r.stderr).decode('utf-8', 'replace')
        if r.returncode != 0:
            why = 'exit code %d' % r.returncode
        elif not os.path.exists(out):
            why = 'no output file'
        elif 'Traceback' in text or 'Error' in text:
            why = 'an error in its output'
    except subprocess.TimeoutExpired:
        why, text = 'no result after %g s' % args.timeout, ''
    except OSError as e:  # (the command not found, ...)
        why, text = 'cannot run %r: %s' % (args.veusz, e), ''
    return why, text

def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--veusz', default='veusz',
                    help='the veusz command (may have arguments, e.g. "micromamba run -n veusz veusz")')
    ap.add_argument('--timeout', type=float, default=120)
    args = ap.parse_args()
    import feusz

    work = tempfile.mkdtemp(prefix='veusz-check-')
    atexit.register(shutil.rmtree, work, ignore_errors=True)
    # (a copy of the test data: documents import files beside them)
    data = os.path.join(work, 'data')
    shutil.copytree(os.path.join(root, 'tests', 'data'), data)
    saved = []
    for source in sorted(glob.glob(os.path.join(data, 'golden', '*.vsz'))):
        try:
            doc = feusz.Document(source)
        except Exception as e:  # (documents Feusz cannot load are tested elsewhere)
            print('skip %s: %s' % (os.path.basename(source), e))
            continue
        target = source[:-4] + '.feusz-saved.vsz'
        with warnings.catch_warnings():
            warnings.simplefilter('ignore')
            doc.Save(target)
        saved.append(target)
    target = os.path.join(data, 'golden', 'feusz-only.feusz-saved.vsz')
    with warnings.catch_warnings(record=True) as w:
        warnings.simplefilter('always')
        feusz_only_document(feusz, os.path.dirname(target)).Save(target)
    if not any('Veusz will ignore' in str(x.message) for x in w):
        sys.exit('saving Feusz-only features as .vsz gave no warning')
    saved.append(target)

    env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    failures = []
    skipped = []
    for path in saved:
        why, text = export(args, env, path)
        original = path.replace('.feusz-saved.vsz', '.vsz')
        if (why and original != path and os.path.exists(original) and
                export(args, env, original)[0]):
            # (Veusz fails on the document as Veusz saved it too, e.g. a
            # data file not kept in the repository: nothing to compare)
            print('skip %s: Veusz cannot export the original either' %
                  os.path.basename(path))
            skipped.append(os.path.basename(path))
            continue
        print('%s %s' % ('FAIL' if why else 'ok  ', os.path.basename(path)))
        if why:
            failures.append(os.path.basename(path))
            print(text[-3000:])
            if len(failures) <= 5:  # (GitHub shows 10 a step)
                annotate(os.path.basename(path), why, text)
    print('%d documents, %d failed, %d skipped' % (len(saved), len(failures), len(skipped)))
    if len(skipped) > len(saved) // 2:
        failures.append('(more skipped than checked: is Veusz working?)')
    if failures:
        annotate('%d of %d documents' % (len(failures), len(saved)), 'see the log',
                 ', '.join(failures))
    sys.exit(1 if failures else 0)

if __name__ == '__main__':
    main()
