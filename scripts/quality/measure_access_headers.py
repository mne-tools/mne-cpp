#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Cost of each access header: preprocessed lines (ratchet) and parse time (information) (T11.3).
"""Measure what including each access header ``<mne/<lib>/<lib>.h>`` costs.

For every library with an access header, the script takes the compile flags of one of the
library's own sources from ``compile_commands.json`` (without its precompiled header; for a
backend the build leaves out, those of the library it extends) and preprocesses a translation
unit that holds only ``#include <the access header>``:

``mne_headers``   MNE-CPP headers the access header pulls in (from ``src/libs``)
``mne_lines``     non-blank preprocessed lines that come from those headers
``total_lines``   non-blank preprocessed lines in all (standard library, Eigen, Qt, ...)
``seconds``       wall time of ``-fsyntax-only`` on the same unit, best of ``--repeat`` runs

``mne_headers`` and ``mne_lines`` are deterministic and nearly independent of the platform,
so they are the ratchet: ``--check`` fails when a library exceeds its ceiling in
``access_header_policy.json``. ``total_lines`` depends on the standard library and the
seconds on the machine and its load; both are information only.

The report goes to ``doc/release/v<version>/access-header-cost.{json,md}`` with the
other release reports, so the evidence bundle carries it.

Usage
-----
    python3 scripts/quality/measure_access_headers.py -p build                 # measure, print
    python3 scripts/quality/measure_access_headers.py -p build --check         # CI: fail above a ceiling
    python3 scripts/quality/measure_access_headers.py -p build --write-report  # update the release report
    python3 scripts/quality/measure_access_headers.py -p build --print-ceilings

Exit codes
----------
    0   measured; no library above its ceiling (with ``--check``)
    1   a library above its ceiling, or an access header that does not compile
    2   no compile command for a library, or no compile_commands.json
"""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import re
import shlex
import subprocess
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path, PurePosixPath
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_headers  # noqa: E402
import release_paths  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
POLICY_FILE = Path(__file__).resolve().parent / "access_header_policy.json"
REPORT_STEM = "access-header-cost"
HEADROOM = 0.10
_LINE_MARKER = re.compile(r'^#\s*(?:line\s+)?\d+\s+"([^"]*)"')


@dataclass
class Cost:
    library: str
    header: str
    mne_headers: int
    mne_lines: int
    total_lines: int
    seconds: float | None


# --------------------------------------------------------------------------------------------------------
# Compile commands
# --------------------------------------------------------------------------------------------------------


def _arguments(entry: dict[str, Any]) -> list[str]:
    return list(entry["arguments"]) if "arguments" in entry else shlex.split(entry["command"])


def strip_compile_arguments(arguments: list[str]) -> list[str]:
    """The compiler and its flags without input, output, dependency files and precompiled headers."""
    result: list[str] = []
    skip = 0
    for index, argument in enumerate(arguments):
        if skip:
            skip -= 1
            continue
        if argument in ("-o", "-c", "-MF", "-MT", "-MQ"):
            skip = 1
            continue
        if argument in ("-MD", "-MMD", "-Winvalid-pch", "-fpch-instantiate-templates"):
            continue
        if argument == "-Xclang" and index + 1 < len(arguments) and arguments[index + 1] in (
            "-include-pch", "-include", "-emit-pch"
        ):
            skip = 3 if index + 2 < len(arguments) and arguments[index + 2] == "-Xclang" else 1
            continue
        if argument == "-include" and index + 1 < len(arguments) and "cmake_pch" in arguments[index + 1]:
            skip = 1
            continue
        if "cmake_pch" in argument or argument.startswith("-include-pch"):
            continue
        result.append(argument)
    return result


def library_commands(
    commands: list[dict[str, Any]], libraries: dict[str, check_headers.Library], repo_root: Path
) -> dict[str, dict[str, Any]]:
    """Library name -> compile command of one of its own sources (the first in path order)."""
    libraries_dir = (repo_root / check_headers.LIBRARIES_SUBDIR).resolve()
    directories = sorted(libraries)
    found: dict[str, tuple[str, dict[str, Any]]] = {}
    for entry in commands:
        source = Path(entry["file"])
        if not source.is_absolute():
            source = Path(entry["directory"]) / source
        try:
            relative = source.resolve().relative_to(libraries_dir).as_posix()
        except ValueError:
            continue
        owner = check_headers.owner_of(relative, directories)
        if owner is None or Path(relative).suffix not in {".cpp", ".cc", ".cxx"}:
            continue
        name = libraries[owner].name
        if name not in found or relative < found[name][0]:
            found[name] = (relative, entry)
    return {name: entry for name, (_, entry) in found.items()}


# --------------------------------------------------------------------------------------------------------
# Measurement
# --------------------------------------------------------------------------------------------------------


def count_lines(preprocessed: str, libraries_dir: Path) -> tuple[int, int, int]:
    """(MNE-CPP headers, lines from them, all lines) of preprocessor output with line markers."""
    prefix = libraries_dir.resolve().as_posix() + "/"
    headers: set[str] = set()
    mne_lines = 0
    total = 0
    current_is_mne = False
    for line in preprocessed.splitlines():
        marker = _LINE_MARKER.match(line)
        if marker:
            name = marker.group(1)
            try:
                resolved = Path(name).resolve().as_posix() if name and not name.startswith("<") else name
            except OSError:
                resolved = name
            current_is_mne = resolved.startswith(prefix)
            if current_is_mne:
                headers.add(resolved)
            continue
        if not line.strip():
            continue
        total += 1
        if current_is_mne:
            mne_lines += 1
    return len(headers), mne_lines, total


def measure(
    library: str, header: str, entry: dict[str, Any], libraries_dir: Path, repeat: int
) -> tuple[Cost | None, str]:
    """The cost of ``#include <header>`` with the flags of ``entry``, or None and the compiler's error."""
    flags = strip_compile_arguments(_arguments(entry))
    source = f"#include <{header}>\n"
    run = {"input": source, "text": True, "cwd": entry["directory"], "capture_output": True}
    pre = subprocess.run([*flags, "-E", "-x", "c++", "-"], **run, check=False)
    if pre.returncode != 0:
        return None, pre.stderr
    mne_headers, mne_lines, total = count_lines(pre.stdout, libraries_dir)
    seconds: float | None = None
    for _ in range(repeat):
        start = time.perf_counter()
        parsed = subprocess.run([*flags, "-fsyntax-only", "-x", "c++", "-"], **run, check=False)
        elapsed = time.perf_counter() - start
        if parsed.returncode != 0:
            return None, parsed.stderr
        seconds = elapsed if seconds is None else min(seconds, elapsed)
    return Cost(library, header, mne_headers, mne_lines, total,
                None if seconds is None else round(seconds, 2)), ""


# --------------------------------------------------------------------------------------------------------
# Ratchet and report
# --------------------------------------------------------------------------------------------------------


def ceiling_of(value: int) -> int:
    """A ceiling with headroom, rounded up to a round number so small changes do not touch the policy."""
    raw = value * (1 + HEADROOM)
    step = 10 ** max(0, int(math.log10(raw)) - 1) if raw >= 10 else 1
    return int(math.ceil(raw / step) * step)


def check_ceilings(costs: list[Cost], policy: dict[str, Any], complete: bool = True) -> list[str]:
    """Libraries above a ceiling or without one; with ``complete``, also ceilings of libraries not measured."""
    ceilings = {k: v for k, v in policy.get("ceilings", {}).items() if not k.startswith("$")}
    failures: list[str] = []
    for cost in costs:
        limits = ceilings.get(cost.library)
        if limits is None:
            failures.append(f"{cost.library}: no ceiling in {POLICY_FILE.name}; add one (--print-ceilings)")
            continue
        for key in ("mne_headers", "mne_lines"):
            if getattr(cost, key) > int(limits[key]):
                failures.append(f"{cost.library}: {key} {getattr(cost, key)} above the ceiling {limits[key]}")
    measured = {cost.library for cost in costs}
    if complete:
        failures += [f"{name}: ceiling for a library without a measured access header" for name in sorted(ceilings)
                     if name not in measured]
    return failures


def render_markdown(report: dict[str, Any]) -> str:
    lines = [
        "# Access header cost",
        "",
        f"Generated by `scripts/quality/measure_access_headers.py` on {report['platform']} "
        f"({report['compiler']}). One translation unit per library holds only `#include <its access header>`; "
        "MNE-CPP headers and their lines are the ratchet (`scripts/quality/access_header_policy.json`), "
        "all lines and seconds (`-fsyntax-only`, best of "
        f"{report['repeat']}, machine load {report['load']}) are information.",
        "",
        "| Library | Access header | MNE-CPP headers | MNE-CPP lines | All lines | Seconds |",
        "|---|---|---:|---:|---:|---:|",
    ]
    for cost in report["libraries"]:
        seconds = "" if cost["seconds"] is None else f"{cost['seconds']:.2f}"
        lines.append(f"| `{cost['library']}` | `<{cost['header']}>` | {cost['mne_headers']} | {cost['mne_lines']} | "
                     f"{cost['total_lines']} | {seconds} |")
    return "\n".join(lines) + "\n"


def compiler_version(entry: dict[str, Any]) -> str:
    compiler = _arguments(entry)[0]
    result = subprocess.run([compiler, "--version"], capture_output=True, text=True, check=False)
    return result.stdout.splitlines()[0].strip() if result.returncode == 0 and result.stdout else Path(compiler).name


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Measure the cost of each access header.")
    parser.add_argument("-p", "--build-dir", type=Path, required=True, help="build directory with compile_commands.json")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root (default: this checkout)")
    parser.add_argument("--policy", type=Path, default=POLICY_FILE, help="path to access_header_policy.json")
    parser.add_argument("--repeat", type=int, default=1, help="parse runs per header, the best counts (0: no timing)")
    parser.add_argument("--library", action="append", default=[], help="measure only this library (repeatable)")
    parser.add_argument("--check", action="store_true", help="fail when a library exceeds its ceiling")
    parser.add_argument("--write-report", action="store_true", help="write doc/release/v<version>/access-header-cost.*")
    parser.add_argument("--print-ceilings", action="store_true", help="print ceilings with headroom for the policy")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    database = args.build_dir / "compile_commands.json"
    if not database.is_file():
        print(f"error: {database} not found (configure with CMAKE_EXPORT_COMPILE_COMMANDS=ON)", file=sys.stderr)
        return 2
    commands = json.loads(database.read_text(encoding="utf-8"))
    libraries_dir = root / check_headers.LIBRARIES_SUBDIR
    libraries = check_headers.discover_libraries(libraries_dir)
    per_library = library_commands(commands, libraries, root)

    costs: list[Cost] = []
    failures: list[str] = []
    missing: list[str] = []
    for directory, library in sorted(libraries.items(), key=lambda item: item[1].name):
        if args.library and library.name not in args.library:
            continue
        if not (libraries_dir / directory / library.access_header).is_file():
            continue
        entry = per_library.get(library.name)
        parent = PurePosixPath(directory).parent
        while entry is None and parent.parts:
            # A backend that this build leaves out (mne_ml_onnx without ONNX Runtime) parses with the flags of the
            # library it extends, as long as its public headers need nothing more.
            enclosing = libraries.get(parent.as_posix())
            entry = per_library.get(enclosing.name) if enclosing else None
            parent = parent.parent
        if entry is None:
            missing.append(library.name)
            continue
        header = f"{library.include_prefix}/{library.access_header}"
        cost, error = measure(library.name, header, entry, libraries_dir, args.repeat)
        if cost is None:
            failures.append(f"{library.name}: <{header}> does not compile on its own:\n{error.strip()}")
            continue
        costs.append(cost)
        seconds = "" if cost.seconds is None else f"{cost.seconds:6.2f} s"
        print(f"{cost.library:20} {cost.mne_headers:5} headers {cost.mne_lines:7} MNE-CPP lines "
              f"{cost.total_lines:8} lines {seconds}")

    if missing:
        print(f"error: no compile command for {', '.join(missing)} (is the library built?)", file=sys.stderr)

    if args.print_ceilings:
        ceilings = {c.library: {"mne_headers": ceiling_of(c.mne_headers), "mne_lines": ceiling_of(c.mne_lines)}
                    for c in costs}
        print(json.dumps(ceilings, indent=2, sort_keys=True))

    if args.check:
        policy = json.loads(args.policy.read_text(encoding="utf-8"))
        failures += check_ceilings(costs, policy, complete=not args.library and not missing)

    if args.write_report:
        first = per_library[costs[0].library] if costs else None
        load = ", ".join(f"{value:.1f}" for value in os.getloadavg()) if hasattr(os, "getloadavg") else "n/a"
        report = {
            "platform": f"{platform.system()} {platform.machine()}",
            "compiler": compiler_version(first) if first else "",
            "repeat": args.repeat,
            "load": load,
            "libraries": [asdict(c) for c in costs],
        }
        target = release_paths.release_dir(root)
        (target / f"{REPORT_STEM}.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        (target / f"{REPORT_STEM}.md").write_text(render_markdown(report), encoding="utf-8")
        print(f"wrote {(target / REPORT_STEM).relative_to(root)}.{{json,md}}")

    for failure in failures:
        print(f"FAIL {failure}")
    if failures:
        return 1
    return 2 if missing else 0


if __name__ == "__main__":
    raise SystemExit(main())
