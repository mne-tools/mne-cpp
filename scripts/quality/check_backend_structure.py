#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fail when a backend of mne_viz holds anything but a host, a GPUFrame renderer and host services.
"""Check that the backends of mne_viz are symmetric and thin (D44, T18.8).

Each backend under ``src/libs/mne/viz/backends/<name>`` consists of the same parts, one directory each:

``host/``       the WorkbenchHost and RenderSurface implementation: windows, input, run loop
``renderer/``   the GPUFrame renderer (QRhi in viz_qt, the SDL3 GPU API in viz_sdl)
``services/``   the host services: dialogs, clipboard, input methods, pointer shapes, theme, settings

plus the files the policy lists at its top level (``CMakeLists.txt``, the access and export headers). Everything a
view computes or draws is in ``mne_viz``. ``scripts/quality/backend_structure_policy.json`` lists, per backend, the
legacy files that are still there and the package that retires them (viz_qt: the Qt-only 3-D stack and the QWidget
forms and views); the list may only shrink: a file that is not in a part, not a top-level file and not listed fails,
and a listed file that no longer exists fails until it is removed from the list (``--update`` removes such entries,
it never adds one). viz_sdl has no legacy files.

Usage
-----
    python3 scripts/quality/check_backend_structure.py            # check, exit 1 on a violation
    python3 scripts/quality/check_backend_structure.py --update   # drop legacy entries whose files are gone

Exit codes
----------
    0   every backend holds only its parts, its top-level files and its listed legacy files
    1   a violation (each is listed)
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
POLICY_FILE = Path(__file__).resolve().parent / "backend_structure_policy.json"


def load_policy(path: Path) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def legacy_files(entry: dict[str, Any]) -> dict[str, str]:
    """The legacy files of a backend, each with the group (retiring package) it belongs to."""
    files: dict[str, str] = {}
    for group, names in entry.get("legacy", {}).items():
        if group.startswith("$"):
            continue
        for name in names:
            files[name] = group
    return files


def check(repo_root: Path, policy: dict[str, Any]) -> tuple[list[str], dict[str, dict[str, int]]]:
    """The violations, and per backend the number of files in each part and of legacy files."""
    backends_dir = repo_root / policy["backends_dir"]
    parts = policy["parts"]
    backends = {name: entry for name, entry in policy["backends"].items() if not name.startswith("$")}
    failures: list[str] = []
    counts: dict[str, dict[str, int]] = {}
    present = sorted(path.name for path in backends_dir.iterdir() if path.is_dir()) if backends_dir.is_dir() else []
    for name in present:
        if name not in backends:
            failures.append(f"{policy['backends_dir']}/{name}: a backend the policy does not list; add it with its parts")
    for name, entry in sorted(backends.items()):
        root = backends_dir / name
        where = f"{policy['backends_dir']}/{name}"
        if not root.is_dir():
            failures.append(f"{where}: listed in the policy but missing")
            continue
        legacy = legacy_files(entry)
        top_level = set(entry.get("files", []))
        count = {part: 0 for part in parts} | {"legacy": 0}
        for path in sorted(p for p in root.rglob("*") if p.is_file()):
            relative = path.relative_to(root).as_posix()
            first = relative.split("/", 1)[0]
            if "/" in relative and first in parts:
                count[first] += 1
            elif relative in top_level:
                continue
            elif relative in legacy:
                count["legacy"] += 1
            else:
                failures.append(f"{where}/{relative}: not part of the host, the renderer or the services; "
                                f"a backend holds {', '.join(f'{p}/' for p in parts)} and {', '.join(sorted(top_level))} only")
        for part in parts:
            if count[part] == 0:
                failures.append(f"{where}/{part}/: missing or empty; every backend has a {part}")
        for relative in sorted(top_level):
            if not (root / relative).is_file():
                failures.append(f"{where}/{relative}: a top-level file the policy lists is missing")
        for relative, group in sorted(legacy.items()):
            if not (root / relative).is_file():
                failures.append(f"{where}/{relative}: gone, remove it from the legacy files ({group}) of "
                                f"{POLICY_FILE.name} (or run --update)")
        counts[name] = count
    return failures, counts


def update(repo_root: Path, policy: dict[str, Any]) -> int:
    """Drops the legacy entries whose files are gone; returns how many."""
    backends_dir = repo_root / policy["backends_dir"]
    dropped = 0
    for name, entry in policy["backends"].items():
        if name.startswith("$"):
            continue
        for group, names in entry.get("legacy", {}).items():
            if group.startswith("$"):
                continue
            kept = [n for n in names if (backends_dir / name / n).is_file()]
            dropped += len(names) - len(kept)
            entry["legacy"][group] = kept
        entry["legacy"] = {group: names for group, names in entry.get("legacy", {}).items() if group.startswith("$") or names}
    return dropped


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check that each backend of mne_viz is a host, a renderer and services.")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root (default: this checkout)")
    parser.add_argument("--policy", type=Path, default=POLICY_FILE, help="path to backend_structure_policy.json")
    parser.add_argument("--update", action="store_true", help="drop legacy entries whose files are gone")
    args = parser.parse_args(argv)
    policy = load_policy(args.policy)
    if args.update:
        dropped = update(args.root, policy)
        args.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
        print(f"dropped {dropped} legacy entr{'y' if dropped == 1 else 'ies'} from {args.policy.name}")
    failures, counts = check(args.root, policy)
    print("Backends of mne_viz (files per part; legacy files that are still to be retired)")
    for name, count in counts.items():
        print(f"  {name:6} " + ", ".join(f"{part} {value}" for part, value in count.items()))
    if failures:
        print()
        for failure in failures:
            print(f"FAIL {failure}")
        print(f"{len(failures)} violation(s)")
        return 1
    print("OK: every backend is a host, a renderer and host services.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
