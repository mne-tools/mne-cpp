#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fail when an installed MNE-CPP header declares a free function whose name is not snake case.
"""Check that every free function of the public API is named in snake case (D19, T13.6).

Free functions are named as in ``base`` and MNE-Python: ``read_raw()``, ``register_brainamp_scheme()``,
``map_range_exact()``. Member functions keep their own style and are not checked.

The check reads the headers each library installs (``install(FILES ...)`` in its ``CMakeLists.txt``, as
``check_headers.py`` does) under ``src/libs/mne`` and lists every function declared or defined at namespace scope
whose name contains a capital letter. It does not count

* functions in a ``detail`` or anonymous namespace,
* operators, member functions defined out of line, and macro invocations (``Q_DECLARE_METATYPE(...)``),
* names a library or the language requires: ``qHash`` (Qt's hash customisation point).

There is no ratchet: every public free function is in snake case.

Usage
-----
    python3 scripts/quality/check_free_functions.py

Exit codes
----------
    0   every public free function is in snake case
    1   a free function is not (each is listed with its header and line)
    2   no installed header found
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_headers  # noqa: E402
import cpp_declarations  # noqa: E402

REQUIRED_NAMES = {"qHash"}
_SNAKE_CASE = re.compile(r"^_?[a-z0-9][a-z0-9_]*$")
_LITERALS = re.compile(r"^\s*[-+]?[0-9][0-9A-Za-z_.']*(\s*,\s*[-+]?[0-9][0-9A-Za-z_.']*)*\s*$")


@dataclass(frozen=True)
class Offender:
    name: str
    header: str
    line: int


def is_snake_case(name: str) -> bool:
    return bool(_SNAKE_CASE.match(name))


def installed_headers(libraries_dir: Path) -> list[Path]:
    """The headers every library under ``libraries_dir`` installs."""
    headers: list[Path] = []
    for directory, library in check_headers.discover_libraries(libraries_dir).items():
        for header in library.public:
            path = libraries_dir / directory / header
            if path.is_file() and path not in headers:
                headers.append(path)
    return sorted(headers)


def is_initialised_variable(lines: list[str], name: str, start: int, end: int) -> bool:
    """Whether ``name(...)`` on lines ``start``..``end`` initialises a variable from literals (``x(0, 3)``).

    The lexer drops number literals, so ``const MatrixXi x(0, 3);`` reads like a function declaration.
    """
    text = " ".join(lines[max(start - 1, 0):end])
    match = re.search(rf"\b{re.escape(name)}\s*\(([^()]*)\)", text)
    return match is not None and bool(_LITERALS.match(match.group(1)))


def offenders_in(path: Path, root: Path) -> list[Offender]:
    """The free functions at namespace scope of ``path`` whose names are not snake case."""
    chunks, _, _ = cpp_declarations.parse_file(path)
    lines = cpp_declarations.read_text(path).splitlines()
    found: dict[str, Offender] = {}
    for chunk in chunks:
        if chunk.kind != "function" or chunk.hidden or not chunk.key:
            continue
        name = chunk.key
        if name in REQUIRED_NAMES or is_snake_case(name) or name in found:
            continue
        if is_initialised_variable(lines, name, chunk.start_line, chunk.end_line):
            continue
        found[name] = Offender(name, cpp_declarations.relative(path, root), chunk.start_line)
    return list(found.values())


def check(libraries_dir: Path, root: Path) -> tuple[list[Offender], int]:
    headers = installed_headers(libraries_dir)
    offenders: list[Offender] = []
    for header in headers:
        offenders.extend(offenders_in(header, root))
    return offenders, len(headers)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--libs-dir", type=Path, default=cpp_declarations.LIBS_DIR / "mne",
                    help="library sources (src/libs/mne)")
    ap.add_argument("--root", type=Path, default=cpp_declarations.REPO_ROOT, help="paths are reported relative to it")
    args = ap.parse_args(argv)

    offenders, count = check(args.libs_dir, args.root)
    if count == 0:
        print(f"no installed headers found under {args.libs_dir}", file=sys.stderr)
        return 2
    if offenders:
        print(f"{len(offenders)} public free function(s) not in snake case (D19):")
        for offender in offenders:
            print(f"  {offender.header}:{offender.line}: {offender.name}")
        return 1
    print(f"every public free function in {count} installed headers is in snake case")
    return 0


if __name__ == "__main__":
    sys.exit(main())
