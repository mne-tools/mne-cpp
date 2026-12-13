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


if __name__ == "__main__":
    unittest.main()
