#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fixtures for scripts/quality/validate_workflow_scenarios.py (T23.1).
"""Fixtures for ``scripts/quality/validate_workflow_scenarios.py`` (TASK 23, T23.1)."""

from __future__ import annotations

import copy
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
_spec = importlib.util.spec_from_file_location("validate_workflow_scenarios", _REPO_ROOT / "scripts" / "quality" / "validate_workflow_scenarios.py")
assert _spec is not None and _spec.loader is not None
validator = importlib.util.module_from_spec(_spec)
sys.modules["validate_workflow_scenarios"] = validator
_spec.loader.exec_module(validator)

ORACLE = {"mne_version": "1.11.0", "peak": {"vertex": 70819, "label": "superiortemporal", "time": 0.0999}, "nsource": 7498}

SCENARIO = {
    "schema": "mne-cpp.workflow-scenario/1",
    "id": "mne-analyze/demo",
    "title": "Demo",
    "application": {"name": "mne_analyze"},
    "data": {"files": {"evoked": "resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"}},
    "oracles": {"demo": {"file": "oracle.json", "generator": "make_oracle.py", "mne_python": "1.11.0"}},
    "steps": [
        {
            "id": "open",
            "goal": "Open the evoked responses of the sample data",
            "command": "analyze.file.open",
            "params": {"file": "${data:evoked}"},
            "expect": [{"kind": "value", "pointer": "/files", "length": 1}],
        },
        {
            "id": "dspm",
            "goal": "Show where the dSPM estimate peaks",
            "command": "analyze.results.apply_inverse",
            "params": {"method": "dSPM"},
            "expect": [
                {"kind": "placement", "pointer": "/peak", "frame": "mri_surface_ras", "hemisphere": "lh",
                 "vertex": {"oracle": "demo:/peak/vertex"}, "label": {"oracle": "demo:/peak/label"}},
                {"kind": "value", "pointer": "/peak/time", "equals": {"oracle": "demo:/peak/time"}, "abs_tol": 1e-6},
                {"kind": "screenshot", "name": "dspm", "tile": "brain", "expected_anatomy": "dSPM peak on the left superior temporal gyrus"},
                {"kind": "error", "params": {"method": "nothing"}, "code": "invalid_params", "hint_contains": "method"},
                {"kind": "undo_redo", "state_command": "analyze.status"},
            ],
        },
        {
            "id": "forward",
            "goal": "Compute the forward solution",
            "command": "analyze.forward.compute",
            "params": {"file": "${out}/x-fwd.fif"},
            "wait": True,
        },
    ],
}

REGISTRY = {
    "schema": "mne-cpp.command-registry/1",
    "version": 1,
    "commands": [
        {"id": "analyze.file.open", "kind": "dialog", "params": {"type": "object", "properties": {"file": {"type": "string"}}, "additionalProperties": False}},
        {"id": "analyze.results.apply_inverse", "kind": "command",
         "params": {"type": "object", "properties": {"method": {"enum": ["dSPM", "MNE"]}}, "additionalProperties": False}},
        {"id": "analyze.forward.compute", "kind": "job", "params": {"type": "object", "properties": {"file": {"type": "string"}}}},
        {"id": "analyze.status", "kind": "status", "params": {"type": "object"}},
        {"id": "edit.undo", "kind": "command", "params": {"type": "object"}},
        {"id": "edit.redo", "kind": "command", "params": {"type": "object"}},
        {"id": "ui.screenshot", "kind": "command", "params": {"type": "object"}},
        {"id": "ui.inspect", "kind": "status", "params": {"type": "object"}},
    ],
}


class TestScenarios(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / "oracle.json").write_text(json.dumps(ORACLE), encoding="utf-8")
        (self.root / "make_oracle.py").write_text("# generator\n", encoding="utf-8")
        self.dir = self.root / "workflows"
        (self.dir / "mne-analyze").mkdir(parents=True)
        (self.root / "registry.json").write_text(json.dumps(REGISTRY), encoding="utf-8")

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def run_validator(self, scenario: dict, registry: bool = False, name: str = "demo") -> tuple:
        (self.dir / "mne-analyze" / f"{name}.scenario.json").write_text(json.dumps(scenario), encoding="utf-8")
        argv = ["--dir", str(self.dir), "--root", str(self.root)]
        if registry:
            argv += ["--registry", f"mne_analyze={self.root / 'registry.json'}"]
        output = io.StringIO()
        with redirect_stdout(output):
            code = validator.main(argv)
        return code, output.getvalue()

    def test_valid_scenario(self) -> None:
        code, output = self.run_validator(SCENARIO, registry=True)
        self.assertEqual(code, 0, output)
        self.assertIn("3 steps are valid against the registries of mne_analyze", output)

    def test_repository_scenarios_are_valid(self) -> None:
        """AC-T23.1-1: every committed scenario is valid."""
        output = io.StringIO()
        with redirect_stdout(output):
            code = validator.main([])
        self.assertEqual(code, 0, output.getvalue())

    def test_unknown_command_with_registry(self) -> None:
        """AC-T23.1-2: a scenario naming an unknown command is rejected."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][1]["command"] = "analyze.results.apply_everything"
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("'analyze.results.apply_everything' is no command of the registry", output)

    def test_withheld_command(self) -> None:
        """A command a profile withholds (MNE Inspect's writes) must be absent from the registry, and is then valid."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][0]["expect"].append({"kind": "error", "command": "analyze.project.write", "withheld": True,
                                               "params": {"file": "${out}/x.mna"}, "code": "read_only", "hint_contains": "MNE Analyze"})
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 0, output)
        scenario["steps"][0]["expect"][-1]["command"] = "analyze.status"
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("'analyze.status' is in the registry, but the scenario expects it withheld", output)

    def test_missing_oracle_value(self) -> None:
        """AC-T23.1-2: a reference to a value the oracle lacks is rejected."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][1]["expect"][1]["equals"] = {"oracle": "demo:/peak/sample"}
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("'demo:/peak/sample' is not in the oracle oracle.json", output)

    def test_unknown_oracle_name(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][1]["expect"][0]["vertex"] = {"oracle": "other:/peak/vertex"}
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("names no oracle", output)

    def test_screenshot_without_expected_anatomy(self) -> None:
        """AC-T23.1-2: a figure without its expected anatomy is rejected."""
        scenario = copy.deepcopy(SCENARIO)
        del scenario["steps"][1]["expect"][2]["expected_anatomy"]
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("expected_anatomy", output)

    def test_goal_names_a_command(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][0]["goal"] = "Run analyze.file.open on the evoked file"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("the goal names the command analyze.file.open", output)

    def test_unknown_placeholder(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][0]["params"]["file"] = "${data:raw}"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("${data:raw} is neither ${out} nor a file of data.files", output)

    def test_analyze_file_reference_must_be_a_whole_argument_from_a_prior_step(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        params = scenario["steps"][1]["params"]
        params["reference"] = "${file_id:open}"
        self.assertEqual(self.run_validator(scenario)[0], 0)
        for value in ("${file_id:dspm}", "${file_id:forward}", "${file_id:unknown}", "path/${file_id:open}"):
            params["reference"] = value
            code, output = self.run_validator(scenario)
            self.assertEqual(code, 1, value)
            self.assertIn("an earlier Analyze step", output)

    def test_prepared_data(self) -> None:
        """The tools of data.prepare are tools of src/tools whose arguments use ${out} and the files of data.files."""
        scenario = copy.deepcopy(SCENARIO)
        scenario.setdefault("data", {})["prepare"] = [{"tool": "mne_raw_to_bids", "args": ["--bids-root", "${out}/ds", "--raw", "${data:missing}"]},
                                                      {"tool": "mne_no_such_tool", "args": []}]
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("data.prepare[0]: ${data:missing} is neither ${out} nor a file of data.files", output)
        self.assertIn("data.prepare[1]: mne_no_such_tool is no tool of src/tools", output)
        del scenario["data"]["prepare"][1]
        scenario["data"]["prepare"][0]["args"] = ["--bids-root", "${out}/ds"]
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 0, output)

    def test_prepare_scripts_and_environment(self) -> None:
        """data.prepare may run a script of the repository; application.environment uses ${out} and data.files only."""
        scenario = copy.deepcopy(SCENARIO)
        scenario.setdefault("data", {})["prepare"] = [{"script": "scripts/release/make_manifest.py", "args": ["demo", "--out", "${out}/channels"]},
                                                      {"script": "scripts/release/no_such_script.py", "args": []}]
        scenario["application"]["environment"] = {"MNE_LAUNCHER_ROOT": "${out}/root", "MNE_CPP_POLICY": "${data:missing}"}
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("data.prepare[1]: scripts/release/no_such_script.py does not exist", output)
        self.assertIn("application.environment MNE_CPP_POLICY: ${data:missing} is neither ${out} nor a file of data.files", output)
        del scenario["data"]["prepare"][1]
        scenario["application"]["environment"]["MNE_CPP_POLICY"] = "${out}/channels/policy.json"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 0, output)
        # A prepared item is a tool or a script, not both
        scenario["data"]["prepare"][0]["tool"] = "mne_raw_to_bids"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("schema /data/prepare/0", output)

    def test_parameters_against_the_command_schema(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][1]["params"] = {"method": "beamformer"}
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("the parameters of 'analyze.results.apply_inverse' do not match its schema", output)

    def test_job_must_be_waited_for(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        del scenario["steps"][2]["wait"]
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("is a job; set \"wait\": true", output)

    def test_until_names_a_state_command_of_the_registry(self) -> None:
        """A step that waits polls a command of the registry; the schema wants its pointer and value."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][0]["until"] = {"command": "analyze.status", "pointer": "/state", "equals": "ready"}
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 0, output)
        scenario["steps"][0]["until"]["command"] = "analyze.state"
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("'analyze.state' is no command of the registry", output)
        # A value to reach or a least value of a number that grows, one of them
        del scenario["steps"][0]["until"]["equals"]
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("is not valid under any of the given schemas", output)
        scenario["steps"][0]["until"]["command"] = "analyze.status"
        scenario["steps"][0]["until"]["min"] = 3
        code, output = self.run_validator(scenario, registry=True)
        self.assertEqual(code, 0, output)
        scenario["steps"][0]["until"]["equals"] = "ready"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)

    def test_user_window_journey(self) -> None:
        """A live MCP journey has its consent phase, checks the window after every step, observes with observing
        commands only and is refused a command that changes something."""
        registry = copy.deepcopy(REGISTRY)
        for entry in registry["commands"]:
            entry["effects"] = ["observe"] if entry["id"] in ("analyze.status", "ui.inspect", "ui.screenshot") else ["configure"]
        (self.root / "registry.json").write_text(json.dumps(registry), encoding="utf-8")
        journey = copy.deepcopy(SCENARIO)
        journey["session"] = "user-window"
        journey["consent"] = {"observe": [{"command": "analyze.status"}], "refused": {"command": "analyze.file.open", "says": "changes the session"},
                              "remembered": {"command": "analyze.results.apply_inverse", "params": {"method": "MNE"}}}
        for step in journey["steps"]:
            step.setdefault("expect", []).append({"kind": "ui"})
        code, output = self.run_validator(journey, registry=True)
        self.assertEqual(code, 0, output)
        journey["steps"][2]["expect"] = []
        journey["consent"]["observe"] = [{"command": "analyze.file.open"}]
        journey["consent"]["refused"]["command"] = "analyze.status"
        code, output = self.run_validator(journey, registry=True)
        self.assertEqual(code, 1)
        self.assertIn("step 'forward': a user-window journey checks the window after every step", output)
        self.assertIn("consent.observe: 'analyze.file.open' changes something", output)
        self.assertIn("consent: 'analyze.status' only observes", output)
        del journey["consent"]
        self.assertIn("needs its consent phase", self.run_validator(journey)[1])
        headless = copy.deepcopy(SCENARIO)
        headless["consent"] = {"observe": [{"command": "analyze.status"}], "refused": {"command": "analyze.file.open", "says": "changes"}}
        self.assertIn("consent belongs to a user-window journey", self.run_validator(headless)[1])
        operated = copy.deepcopy(SCENARIO)
        operated["steps"][0]["as"] = "operator"
        self.assertIn("only a user-window journey or the MNE Scan service has an operator", self.run_validator(operated)[1])

    def test_id_follows_the_file(self) -> None:
        code, output = self.run_validator(SCENARIO, name="other")
        self.assertEqual(code, 1)
        self.assertIn("id 'mne-analyze/demo' is not 'mne-analyze/other'", output)

    def test_value_compares_with_something(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][0]["expect"] = [{"kind": "value", "pointer": "/files"}]
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("compares with nothing", output)

    def test_duplicate_step_ids(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["steps"][2]["id"] = "open"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("the id is used twice", output)

    def test_oracle_version_must_match(self) -> None:
        scenario = copy.deepcopy(SCENARIO)
        scenario["oracles"]["demo"]["mne_python"] = "1.10.0"
        code, output = self.run_validator(scenario)
        self.assertEqual(code, 1)
        self.assertIn("was made with MNE-Python 1.11.0", output)


if __name__ == "__main__":
    unittest.main()
