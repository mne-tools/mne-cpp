#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Track the size of the minimal static acquisition program against a ratchet (G15, T13.7).
"""Size of the minimal static acquisition program, as a ratchet (G15, T13.7).

In a static build a program carries only what it references: the libraries register their backends only through
the ``register_<name>()`` functions a program calls, and release builds drop unreferenced sections
(``MNE_DEAD_CODE_ELIMINATION``). ``src/tests/test_acq_minimal_program`` is the smallest useful acquisition
program; this script measures it so that growth is noticed.

The measured size is that of a stripped copy of the program (``strip``; the symbol table is not code), next to the
size of the program as built. ``scripts/quality/static_size_policy.json`` holds a ceiling per program and platform
(``platform.system()``). ``--check`` fails when the stripped size exceeds the ceiling plus ``headroom_percent``;
growth beyond that needs a reviewed change of the ceiling that says why. ``--update`` lowers a ceiling to the
measured size (never raises one), so savings are kept.

Usage
-----
    python3 scripts/quality/check_static_size.py --binary build/static/out/tests/test_acq_minimal_program --check
    python3 scripts/quality/check_static_size.py --binary ... --check --summary "$GITHUB_STEP_SUMMARY" \\
        --record static-size.json                                # CI: step summary and artifact of the run
    python3 scripts/quality/check_static_size.py --binary ... --update   # lower the ceiling after a saving

Exit codes
----------
    0   measured; within ceiling plus headroom (or the ceiling was updated)
    1   the program grew beyond its ceiling plus headroom, or has no ceiling for this platform
    2   the binary or the policy cannot be read
"""

from __future__ import annotations

import argparse
import json
import platform
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

POLICY_FILE = Path(__file__).resolve().parent / "static_size_policy.json"


def program_name(binary: Path) -> str:
    """The program name of ``binary``, without a Windows ``.exe``."""
    return binary.name.removesuffix(".exe")


def stripped_size(binary: Path) -> int | None:
    """The size of a stripped copy of ``binary`` (written next to it and removed), or None without ``strip``."""
    tool = shutil.which("strip")
    if tool is None:
        return None
    copy = binary.with_name(binary.name + ".stripped")
    try:
        shutil.copyfile(binary, copy)
        result = subprocess.run([tool, str(copy)], capture_output=True, text=True, check=False)
        return copy.stat().st_size if result.returncode == 0 else None
    finally:
        copy.unlink(missing_ok=True)


def measure(binary: Path, system: str) -> dict[str, Any]:
    """The sizes of ``binary``; ``size`` is the stripped size if ``strip`` works, else the size as built."""
    built = binary.stat().st_size
    stripped = stripped_size(binary)
    return {
        "program": program_name(binary),
        "platform": system,
        "built_bytes": built,
        "stripped_bytes": stripped,
        "size": stripped if stripped is not None else built,
    }


def ceiling_of(policy: dict[str, Any], program: str, system: str) -> int | None:
    entry = policy.get("programs", {}).get(program, {}).get(system)
    return int(entry["ceiling_bytes"]) if entry else None


def evaluate(record: dict[str, Any], policy: dict[str, Any]) -> tuple[bool, str]:
    """(within the ratchet, message)."""
    ceiling = ceiling_of(policy, record["program"], record["platform"])
    if ceiling is None:
        return False, (f"{record['program']} has no ceiling for {record['platform']} in static_size_policy.json; add "
                       f"\"{record['platform']}\": {{\"ceiling_bytes\": {record['size']}}}")
    headroom = float(policy.get("headroom_percent", 0.0))
    limit = int(ceiling * (1.0 + headroom / 100.0))
    record.update({"ceiling_bytes": ceiling, "limit_bytes": limit})
    change = 100.0 * (record["size"] - ceiling) / ceiling
    text = (f"{record['program']} ({record['platform']}): {record['size']} bytes, ceiling {ceiling} ({change:+.1f}%), "
            f"limit {limit} with {headroom:g}% headroom")
    if record["size"] > limit:
        return False, (text + ". It grew beyond the ceiling plus headroom: find what the program pulls in now "
                       "(a backend registered without being used, a new dependency of mne_acq), or raise the ceiling "
                       "in a reviewed commit that says why (G15)")
    if record["size"] < ceiling:
        text += "; smaller than the ceiling, --update lowers it"
    return True, text


def update(record: dict[str, Any], policy: dict[str, Any]) -> bool:
    """Lowers the ceiling of the record's program and platform to its size; True if it changed."""
    entry = policy.setdefault("programs", {}).setdefault(record["program"], {}).get(record["platform"])
    if entry is None or record["size"] >= int(entry["ceiling_bytes"]):
        return False
    entry["ceiling_bytes"] = record["size"]
    return True


def summary_markdown(record: dict[str, Any], ok: bool) -> str:
    def kib(value: int | None) -> str:
        return "-" if value is None else f"{value / 1024:.1f} KiB"

    return "\n".join([
        "### Minimal static acquisition program (G15)",
        "",
        "| Program | Platform | Stripped | As built | Ceiling | Limit | Status |",
        "|---|---|---:|---:|---:|---:|---|",
        f"| `{record['program']}` | {record['platform']} | {kib(record['stripped_bytes'])} | "
        f"{kib(record['built_bytes'])} | {kib(record.get('ceiling_bytes'))} | {kib(record.get('limit_bytes'))} | "
        f"{'within' if ok else 'over'} |",
        "",
    ])


def run(args: argparse.Namespace) -> int:
    if not args.binary.is_file():
        print(f"no such program: {args.binary}")
        return 2
    try:
        policy = json.loads(args.policy.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(f"unreadable policy {args.policy}: {exc}")
        return 2
    record = measure(args.binary, args.platform)
    ok, message = evaluate(record, policy)
    print(message)
    if args.update and update(record, policy):
        args.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
        print(f"lowered the ceiling of {record['program']} ({record['platform']}) to {record['size']} bytes")
        ok = True
    if args.record:
        args.record.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    if args.summary:
        with args.summary.open("a", encoding="utf-8") as handle:
            handle.write(summary_markdown(record, ok))
    if args.check and not ok:
        print("FAIL: the minimal static acquisition program is over its size limit (G15).")
        return 1
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", type=Path, required=True, help="the statically linked program")
    ap.add_argument("--policy", type=Path, default=POLICY_FILE, help="static_size_policy.json")
    ap.add_argument("--platform", default=platform.system(), help="platform key of the ceiling (default: this one)")
    ap.add_argument("--check", action="store_true", help="fail beyond the ceiling plus headroom")
    ap.add_argument("--update", action="store_true", help="lower the ceiling to the measured size")
    ap.add_argument("--record", type=Path, help="write the measurement as JSON (CI artifact)")
    ap.add_argument("--summary", type=Path, help="append a Markdown table (e.g. $GITHUB_STEP_SUMMARY)")
    return ap


def main(argv: list[str] | None = None) -> int:
    return run(build_parser().parse_args(argv))


if __name__ == "__main__":
    sys.exit(main())
