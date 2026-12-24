#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check an installed Feusz (plan §11): run it from the command line to
export documents, with an environment that has no Python or Qt of the
build's, and check that it used the Python installed with it.

    python -I tools/packaging/smoke_test.py FEUSZ OUTDIR

FEUSZ is the installed program (feusz.exe, feusz.app/Contents/MacOS/feusz,
or an AppImage); OUTDIR receives the exported files.
"""

import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
EXAMPLES = ROOT / "tests" / "data" / "golden"

# a document that is a Python program (run only with --unsafe-mode):
# it writes where its Python and numpy are
PROBE = """import os, sys, numpy
licences = [os.path.join(d, 'LICENSE.txt') for d in (sys.base_prefix, os.path.dirname(os.__file__))]
open(%r, 'w').write(sys.base_prefix + chr(10) + numpy.__file__ + chr(10)
                    + str(any(os.path.isfile(f) for f in licences)))
SetData('x', numpy.linspace(0, 1, 5))
To(Add('page'))
To(Add('graph'))
Add('xy', xData='x', yData='x')
"""


def environment():
    env = dict(os.environ)
    for name in ("PYTHONHOME", "PYTHONPATH", "FEUSZ_PYTHONHOME", "QT_PLUGIN_PATH",
                 "QML2_IMPORT_PATH", "VIRTUAL_ENV"):
        env.pop(name, None)
    if os.name == "nt":
        # (Windows finds DLLs on PATH: keep only Windows' own folders)
        system = os.environ.get("SystemRoot", r"C:\Windows")
        env["PATH"] = os.pathsep.join([os.path.join(system, "System32"), system])
    if sys.platform.startswith("linux"):
        # (CI machines have no display; the AppImage includes the offscreen
        # platform for this. Windows and macOS export without a window.)
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
    else:
        env.pop("QT_QPA_PLATFORM", None)
    env["APPIMAGE_EXTRACT_AND_RUN"] = "1"  # (no FUSE on CI machines)
    return env


def run(feusz, args):
    print("$ feusz " + " ".join(args), flush=True)
    r = subprocess.run([str(feusz)] + args, env=environment(), capture_output=True, text=True,
                       timeout=600)
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.stderr.strip():
        print(r.stderr.strip())
    return r.returncode


def check_series(feusz, out):
    source = out / "series.fsz"
    source.write_text("""SetData('x',[0.0,1.0])
SetData('y',[0.0,1.0])
Add('page')
To('page1')
Add('graph')
To('graph1')
Add('xy')
To('xy1')
Set('xData','x')
Set('yData','y')
Set('PlotLine/color','#13579b')
""", encoding="utf-8")
    target = out / "series.svg"
    target.unlink(missing_ok=True)
    code = run(feusz, ["--export-option", "strict=True", "--export", str(target), str(source)])
    return (code == 0 and target.is_file()
            and 'stroke="#13579b"' in target.read_text(encoding="utf-8").lower())


def check_ole_server(server):
    """The OLE server starts (its DLLs are in the package) and waits for
    requests. Nothing is registered."""
    if not server.is_file():
        return False
    import ctypes
    # (a missing DLL ends the program at once, without a dialog to answer)
    SEM_FAILCRITICALERRORS = 1
    old = ctypes.windll.kernel32.SetErrorMode(SEM_FAILCRITICALERRORS)
    try:
        process = subprocess.Popen([str(server), "-Embedding"], env=environment())
    finally:
        ctypes.windll.kernel32.SetErrorMode(old)
    try:
        print("  feusz_ole ended with %#x" % (process.wait(timeout=5) & 0xffffffff))
        return False
    except subprocess.TimeoutExpired:
        return True
    finally:
        process.kill()
        process.wait()


def main():
    feusz = pathlib.Path(sys.argv[1]).resolve()
    out = pathlib.Path(sys.argv[2]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    failures = []

    def check(ok, what):
        print(("ok    " if ok else "FAIL  ") + what, flush=True)
        if not ok:
            failures.append(what)

    expected = os.environ.get("FEUSZ_APPLICATION_VERSION")
    if expected:
        version = subprocess.run([str(feusz), "--version"], env=environment(),
                                 capture_output=True, text=True, timeout=60, check=True)
        check(version.stdout.strip() == f"Feusz {expected}",
              f"expected Feusz {expected}, got {version.stdout.strip()!r}")
    if os.name == "nt":
        check(check_ole_server(feusz.with_name("feusz_ole.exe")), "feusz_ole starts")
    check(check_series(feusz, out), "SVG contains the XY series stroke")
    for name, ext in (("barplots", "pdf"), ("3d_surface", "png"), ("contour_labels", "svg")):
        target = out / (name + "." + ext)
        target.unlink(missing_ok=True)
        code = run(feusz, ["--export", str(target), str(EXAMPLES / (name + ".vsz"))])
        check(code == 0 and target.is_file() and target.stat().st_size > 1000,
              "%s exported as %s" % (name, ext))
    # Qt Image Formats' plugins are in the package
    for ext, magic in (("tiff", (b"II*\0", b"MM\0*")), ("webp", (b"RIFF",))):
        target = out / ("sin." + ext)
        target.unlink(missing_ok=True)
        code = run(feusz, ["--export", str(target), str(EXAMPLES / "sin.vsz")])
        check(code == 0 and target.is_file() and target.read_bytes()[:4] in magic,
              "sin exported as " + ext)
    # a document that is a Python program is refused without --unsafe-mode
    target = out / "mandelbrot.png"
    target.unlink(missing_ok=True)
    code = run(feusz, ["--export", str(target), str(EXAMPLES / "mandelbrot.vsz")])
    check(code != 0 and not target.exists(), "a Python program needs --unsafe-mode")
    code = run(feusz, ["--unsafe-mode", "--export", str(target), str(EXAMPLES / "mandelbrot.vsz")])
    check(code == 0 and target.is_file(), "mandelbrot (a Python program) exported")

    # the Python and numpy installed with Feusz, not the build's
    report = out / "python.txt"
    report.unlink(missing_ok=True)
    probe = out / "probe.vsz"
    image = out / "probe.png"
    image.unlink(missing_ok=True)
    probe.write_text(PROBE % str(report), encoding="utf-8")
    code = run(feusz, ["--unsafe-mode", "--export", str(image), str(probe)])
    lines = report.read_text(encoding="utf-8").splitlines() if report.is_file() else []
    print("\n".join("  " + line for line in lines))
    check(code == 0 and len(lines) == 3 and image.is_file() and image.stat().st_size > 0,
          "the probe ran and exported a plot")
    if len(lines) == 3:
        home = pathlib.PurePath(lines[0])
        build = pathlib.Path(sys.base_prefix).resolve()
        check(home.name == "python" and pathlib.Path(lines[0]).resolve() != build,
              "Feusz used its own Python (%s)" % home)
        check(pathlib.PurePath(lines[1]).is_relative_to(home), "and its own numpy")
        check(lines[2] == "True", "Python's licence is with it")

    if failures:
        print("%d check(s) failed" % len(failures))
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
