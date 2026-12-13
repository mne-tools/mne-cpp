#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fails when an image committed under doc/website/static is referenced by nothing.
"""Find the images committed under ``doc/website/static`` that nothing references.

An image is referenced when its file name appears in a tracked text file outside ``doc/website/static`` (a page, a
component, the sidebar, the site configuration, a script, a README) or in a tracked text file of the static folder
itself (an SVG or HTML page that embeds it). The change log, the development notes and the release reports only
describe images and do not count. Only committed images are checked: the screenshots ``mne_doc_shots`` renders into
``img/manual/auto`` and the figures of the examples' run in ``img/examples`` are generated in CI and not versioned.

Usage
-----
    python3 scripts/quality/check_static_images.py           # exit 1 and list them if an image is unreferenced

Exit codes
----------
    0   every committed image is referenced
    1   an image is referenced by nothing
    2   the repository cannot be listed
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path, PurePosixPath

REPO_ROOT = Path(__file__).resolve().parents[2]
STATIC = "doc/website/static/"
IMAGE_SUFFIXES = {".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp", ".ico", ".bmp", ".avif"}
# Files that describe images without using them
NOT_REFERRERS = ("CHANGELOG.md", "doc/dev-notes/", "doc/release/", "src/3rdparty/")
MAX_TEXT_BYTES = 8 * 1024 * 1024


def tracked_files(root: Path) -> list[str]:
    """The files of the repository at @p root that git tracks, as POSIX paths relative to it."""
    out = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], capture_output=True, check=True)
    return [name for name in out.stdout.decode("utf-8").split("\0") if name]


def read_text(path: Path) -> str | None:
    """The content of @p path, or None for binary and very large files."""
    try:
        if path.stat().st_size > MAX_TEXT_BYTES:
            return None
        data = path.read_bytes()
    except OSError:
        return None
    if b"\0" in data[:8192]:
        return None
    return data.decode("utf-8", errors="replace")


def unreferenced_images(root: Path, files: list[str]) -> list[str]:
    """The images below doc/website/static among @p files whose name no referring file of @p files contains."""
    images = [f for f in files if f.startswith(STATIC) and PurePosixPath(f).suffix.lower() in IMAGE_SUFFIXES]
    texts: list[str] = []
    for name in files:
        if name.startswith(NOT_REFERRERS) or PurePosixPath(name).suffix.lower() in IMAGE_SUFFIXES - {".svg"}:
            continue
        content = read_text(root / name)
        if content is not None:
            texts.append(content)
    corpus = "\n".join(texts)
    # Every file name with an image suffix in the texts, whole: logo.svg is no reference to mne_logo.svg
    suffixes = "|".join(re.escape(s[1:]) for s in sorted(IMAGE_SUFFIXES))
    named = set(re.findall(r"[\w.-]+\.(?:" + suffixes + r")(?![\w])", corpus, flags=re.IGNORECASE))
    missing = []
    for image in images:
        name = PurePosixPath(image).name
        if name in named:
            continue
        if re.fullmatch(r"[\w.-]+", name) or not re.search(r"(?<![\w.-])" + re.escape(name), corpus):
            missing.append(image)
    return missing


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--root", default=str(REPO_ROOT), help="root of the repository")
    args = parser.parse_args(argv)
    root = Path(args.root)
    try:
        files = tracked_files(root)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f"error: cannot list the files of {root}: {error}", file=sys.stderr)
        return 2
    missing = unreferenced_images(root, files)
    for image in missing:
        print(f"{image}: referenced by no page, component, configuration or script; remove it or use it",
              file=sys.stderr)
    if missing:
        return 1
    print(f"OK: every image committed under {STATIC} is referenced.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
