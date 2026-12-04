#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Check the engine latency report of mne_acq_bench --latency against a budget ratchet (G16, T14.1).
"""Latency budgets of the replay -> filter -> trigger graph, as a ratchet (G16, T14.1).

``mne_acq_bench --latency synthetic --json report.json`` runs the graph on a device whose trigger output is recorded
back and reports, in microseconds, the amplifier-to-output latency of every trial (``end_to_end``), the time of
``process()`` per block (``graph``) and per node (``nodes``), each as count, p50, p99, p99.9 and max.
``scripts/quality/latency_budget_policy.json`` holds a ceiling per platform (``platform.system()``) for every
percentile it gates; a group may gate fewer percentiles than the report publishes. ``--check`` fails when a gated
percentile exceeds its ceiling plus the group's ``headroom_percent``, when more triggers went without a pulse
(``missed_percent``, deadline misses) or more pulses had no trigger of their own (``spurious_percent``) than
``max_missed_percent`` and ``max_spurious_percent`` allow, when the run itself failed (nothing paired, a lost
sample) or when it paired fewer than ``min_matched`` pulses, so that p99.9 rests on enough trials. ``--update`` lowers every ceiling to the measured value (never raises one); the first CI run re-pins
the provisional values this way, like the size ceiling of the static build.

Usage
-----
    python3 scripts/quality/check_latency_budget.py --report latency.json --check
    python3 scripts/quality/check_latency_budget.py --report latency.json --check --summary "$GITHUB_STEP_SUMMARY"
    python3 scripts/quality/check_latency_budget.py --report latency.json --update   # lower the ceilings

Exit codes
----------
    0   within the budgets plus headroom (or the ceilings were updated)
    1   a budget regression, a failed run, too few trials, or no budgets for this platform
    2   the report or the policy cannot be read
"""

from __future__ import annotations

import argparse
import json
import platform
import sys
from pathlib import Path
from typing import Any, Iterator

POLICY_FILE = Path(__file__).resolve().parent / "latency_budget_policy.json"
PERCENTILES = ("p50", "p99", "p999")
LABELS = {"p50": "p50", "p99": "p99", "p999": "p99.9"}


def measured_groups(report: dict[str, Any]) -> Iterator[tuple[str, str, dict[str, Any]]]:
    """(group, name, summary) of every distribution in the report: end_to_end, graph and each node."""
    yield "end_to_end", "end to end", report.get("end_to_end", {})
    yield "graph", "graph", report.get("graph", {})
    for node, summary in sorted(report.get("nodes", {}).items()):
        yield "nodes", node, summary


def budget_of(budgets: dict[str, Any], group: str, name: str) -> dict[str, Any]:
    """The ceilings of one distribution: budgets[group] or, for nodes, budgets["nodes"][name]."""
    entry = budgets.get(group, {})
    return entry.get(name, {}) if group == "nodes" else entry


def headroom_of(policy: dict[str, Any], group: str) -> float:
    headroom = policy.get("headroom_percent", 0.0)
    return float(headroom.get(group, 0.0) if isinstance(headroom, dict) else headroom)


def evaluate(report: dict[str, Any], policy: dict[str, Any], system: str) -> tuple[bool, list[dict[str, Any]], list[str]]:
    """(within the budgets, one row per distribution and percentile, the failures)."""
    failures: list[str] = []
    rows: list[dict[str, Any]] = []
    if not report.get("passed", False):
        failures.append("the latency run failed: " + "; ".join(report.get("violations", [])))
    minimum = int(policy.get("min_matched", 0))
    if int(report.get("matched", 0)) < minimum:
        failures.append(f"only {report.get('matched', 0)} pulses were paired, fewer than the {minimum} p99.9 needs")
    for key, what in (("missed_percent", "triggers got no pulse"), ("spurious_percent", "pulses had no trigger")):
        allowed = policy.get(f"max_{key}")
        value = float(report.get(key, 0.0))
        if allowed is not None and value > float(allowed):
            failures.append(f"{value:.3f}% of the {what}, more than the {float(allowed):g}% allowed")
    budgets = policy.get("budgets", {}).get(system)
    if budgets is None:
        failures.append(f"latency_budget_policy.json has no budgets for {system}")
        budgets = {}
    for group, name, summary in measured_groups(report):
        ceilings = budget_of(budgets, group, name)
        headroom = headroom_of(policy, group)
        for percentile in PERCENTILES:
            value = summary.get(f"{percentile}_us")
            ceiling = ceilings.get(f"{percentile}_us")
            row = {"group": group, "name": name, "percentile": percentile, "value_us": value, "ceiling_us": ceiling,
                   "limit_us": None, "status": "published"}
            if ceiling is not None:
                limit = float(ceiling) * (1.0 + headroom / 100.0)
                row["limit_us"] = limit
                if value is None:
                    row["status"] = "missing"
                    failures.append(f"{name} {LABELS[percentile]} is gated but missing from the report")
                elif float(value) > limit:
                    row["status"] = "over"
                    failures.append(f"{name} {LABELS[percentile]}: {float(value):.2f} us, over the budget {float(ceiling):.2f} us "
                                    f"plus {headroom:g}% ({limit:.2f} us)")
                else:
                    row["status"] = "within"
            rows.append(row)
    return not failures, rows, failures


def update(report: dict[str, Any], policy: dict[str, Any], system: str) -> list[str]:
    """Lowers every gated ceiling of ``system`` above its measured value to that value; the changes."""
    changes: list[str] = []
    budgets = policy.get("budgets", {}).get(system, {})
    for group, name, summary in measured_groups(report):
        ceilings = budget_of(budgets, group, name)
        for percentile in PERCENTILES:
            key = f"{percentile}_us"
            if key in ceilings and summary.get(key) is not None and float(summary[key]) < float(ceilings[key]):
                changes.append(f"{name} {LABELS[percentile]}: {float(ceilings[key]):.2f} -> {float(summary[key]):.2f} us")
                ceilings[key] = round(float(summary[key]), 2)
    return changes


def summary_markdown(report: dict[str, Any], rows: list[dict[str, Any]], ok: bool, system: str) -> str:
    def us(value: Any) -> str:
        return "-" if value is None else f"{float(value):.2f}"

    lines = [
        "### Engine latency: replay -> filter -> trigger (G16, T14.1)",
        "",
        f"{report.get('uri', '')} on {system}: {report.get('matched', 0)} of {report.get('triggers', 0)} triggers answered "
        f"({report.get('missed', 0)} missed, {report.get('spurious', 0)} spurious pulses), "
        f"block {us(report.get('block_us'))} us, {report.get('blocks', 0)} blocks, "
        f"{report.get('overloads', 0)} over the block budget of {us(report.get('block_budget_us'))} us; "
        f"{'within the budgets' if ok else 'BUDGET REGRESSION'}.",
        "",
        "| Distribution | Count | p50 (us) | p99 (us) | p99.9 (us) | Max (us) | Budget p50 / p99 / p99.9 (us) | Status |",
        "|---|---:|---:|---:|---:|---:|---|---|",
    ]
    for group, name, summary in measured_groups(report):
        own = [row for row in rows if row["group"] == group and row["name"] == name]
        budget = " / ".join(us(row["ceiling_us"]) for row in own)
        statuses = {row["status"] for row in own}
        status = "over" if "over" in statuses or "missing" in statuses else ("within" if "within" in statuses else "published")
        lines.append(f"| {name} | {summary.get('count', 0)} | {us(summary.get('p50_us'))} | {us(summary.get('p99_us'))} | "
                     f"{us(summary.get('p999_us'))} | {us(summary.get('max_us'))} | {budget} | {status} |")
    lines.append("")
    return "\n".join(lines)


def run(args: argparse.Namespace) -> int:
    try:
        report = json.loads(args.report.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(f"unreadable report {args.report}: {exc}")
        return 2
    try:
        policy = json.loads(args.policy.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(f"unreadable policy {args.policy}: {exc}")
        return 2
    ok, rows, failures = evaluate(report, policy, args.platform)
    for row in rows:
        if row["ceiling_us"] is not None:
            print(f"{row['name']} {LABELS[row['percentile']]}: {row['value_us']} us, budget {row['ceiling_us']} us, "
                  f"limit {row['limit_us']:.2f} us: {row['status']}")
    if args.update:
        changes = update(report, policy, args.platform)
        if changes:
            args.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
            print("lowered: " + "; ".join(changes))
            ok, rows, failures = evaluate(report, policy, args.platform)
    if args.summary:
        with args.summary.open("a", encoding="utf-8") as handle:
            handle.write(summary_markdown(report, rows, ok, args.platform))
    for failure in failures:
        print(f"FAIL: {failure}")
    if args.check and not ok:
        print("FAIL: the engine latency is over its budget (G16).")
        return 1
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--report", type=Path, required=True, help="JSON of mne_acq_bench --latency")
    ap.add_argument("--policy", type=Path, default=POLICY_FILE, help="latency_budget_policy.json")
    ap.add_argument("--platform", default=platform.system(), help="platform key of the budgets (default: this one)")
    ap.add_argument("--check", action="store_true", help="fail on a budget regression")
    ap.add_argument("--update", action="store_true", help="lower the ceilings to the measured values")
    ap.add_argument("--summary", type=Path, help="append a Markdown table (e.g. $GITHUB_STEP_SUMMARY)")
    return ap


def main(argv: list[str] | None = None) -> int:
    return run(build_parser().parse_args(argv))


if __name__ == "__main__":
    sys.exit(main())
