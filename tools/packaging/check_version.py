#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate release metadata and pass the application version to the package tests."""

import json
import os
from pathlib import Path
import sys
import tomllib


def check_version(cache, tag, project, manifest):
    """The versions in CMakeLists.txt, pyproject.toml and vcpkg.json must be
    the same, and that of the tag if there is one.

    >>> cache = "CMAKE_PROJECT_VERSION:STATIC=1.2.3"
    >>> wheel = 'project.version = "1.2.3"'
    >>> vcpkg = '{"version-semver": "1.2.3"}'
    >>> check_version(cache, "v1.2.3", wheel, vcpkg)
    '1.2.3'
    >>> check_version(cache, None, wheel, vcpkg)
    '1.2.3'
    >>> check_version(cache, "v1.2.4", wheel, vcpkg)
    Traceback (most recent call last):
        ...
    ValueError: Tag 'v1.2.4' does not match application version 1.2.3
    >>> check_version(cache, None, 'project.version = "1.2.2"', vcpkg)
    Traceback (most recent call last):
        ...
    ValueError: pyproject.toml has version 1.2.2, the application 1.2.3
    >>> check_version(cache, None, wheel, '{"version-semver": "1.2.2"}')
    Traceback (most recent call last):
        ...
    ValueError: vcpkg.json has version 1.2.2, the application 1.2.3
    """
    prefix = "CMAKE_PROJECT_VERSION:STATIC="
    version = next((line.removeprefix(prefix) for line in cache.splitlines()
                    if line.startswith(prefix)), "")
    if not version:
        raise ValueError("Missing CMake project version")
    for name, other in (("pyproject.toml", tomllib.loads(project)["project"]["version"]),
                        ("vcpkg.json", json.loads(manifest)["version-semver"])):
        if other != version:
            raise ValueError(f"{name} has version {other}, the application {version}")
    if tag is not None and tag != "v" + version:
        raise ValueError(f"Tag {tag!r} does not match application version {version}")
    return version


if __name__ == "__main__":
    tag = os.environ["GITHUB_REF_NAME"] if os.environ.get("GITHUB_REF_TYPE") == "tag" else None
    version = check_version(Path(sys.argv[1]).read_text(encoding="utf-8"), tag,
                            Path("pyproject.toml").read_text(encoding="utf-8"),
                            Path("vcpkg.json").read_text(encoding="utf-8"))
    print(f"FEUSZ_APPLICATION_VERSION={version}")
