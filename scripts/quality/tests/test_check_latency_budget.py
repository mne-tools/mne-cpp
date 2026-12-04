# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/quality/check_latency_budget.py.
"""The latency budget ratchet of the replay -> filter -> trigger graph (G16, T14.1)."""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import check_latency_budget as budget  # noqa: E402

_ROOT = Path(__file__).resolve().parents[3]
_WORKFLOWS = _ROOT / ".github" / "workflows"


def _summary(p50: float, p99: float, p999: float) -> dict[str, float]:
    return {"count": 1000, "min_us": p50 / 2, "p50_us": p50, "p99_us": p99, "p999_us": p999, "max_us": p999 * 2, "mean_us": p50}


def _report(**changes: object) -> dict[str, object]:
    report: dict[str, object] = {
        "mode": "latency", "uri": "synthetic://?trigger_out=1", "passed": True, "violations": [],
        "triggers": 1000, "matched": 1000, "block_us": 2000.0, "blocks": 60000,
        "end_to_end": _summary(3000.0, 3900.0, 4000.0),
        "graph": _summary(2.0, 6.0, 20.0),
        "nodes": {"filter": _summary(1.0, 3.0, 10.0), "trigger": _summary(0.1, 2.0, 3.0)},
    }
    report.update(changes)
    return report


def _policy() -> dict[str, object]:
    return {
        "headroom_percent": {"end_to_end": 10, "graph": 100, "nodes": 100},
        "min_matched": 500,
        "max_missed_percent": 1.0,
        "max_spurious_percent": 0.5,
        "budgets": {"Linux": {
            "end_to_end": {"p50_us": 3000.0, "p99_us": 4000.0, "p999_us": 4000.0},
            "graph": {"p50_us": 2.0, "p99_us": 6.0},
            "nodes": {"filter": {"p50_us": 1.0, "p99_us": 3.0}},
        }},
    }


class LatencyBudgetTests(unittest.TestCase):
    def _run(self, root: Path, report: dict[str, object], *extra: str,
             policy: dict[str, object] | None = None) -> tuple[int, str, Path]:
        report_path, policy_path = root / "latency.json", root / "policy.json"
        report_path.write_text(json.dumps(report))
        policy_path.write_text(json.dumps(policy if policy is not None else _policy()))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = budget.main(["--report", str(report_path), "--policy", str(policy_path), "--platform", "Linux", *extra])
        return status, out.getvalue(), policy_path

    def test_within_the_budgets_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            status, out, _ = self._run(Path(tmp), _report(), "--check")
        self.assertEqual(status, 0, out)
        self.assertIn("end to end p99.9: 4000.0 us, budget 4000.0 us, limit 4400.00 us: within", out)

    def test_a_regression_beyond_the_headroom_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            status, out, _ = self._run(Path(tmp), _report(end_to_end=_summary(3000.0, 3900.0, 6000.0)), "--check")
        self.assertEqual(status, 1)
        self.assertIn("end to end p99.9: 6000.00 us, over the budget 4000.00 us plus 10% (4400.00 us)", out)

    def test_a_slower_node_fails_but_the_headroom_absorbs_noise(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            nodes = {"filter": _summary(1.9, 3.0, 10.0), "trigger": _summary(0.1, 2.0, 3.0)}
            self.assertEqual(self._run(root, _report(nodes=nodes), "--check")[0], 0)
            nodes["filter"] = _summary(2.5, 3.0, 10.0)
            status, out, _ = self._run(root, _report(nodes=nodes), "--check")
        self.assertEqual(status, 1)
        self.assertIn("filter p50: 2.50 us, over the budget 1.00 us plus 100%", out)

    def test_a_failed_run_or_too_few_trials_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            status, out, _ = self._run(root, _report(passed=False, violations=["3 samples were lost"]), "--check")
            self.assertEqual(status, 1)
            self.assertIn("the latency run failed: 3 samples were lost", out)
            status, out, _ = self._run(root, _report(matched=100), "--check")
            self.assertEqual(status, 1)
            self.assertIn("only 100 pulses were paired", out)

    def test_deadline_misses_within_the_allowance_pass(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertEqual(self._run(root, _report(missed=10, missed_percent=1.0, spurious_percent=0.5), "--check")[0], 0)
            status, out, _ = self._run(root, _report(missed=11, missed_percent=1.1), "--check")
            self.assertEqual(status, 1)
            self.assertIn("1.100% of the triggers got no pulse, more than the 1% allowed", out)
            status, out, _ = self._run(root, _report(spurious_percent=0.6), "--check")
            self.assertEqual(status, 1)
            self.assertIn("0.600% of the pulses had no trigger, more than the 0.5% allowed", out)

    def test_missing_budgets_or_values_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            status, out, _ = self._run(root, _report(), "--check", policy={"budgets": {}})
            self.assertEqual(status, 1)
            self.assertIn("no budgets for Linux", out)
            status, out, _ = self._run(root, _report(graph={"count": 0}), "--check")
            self.assertEqual(status, 1)
            self.assertIn("graph p50 is gated but missing", out)

    def test_update_only_lowers_the_ceilings(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            faster = _report(end_to_end=_summary(2500.0, 3900.0, 5000.0))
            status, out, policy = self._run(root, faster, "--update")
            self.assertEqual(status, 0)
            self.assertIn("end to end p50: 3000.00 -> 2500.00 us", out)
            ceilings = json.loads(policy.read_text())["budgets"]["Linux"]["end_to_end"]
            self.assertEqual(ceilings, {"p50_us": 2500.0, "p99_us": 3900.0, "p999_us": 4000.0})

    def test_summary_publishes_every_percentile(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            summary = root / "summary.md"
            status, _, _ = self._run(root, _report(), "--check", "--summary", str(summary))
            text = summary.read_text()
        self.assertEqual(status, 0)
        self.assertIn("| end to end | 1000 | 3000.00 | 3900.00 | 4000.00 | 8000.00 | 3000.00 / 4000.00 / 4000.00 | within |", text)
        self.assertIn("| trigger | 1000 | 0.10 | 2.00 | 3.00 | 6.00 | - / - / - | published |", text)

    def test_committed_policy_gates_linux(self) -> None:
        policy = json.loads(budget.POLICY_FILE.read_text(encoding="utf-8"))
        linux = policy["budgets"]["Linux"]
        self.assertEqual(set(linux["end_to_end"]), {"p50_us", "p99_us", "p999_us"})
        self.assertIn("p99_us", linux["graph"])
        self.assertGreater(int(policy["min_matched"]), 0)
        self.assertIn("max_missed_percent", policy)
        self.assertIn("max_spurious_percent", policy)
        self.assertIn("Darwin", policy["budgets"])

    def test_ci_runs_the_latency_bench_and_checks_the_budget(self) -> None:
        reusable = (_WORKFLOWS / "_reusable-acq-soak.yml").read_text(encoding="utf-8")
        self.assertIn("--latency synthetic", reusable)
        self.assertIn("python3 scripts/quality/check_latency_budget.py", reusable)
        self.assertIn("uses: ./.github/workflows/_reusable-acq-soak.yml", (_WORKFLOWS / "staging.yml").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
