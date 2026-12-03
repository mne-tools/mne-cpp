#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    2.4.0
# @date     October, 2026
#
#
# @brief    The hand-written library overviews only name API that exists.
"""Every identifier in the first column of a ``doc/api_overviews/*.mdx`` table must occur in a header, and every
library has an overview.

These overviews become the API landing pages; they are hand-written and had listed classes
(``MlScaler``, ``MlPipeline``, ``RtFilter``, ...) that were never part of the library. Each library under
``src/libs/mne`` is a module of ``doc/api_registry.json`` with the page ``doc/api_overviews/<module>.mdx``
(purpose, access header, imported target, classes, example; T13.6).
"""

from __future__ import annotations

import json
import re
import subprocess
import sys
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(_REPO_ROOT / "scripts" / "quality"))
import check_headers  # noqa: E402
_FIRST_COLUMN = re.compile(r"^\|\s*`([A-Za-z_][A-Za-z0-9_:]*)`", re.MULTILINE)


def missing_names(repo_root: Path) -> list[str]:
    files = subprocess.run(["git", "ls-files", "src/libs/mne", "src/apps"], cwd=repo_root, check=True,
                           capture_output=True, text=True).stdout.split()
    headers = "\n".join((repo_root / f).read_text(encoding="utf-8", errors="replace")
                        for f in files if f.endswith((".h", ".hpp")))
    words = set(re.findall(r"\b[A-Za-z_][A-Za-z0-9_]*\b", headers))
    missing = []
    for overview in sorted((repo_root / "doc" / "api_overviews").glob("*.mdx")):
        for name in sorted(set(_FIRST_COLUMN.findall(overview.read_text(encoding="utf-8")))):
            if name.split("::")[-1] not in words:
                missing.append(f"{overview.name}: {name}")
    return missing


def pages_missing(repo_root: Path) -> list[str]:
    """Libraries without a registry module, an overview page, or its imported target, access header and example."""
    modules = json.loads((repo_root / "doc" / "api_registry.json").read_text(encoding="utf-8"))["modules"]
    missing = []
    for library in check_headers.discover_libraries(repo_root / "src" / "libs" / "mne").values():
        name = library.stem
        page = repo_root / "doc" / "api_overviews" / f"{name}.mdx"
        if name not in modules:
            missing.append(f"{name}: no module in doc/api_registry.json")
        if not page.is_file():
            missing.append(f"{name}: no {page.relative_to(repo_root).as_posix()}")
            continue
        text = page.read_text(encoding="utf-8")
        for wanted in (f"MNE-CPP::{name})", f"#include <{library.include_prefix}/{library.access_header}>"):
            if wanted not in text:
                missing.append(f"{name}: {page.name} lacks {wanted}")
        if text.count("```cpp") < 2:  # the access header, and an example
            missing.append(f"{name}: {page.name} has no example")
    return missing


class ApiOverviewTests(unittest.TestCase):
    def test_overviews_name_existing_api(self) -> None:
        self.assertEqual(missing_names(_REPO_ROOT), [])

    def test_every_library_has_an_overview(self) -> None:
        self.assertEqual(pages_missing(_REPO_ROOT), [])


if __name__ == "__main__":
    unittest.main()
