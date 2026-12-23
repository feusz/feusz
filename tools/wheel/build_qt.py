# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the Qt the feusz wheel bundles: Qt's qtbase, qtsvg and
qtimageformats (TIFF and WebP) with a library infix (owner's decision), so that its libraries (Qt6Core_feusz.dll,
libQt6Core_feusz.so.6, ...) never meet the Qt of PyQt or PySide when both
are imported into one Python.

    python tools/wheel/build_qt.py <work dir> [--version 6.9.1] [--jobs N]

Downloads the sources from download.qt.io (checked against the SHA-256
published beside them), then configures, builds and installs them into
<work dir>/<version> with CMake and Ninja; run it where a C++ compiler is
set up (on Windows, a Visual Studio developer prompt). Then build the
wheel against that Qt (CMAKE_PREFIX_PATH), with
-DFEUSZ_WHEEL_REQUIRE_QT_INFIX=ON.
"""

import argparse
import hashlib
import os
import subprocess
import sys
import tarfile
import urllib.request

INFIX = "_feusz"
MODULES = ["qtbase", "qtsvg", "qtimageformats"]
BASE_OPTIONS = [
    "-DQT_BUILD_TESTS=OFF",
    "-DQT_BUILD_EXAMPLES=OFF",
    "-DFEATURE_sql=OFF",
]
# (the libtiff and libwebp in Qt's sources, not ones the machine has)
IMAGE_FORMATS_OPTIONS = [
    "-DFEATURE_system_tiff=OFF",
    "-DFEATURE_system_webp=OFF",
]


def fetch(url, path):
    if not os.path.exists(path):
        print("downloading", url, flush=True)
        urllib.request.urlretrieve(url, path)
    with urllib.request.urlopen(url + ".sha256") as f:
        expected = f.read().decode().split()[0]
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    if h.hexdigest() != expected:
        os.remove(path)
        sys.exit(f"{path}: SHA-256 mismatch")


def run(*args):
    print("+", " ".join(args), flush=True)
    subprocess.run(args, check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("work")
    ap.add_argument("--version", default="6.9.1")
    ap.add_argument("--jobs", type=int)
    a = ap.parse_args()
    work = os.path.abspath(a.work)
    prefix = os.path.join(work, a.version)
    os.makedirs(work, exist_ok=True)
    series = ".".join(a.version.split(".")[:2])
    build = ["cmake", "--build"]
    jobs = ["--parallel", str(a.jobs)] if a.jobs else []
    for module in MODULES:
        name = f"{module}-everywhere-src-{a.version}"
        archive = os.path.join(work, name + ".tar.xz")
        fetch(f"https://download.qt.io/archive/qt/{series}/{a.version}/submodules/"
              f"{name}.tar.xz", archive)
        source = os.path.join(work, name)
        if not os.path.isdir(source):
            with tarfile.open(archive) as t:
                t.extractall(work, filter="data")
        binary = os.path.join(work, "build-" + module)
        options = [f"-DCMAKE_INSTALL_PREFIX={prefix}"]
        if module == "qtbase":
            options += [f"-DQT_LIBINFIX={INFIX}"] + BASE_OPTIONS
        else:
            options += [f"-DCMAKE_PREFIX_PATH={prefix}", "-DQT_BUILD_TESTS=OFF",
                        "-DQT_BUILD_EXAMPLES=OFF"]
        if module == "qtimageformats":
            options += IMAGE_FORMATS_OPTIONS
        run("cmake", "-G", "Ninja", "-S", source, "-B", binary,
            "-DCMAKE_BUILD_TYPE=Release", *options)
        run(*build, binary, *jobs)
        run("cmake", "--install", binary)
    print("Qt installed in", prefix)


if __name__ == "__main__":
    main()
