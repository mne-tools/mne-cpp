#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     September, 2026
#
#
# @brief    Tests for the combined quality baseline.
"""Tests for ``scripts/quality/generate_quality_report.py``."""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "generate_quality_report.py"
_spec = importlib.util.spec_from_file_location("generate_quality_report", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
report = importlib.util.module_from_spec(_spec)
sys.modules["generate_quality_report"] = report
_spec.loader.exec_module(report)


class DashboardTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            cls.exit_code = report.main(["--out-dir", str(out)])
            cls.files = {path.name: path.read_text(encoding="utf-8") for path in out.iterdir()}

    def test_one_command_writes_every_report(self) -> None:
        self.assertEqual(self.exit_code, 0)
        for stem in ("test-inventory", "api-evidence-baseline", "visual-baseline",
                     "maintainability-baseline", "parity-baseline", "quality-baseline", "qt-usage-baseline"):
            self.assertIn(f"{stem}.json", self.files)
            self.assertIn(f"{stem}.md", self.files)
        self.assertIn("coverage-baseline.md", self.files)

    def test_dashboard_totals_match_the_section_reports(self) -> None:
        gates = json.loads(self.files["quality-baseline.json"])["gates"]
        tests = json.loads(self.files["test-inventory.json"])["summary"]
        api = json.loads(self.files["api-evidence-baseline.json"])["summary"]
        parity = json.loads(self.files["parity-baseline.json"])["summary"]
        self.assertEqual(gates["G1_test_integrity"]["without_labels"], tests["without_labels"])
        self.assertEqual(gates["G3_api_documentation"]["example_eligible"], api["example_eligible"])
        self.assertEqual(sum(gates["G6_parity"]["claims_by_evidence"].values()), parity["claims"])
        coverage = json.loads((report.RELEASE_DIR / "coverage-baseline.json").read_text(encoding="utf-8"))
        self.assertEqual(gates["G2_coverage"]["line_combined"], coverage["totals"]["line_percent"])

    def test_g2_uses_release_minima_not_lower_ci_ratchets_or_group_averages(self) -> None:
        policy = {"scope_minimums": {"src/tools/": {"unit_depth": 2, "unit_line_percent": 80,
                                                     "unit_branch_percent": 50}},
                  "unit_floors": {"src/tools/info/a/": 77, "src/tools/info/absent/": 80}}
        files = [{"path": f"src/tools/info/{name}", "lines_hit": lines, "lines_found": 100,
                  "branches_hit": branches, "branches_found": 100}
                 for name, lines, branches in (("a/main.cpp", 78, 50), ("b/main.cpp", 100, 49),
                                               ("c/main.cpp", 60, 20), ("c/io.cpp", 100, 80))]
        gaps = report.unit_coverage_gaps(files, policy)
        self.assertEqual(set(gaps), {"src/tools/info/a/", "src/tools/info/b/", "src/tools/info/absent/"})
        self.assertIn("line", gaps["src/tools/info/a/"])
        self.assertIn("branch", gaps["src/tools/info/b/"])
        dashboard = json.loads(self.files["quality-baseline.json"])
        dashboard["gates"]["G2_coverage"]["unit_gaps"] = gaps
        self.assertTrue(any(gate == "G2" and "info/b/" in value and status == "**open**"
                            for gate, _, value, status in report.dashboard_rows(dashboard)))

    def test_g1_is_open_when_a_registered_test_did_not_run(self) -> None:
        dashboard = json.loads(self.files["quality-baseline.json"])
        g1 = dashboard["gates"]["G1_test_integrity"]
        g1["ci_not_executed"] = {}
        # Independent of the pinned CI run, which lags behind tests added since
        g1["ci_executed"] = {platform: g1["registered"] for platform in g1["ci_executed"]}
        row = next(line for line in report.render_dashboard(dashboard).splitlines() if "runs in CI" in line)
        self.assertTrue(row.endswith("| met |"), row)
        g1["ci_not_executed"] = {"ubuntu-24.04": ["test_new"]}
        row = next(line for line in report.render_dashboard(dashboard).splitlines() if "runs in CI" in line)
        self.assertTrue(row.endswith("| **open** |"), row)
        self.assertIn("test_new", row)

    def test_g20_requires_pretrained_workflow_evidence_for_each_application(self) -> None:
        dashboard = json.loads(self.files["quality-baseline.json"])
        gates = dashboard["gates"]
        gates.pop("G20_ubm_integration", None)

        def statuses():
            return [row[3] for row in report.dashboard_rows(dashboard) if row[0] == "G20"]

        self.assertEqual(statuses(), ["**open**"] * 3)
        result = {"model_id": "universal-brain", "weights": "pretrained", "passed": True,
                  "evidence": "https://example.org/comparison/1"}
        gates["G20_ubm_integration"] = {app: result.copy() for app in ("mne_analyze", "mne_scan", "mne_browse")}
        self.assertEqual(statuses(), ["met"] * 3)
        for change in ({"weights": "random"}, {"passed": "skipped"}, {"passed": False}, {"evidence": ""}, {"model_id": None}):
            gates["G20_ubm_integration"]["mne_scan"] = {**result, **change}
            self.assertEqual(statuses(), ["met", "**open**", "met"], change)

    def test_g21_does_not_promote_retrieval_to_reconstruction_or_accept_simulations(self) -> None:
        dashboard = json.loads(self.files["quality-baseline.json"])
        evidence = dashboard["gates"]["G21_speech_vision"] = {}
        result = {"workflow": "image_retrieval", "modality": "EEG", "dataset": "THINGS-EEG2",
                  "protocol": "held-out images", "split": "by identity", "baseline": "permuted labels",
                  "metrics": "top-1 and top-5", "uncertainty": "participant bootstrap", "timing": "event locked",
                  "limitations": "single session", "passed": True, "reviewed": True, "held_out": True,
                  "real_recordings": True, "evidence": "https://example.org/reviews/1"}
        evidence["image_retrieval"] = result
        evidence["image_reconstruction"] = result
        rows = [row for row in report.dashboard_rows(dashboard) if row[0] == "G21"]
        self.assertEqual([row[1] for row in rows if row[3] == "met"], [report.DECODING_WORKFLOWS["image_retrieval"]])
        for change in ({"real_recordings": False}, {"reviewed": "yes"}, {"held_out": False}, {"split": ""},
                       {"timing": None}, {"evidence": "file:///private"}, {"uncertainty": ""}):
            self.assertFalse(report.decoding_verified("image_retrieval", {**result, **change}), change)

    def test_dashboard_has_a_g13_row_per_scope(self) -> None:
        """AC-T10.1-2 / AC-T10.8-2 / T10.11: libraries, tools, applications and examples each have a G13 row with an honest status."""
        dashboard = json.loads(self.files["quality-baseline.json"])
        g13 = dashboard["gates"]["G13_less_qt"]
        qt = json.loads(self.files["qt-usage-baseline.json"])
        self.assertEqual(g13["libraries"]["count"], len(qt["libraries"]))
        self.assertEqual(g13["tools"]["count"], qt["tools"]["summary"]["units"])
        self.assertEqual(g13["applications"]["non_ui_files"], qt["applications"]["summary"]["non_ui_files"])
        rows = [line for line in self.files["quality-baseline.md"].splitlines() if line.startswith("| G13 |")]
        self.assertEqual([row.split(" | ")[1] for row in rows], [
            "Libraries Qt-free except `viz_qt`", "Command-line tools Qt-free except window code",
            "Applications: no Qt in non-UI files", "Examples Qt-free"])
        expected = [not g13["libraries"]["with_qt_outside_design"], not g13["tools"]["with_qt_outside_window"],
                    g13["applications"]["non_ui_files"] == 0, not g13["examples"]["with_qt"]]
        self.assertEqual([row.endswith("| met |") for row in rows], expected)
        self.assertIn("[Qt usage](qt-usage-baseline.md)", self.files["quality-baseline.md"])

    def test_g13_rows_follow_the_numbers(self) -> None:
        dashboard = json.loads(self.files["quality-baseline.json"])
        g13 = dashboard["gates"]["G13_less_qt"]
        g13["libraries"]["with_qt_outside_design"] = []
        g13["tools"]["with_qt_outside_window"] = []
        g13["applications"]["non_ui_files"] = 0
        g13["examples"]["with_qt"] = []
        statuses = [row[3] for row in report.dashboard_rows(dashboard) if row[0] == "G13"]
        self.assertEqual(statuses, ["met", "met", "met", "met"])
        g13["libraries"]["with_qt_outside_design"] = ["fiff"]
        g13["tools"]["with_qt_outside_window"] = ["conversion/mne_a"]
        g13["applications"]["non_ui_files"] = 1
        g13["examples"]["with_qt"] = ["ex_a"]
        rows = [row for row in report.dashboard_rows(dashboard) if row[0] == "G13"]
        self.assertEqual([row[3] for row in rows], ["**open**"] * 4)
        self.assertIn("fiff", rows[0][2])

    def test_website_page_shows_the_g13_rows(self) -> None:
        dashboard = json.loads(self.files["quality-baseline.json"])
        load = lambda name: json.loads((report.RELEASE_DIR / name).read_text(encoding="utf-8"))  # noqa: E731
        registry = json.loads((report.REPO_ROOT / "doc" / "api_registry.json").read_text(encoding="utf-8"))
        page = report.render_quality_pages.render(
            load("coverage-baseline.json"), json.loads(self.files["api-evidence-baseline.json"]),
            json.loads(self.files["test-inventory.json"]), json.loads(self.files["parity-baseline.json"]),
            dashboard, registry, report.VERSION)
        self.assertIn("## Less Qt (G13)", page)
        for criterion, _, ok in report.audit_qt_usage.g13_rows(dashboard["gates"]["G13_less_qt"]):
            self.assertIn(f"| {criterion} |", page)
            row = next(line for line in page.splitlines() if line.startswith(f"| {criterion} |"))
            self.assertTrue(row.endswith("| met |" if ok else "| **open** |"), row)

    def test_check_detects_a_stale_report(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp)
            self.assertEqual(report.main(["--out-dir", str(out)]), 0)
            self.assertEqual(report.main(["--out-dir", str(out), "--check"]), 0)
            (out / "visual-baseline.md").write_text("edited by hand\n", encoding="utf-8")
            self.assertEqual(report.main(["--out-dir", str(out), "--check"]), 1)


if __name__ == "__main__":
    unittest.main()


class ReleasePathTests(unittest.TestCase):
    """T0.2: the report follows the project version and the G2 table of its requirements."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        (self.root / "src").mkdir()
        (self.root / "src" / "CMakeLists.txt").write_text(
            "set(MNE_CPP_VERSION_MAJOR 4)\nset(MNE_CPP_VERSION_MINOR 1)\nset(MNE_CPP_VERSION_PATCH 2)\n")
        (self.root / "CHANGELOG.md").write_text("## [Unreleased]\n\n## [4.0.0] - 2027-01-02\n\n## [3.0.0] - 2026-12-01\n")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_release_dir_and_requirements_follow_the_cmake_version(self) -> None:
        paths = report.release_paths
        self.assertEqual(paths.release_dir(self.root), self.root / "doc" / "release" / "v4.1.2")
        self.assertEqual(paths.requirements_doc(self.root), self.root / "doc" / "dev-notes" / "v4.1.2-requirements.md")
        self.assertEqual(paths.released_version(self.root), "4.0.0")
        self.assertEqual(report.RELEASE_DIR, paths.release_dir(report.REPO_ROOT))

    def test_thresholds_are_read_from_the_g2_table(self) -> None:
        doc = ("### G2 - Coverage\n\n| Scope | old | new |\n|---|---:|---:|\n"
               "| Combined (gate model) | 1% | **>= 82% line / >= 62% branch** |\n| Codecov project | 1% | **>= 81%** |\n"
               "| Libraries | 1% | >= 90% line / >= 70% branch |\n| Applications | 1% | >= 70% line |\n"
               "| Tools | 1% | >= 85.5% line / >= 60% branch |\n\n### G9 - Other\n\n| Tools | x | >= 1% line |\n")
        self.assertEqual(report.release_paths.coverage_thresholds(doc), {
            "coverage_line_combined": 82.0, "coverage_branch_combined": 62.0,
            "coverage_line_libraries": 90.0, "coverage_branch_libraries": 70.0,
            "coverage_line_applications": 70.0,
            "coverage_line_tools": 85.5, "coverage_branch_tools": 60.0})
        with self.assertRaises(ValueError):
            report.release_paths.coverage_thresholds(doc.replace("| Tools | 1% | >= 85.5% line / >= 60% branch |\n", ""))

    def test_dashboard_uses_the_thresholds_of_the_requirements(self) -> None:
        text = report.release_paths.requirements_doc(report.REPO_ROOT).read_text(encoding="utf-8")
        expected = report.release_paths.coverage_thresholds(text)
        self.assertEqual({key: report.THRESHOLDS[key] for key in expected}, expected)
