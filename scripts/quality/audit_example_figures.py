#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Ratchet of the examples that publish no figure (G11, T8.1).
"""Ratchet of the examples that publish no figure (G11, T8.1).

Every example under ``src/examples`` has to publish at least one figure on its
gallery page (G11). Until all of them do, the examples without a figure are
listed in ``scripts/quality/example_figures_policy.json`` and the list may only
shrink:

* an example writes a figure when one of its sources calls
  ``FigureExporter::save`` (Qt), ``FigureWriter::save`` (``mne_viz``) or, in an
  example on the standard library only, its own ``PNGFigureWriter::save``;
* ``--check`` fails when an example without a figure call is not listed (a new
  example comes with a figure, T8.6), when a listed example has gained one (take
  it off the list) and when a listed example does not exist;
* ``scripts/doxy2mdx/run_examples.py --check`` runs the examples and checks that
  every example that is not listed really writes valid figures, and
  ``generate_examples.py --require-figures`` fails on a page without one.

Usage
-----
    python3 scripts/quality/audit_example_figures.py            # report
    python3 scripts/quality/audit_example_figures.py --check    # enforce the ratchet
    python3 scripts/quality/audit_example_figures.py --update   # drop listed examples that have a figure now

Exit codes: 0 pass, 1 the ratchet is violated.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
EXAMPLES = Path("src/examples")
POLICY = Path(__file__).resolve().parent / "example_figures_policy.json"
FIGURE_CALL = re.compile(r"\b(?:PNG)?Figure(?:Exporter|Writer)::save\s*\(")
LINE_COMMENT = re.compile(r"//.*$", re.M)
SOURCES = ("*.cpp", "*.h")


def examples(root: Path = REPO_ROOT) -> list[str]:
    """The example programs: ``src/examples/ex_*`` directories with a CMakeLists.txt."""
    return sorted(p.name for p in (root / EXAMPLES).glob("ex_*") if (p / "CMakeLists.txt").is_file())


def writes_figure(name: str, root: Path = REPO_ROOT) -> bool:
    """Whether a source of the example calls a figure writer outside a line comment."""
    for pattern in SOURCES:
        for source in (root / EXAMPLES / name).rglob(pattern):
            if FIGURE_CALL.search(LINE_COMMENT.sub("", source.read_text(encoding="utf-8", errors="replace"))):
                return True
    return False


def load_policy(path: Path = POLICY) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def build_report(root: Path = REPO_ROOT) -> dict[str, Any]:
    """Examples with and without a figure call."""
    names = examples(root)
    without = [n for n in names if not writes_figure(n, root)]
    return {"examples": len(names), "with_figure": len(names) - len(without), "without_figure": without}


def problems(report: dict[str, Any], policy: dict[str, Any], root: Path = REPO_ROOT) -> list[str]:
    """Violations of the ratchet."""
    listed = set(policy.get("without_figure", []))
    found = set(report["without_figure"])
    existing = set(examples(root))
    out = [f"{name}: writes no figure (FigureExporter::save, FigureWriter::save or PNGFigureWriter::save); every new example needs one (G11)"
           for name in sorted(found - listed)]
    out += [f"{name}: writes a figure now; take it off without_figure in {POLICY.name} (the list only shrinks)"
            for name in sorted((listed - found) & existing)]
    out += [f"{name}: listed in {POLICY.name} but there is no such example" for name in sorted(listed - existing)]
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="fail when the ratchet is violated")
    mode.add_argument("--update", action="store_true", help="drop listed examples that write a figure now")
    args = parser.parse_args(argv)

    report = build_report()
    summary = f"{len(report['without_figure'])} of {report['examples']} examples publish no figure"
    if args.update:
        policy = load_policy()
        found = set(report["without_figure"])
        policy["without_figure"] = [n for n in policy.get("without_figure", []) if n in found]
        POLICY.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
        print(f"wrote {POLICY.relative_to(REPO_ROOT)}: {len(policy['without_figure'])} examples without a figure")
        return 0
    if args.check:
        found = problems(report, load_policy())
        for problem in found:
            print(f"FAIL {problem}")
        print(f"{'FAIL' if found else 'OK'}: {summary}.")
        return 1 if found else 0
    for name in report["without_figure"]:
        print(f"  {name}")
    print(f"{summary}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
