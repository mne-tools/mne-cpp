#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Count TODO/FIXME/HACK markers and commented-out code per area so they can only fall (T12.1).
"""Open TODOs and commented-out code per area (v3.0.0 TASK 12, T12.1).

For every C++ source (``.h``, ``.hpp``, ``.cpp``, ``.cc``, ``.cxx``, ``.c``) under ``src`` it counts

* ``markers``      comment lines with a ``TODO``, ``FIXME`` or ``HACK`` marker (upper case, whole word),
* ``code_lines``   full-line comment lines that look like code: the text ends in ``;``, ``{`` or ``}``, or starts
                   with a control statement (``if (``, ``for (``, ``while (``, ``switch (``, ``catch (``,
                   ``else``, ``do {``, ``try {``, ``case ...:``),
* ``code_blocks``  runs of consecutive such lines.

Areas are each library (``src/libs/mne/<lib>``) and the top-level directories ``src/apps``, ``src/tools``,
``src/examples`` and ``src/tests``. ``src/3rdparty`` is never read; generated files are skipped. Documentation is
not code: Doxygen blocks (``/** ... */``, ``/*! ... */``), ``///`` and ``//!`` lines (including snippet markers
``//! [name]``), ``@code ... @endcode`` sections, ``//===`` banners and license headers do not count as
commented-out code (a marker in them still counts).

The policy keeps a ceiling per area and metric; ``--ceilings`` fails when one is exceeded, so the counts may only
fall. An area without an entry has ceilings of 0, so a renamed library moves its entry. ``--update`` lowers the
ceilings to today's counts and never raises one.

Usage
-----
    python3 scripts/quality/check_dead_code.py                 # table per area
    python3 scripts/quality/check_dead_code.py --ceilings      # CI: fail above a ceiling
    python3 scripts/quality/check_dead_code.py --update        # lower ceilings after a clean-up
    python3 scripts/quality/check_dead_code.py --list src/libs/mne/fiff   # every finding of an area
    python3 scripts/quality/check_dead_code.py --print-ceilings           # today's counts as JSON

Exit codes
----------
    0   report printed, ceilings met or updated
    1   a count is above its ceiling
    2   unreadable policy
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
POLICY_FILE = Path(__file__).resolve().parent / "dead_code_policy.json"
EXTENSIONS = {".h", ".hpp", ".cpp", ".cc", ".cxx", ".c"}
METRICS = ("markers", "code_lines", "code_blocks")

_MARKER = re.compile(r"\b(?:TODO|FIXME|HACK)\b", re.IGNORECASE)
_CONTROL = re.compile(
    r"^(?:(?:if|for|while|switch|catch)\s*\(|else\b\s*(?:\{|if\b|$)|do\s*(?:\{|$)|try\s*(?:\{|$)"
    r"|case\s+[^:]+:\s*(?:\{)?$|default\s*:\s*$)")
_DECORATION = set("=-*/#~+_<>|. \t")
_LICENSE = re.compile(r"Copyright|SPDX-License-Identifier|@file\b|\\file\b|Redistribution and use", re.IGNORECASE)
_CODE_START = re.compile(r"[@\\]code\b")
_CODE_END = re.compile(r"[@\\]endcode\b")


@dataclass
class Comment:
    """One comment of a file: ``//`` (kind ``line``) or ``/* */`` (kind ``block``), split into lines."""

    kind: str
    line: int
    full_line: bool
    lines: list[str]


@dataclass
class FileFindings:
    markers: list[int] = field(default_factory=list)
    code_lines: list[int] = field(default_factory=list)

    @property
    def code_blocks(self) -> int:
        return sum(1 for i, line in enumerate(self.code_lines) if i == 0 or self.code_lines[i - 1] != line - 1)


def _raw_string_end(text: str, i: int) -> int | None:
    """End index of a raw string literal starting with ``R"`` at ``i``, or None if this is no raw string."""
    j = i
    while j > 0 and (text[j - 1].isalnum() or text[j - 1] == "_"):
        j -= 1
    if text[j:i] not in ("", "u8", "u", "U", "L"):
        return None
    match = re.match(r'R"([^()\\\s]{0,16})\(', text[i:i + 20])
    if not match:
        return None
    end = text.find(")" + match.group(1) + '"', i + match.end())
    return len(text) if end < 0 else end + len(match.group(1)) + 2


def comments(text: str) -> list[Comment]:
    """Every comment of a C++ source; string, character and raw string literals are skipped."""
    found: list[Comment] = []
    i, n, line, line_start = 0, len(text), 1, True
    while i < n:
        c = text[i]
        if c == "\n":
            line, line_start, i = line + 1, True, i + 1
            continue
        if c == "/" and text.startswith("//", i):
            end = text.find("\n", i)
            end = n if end < 0 else end
            found.append(Comment("line", line, line_start, [text[i:end]]))
            i = end
            continue
        if c == "/" and text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            body = text[i:end]
            found.append(Comment("block", line, line_start, body.split("\n")))
            line += body.count("\n")
            line_start, i = False, end
            continue
        if c == "R" and text.startswith('R"', i):
            end = _raw_string_end(text, i)
            if end is not None:
                line += text.count("\n", i, end)
                line_start, i = False, end
                continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            line_start, i = False, j + 1 if j < n and text[j] == c else j
            continue
        if not c.isspace():
            line_start = False
        i += 1
    return found


def looks_like_code(content: str) -> bool:
    """The lexical estimate of TASK 12: ends in ``;``, ``{`` or ``}`` or starts with a control statement."""
    if not content or set(content) <= _DECORATION:
        return False
    return content.endswith((";", "{", "}")) or bool(_CONTROL.match(content))


def scan_text(text: str) -> FileFindings:
    findings = FileFindings()
    in_code_section = False
    for comment in comments(text):
        first = comment.lines[0]
        if comment.kind == "line":
            doc = first.startswith(("///", "//!"))
            contents = [first[2:].strip()]
        else:
            doc = (first.startswith(("/**", "/*!")) and not first.startswith("/**/")) or bool(
                _LICENSE.search("\n".join(comment.lines)))
            contents = []
            for k, raw in enumerate(comment.lines):
                body = raw[2:] if k == 0 else raw
                if k == len(comment.lines) - 1 and body.rstrip().endswith("*/"):
                    body = body.rstrip()[:-2]
                contents.append(body.strip().lstrip("*").strip())
        for k, content in enumerate(contents):
            number = comment.line + k
            if _MARKER.search(content):
                findings.markers.append(number)
            if comment.kind == "line" and not doc:
                if _CODE_START.search(content):
                    in_code_section = True
                    continue
                if in_code_section:
                    in_code_section = not _CODE_END.search(content)
                    continue
            if doc or not (comment.full_line or k > 0):
                continue
            if looks_like_code(content):
                findings.code_lines.append(number)
    return findings


def load_policy(path: Path) -> dict[str, Any]:
    policy = json.loads(path.read_text(encoding="utf-8"))
    if "ceilings" not in policy:
        raise ValueError(f"{path}: missing 'ceilings'")
    return policy


def area_of(relative: str, policy: dict[str, Any]) -> str:
    """``src/libs/mne/<lib>`` for a library, else the first directory under the scan root."""
    parts = relative.split("/")
    for prefix in policy.get("split_areas", []):
        depth = len(prefix.split("/"))
        if relative.startswith(prefix.rstrip("/") + "/") and len(parts) > depth + 1:
            return "/".join(parts[:depth + 1])
    root_depth = len(policy.get("scan_root", "src").split("/"))
    return "/".join(parts[:root_depth + 1]) if len(parts) > root_depth + 1 else "/".join(parts[:root_depth])


def source_files(repo_root: Path, policy: dict[str, Any]) -> list[str]:
    """Repository-relative sources under the scan root; skipped directories are never entered."""
    skip_dirs = {name for name in policy.get("skip_dirs", {}) if not name.startswith("$")}
    skip_files = [re.compile(p) for p in policy.get("skip_files", {}) if not p.startswith("$")]
    scan_root = repo_root / policy.get("scan_root", "src")
    result = []
    for directory, subdirs, files in os.walk(scan_root):
        subdirs[:] = sorted(d for d in subdirs if d not in skip_dirs and not d.endswith("_autogen"))
        for name in files:
            if Path(name).suffix in EXTENSIONS and not any(p.search(name) for p in skip_files):
                result.append((Path(directory) / name).relative_to(repo_root).as_posix())
    return sorted(result)


def scan(repo_root: Path, policy: dict[str, Any]) -> dict[str, dict[str, FileFindings]]:
    """area -> file -> findings, for files with at least one finding."""
    areas: dict[str, dict[str, FileFindings]] = {}
    for relative in source_files(repo_root, policy):
        text = (repo_root / relative).read_text(encoding="utf-8", errors="replace")
        findings = scan_text(text)
        area = areas.setdefault(area_of(relative, policy), {})
        if findings.markers or findings.code_lines:
            area[relative] = findings
    return dict(sorted(areas.items()))


def counts(areas: dict[str, dict[str, FileFindings]]) -> dict[str, dict[str, int]]:
    return {area: {"markers": sum(len(f.markers) for f in files.values()),
                   "code_lines": sum(len(f.code_lines) for f in files.values()),
                   "code_blocks": sum(f.code_blocks for f in files.values())}
            for area, files in areas.items()}


def _ceilings(policy: dict[str, Any]) -> dict[str, dict[str, int]]:
    return {area: limits for area, limits in policy["ceilings"].items() if not area.startswith("$")}


def check_ceilings(measured: dict[str, dict[str, int]], policy: dict[str, Any]) -> tuple[list[str], list[str]]:
    """(failures, hints): a count above its ceiling fails; one below it asks for the ceiling to be lowered."""
    ceilings = _ceilings(policy)
    failures, hints = [], []
    for area in sorted(set(measured) | set(ceilings)):
        values = measured.get(area, dict.fromkeys(METRICS, 0))
        limits = ceilings.get(area, {})
        for metric in METRICS:
            value, limit = values[metric], int(limits.get(metric, 0))
            if value > limit:
                where = "" if area in ceilings else " (no ceiling: a new or renamed area starts at 0)"
                failures.append(f"{area}: {metric} {value} > ceiling {limit}{where}")
            elif value < limit:
                hints.append(f"{area}: {metric} fell to {value} (ceiling {limit}); lower it with --update")
    return failures, hints


def lowered_ceilings(measured: dict[str, dict[str, int]], policy: dict[str, Any]) -> dict[str, Any]:
    """The policy's ceilings lowered to today's counts; never raised, and no area is added."""
    updated: dict[str, Any] = {}
    for area, limits in policy["ceilings"].items():
        if area.startswith("$"):
            updated[area] = limits
            continue
        values = measured.get(area, dict.fromkeys(METRICS, 0))
        updated[area] = {metric: min(int(limits.get(metric, 0)), values[metric]) for metric in METRICS}
    return updated


def render_table(measured: dict[str, dict[str, int]], policy: dict[str, Any]) -> str:
    ceilings = _ceilings(policy)
    width = max([len("Area")] + [len(area) for area in measured])
    lines = [f"{'Area':<{width}}  {'TODO/FIXME/HACK':>15}  {'code lines':>10}  {'code blocks':>11}  ceilings",
             "-" * (width + 52)]
    for area, values in measured.items():
        limit = ceilings.get(area)
        limits = "/".join(str(limit.get(m, 0)) for m in METRICS) if limit else "none"
        lines.append(f"{area:<{width}}  {values['markers']:>15}  {values['code_lines']:>10}  "
                     f"{values['code_blocks']:>11}  {limits}")
    totals = {m: sum(v[m] for v in measured.values()) for m in METRICS}
    lines += ["-" * (width + 52), f"{'total':<{width}}  {totals['markers']:>15}  {totals['code_lines']:>10}  "
                                  f"{totals['code_blocks']:>11}"]
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ceilings", action="store_true", help="fail if an area exceeds its policy ceiling")
    parser.add_argument("--update", action="store_true", help="lower the policy ceilings to today's counts")
    parser.add_argument("--print-ceilings", action="store_true", help="print today's counts as policy JSON")
    parser.add_argument("--list", nargs="?", const="", metavar="AREA", help="print every finding (of one area)")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help=argparse.SUPPRESS)
    parser.add_argument("--policy", type=Path, default=POLICY_FILE, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)

    try:
        policy = load_policy(args.policy)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    areas = scan(args.root, policy)
    measured = counts(areas)

    if args.list is not None:
        for area, files in areas.items():
            if args.list and area != args.list.rstrip("/"):
                continue
            for path, findings in files.items():
                for number in findings.markers:
                    print(f"{path}:{number}: marker")
                for number in findings.code_lines:
                    print(f"{path}:{number}: commented-out code")
        return 0
    if args.print_ceilings:
        print(json.dumps(measured, indent=2))
        return 0
    if args.update:
        policy["ceilings"] = lowered_ceilings(measured, policy)
        args.policy.write_text(json.dumps(policy, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"updated {args.policy}")
        return 0

    print(render_table(measured, policy))
    if not args.ceilings:
        return 0
    failures, hints = check_ceilings(measured, policy)
    for hint in hints:
        print(f"NOTE {hint}")
    for failure in failures:
        print(f"ERROR {failure}")
    print("OK: no area has more TODOs or commented-out code than its ceiling." if not failures
          else f"{len(failures)} over ceiling")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
