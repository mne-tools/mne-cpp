#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     September, 2026
#
#
# @brief    Enforce the CI coverage floor and regression tolerance from one policy.
"""Check line coverage from an LCOV file against ``coverage_policy.json``.

The workflow used to hard-code a 20% floor and a 2.0-point regression allowance
in shell, neither of which matched release gate G2.  The numbers now live in one
policy file, the CI log prints exactly what is enforced, and the script can be
tested like any other code.

The libraries listed under ``library_floors`` have their own floors, so a weak
library on the signal path cannot hide behind the global figure.

``scope_minimums`` and ``unit_floors`` extend this to every unit (v3.0.0 T1.12,
gate G2).  Each scope is a path prefix (``src/libs/``, ``src/apps/``,
``src/apps/mne_scan/core/``, ``src/tools/``) with

* ``line_percent``       the floor of the whole scope (ratchet, may only rise),
* ``unit_depth``         directory levels below the prefix that name a unit
                         (library ``src/libs/mne/<lib>/``, application
                         ``src/apps/<app>/``, or 0 for a scope that is one
                         unit such as ``src/apps/mne_scan/core/``, tool
                         ``src/tools/<group>/<tool>/``); a file belongs to the
                         unit of the longest matching scope,
* ``unit_line_percent``  the floor of a unit that has no ``unit_floors`` entry.

``unit_floors`` holds the floor of each unit (today's value rounded down to a
whole percent, so run-to-run noise does not flap the gate; scope floors keep
0.1 point).  A listed unit missing from the report fails, so a rename has to
move its floor.  ``--update-floors`` ratchets the policy from a report: it
raises scope and unit floors to the measured values, adds new units that meet
their scope minimum, and never lowers or removes a floor.  ``--print-floors``
prints today's values of every unit as JSON (used to seed ``unit_floors``).

The previous run's coverage is read from ``--baseline`` (restored from the
Actions cache).  Only a passing run writes the current value back, so a failing
run cannot lower the bar for the next one.

Usage
-----
    python3 scripts/quality/check_coverage_gate.py coverage_filtered.info \\
        --baseline .coverage-baseline
    python3 scripts/quality/check_coverage_gate.py coverage_filtered.info --print-floors
    python3 scripts/quality/check_coverage_gate.py coverage_filtered.info --update-floors

Exit codes
----------
    0   floor and regression check pass (or floors printed/updated)
    1   coverage below a floor (total, library, scope or unit) or dropped more
        than the tolerance
    2   unreadable input or policy
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

POLICY_FILE = Path(__file__).resolve().parent / "coverage_policy.json"


def line_coverage(lcov: Path) -> tuple[int, int]:
    """(hit, found) over every ``DA:`` record, the same count the workflow used."""
    hit = found = 0
    for file_hit, file_found in file_coverage(lcov).values():
        hit += file_hit
        found += file_found
    return hit, found


def file_coverage(lcov: Path) -> dict[str, tuple[int, int]]:
    """(hit, found) of every source file (``SF:``) of the report."""
    files: dict[str, list[int]] = {}
    counts = files.setdefault("", [0, 0])
    with lcov.open(encoding="utf-8", errors="replace") as handle:
        for line in handle:
            if line.startswith("SF:"):
                counts = files.setdefault(line[3:].strip(), [0, 0])
            elif line.startswith("DA:"):
                counts[1] += 1
                fields = line[3:].strip().split(",")
                if len(fields) >= 2 and fields[1].lstrip("-").isdigit() and int(fields[1]) > 0:
                    counts[0] += 1
    return {name: (hit, found) for name, (hit, found) in files.items() if found}


def library_coverage(files: dict[str, tuple[int, int]], prefixes: list[str]) -> dict[str, tuple[int, int]]:
    """(hit, found) summed over the files under each path prefix; reports may hold relative or absolute paths."""
    result = {}
    for prefix in prefixes:
        needle = "/" + prefix.strip("/") + "/"
        matched = [counts for name, counts in files.items() if needle in "/" + name.replace("\\", "/")]
        result[prefix] = (sum(h for h, _ in matched), sum(f for _, f in matched))
    return result


def library_floors(policy: dict) -> dict[str, float]:
    return {prefix: float(floor) for prefix, floor in policy.get("library_floors", {}).items() if not prefix.startswith("$")}


def _relative(name: str, prefix: str) -> str | None:
    """The part of ``name`` after the path prefix; reports may hold relative or absolute paths."""
    needle = "/" + prefix.strip("/") + "/"
    path = "/" + name.replace("\\", "/")
    index = path.find(needle)
    return None if index < 0 else path[index + len(needle):]


def scope_minimums(policy: dict) -> dict[str, dict]:
    return {prefix: scope for prefix, scope in policy.get("scope_minimums", {}).items() if not prefix.startswith("$")}


def unit_floors(policy: dict) -> dict[str, float]:
    return {unit: float(floor) for unit, floor in policy.get("unit_floors", {}).items() if not unit.startswith("$")}


def unit_of(name: str, scopes: dict[str, dict]) -> tuple[str, str] | None:
    """(scope, unit) of a report file: the unit directory under the longest matching scope prefix."""
    for prefix in sorted(scopes, key=len, reverse=True):
        rest = _relative(name, prefix)
        if rest is None:
            continue
        directories = rest.split("/")[:-1][:int(scopes[prefix].get("unit_depth", 1))]
        return prefix, prefix.rstrip("/") + "/" + "".join(d + "/" for d in directories)
    return None


def scope_coverage(files: dict[str, tuple[int, int]], scopes: dict[str, dict]) -> dict[str, tuple[int, int]]:
    """(hit, found) of every file under each scope prefix (nested scopes count in their parents too)."""
    return library_coverage(files, list(scopes))


def unit_coverage(files: dict[str, tuple[int, int]], scopes: dict[str, dict]) -> dict[str, tuple[str, int, int]]:
    """unit -> (scope, hit, found), sorted by unit."""
    units: dict[str, list] = {}
    for name, (hit, found) in files.items():
        owner = unit_of(name, scopes)
        if owner is None:
            continue
        entry = units.setdefault(owner[1], [owner[0], 0, 0])
        entry[1] += hit
        entry[2] += found
    return {unit: (scope, hit, found) for unit, (scope, hit, found) in sorted(units.items())}


def floor_of(percent: float) -> float:
    """A measured percentage rounded down to 0.1 point, the value a scope floor is pinned at."""
    return math.floor(percent * 10.0 + 1e-6) / 10.0


def unit_floor_of(percent: float) -> float:
    """A measured percentage rounded down to a whole percent, the value a unit floor is pinned at."""
    return float(math.floor(percent + 1e-6))


def load_policy(path: Path) -> dict:
    policy = json.loads(path.read_text(encoding="utf-8"))
    for key in ("line_floor_percent", "max_regression_points"):
        if key not in policy:
            raise ValueError(f"{path}: missing '{key}'")
    return policy


def evaluate(current: float, previous: float | None, policy: dict) -> list[str]:
    failures = []
    floor = float(policy["line_floor_percent"])
    tolerance = float(policy["max_regression_points"])
    if current < floor:
        failures.append(f"line coverage {current:.2f}% is below the floor of {floor:.2f}%")
    if previous is not None and previous - current > tolerance + 1e-9:
        failures.append(
            f"line coverage dropped {previous - current:.2f} points ({previous:.2f}% -> {current:.2f}%), "
            f"more than the allowed {tolerance:.2f}"
        )
    return failures


def evaluate_libraries(libraries: dict[str, tuple[int, int]], policy: dict) -> list[str]:
    failures = []
    for prefix, floor in library_floors(policy).items():
        hit, found = libraries.get(prefix, (0, 0))
        if found == 0:
            failures.append(f"{prefix} has a coverage floor but no lines in the report")
        elif hit * 100.0 / found < floor:
            failures.append(f"{prefix} line coverage {hit * 100.0 / found:.2f}% is below its floor of {floor:.2f}%")
    return failures


def evaluate_scopes(scopes_measured: dict[str, tuple[int, int]], policy: dict) -> list[str]:
    failures = []
    for prefix, scope in scope_minimums(policy).items():
        if "line_percent" not in scope:
            continue
        hit, found = scopes_measured.get(prefix, (0, 0))
        floor = float(scope["line_percent"])
        if found and hit * 100.0 / found < floor - 1e-9:
            failures.append(
                f"scope {prefix} line coverage {hit * 100.0 / found:.2f}% is below its floor of {floor:.2f}%")
    return failures


def unit_requirement(unit: str, scope: str, policy: dict) -> float:
    """The unit's own floor, else the minimum of its scope."""
    floors = unit_floors(policy)
    if unit in floors:
        return floors[unit]
    return float(scope_minimums(policy).get(scope, {}).get("unit_line_percent", 0.0))


def evaluate_units(units: dict[str, tuple[str, int, int]], policy: dict) -> list[str]:
    failures = []
    for unit, (scope, hit, found) in units.items():
        floor = unit_requirement(unit, scope, policy)
        source = "its floor" if unit in unit_floors(policy) else f"the {scope} minimum"
        if hit * 100.0 / found < floor - 1e-9:
            failures.append(f"{unit} line coverage {hit * 100.0 / found:.2f}% is below {source} of {floor:.2f}%")
    for unit in unit_floors(policy):
        if unit not in units:
            failures.append(f"{unit} has a unit floor but no lines in the report (move or remove its entry)")
    return failures


def current_floors(units: dict[str, tuple[str, int, int]]) -> dict[str, float]:
    """Today's value of every unit, rounded down to a whole percent."""
    return {unit: unit_floor_of(hit * 100.0 / found) for unit, (_, hit, found) in units.items()}


def ratchet(policy: dict, scopes_measured: dict[str, tuple[int, int]],
            units: dict[str, tuple[str, int, int]]) -> list[str]:
    """Raise scope and unit floors in ``policy`` to the measured values; never lower or remove one."""
    changes = []
    for prefix, scope in scope_minimums(policy).items():
        hit, found = scopes_measured.get(prefix, (0, 0))
        if "line_percent" in scope and found:
            measured = floor_of(hit * 100.0 / found)
            if measured > float(scope["line_percent"]):
                changes.append(f"scope {prefix}: {float(scope['line_percent']):.1f} -> {measured:.1f}")
                scope["line_percent"] = measured
    floors = policy.setdefault("unit_floors", {})
    for unit, measured in current_floors(units).items():
        if unit in floors:
            if measured > float(floors[unit]):
                changes.append(f"{unit}: {float(floors[unit]):.1f} -> {measured:.1f}")
                floors[unit] = measured
        elif measured >= unit_requirement(unit, units[unit][0], policy):
            changes.append(f"{unit}: new floor {measured:.1f}")
            floors[unit] = measured
        else:
            changes.append(f"{unit}: {measured:.1f} is below the {units[unit][0]} minimum, not added")
    comment = {k: v for k, v in floors.items() if k.startswith("$")}
    policy["unit_floors"] = {**comment, **{k: floors[k] for k in sorted(floors) if not k.startswith("$")}}
    return changes


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("lcov", type=Path, help="filtered LCOV report")
    parser.add_argument("--baseline", type=Path, help="previous coverage value; rewritten with the current one")
    parser.add_argument("--policy", type=Path, default=POLICY_FILE)
    parser.add_argument("--print-floors", action="store_true",
                        help="print today's unit floors (measured, rounded down to a whole percent) as JSON and exit")
    parser.add_argument("--update-floors", action="store_true",
                        help="raise the scope and unit floors of the policy to the report's values (never lowers)")
    args = parser.parse_args(argv)

    try:
        policy = load_policy(args.policy)
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    try:
        files = file_coverage(args.lcov)
    except OSError as exc:
        print(f"error: cannot read {args.lcov}: {exc}", file=sys.stderr)
        return 2
    hit = sum(h for h, _ in files.values())
    found = sum(f for _, f in files.values())
    if found == 0:
        print(f"error: {args.lcov} has no line records", file=sys.stderr)
        return 2
    current = round(hit * 100.0 / found, 2)

    scopes = scope_minimums(policy)
    scopes_measured = scope_coverage(files, scopes)
    units = unit_coverage(files, scopes)
    if args.print_floors:
        print(json.dumps(current_floors(units), indent=2))
        return 0
    if args.update_floors:
        for change in ratchet(policy, scopes_measured, units):
            print(change)
        args.policy.write_text(json.dumps(policy, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"updated {args.policy}")
        return 0

    previous = None
    if args.baseline and args.baseline.is_file():
        try:
            previous = float(args.baseline.read_text(encoding="utf-8").strip())
        except ValueError:
            print(f"warning: ignoring unreadable baseline {args.baseline}", file=sys.stderr)

    print(f"Line coverage        : {current:.2f}% ({hit:,} / {found:,} lines)")
    print(f"Floor                : {float(policy['line_floor_percent']):.2f}%")
    print(f"Regression tolerance : {float(policy['max_regression_points']):.2f} points")
    print(f"Previous baseline    : {'none' if previous is None else f'{previous:.2f}%'}")

    libraries = library_coverage(files, list(library_floors(policy)))
    for prefix, floor in library_floors(policy).items():
        lib_hit, lib_found = libraries[prefix]
        measured = f"{lib_hit * 100.0 / lib_found:.2f}%" if lib_found else "no lines"
        print(f"Floor {prefix:<20}: {floor:.2f}% (measured {measured})")

    for prefix, scope in scopes.items():
        scope_hit, scope_found = scopes_measured[prefix]
        measured = f"{scope_hit * 100.0 / scope_found:.2f}%" if scope_found else "no lines"
        floor = f"{float(scope['line_percent']):.2f}%" if "line_percent" in scope else "none"
        print(f"Scope {prefix:<28}: floor {floor}, unit minimum "
              f"{float(scope.get('unit_line_percent', 0.0)):.2f}% (measured {measured})")
    for unit, (scope, unit_hit, unit_found) in units.items():
        print(f"Unit {unit:<45}: {unit_hit * 100.0 / unit_found:6.2f}% "
              f"(floor {unit_requirement(unit, scope, policy):.2f}%)")

    failures = (evaluate(current, previous, policy) + evaluate_libraries(libraries, policy)
                + evaluate_scopes(scopes_measured, policy) + evaluate_units(units, policy))
    for failure in failures:
        print(f"FAIL: {failure}")

    if args.baseline and not failures:
        args.baseline.write_text(f"{current:.2f}\n", encoding="utf-8")

    if failures:
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
