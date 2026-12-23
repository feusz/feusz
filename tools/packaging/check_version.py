#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate release metadata and pass the application version to the package tests."""

import os
from pathlib import Path
import sys
import tomllib


def check_version(cache, tag, project):
    """Tagged packages must agree with both published versions.

    >>> cache = "CMAKE_PROJECT_VERSION:STATIC=1.2.3"
    >>> wheel = 'project.version = "1.2.3"'
    >>> check_version(cache, "v1.2.3", wheel)
    '1.2.3'
    >>> check_version(cache, None, "")
    '1.2.3'
    >>> check_version(cache, "v1.2.4", wheel)
    Traceback (most recent call last):
        ...
    ValueError: Tag 'v1.2.4' does not match application version 1.2.3
    >>> check_version(cache, "v1.2.3", 'project.version = "1.2.2"')
    Traceback (most recent call last):
        ...
    ValueError: Wheel version 1.2.2 does not match application version 1.2.3
    """
    prefix = "CMAKE_PROJECT_VERSION:STATIC="
    version = next((line.removeprefix(prefix) for line in cache.splitlines()
                    if line.startswith(prefix)), "")
    if not version:
        raise ValueError("Missing CMake project version")
    if tag is not None:
        if tag != "v" + version:
            raise ValueError(f"Tag {tag!r} does not match application version {version}")
        wheel = tomllib.loads(project)["project"]["version"]
        if wheel != version:
            raise ValueError(f"Wheel version {wheel} does not match application version {version}")
    return version


if __name__ == "__main__":
    tag = os.environ["GITHUB_REF_NAME"] if os.environ.get("GITHUB_REF_TYPE") == "tag" else None
    version = check_version(Path(sys.argv[1]).read_text(encoding="utf-8"), tag,
                            Path("pyproject.toml").read_text(encoding="utf-8"))
    print(f"FEUSZ_APPLICATION_VERSION={version}")
