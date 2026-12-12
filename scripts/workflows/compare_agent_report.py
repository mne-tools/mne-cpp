#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Compares an agent report of the workflow scenarios with the baseline of a release (TASK 23, T23.3).
"""Compare a report of ``run_agent.py`` with the agent baseline of the previous release (TASK 23, T23.3, D56).

The baseline of a release, ``doc/release/v<version>/agent-baseline.json``, keeps per scenario the numbers of the agent
runs of its release candidate: success rate (runs and steps), steps not judged, tool calls per shortest path,
rejected commands per run and how many the next call recovered, registry searches, seconds per step and tokens per
run, and the steps where agents got stuck. Without ``--baseline`` the newest baseline under ``doc/release`` is taken.

Usage
-----
    python3 scripts/workflows/compare_agent_report.py --report build/agent/report.json
    python3 scripts/workflows/compare_agent_report.py --report build/agent/report.json --baseline doc/release/v3.0.0/agent-baseline.json
    python3 scripts/workflows/compare_agent_report.py --report build/agent/report.json --write-baseline doc/release/v3.1.0/agent-baseline.json

Exit codes
----------
    0   compared (or written)
    2   unreadable report or baseline
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
RELEASE_DIR = REPO_ROOT / "doc" / "release"
BASELINE_NAME = "agent-baseline.json"
SCHEMA = "mne-cpp.workflow-agent-baseline/1"

# Each metric and whether more of it is better
METRICS: List[Tuple[str, str, bool]] = [
    ("success_rate", "runs passed", True),
    ("step_success_rate", "steps passed", True),
    ("steps_not_judged", "steps not judged", False),
    ("calls_per_shortest", "calls / shortest path", False),
    ("rejected_per_run", "rejected per run", False),
    ("recovery_rate", "recovered by the next call", True),
    ("searches_per_run", "searches per run", False),
    ("seconds_per_step", "s per step", False),
    ("tokens_per_run", "tokens per run", False),
]
RATES = {"success_rate", "step_success_rate", "recovery_rate"}


def percent(value: Optional[float]) -> str:
    return "-" if value is None else f"{value:.0%}"


def version_key(path: Path) -> Tuple[int, ...]:
    return tuple(int(part) for part in re.findall(r"\d+", path.parent.name))


def find_baseline(spec: str, release_dir: Path = RELEASE_DIR) -> Optional[Tuple[Path, Dict[str, Any]]]:
    """The baseline named by @p spec: a file, 'auto' for the newest release's, 'none'; None if there is none."""
    if spec == "none":
        return None
    if spec == "auto":
        found = sorted(release_dir.glob(f"v*/{BASELINE_NAME}"), key=version_key)
        if not found:
            return None
        path = found[-1]
    else:
        path = Path(spec)
    return path, json.loads(path.read_text(encoding="utf-8"))


def metrics_of_report(report: Dict[str, Any]) -> Dict[str, Any]:
    """The numbers a baseline keeps, from a report.json of run_agent.py."""
    return {"model": report.get("model"), "runs": report.get("runs"), "date": report.get("date"), "commit": report.get("commit"),
            "scenarios": {scenario["id"]: scenario["metrics"] for scenario in report.get("scenarios", [])}}


def baseline_document(report: Dict[str, Any], version: str) -> Dict[str, Any]:
    return {"schema": SCHEMA, "version": version, **metrics_of_report(report)}


def shown(name: str, value: Any) -> str:
    if value is None:
        return "-"
    return percent(value) if name in RATES else str(value)


def delta(name: str, now: Any, then: Any, more_is_better: bool) -> str:
    if now is None or then is None:
        return "-"
    change = now - then
    if abs(change) < 1e-9:
        return "="
    text = f"{change * 100:+.0f} pp" if name in RATES else (f"{change:+.2f}" if isinstance(change, float) else f"{change:+d}")
    return f"{text} ({'better' if (change > 0) == more_is_better else 'worse'})"


def compare(current: Dict[str, Any], reference: Dict[str, Any]) -> List[Dict[str, Any]]:
    """One row per scenario and metric: the value now, in the baseline and the change."""
    rows = []
    for scenario_id, now in current.get("scenarios", {}).items():
        then = reference.get("scenarios", {}).get(scenario_id)
        for name, label, more_is_better in METRICS:
            rows.append({"scenario": scenario_id, "metric": name, "label": label, "now": now.get(name),
                         "baseline": None if then is None else then.get(name),
                         "delta": "new scenario" if then is None else delta(name, now.get(name), then.get(name), more_is_better)})
        if then is not None:
            newly = sorted(set(now.get("stuck_steps", [])) - set(then.get("stuck_steps", [])))
            solved = sorted(set(then.get("stuck_steps", [])) - set(now.get("stuck_steps", [])))
            if newly or solved:
                rows.append({"scenario": scenario_id, "metric": "stuck_steps", "label": "stuck steps", "now": ", ".join(now.get("stuck_steps", [])),
                             "baseline": ", ".join(then.get("stuck_steps", [])),
                             "delta": "; ".join(part for part in (f"new: {', '.join(newly)}" if newly else "", f"solved: {', '.join(solved)}" if solved else "") if part)})
    return rows


def compare_markdown(current: Dict[str, Any], found: Optional[Tuple[Path, Dict[str, Any]]]) -> str:
    if found is None:
        return "No agent baseline of a previous release yet (`doc/release/v<version>/agent-baseline.json`)."
    path, reference = found
    try:
        where = path.resolve().relative_to(REPO_ROOT)
    except ValueError:
        where = path
    lines = [f"### Compared with the baseline of {reference.get('version', '?')} (`{where}`, {reference.get('model')}, {reference.get('runs')} run(s))", "",
             "| Scenario | Metric | Now | Baseline | Change |", "|---|---|---|---|---|"]
    for row in compare(current, reference):
        if row["metric"] == "stuck_steps":
            lines.append(f"| `{row['scenario']}` | {row['label']} | {row['now']} | {row['baseline']} | {row['delta']} |")
        else:
            lines.append(f"| `{row['scenario']}` | {row['label']} | {shown(row['metric'], row['now'])} | {shown(row['metric'], row['baseline'])} | {row['delta']} |")
    if current.get("model") and reference.get("model") and current["model"] != reference["model"]:
        lines += ["", f"The baseline was taken with {reference['model']}, this report with {current['model']}."]
    return "\n".join(lines)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--report", type=Path, required=True, help="report.json of run_agent.py")
    parser.add_argument("--baseline", default="auto", help="a baseline file, or 'auto' for the newest under doc/release")
    parser.add_argument("--write-baseline", type=Path, help="write the report's numbers as the baseline of a release to this file")
    parser.add_argument("--version", default="", help="the release of --write-baseline (default: from its folder, e.g. v3.1.0)")
    arguments = parser.parse_args(argv)
    try:
        report = json.loads(arguments.report.read_text(encoding="utf-8"))
        if arguments.write_baseline:
            version = arguments.version or arguments.write_baseline.parent.name.lstrip("v")
            arguments.write_baseline.parent.mkdir(parents=True, exist_ok=True)
            arguments.write_baseline.write_text(json.dumps(baseline_document(report, version), indent=2) + "\n", encoding="utf-8")
            print(f"wrote {arguments.write_baseline}")
            return 0
        print(compare_markdown(metrics_of_report(report), find_baseline(arguments.baseline)))
    except (OSError, ValueError, KeyError) as error:
        print(f"ERROR: {error}")
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
