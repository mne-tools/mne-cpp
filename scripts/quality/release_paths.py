#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Release directory, requirements document and gate thresholds of the project version (T0.2).
"""Where the quality evidence of the version under development lives (T0.2).

The version is the one ``src/CMakeLists.txt`` declares (``MNE_CPP_VERSION_MAJOR``,
``_MINOR``, ``_PATCH``). Its evidence lives in ``doc/release/v<version>`` and its
release criteria in ``doc/dev-notes/v<version>-requirements.md``; the coverage
thresholds of the dashboard are read from the G2 table of that document, so the
document stays the only place that states them.

The released version (what the website offers as stable) is the newest dated
``## [X.Y.Z] - YYYY-MM-DD`` section of ``CHANGELOG.md``; between two releases it
is older than the project version.
"""

from __future__ import annotations

import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

# G2 row label -> scope key of the dashboard thresholds
_G2_SCOPES = {"Combined": "combined", "Libraries": "libraries", "Applications": "applications", "Tools": "tools"}


def project_version(repo_root: Path = REPO_ROOT) -> str:
    """The version declared in src/CMakeLists.txt, e.g. ``3.0.0``."""
    text = (repo_root / "src" / "CMakeLists.txt").read_text(encoding="utf-8")
    parts = []
    for part in ("MAJOR", "MINOR", "PATCH"):
        match = re.search(rf"^set\(MNE_CPP_VERSION_{part}\s+(\d+)\)", text, re.M)
        if not match:
            raise ValueError(f"src/CMakeLists.txt does not declare MNE_CPP_VERSION_{part}")
        parts.append(match.group(1))
    return ".".join(parts)


def release_dir(repo_root: Path = REPO_ROOT) -> Path:
    """``doc/release/v<version>`` of the project version."""
    return repo_root / "doc" / "release" / f"v{project_version(repo_root)}"


def requirements_doc(repo_root: Path = REPO_ROOT) -> Path:
    """``doc/dev-notes/v<version>-requirements.md`` of the project version."""
    return repo_root / "doc" / "dev-notes" / f"v{project_version(repo_root)}-requirements.md"


def released_version(repo_root: Path = REPO_ROOT) -> str:
    """The newest version with a dated section in CHANGELOG.md."""
    text = (repo_root / "CHANGELOG.md").read_text(encoding="utf-8")
    match = re.search(r"^## \[(\d+\.\d+\.\d+)\] - \d{4}-\d{2}-\d{2}\s*$", text, re.M)
    if not match:
        raise ValueError("CHANGELOG.md has no dated '## [X.Y.Z] - YYYY-MM-DD' section")
    return match.group(1)


def coverage_thresholds(requirements: str) -> dict[str, float]:
    """The v3-style G2 minimums of a requirements document.

    Reads the rows of the table under ``### G2`` whose last cell states
    ``>= <x>% line`` and optionally ``>= <y>% branch`` and returns
    ``coverage_line_<scope>`` and ``coverage_branch_<scope>`` keys.
    """
    section = re.search(r"^### G2\b.*?$(.*?)(?=^### |\Z)", requirements, re.M | re.S)
    if not section:
        raise ValueError("the requirements document has no '### G2' section")
    thresholds: dict[str, float] = {}
    for row in re.findall(r"^\|(.+)\|\s*$", section.group(1), re.M):
        cells = [cell.strip() for cell in row.split("|")]
        scope = next((key for label, key in _G2_SCOPES.items() if cells[0].startswith(label)), None)
        if scope is None:
            continue
        minimum = cells[-1]
        line = re.search(r">=\s*([\d.]+)%\s*line", minimum)
        branch = re.search(r">=\s*([\d.]+)%\s*branch", minimum)
        if not line:
            raise ValueError(f"G2 row '{cells[0]}' states no '>= x% line' minimum: {minimum}")
        thresholds[f"coverage_line_{scope}"] = float(line.group(1))
        if branch:
            thresholds[f"coverage_branch_{scope}"] = float(branch.group(1))
    missing = {f"coverage_line_{scope}" for scope in _G2_SCOPES.values()} - set(thresholds)
    if missing:
        raise ValueError(f"the G2 table lacks {', '.join(sorted(missing))}")
    return thresholds
