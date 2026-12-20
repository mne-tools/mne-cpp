#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fixtures for the expectation checks of scripts/workflows/run_scenarios.py (T23.2).
"""Fixtures for the expectation checks of ``scripts/workflows/run_scenarios.py`` (TASK 23, T23.2)."""

from __future__ import annotations

import importlib.util
import os
import sys
import tempfile
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
_spec = importlib.util.spec_from_file_location("run_scenarios", _REPO_ROOT / "scripts" / "workflows" / "run_scenarios.py")
assert _spec is not None and _spec.loader is not None
runner = importlib.util.module_from_spec(_spec)
sys.modules["run_scenarios"] = runner
_spec.loader.exec_module(runner)

ORACLES = {"o": {"peak": {"vertex": 70819, "label": "superiortemporal", "value": 33.1681, "position_mm": [-42.66, -20.73, 29.87]}}}
RESULT = {
    "files": ["f1", "f2", "f3"],
    "peak": {"frame": "MRI (surface RAS)", "hemisphere": "lh", "label": "superiortemporal", "vertex": 70819, "value": 33.16812, "position_mm": [-42.662, -20.733, 29.873]},
}


class TestChecks(unittest.TestCase):
    def test_value_against_the_oracle_within_tolerance(self) -> None:
        self.assertEqual(runner.check_value({"pointer": "/peak/value", "equals": {"oracle": "o:/peak/value"}, "rel_tol": 1e-4}, RESULT, ORACLES), [])
        failures = runner.check_value({"pointer": "/peak/value", "equals": {"oracle": "o:/peak/value"}, "rel_tol": 1e-7}, RESULT, ORACLES)
        self.assertEqual(len(failures), 1)
        self.assertIn("/peak/value is 33.16812, expected 33.1681", failures[0])

    def test_value_length_range_and_missing_pointer(self) -> None:
        self.assertEqual(runner.check_value({"pointer": "/files", "length": 3}, RESULT, ORACLES), [])
        self.assertEqual(len(runner.check_value({"pointer": "/peak/value", "min": 40}, RESULT, ORACLES)), 1)
        self.assertEqual(runner.check_value({"pointer": "/nothing", "length": 1}, RESULT, ORACLES), ["/nothing is not in the result"])

    def test_placement(self) -> None:
        expectation = {"pointer": "/peak", "frame": "mri_surface_ras", "hemisphere": "lh", "vertex": {"oracle": "o:/peak/vertex"},
                       "label": {"oracle": "o:/peak/label"}, "position_mm": {"oracle": "o:/peak/position_mm"}, "position_tol_mm": 0.01}
        self.assertEqual(runner.check_placement(expectation, RESULT, ORACLES), [])
        wrong = dict(expectation, hemisphere="rh", frame="head", vertex=1)
        failures = runner.check_placement(wrong, RESULT, ORACLES)
        self.assertEqual(len(failures), 3)
        self.assertTrue(any("frame" in failure for failure in failures))

    def test_ui(self) -> None:
        inspected = {"state": {"step": "labels"}, "tiles": [{"id": "brain"}, {"id": "labels"}, {"id": "mri", "hidden": True}]}
        self.assertEqual(runner.check_ui({"step": "labels", "tiles_visible": ["brain", "labels"], "tiles_hidden": ["mri"]}, inspected), [])
        failures = runner.check_ui({"step": "results", "tiles_visible": ["mri"]}, inspected)
        self.assertEqual(len(failures), 2)

    def test_ui_of_the_scan_window(self) -> None:
        """MNE Scan's window names its step and side panel at the top; its "state" is the acquisition's."""
        inspected = {"state": "stopped", "step": "record", "side_panel": "", "tiles": [{"id": "sources"}]}
        self.assertEqual(runner.check_ui({"step": "record", "panel": "", "tiles_visible": ["sources"]}, inspected), [])
        self.assertEqual(len(runner.check_ui({"step": "check"}, inspected)), 1)

    def test_comparable_ignores_volatile_and_named_pointers(self) -> None:
        before = {"step": "results", "job": {"seconds": 1}, "labels": None}
        after = {"step": "labels", "job": {"seconds": 9}, "labels": None}
        self.assertEqual(runner.differences(runner.comparable(before, ("/step",)), runner.comparable(after, ("/step",))), [])
        self.assertEqual(runner.differences(runner.comparable(before), runner.comparable(after)), ['/step "labels" instead of "results"'])

    def test_prepare_data(self) -> None:
        """The tools of data.prepare run from the folder of the programs, before the steps; a failure stops them."""
        with tempfile.TemporaryDirectory() as folder:
            bin_dir = Path(folder) / "bin"
            out = Path(folder) / "out"
            bin_dir.mkdir()
            out.mkdir()
            self.assertEqual(runner.prepare_data({"data": {}}, bin_dir, out).failures, [])
            missing = runner.prepare_data({"data": {"prepare": [{"tool": "mne_absent", "args": []}]}}, bin_dir, out)
            self.assertIn("mne_absent is not in", missing.failures[0])
            if os.name == "nt":
                return
            (bin_dir / "mne_fake").symlink_to(sys.executable)
            write = "import pathlib, sys; pathlib.Path(sys.argv[1]).write_text('made')"
            done = runner.prepare_data({"data": {"prepare": [{"tool": "mne_fake", "args": ["-c", write, "${out}/made.txt"]}]}}, bin_dir, out)
            self.assertEqual(done.failures, [])
            self.assertEqual((out / "made.txt").read_text(), "made")
            failing = runner.prepare_data({"data": {"prepare": [{"tool": "mne_fake", "args": ["-c", "import sys; sys.exit(3)"]}]}}, bin_dir, out)
            self.assertIn("failed (3)", failing.failures[0])

    def test_prepare_scripts(self) -> None:
        """A script of data.prepare runs with this Python from the repository; a failure stops the preparation."""
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / "out"
            out.mkdir()
            done = runner.prepare_data({"data": {"prepare": [{"script": "scripts/release/make_manifest.py", "args": ["demo", "--out", "${out}/channels",
                                                                                                                 "--installable", "runtime"]}]}}, Path(folder), out)
            self.assertEqual(done.failures, [])
            self.assertTrue((out / "channels" / "policy.json").is_file())
            failing = runner.prepare_data({"data": {"prepare": [{"script": "scripts/release/make_manifest.py", "args": ["nothing"]}]}}, Path(folder), out)
            self.assertIn("scripts/release/make_manifest.py nothing failed (2)", failing.failures[0])

    def test_substitute(self) -> None:
        out = Path("/tmp/out")
        value = runner.substitute({"file": "${out}/a.fif", "raw": "${data:raw}"}, {"raw": "resources/data/x.fif"}, out)
        self.assertEqual(value["file"], "/tmp/out/a.fif")
        self.assertEqual(value["raw"], str(runner.REPO_ROOT / "resources/data/x.fif"))



class FakeSession:
    """What the runner asks of mne_mcp: the calls are recorded, the states and instances come from lists."""

    def __init__(self, folder: Path, states: list, instances: list) -> None:
        self.settings = folder / "settings"
        self.calls: list = []
        self.states = states
        self.listed = instances

    def call(self, tool: str, command: str, params: dict) -> dict:
        self.calls.append((tool, command, params))
        return {"result": self.states.pop(0) if len(self.states) > 1 else self.states[0]}

    def log_file(self, application: str) -> Path:
        return self.settings / "logs" / f"{application}_mcp.log"

    def instances(self, application: str) -> list:
        return self.listed.pop(0) if len(self.listed) > 1 else self.listed[0]


class TestScan(unittest.TestCase):
    """MNE Scan: the consolidated tool, the service the runner starts as the operator, steps that wait."""

    def test_commands_run_through_the_consolidated_tool(self) -> None:
        session = object.__new__(runner.McpSession)
        sent: list = []
        session.request = lambda method, params: sent.append(params) or {"structuredContent": {"result": {"state": "ready"}}}  # type: ignore[method-assign]
        self.assertEqual(session.call("mne_command", "scan.status", {}), {"result": {"state": "ready"}})
        self.assertEqual(sent[-1], {"name": "mne_command", "arguments": {"command": "scan.status", "params": {}, "detail": "full", "action": "run"}})
        session.call("mne_app_analyze", "analyze.status", {"x": 1})
        self.assertEqual(sent[-1]["arguments"], {"command": "analyze.status", "params": {"x": 1}, "detail": "full"})
        scenario = {"application": {"name": "mne_scan"}, "steps": []}
        with tempfile.TemporaryDirectory() as folder:
            run = runner.ScenarioRun(scenario, FakeSession(Path(folder), [{}], [[]]), Path(folder), Path(folder))
        self.assertEqual((run.tool, run.state_command), ("mne_command", "scan.status"))

    def test_a_step_waits_until_the_replay_ends(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            session = FakeSession(Path(folder), [{"state": "running"}, {"state": "running"}, {"state": "stopped"}], [[]])
            run = runner.ScenarioRun({"application": {"name": "mne_scan"}, "steps": []}, session, Path(folder), Path(folder))
            report = run.run_step({"id": "replay", "goal": "Replay it", "command": "scan.start", "budget_s": 30,
                                   "until": {"command": "scan.status", "pointer": "/state", "equals": "stopped"},
                                   "expect": [{"kind": "value", "pointer": "/state", "equals": "stopped"}]})
            self.assertEqual(report.failures, [])
            self.assertEqual([call[1] for call in session.calls], ["scan.start", "scan.status", "scan.status"])
            stuck = runner.ScenarioRun({"application": {"name": "mne_scan"}, "steps": []}, FakeSession(Path(folder), [{"state": "running"}], [[]]), Path(folder), Path(folder))
            report = stuck.run_step({"id": "replay", "goal": "Replay it", "command": "scan.start", "budget_s": 0.1,
                                     "until": {"command": "scan.status", "pointer": "/state", "equals": "stopped"}})
            self.assertIn('scan.status /state is "running", it did not become "stopped" in time', report.failures[0])

    def test_a_step_waits_until_a_number_has_grown(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            session = FakeSession(Path(folder), [{}, {"block": {"count": 10}}, {"block": {"count": 39}}, {"block": {"count": 41}}], [[]])
            run = runner.ScenarioRun({"application": {"name": "mne_scan"}, "steps": []}, session, Path(folder), Path(folder))
            report = run.run_step({"id": "latency", "goal": "Let it run", "command": "observe.latency", "budget_s": 30,
                                   "until": {"command": "observe.latency", "pointer": "/block/count", "min": 40}})
            self.assertEqual(report.failures, [])
            self.assertEqual(len(session.calls), 4)
            slow = runner.ScenarioRun({"application": {"name": "mne_scan"}, "steps": []}, FakeSession(Path(folder), [{"block": {"count": 3}}], [[]]), Path(folder), Path(folder))
            report = slow.run_step({"id": "latency", "goal": "Let it run", "command": "observe.latency", "budget_s": 0.1,
                                    "until": {"command": "observe.latency", "pointer": "/block/count", "min": 40}})
            self.assertIn("observe.latency /block/count is 3, it did not become at least 40 in time", report.failures[0])

    def test_the_runner_starts_and_quits_the_service(self) -> None:
        if os.name == "nt":
            return
        with tempfile.TemporaryDirectory() as folder:
            bin_dir = Path(folder) / "bin"
            (bin_dir / "mne_scan.app" / "Contents" / "MacOS").mkdir(parents=True)
            self.assertIsNone(runner.find_program(bin_dir, "mne_scan"))
            program = bin_dir / "mne_scan.app" / "Contents" / "MacOS" / "mne_scan"
            program.symlink_to(sys.executable)
            self.assertEqual(runner.find_program(bin_dir, "mne_scan"), program)
            # A service that opens its control channel and ends when asked to quit
            session = FakeSession(Path(folder), [{}], [[], [{"application": "mne_scan"}]])
            service = runner.Service(program, ["-c", "print('serving', flush=True); import time; time.sleep(60)"], session, "mne_scan", {}, 30.0)
            service.stop(lambda: service.process.terminate())
            self.assertIsNotNone(service.process.returncode)
            self.assertTrue(session.log_file("mne_scan").is_file())
            # One that ends before, and one that never opens it
            ended = FakeSession(Path(folder), [{}], [[]])
            with self.assertRaisesRegex(runner.RunnerError, "ended \\(4\\) before it opened its control channel"):
                runner.Service(program, ["-c", "import sys; sys.exit(4)"], ended, "mne_scan", {}, 30.0)
            with self.assertRaisesRegex(runner.RunnerError, "opened no control channel in 0 s"):
                runner.Service(program, ["-c", "import time; time.sleep(60)"], ended, "mne_scan", {}, 0.5)

    def test_a_scan_scenario_needs_mne_scan(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            mcp = Path(folder) / "mne_mcp"
            report = runner.run_scenario(runner.SCENARIO_DIR / "mne-scan" / "replay-average-source.scenario.json", mcp, Path(folder), 10.0)
            self.assertIn("mne_scan is not in", report.skipped)


if __name__ == "__main__":
    unittest.main()
