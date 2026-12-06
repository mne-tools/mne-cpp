#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     September, 2026
#
#
# @brief    Fixtures for the coverage gate and its CI wiring.
"""Fixtures for ``scripts/quality/check_coverage_gate.py`` and the workflows that call it."""

from __future__ import annotations

import importlib.util
import io
import json
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

_QUALITY_DIR = Path(__file__).resolve().parent.parent
_REPO_ROOT = _QUALITY_DIR.parents[1]
_WORKFLOWS = _REPO_ROOT / ".github" / "workflows"

_spec = importlib.util.spec_from_file_location("check_coverage_gate", _QUALITY_DIR / "check_coverage_gate.py")
assert _spec is not None and _spec.loader is not None
gate = importlib.util.module_from_spec(_spec)
sys.modules["check_coverage_gate"] = gate
_spec.loader.exec_module(gate)


def _lcov(hit: int, missed: int) -> str:
    records = [f"DA:{i},3" for i in range(1, hit + 1)] + [f"DA:{i},0" for i in range(hit + 1, hit + missed + 1)]
    return "SF:/src/libs/mne/a.cpp\n" + "\n".join(records) + "\nend_of_record\n"


class GateTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.policy = self.root / "policy.json"
        self.policy.write_text(json.dumps({"line_floor_percent": 50.0, "max_regression_points": 0.1}), encoding="utf-8")
        self.baseline = self.root / ".coverage-baseline"

    def run_gate(self, hit: int, missed: int) -> tuple[int, str]:
        lcov = self.root / "coverage.info"
        lcov.write_text(_lcov(hit, missed), encoding="utf-8")
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(io.StringIO()):
            code = gate.main([str(lcov), "--baseline", str(self.baseline), "--policy", str(self.policy)])
        return code, out.getvalue()


class TestGate(GateTestCase):
    def test_log_reports_the_enforced_numbers(self) -> None:
        """The log states the floor and tolerance the policy configures."""
        code, text = self.run_gate(60, 40)
        self.assertEqual(0, code)
        self.assertIn("Line coverage        : 60.00% (60 / 100 lines)", text)
        self.assertIn("Floor                : 50.00%", text)
        self.assertIn("Regression tolerance : 0.10 points", text)

    def test_below_floor_fails(self) -> None:
        code, text = self.run_gate(49, 51)
        self.assertEqual(1, code)
        self.assertIn("below the floor of 50.00%", text)

    def test_second_run_compares_against_the_first(self) -> None:
        """A passing run leaves a baseline that the next run is held to."""
        self.assertEqual(0, self.run_gate(60, 40)[0])
        self.assertEqual("60.00", self.baseline.read_text(encoding="utf-8").strip())
        code, text = self.run_gate(598, 402)
        self.assertEqual(1, code)
        self.assertIn("Previous baseline    : 60.00%", text)
        self.assertIn("dropped 0.20 points", text)

    def test_drop_within_tolerance_passes(self) -> None:
        self.baseline.write_text("60.00\n", encoding="utf-8")
        self.assertEqual(0, self.run_gate(5995, 4005)[0])

    def test_failing_run_does_not_lower_the_baseline(self) -> None:
        self.baseline.write_text("60.00\n", encoding="utf-8")
        self.assertEqual(1, self.run_gate(55, 45)[0])
        self.assertEqual("60.00", self.baseline.read_text(encoding="utf-8").strip())

    def test_empty_report_is_an_error(self) -> None:
        lcov = self.root / "empty.info"
        lcov.write_text("SF:/a.cpp\nend_of_record\n", encoding="utf-8")
        with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            self.assertEqual(2, gate.main([str(lcov), "--policy", str(self.policy)]))


class TestLibraryFloors(GateTestCase):
    def run_report(self, report: str) -> tuple[int, str]:
        self.policy.write_text(json.dumps({"line_floor_percent": 50.0, "max_regression_points": 0.1,
                                           "library_floors": {"$comment": "x", "src/libs/mne/fiff/": 80.0}}),
                               encoding="utf-8")
        lcov = self.root / "coverage.info"
        lcov.write_text(report, encoding="utf-8")
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(io.StringIO()):
            code = gate.main([str(lcov), "--policy", str(self.policy)])
        return code, out.getvalue()

    @staticmethod
    def record(path: str, hit: int, missed: int) -> str:
        return _lcov(hit, missed).replace("/src/libs/mne/a.cpp", path)

    def test_weak_library_fails_although_the_total_passes(self) -> None:
        code, text = self.run_report(self.record("src/libs/mne/fiff/a.cpp", 70, 30)
                                     + self.record("src/libs/mne/dsp/b.cpp", 900, 0))
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/fiff/ line coverage 70.00% is below its floor of 80.00%", text)

    def test_library_at_its_floor_passes(self) -> None:
        code, text = self.run_report(self.record("/home/ci/mne-cpp/src/libs/mne/fiff/a.cpp", 80, 20))
        self.assertEqual(0, code)
        self.assertIn("(measured 80.00%)", text)

    def test_library_missing_from_the_report_fails(self) -> None:
        code, text = self.run_report(self.record("src/libs/mne/dsp/b.cpp", 90, 10))
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/fiff/ has a coverage floor but no lines in the report", text)


_SCOPES = {"$comment": "x",
           "src/libs/": {"unit_depth": 2, "unit_line_percent": 80.0},
           "src/apps/": {"unit_depth": 1, "unit_line_percent": 60.0},
           "src/apps/mne_scan/plugins/": {"unit_depth": 1, "unit_line_percent": 50.0},
           "src/tools/": {"unit_depth": 2, "unit_line_percent": 70.0}}
_TOOL = "src/tools/forward/mne_x/"


class TestUnitFloors(GateTestCase):
    """AC-T1.12-1: scope minimums and per-unit floors from the policy."""

    def write_policy(self, scopes: dict | None = None, floors: dict | None = None) -> None:
        policy = {"line_floor_percent": 10.0, "max_regression_points": 0.1, "scope_minimums": scopes or _SCOPES}
        if floors is not None:
            policy["unit_floors"] = {"$comment": "x", **floors}
        self.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")

    def run_report(self, report: str, *extra: str) -> tuple[int, str]:
        lcov = self.root / "coverage.info"
        lcov.write_text(report, encoding="utf-8")
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(io.StringIO()):
            code = gate.main([str(lcov), "--policy", str(self.policy), *extra])
        return code, out.getvalue()

    @staticmethod
    def record(path: str, hit: int, missed: int) -> str:
        return _lcov(hit, missed).replace("/src/libs/mne/a.cpp", path)

    def test_tool_below_its_floor_fails(self) -> None:
        self.write_policy(floors={_TOOL: 70.0})
        code, text = self.run_report(self.record(_TOOL + "main.cpp", 69, 31)
                                     + self.record("src/libs/mne/fiff/a.cpp", 900, 0))
        self.assertEqual(1, code)
        self.assertIn(f"{_TOOL} line coverage 69.00% is below its floor of 70.00%", text)

    def test_tool_at_its_floor_passes(self) -> None:
        self.write_policy(floors={_TOOL: 70.0})
        code, text = self.run_report(self.record("/home/ci/mne-cpp/" + _TOOL + "main.cpp", 70, 30))
        self.assertEqual(0, code, text)

    def test_unit_without_floor_gets_the_scope_minimum(self) -> None:
        self.write_policy(floors={})
        code, text = self.run_report(self.record(_TOOL + "main.cpp", 69, 31))
        self.assertEqual(1, code)
        self.assertIn(f"{_TOOL} line coverage 69.00% is below the src/tools/ minimum of 70.00%", text)
        self.assertEqual(0, self.run_report(self.record(_TOOL + "main.cpp", 70, 30))[0])

    def test_unit_floor_overrides_the_scope_minimum(self) -> None:
        self.write_policy(floors={_TOOL: 30.0})
        self.assertEqual(0, self.run_report(self.record(_TOOL + "main.cpp", 30, 70))[0])

    def test_plugin_is_its_own_unit(self) -> None:
        """Files belong to the unit of the longest scope: the plugin, not the mne_scan application."""
        self.write_policy(floors={})
        report = (self.record("src/apps/mne_scan/plugins/hpi/hpi.cpp", 50, 50)
                  + self.record("src/apps/mne_scan/libs/scShared/a.cpp", 60, 40))
        code, text = self.run_report(report)
        self.assertEqual(0, code, text)
        self.assertIn("Unit src/apps/mne_scan/plugins/hpi/", text)
        self.assertIn("Unit src/apps/mne_scan/ ", text)

    def test_library_unit_is_the_library_directory(self) -> None:
        self.write_policy(floors={})
        code, text = self.run_report(self.record("src/libs/mne/fiff/detail/a.cpp", 79, 21))
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/fiff/ line coverage 79.00% is below the src/libs/ minimum of 80.00%", text)

    def test_scope_below_its_floor_fails(self) -> None:
        scopes = json.loads(json.dumps(_SCOPES))
        scopes["src/tools/"]["line_percent"] = 75.0
        self.write_policy(scopes, floors={_TOOL: 70.0, "src/tools/info/mne_y/": 70.0})
        code, text = self.run_report(self.record(_TOOL + "a.cpp", 70, 30)
                                     + self.record("src/tools/info/mne_y/a.cpp", 70, 30))
        self.assertEqual(1, code)
        self.assertIn("scope src/tools/ line coverage 70.00% is below its floor of 75.00%", text)

    def test_unit_floor_missing_from_the_report_fails(self) -> None:
        self.write_policy(floors={_TOOL: 70.0, "src/tools/info/mne_gone/": 50.0})
        code, text = self.run_report(self.record(_TOOL + "a.cpp", 80, 20))
        self.assertEqual(1, code)
        self.assertIn("src/tools/info/mne_gone/ has a unit floor but no lines in the report", text)

    def test_print_floors_rounds_down_to_whole_percent(self) -> None:
        self.write_policy(floors={})
        report = self.record(_TOOL + "a.cpp", 2, 1) + self.record("src/tools/info/mne_y/a.cpp", 709, 291)
        code, text = self.run_report(report, "--print-floors")
        self.assertEqual(0, code)
        self.assertEqual({_TOOL: 66.0, "src/tools/info/mne_y/": 70.0}, json.loads(text))

    def test_update_floors_ratchets_up_only(self) -> None:
        """Raised floors rise, higher floors stay, new units enter only at their scope minimum or above."""
        self.write_policy(floors={_TOOL: 60.0, "src/tools/info/mne_y/": 90.0})
        report = (self.record(_TOOL + "a.cpp", 75, 25) + self.record("src/tools/info/mne_y/a.cpp", 80, 20)
                  + self.record("src/tools/info/mne_new/a.cpp", 71, 29)
                  + self.record("src/tools/info/mne_weak/a.cpp", 10, 90))
        code, _ = self.run_report(report, "--update-floors")
        self.assertEqual(0, code)
        floors = json.loads(self.policy.read_text(encoding="utf-8"))["unit_floors"]
        self.assertEqual({"$comment": "x", "src/tools/forward/mne_x/": 75.0, "src/tools/info/mne_new/": 71.0,
                          "src/tools/info/mne_y/": 90.0}, floors)
        self.assertEqual("$comment", next(iter(floors)))

    def test_update_floors_pins_whole_percent_and_keeps_finer_floors(self) -> None:
        """70.9% pins 70; an existing 70.5 floor is not lowered to 70, and 71.4% raises it to 71."""
        self.write_policy(floors={"src/tools/info/mne_y/": 70.5})
        report = self.record(_TOOL + "a.cpp", 709, 291) + self.record("src/tools/info/mne_y/a.cpp", 709, 291)
        self.run_report(report, "--update-floors")
        floors = json.loads(self.policy.read_text(encoding="utf-8"))["unit_floors"]
        self.assertEqual(70.0, floors[_TOOL])
        self.assertEqual(70.5, floors["src/tools/info/mne_y/"])
        self.run_report(self.record(_TOOL + "a.cpp", 709, 291) + self.record("src/tools/info/mne_y/a.cpp", 714, 286),
                        "--update-floors")
        floors = json.loads(self.policy.read_text(encoding="utf-8"))["unit_floors"]
        self.assertEqual(71.0, floors["src/tools/info/mne_y/"])

    def test_update_floors_raises_scope_floor(self) -> None:
        scopes = json.loads(json.dumps(_SCOPES))
        scopes["src/tools/"]["line_percent"] = 50.0
        self.write_policy(scopes, floors={})
        self.run_report(self.record(_TOOL + "a.cpp", 3, 1), "--update-floors")
        policy = json.loads(self.policy.read_text(encoding="utf-8"))
        self.assertEqual(75.0, policy["scope_minimums"]["src/tools/"]["line_percent"])
        self.run_report(self.record(_TOOL + "a.cpp", 1, 1), "--update-floors")
        policy = json.loads(self.policy.read_text(encoding="utf-8"))
        self.assertEqual(75.0, policy["scope_minimums"]["src/tools/"]["line_percent"])
        self.assertEqual(75.0, policy["unit_floors"][_TOOL])


class TestPolicy(unittest.TestCase):
    def test_policy_is_consistent_with_release_gate_g2(self) -> None:
        policy = gate.load_policy(gate.POLICY_FILE)
        self.assertGreater(policy["line_floor_percent"], 20.0)
        self.assertLessEqual(policy["line_floor_percent"], 82.0)  # the v3.0.0 G2 combined minimum
        self.assertEqual(0.1, policy["max_regression_points"])

    def test_unit_minimums_are_the_v3_g2_floors(self) -> None:
        scopes = gate.scope_minimums(gate.load_policy(gate.POLICY_FILE))
        self.assertEqual({"src/libs/": 80.0, "src/apps/": 60.0, "src/apps/mne_scan/plugins/": 50.0, "src/apps/mne_scan/core/": 60.0,
                          "src/apps/mne_scan/app/": 60.0, "src/apps/mne_scan/ui/": 60.0, "src/apps/mne_scan/sdl/": 60.0, "src/tools/": 80.0},
                         {prefix: scope["unit_line_percent"] for prefix, scope in scopes.items()})

    def test_every_unit_floor_names_a_unit_directory(self) -> None:
        policy = gate.load_policy(gate.POLICY_FILE)
        scopes = gate.scope_minimums(policy)
        floors = gate.unit_floors(policy)
        self.assertTrue(floors)
        for unit, floor in floors.items():
            with self.subTest(unit=unit):
                self.assertEqual(unit, gate.unit_of(unit + "x.cpp", scopes)[1])
                self.assertTrue((_REPO_ROOT / unit).is_dir())
                self.assertEqual(floor, float(int(floor)), "unit floors are whole percent")


# The lint jobs run on a bare interpreter, so read the few keys under test without PyYAML.
def _block(text: str, header: str) -> str:
    """The lines indented under the first line equal to ``header`` (stripped)."""
    lines = text.splitlines()
    for index, line in enumerate(lines):
        if line.strip() == header:
            indent = len(line) - len(line.lstrip())
            body = []
            for following in lines[index + 1:]:
                if following.strip() and len(following) - len(following.lstrip()) <= indent:
                    break
                body.append(following)
            return "\n".join(body)
    raise AssertionError(f"no line {header!r}")


def _step(name: str) -> str:
    text = (_WORKFLOWS / "_reusable-tests.yml").read_text(encoding="utf-8")
    return _block(text, f"- name: {name}")


def _value(block: str, key: str) -> str | None:
    match = re.search(rf"^\s*{re.escape(key)}:\s*(.*?)\s*$", block, re.MULTILINE)
    return match.group(1) if match else None


class TestWorkflowWiring(unittest.TestCase):
    def test_release_branches_cannot_disable_coverage(self) -> None:
        """Staging and main pass literal true, with no commit-message override."""
        for name in ("staging.yml", "main.yml"):
            with self.subTest(workflow=name):
                text = (_WORKFLOWS / name).read_text(encoding="utf-8")
                call = _block(_block(text, "Tests:"), "with:")
                for key in ("with_code_coverage", "upload_codecov", "enforce_coverage_gate"):
                    self.assertEqual("true", _value(call, key), f"{name}: {key} must be the literal true")
                self.assertNotIn("skip-coverage", text)

    def test_restore_prefix_matches_saved_keys(self) -> None:
        """The saved key starts with the restore prefix, so the next run finds it."""
        save_key = _value(_step("Save coverage baseline"), "key")
        restore = _step("Restore previous coverage baseline")
        prefixes = [line.strip() for line in _block(restore, "restore-keys: |").splitlines() if line.strip()]
        self.assertTrue(save_key and prefixes)
        for prefix in prefixes:
            self.assertTrue(save_key.startswith(prefix), f"{save_key!r} does not start with {prefix!r}")

    def test_gate_uses_the_policy_script(self) -> None:
        run = _value(_step("Check coverage gate"), "run") or ""
        self.assertIn("scripts/quality/check_coverage_gate.py", run)
        self.assertIsNone(re.search(r"\bbc\b|ALLOWED_DROP|THRESHOLD", run))


if __name__ == "__main__":
    unittest.main()
