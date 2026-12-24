#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copy the Python running this script into DEST, as the Python Feusz
embeds when installed (plan §11, D17; cmake/FeuszPackaging.cmake runs it
with the Python Feusz was built with): its standard library and
extension modules, laid out as Python looks for them under its home
(Windows: Lib, DLLs; elsewhere: lib/pythonX.Y with lib-dynload), its
licence, and the packages documents use (numpy, with their licences),
without tests, IDLE, Tk and caches.

    python -I tools/packaging/bundle_python.py DEST [--python-version X.Y]
                                               [--package NAME ...]
"""

import argparse
import fnmatch
import importlib.metadata
import os
import pathlib
import shutil
import sys
import sysconfig

# never copied: tests, the IDE, Tk and what installs packages
SKIP_DIRS = {"__pycache__", "test", "tests", "idlelib", "tkinter", "turtledemo", "ensurepip",
             "lib2to3", "site-packages", "dist-packages"}
SKIP_FILES = ["*.pyc", "*.whl", "_tkinter*", "tcl*", "tk*", "turtle.py", "_test*", "*_test.*"]


def ignore(directory, names):
    out = []
    for name in names:
        path = os.path.join(directory, name)
        if os.path.isdir(path):
            if name in SKIP_DIRS or name.startswith("config-"):
                out.append(name)
        elif any(fnmatch.fnmatch(name, p) for p in SKIP_FILES):
            out.append(name)
    return out


def copy_package(name, dest_site):
    """The files of distribution `name`, with its .dist-info (which has its
    licences), and the folders of shared libraries pip puts beside it,
    such as numpy.libs."""
    dist = importlib.metadata.distribution(name)
    # (its own site-packages: some systems keep those with compiled modules
    # apart, in lib64)
    site = pathlib.Path(dist.locate_file(""))
    tops = set()
    for f in dist.files or []:
        top = pathlib.PurePath(f).parts[0]
        if top == "..":
            continue
        tops.add(top)
    tops |= {p.name for p in site.glob(name + ".libs")}
    for top in sorted(tops):
        source = site / top
        if source.is_dir():
            shutil.copytree(source, dest_site / top, ignore=ignore, dirs_exist_ok=True)
        elif source.is_file() and not ignore(str(site), [top]):
            shutil.copy2(source, dest_site / top)
    return sorted(tops)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("dest", type=pathlib.Path)
    parser.add_argument("--package", action="append", default=None,
                        help="a package to add (default: numpy)")
    parser.add_argument("--python-version",
                        help="X.Y: the Python Feusz was built with, which must run this")
    args = parser.parse_args()
    packages = args.package or ["numpy"]
    running = "%d.%d" % sys.version_info[:2]
    if args.python_version and args.python_version != running:
        print("error: Feusz was built with Python %s, not %s" % (args.python_version, running),
              file=sys.stderr)
        return 1

    stdlib = pathlib.Path(sysconfig.get_path("stdlib", vars={"installed_base": sys.base_prefix}))
    if os.name == "nt":
        lib = args.dest / "Lib"
        extra = [(pathlib.Path(sys.base_prefix) / "DLLs", args.dest / "DLLs")]
    else:
        lib = args.dest / "lib" / ("python%d.%d" % sys.version_info[:2])
        extra = []  # (lib-dynload is in the standard library's folder)
    print("Bundling Python %s from %s into %s" % (sys.version.split()[0], stdlib, args.dest))
    shutil.copytree(stdlib, lib, ignore=ignore, dirs_exist_ok=True)
    for source, dest in extra:
        if source.is_dir():
            shutil.copytree(source, dest, ignore=ignore, dirs_exist_ok=True)
    # Python's licence (on Windows beside the standard library, not in it)
    licence = pathlib.Path(sys.base_prefix) / "LICENSE.txt"
    if licence.is_file() and not (lib / "LICENSE.txt").is_file():
        shutil.copy2(licence, args.dest / "LICENSE.txt")
    dest_site = lib / "site-packages"
    dest_site.mkdir(parents=True, exist_ok=True)
    for name in packages:
        print("  %s: %s" % (name, ", ".join(copy_package(name, dest_site))))
    if not (lib / "os.py").is_file():
        print("error: no os.py in %s" % lib, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
