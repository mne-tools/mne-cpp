#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Replay runner of the workflow scenarios (TASK 23, T23.2, D56).
"""Replay the workflow scenarios of ``src/tests/workflows`` against the built applications (TASK 23, T23.2).

Each application is started headless through ``mne_mcp`` (the path agents take), and every step runs its reference
command exactly. The runner checks every expectation of the step:

- ``value``: a JSON pointer into the result against a literal or an MNE-Python oracle, with tolerances;
- ``placement``: hemisphere, vertex, label, position and coordinate frame; any ``[placement/...]`` warning the
  application logs during the step fails it;
- ``ui``: what ``ui.inspect`` reports (step, panel, visible and hidden tiles, the tile with the focus);
- ``screenshot``: ``ui.screenshot`` written next to the report with its expected anatomy, for the figure review;
- ``undo_redo``: ``edit.undo`` returns the state before the step, ``edit.redo`` the state after it;
- ``error``: invalid input gives the structured error with a hint and changes nothing;
- ``budget_s``: the step, its job included, ends in time.

A step with ``until`` polls a state command after its command until a value is reached (the end of a replay) or a
number has grown to a least value (the blocks a replay has processed); its expectations then see that command's last
result.

MNE Scan has no tool of its own: its acquisition service is served by the consolidated tools of mne_mcp, and the
gateway starts it with agents observing only (D23). The runner, standing in for the operator, starts the service
itself with ``mne_scan --headless --control --grant-agents --window``: agents may act from the start, on simulated
devices and file replays only (the service refuses hardware for its whole life), and the service draws its window
without showing it, so ``ui.inspect`` and ``ui.screenshot`` work. Every command then runs through ``mne_command``
(action ``run``) of mne_mcp, which reaches the running service, and the service ends with ``scan.quit``.

It writes ``report.json`` and ``report.md`` with the screenshots to ``--out`` and fails when an expectation is not
met. Scenarios whose data is missing are skipped and say so.

Usage
-----
    python3 scripts/workflows/run_scenarios.py --bin out/Release/bin --out build/workflows
    python3 scripts/workflows/run_scenarios.py --bin out/Release/bin --out build/workflows --scenario mne-analyze/cookbook-auditory

Exit codes
----------
    0   every expectation of every scenario that ran was met
    1   an expectation failed
    2   the runner could not run (no mne_mcp, unreadable scenario)
"""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
SCENARIO_DIR = REPO_ROOT / "src" / "tests" / "workflows"
SUFFIX = ".scenario.json"
PLACEHOLDER = re.compile(r"\$\{([^}]*)\}")
PLACEMENT_TAG = re.compile(r"\[placement/[a-z-]+\]")

# The tool of mne_mcp per application of a scenario
TOOLS = {"mne_analyze": "mne_app_analyze", "mne_inspect": "mne_app_inspect", "mne_browse": "mne_app_browse", "mne_anonymize": "mne_app_anonymize_gui", "mne_digitize": "mne_app_digitize", "mne_launcher": "mne_app_launcher"}
# Applications served by a consolidated tool of mne_mcp, which the runner starts itself as the operator would
CONSOLIDATED = {"mne_scan": "mne_command"}
# How the runner starts them: MNE Scan's acquisition service letting agents act on simulated devices only, with its
# window drawn offscreen for ui.inspect and ui.screenshot
SERVICE_OPTIONS = {"mne_scan": ["--headless", "--control", "--grant-agents", "--window"]}
SERVICE_QUIT = {"mne_scan": "scan.quit"}
# The state of a profile of another application's core is that application's, e.g. MNE Inspect's of MNE Analyze;
# MNE Launcher's is its list of installed components (its status fetches the manifest); MNE Browse's is browse.info
STATE_COMMANDS = {"mne_inspect": "analyze.status", "mne_launcher": "launcher.list", "mne_scan": "scan.status", "mne_browse": "browse.info"}
# How the applications name the coordinate frames of a placement
FRAMES = {
    "mri_surface_ras": ("MRI (surface RAS)", "mri_surface_ras"),
    "mri": ("MRI (surface RAS)", "MRI", "mri"),
    "scanner_ras": ("scanner RAS", "scanner_ras"),
    "head": ("head", "Head"),
    "device": ("device", "Device", "MEG device"),
    "fsaverage": ("fsaverage", "fsaverage (surface RAS)", "MRI (surface RAS)"),
    "mni": ("MNI", "mni", "MNI Talairach"),
}
DATA_SETS = {
    "MNE-sample-data": "resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
    "mne-cpp-test-data": "resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif",
    "fsaverage": "resources/data/MNE-sample-data/subjects/fsaverage/surf/lh.white",
}


class RunnerError(Exception):
    """The runner itself cannot go on."""


def resolve_pointer(document: Any, pointer: str) -> Tuple[bool, Any]:
    if pointer == "":
        return True, document
    current = document
    for raw in pointer.split("/")[1:]:
        token = raw.replace("~1", "/").replace("~0", "~")
        if isinstance(current, dict) and token in current:
            current = current[token]
        elif isinstance(current, list) and token.isdigit() and int(token) < len(current):
            current = current[int(token)]
        else:
            return False, None
    return True, current


class McpSession:
    """One mne_mcp process speaking MCP over standard input and output."""

    def __init__(self, mcp: Path, work: Path, out: Path, timeout_s: float, variables: Optional[Dict[str, str]] = None,
                 extra_arguments: Optional[List[str]] = None) -> None:
        self.settings = work / "settings"
        self.settings.mkdir(parents=True, exist_ok=True)
        # The applications mne_mcp starts inherit its environment, with the scenario's variables
        environment = dict(os.environ, MNE_CPP_UPDATE_CHECK="0", MNE_CPP_SETTINGS_DIR=str(self.settings), **(variables or {}))
        arguments = [str(mcp), "--no-tools", "--read-root", str(REPO_ROOT), "--write-root", str(out), "--timeout", str(int(timeout_s)), *(extra_arguments or [])]
        self.stderr = open(work / "mne_mcp.err", "w", encoding="utf-8")
        self.process = subprocess.Popen(arguments, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.stderr, text=True, env=environment)
        self.counter = 0
        self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "mne-cpp-replay", "version": "1"}})
        self.notify("notifications/initialized")

    def notify(self, method: str) -> None:
        assert self.process.stdin is not None
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.process.stdin.flush()

    def request(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        assert self.process.stdin is not None and self.process.stdout is not None
        self.counter += 1
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.counter, "method": method, "params": params}) + "\n")
        self.process.stdin.flush()
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise RunnerError("mne_mcp ended")
            message = json.loads(line)
            if message.get("id") == self.counter:
                if "error" in message:
                    raise RunnerError(f"{method}: {message['error']}")
                return message["result"]

    def call(self, tool: str, command: str, params: Dict[str, Any]) -> Dict[str, Any]:
        """Run a command; return {"result": ...} or {"error": {"code", "message", "hint"}}. Through a consolidated tool
        (mne_command) the command is its action "run"; the result is never shortened."""
        arguments: Dict[str, Any] = {"command": command, "params": params, "detail": "full"}
        if tool in CONSOLIDATED.values():
            arguments["action"] = "run"
        reply = self.request("tools/call", {"name": tool, "arguments": arguments})
        content = reply.get("structuredContent")
        if content is None:
            texts = [item.get("text", "") for item in reply.get("content", []) if item.get("type") == "text"]
            try:
                content = json.loads(texts[0]) if texts else {}
            except ValueError:
                content = {"error": {"code": "unreadable", "message": " ".join(texts), "hint": ""}}
        if content.get("error"):
            return {"error": content["error"]}
        return {"result": content.get("result")}

    def log_file(self, application: str) -> Path:
        return self.settings / "logs" / f"{application}_mcp.log"

    def instances(self, application: str) -> List[Dict[str, Any]]:
        """The running instances of an application that mne_mcp reaches."""
        reply = self.request("tools/call", {"name": "mne_instances", "arguments": {"action": "list"}})
        listed = ((reply.get("structuredContent") or {}).get("result") or {}).get("instances", [])
        return [instance for instance in listed if instance.get("application") == application]

    def close(self) -> None:
        try:
            if self.process.stdin:
                self.process.stdin.close()
            self.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            self.process.kill()
        self.stderr.close()


class Service:
    """An application the runner starts itself, as its operator would (MNE Scan's acquisition service), with its output
    in the log mne_mcp would give it; ended by its quit command, else by force."""

    def __init__(self, program: Path, options: List[str], session: McpSession, application: str, environment: Dict[str, str], timeout_s: float) -> None:
        self.application = application
        log = session.log_file(application)
        log.parent.mkdir(parents=True, exist_ok=True)
        self.log = open(log, "w", encoding="utf-8")
        variables = {**os.environ, "MNE_CPP_UPDATE_CHECK": "0", "MNE_CPP_SETTINGS_DIR": str(session.settings), **environment}
        self.process = subprocess.Popen([str(program), *options], stdout=self.log, stderr=subprocess.STDOUT, env=variables)
        deadline = time.monotonic() + timeout_s
        while not session.instances(application):
            if self.process.poll() is not None:
                self.log.close()
                raise RunnerError(f"{program.name} {' '.join(options)} ended ({self.process.returncode}) before it opened its control channel; see {log}")
            if time.monotonic() > deadline:
                self.stop(None)
                raise RunnerError(f"{program.name} {' '.join(options)} opened no control channel in {timeout_s:.0f} s")
            time.sleep(0.2)

    def stop(self, quit_call: Optional[Any]) -> None:
        """Asks the service to quit through @p quit_call, waits for it, ends it by force if it does not."""
        if self.process.poll() is None:
            if quit_call is None:
                self.process.kill()
            else:
                try:
                    quit_call()
                except RunnerError:
                    pass
        try:
            self.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait(timeout=30)
        self.log.close()


def find_program(bin_dir: Path, name: str) -> Optional[Path]:
    """A program in the folder of the programs, also inside its macOS bundle."""
    for candidate in (bin_dir / name, bin_dir / f"{name}.exe", bin_dir / f"{name}.app" / "Contents" / "MacOS" / name):
        if candidate.is_file():
            return candidate
    return None


@dataclass
class StepReport:
    id: str
    goal: str
    command: str
    seconds: float = 0.0
    failures: List[str] = field(default_factory=list)
    screenshots: List[Dict[str, str]] = field(default_factory=list)


@dataclass
class ScenarioReport:
    id: str
    title: str
    skipped: str = ""
    steps: List[StepReport] = field(default_factory=list)

    @property
    def failed(self) -> bool:
        return any(step.failures for step in self.steps)


def substitute(value: Any, data: Dict[str, str], out: Path) -> Any:
    if isinstance(value, str):
        def replace(match: "re.Match[str]") -> str:
            name = match.group(1)
            if name == "out":
                return str(out)
            return str(REPO_ROOT / data[name.partition(":")[2]])
        return PLACEHOLDER.sub(replace, value)
    if isinstance(value, dict):
        return {key: substitute(item, data, out) for key, item in value.items()}
    if isinstance(value, list):
        return [substitute(item, data, out) for item in value]
    return value


def expected_value(value: Any, oracles: Dict[str, Any]) -> Any:
    if isinstance(value, dict) and set(value) == {"oracle"}:
        name, _, pointer = value["oracle"].partition(":")
        found, resolved = resolve_pointer(oracles[name], pointer)
        if not found:
            raise RunnerError(f"{value['oracle']} is not in the oracle")
        return resolved
    return value


def near(got: Any, want: Any, abs_tol: float, rel_tol: float) -> bool:
    if isinstance(want, bool) or isinstance(got, bool):
        return got == want
    if isinstance(want, (int, float)) and isinstance(got, (int, float)):
        return math.isclose(float(got), float(want), rel_tol=rel_tol, abs_tol=abs_tol)
    return got == want


def describe(value: Any) -> str:
    text = json.dumps(value)
    return text if len(text) < 120 else text[:117] + "..."


def check_value(expectation: Dict[str, Any], result: Any, oracles: Dict[str, Any]) -> List[str]:
    pointer = expectation["pointer"]
    found, got = resolve_pointer(result, pointer)
    if not found:
        return [f"{pointer} is not in the result"]
    failures: List[str] = []
    if "equals" in expectation:
        want = expected_value(expectation["equals"], oracles)
        if not near(got, want, expectation.get("abs_tol", 0.0), expectation.get("rel_tol", 0.0)):
            failures.append(f"{pointer} is {describe(got)}, expected {describe(want)}")
    if "min" in expectation and not (isinstance(got, (int, float)) and got >= expectation["min"]):
        failures.append(f"{pointer} is {describe(got)}, expected at least {expectation['min']}")
    if "max" in expectation and not (isinstance(got, (int, float)) and got <= expectation["max"]):
        failures.append(f"{pointer} is {describe(got)}, expected at most {expectation['max']}")
    if "contains" in expectation:
        text = got if isinstance(got, str) else json.dumps(got)
        if expectation["contains"] not in text:
            failures.append(f"{pointer} does not contain '{expectation['contains']}'")
    if "length" in expectation and (not isinstance(got, (list, str, dict)) or len(got) != expectation["length"]):
        count = len(got) if isinstance(got, (list, str, dict)) else "no"
        failures.append(f"{pointer} has {count} entries, expected {expectation['length']}")
    return failures


def check_placement(expectation: Dict[str, Any], result: Any, oracles: Dict[str, Any]) -> List[str]:
    pointer = expectation["pointer"]
    found, place = resolve_pointer(result, pointer)
    if not found or not isinstance(place, dict):
        return [f"{pointer} is not a placement in the result"]
    failures: List[str] = []
    frame = place.get("frame")
    if frame not in FRAMES[expectation["frame"]]:
        failures.append(f"{pointer} is in the frame {describe(frame)}, expected {expectation['frame']}")
    if "hemisphere" in expectation and place.get("hemisphere") != expectation["hemisphere"]:
        failures.append(f"{pointer} is on {describe(place.get('hemisphere'))}, expected {expectation['hemisphere']}")
    for key in ("vertex", "label"):
        if key in expectation:
            want = expected_value(expectation[key], oracles)
            if place.get(key) != want:
                failures.append(f"{pointer}/{key} is {describe(place.get(key))}, expected {describe(want)}")
    if "position_mm" in expectation:
        want = expected_value(expectation["position_mm"], oracles)
        got = place.get("position_mm")
        tolerance = expectation.get("position_tol_mm", 0.0)
        if not isinstance(got, list) or len(got) != 3 or max(abs(a - b) for a, b in zip(got, want)) > tolerance:
            failures.append(f"{pointer}/position_mm is {describe(got)}, expected {describe(want)} within {tolerance} mm")
    return failures


def check_ui(expectation: Dict[str, Any], inspected: Dict[str, Any]) -> List[str]:
    failures: List[str] = []
    state = inspected.get("state", {}) if isinstance(inspected, dict) else {}
    if not isinstance(state, dict):
        # MNE Scan's window names its step and side panel at the top, its "state" is the acquisition's
        state = inspected
    if "step" in expectation and state.get("step") != expectation["step"]:
        failures.append(f"the window shows the step {describe(state.get('step'))}, expected {expectation['step']}")
    if "panel" in expectation and state.get("side_panel") != expectation["panel"]:
        failures.append(f"the side panel is {describe(state.get('side_panel'))}, expected {expectation['panel']}")
    focused = inspected.get("focused") if isinstance(inspected, dict) else None
    if "focused" in expectation and focused != expectation["focused"]:
        failures.append(f"the tile {describe(focused)} has the focus, expected {expectation['focused']}")
    tiles = inspected.get("tiles", []) if isinstance(inspected, dict) else []
    visible = {tile.get("id") for tile in tiles if not tile.get("hidden", False)}
    for tile in expectation.get("tiles_visible", []):
        if tile not in visible:
            failures.append(f"the tile '{tile}' is not shown (shown: {', '.join(sorted(t for t in visible if t))})")
    for tile in expectation.get("tiles_hidden", []):
        if tile in visible:
            failures.append(f"the tile '{tile}' is shown, expected hidden")
    return failures


def comparable(state: Any, ignore: Tuple[str, ...] = ()) -> Any:
    """A state without what changes on its own (running jobs, timings, the undo history) and the ignored pointers."""

    def strip(value: Any, pointer: str) -> Any:
        if isinstance(value, dict):
            return {key: strip(item, f"{pointer}/{key}") for key, item in value.items()
                    if key not in ("job", "jobs", "seconds", "history") and f"{pointer}/{key}" not in ignore}
        if isinstance(value, list):
            return [strip(item, f"{pointer}/{index}") for index, item in enumerate(value)]
        return value

    return strip(state, "")


def differences(want: Any, got: Any, pointer: str = "") -> List[str]:
    """Where two states differ, as JSON pointers with both values."""
    if isinstance(want, dict) and isinstance(got, dict):
        found: List[str] = []
        for key in sorted(set(want) | set(got)):
            found += differences(want.get(key), got.get(key), f"{pointer}/{key}")
        return found
    return [] if want == got else [f"{pointer or '/'} {describe(got)} instead of {describe(want)}"]


def placement_warnings(log: Path, offset: int) -> List[str]:
    """The [placement/...] warnings the application logged after @p offset, as failures."""
    if not log.exists():
        return []
    with open(log, encoding="utf-8", errors="replace") as handle:
        handle.seek(offset)
        return [f"placement warning: {line.strip()}" for line in handle if PLACEMENT_TAG.search(line)]


def data_missing(scenario: Dict[str, Any]) -> str:
    missing = [name for name in scenario.get("data", {}).get("requires", []) if not (REPO_ROOT / DATA_SETS[name]).exists()]
    missing += [path for path in scenario.get("data", {}).get("files", {}).values() if not (REPO_ROOT / path).exists()]
    return ", ".join(missing)


class ScenarioRun:
    """The steps of one scenario on one application session."""

    def __init__(self, scenario: Dict[str, Any], session: McpSession, out: Path, out_root: Path) -> None:
        self.scenario = scenario
        self.session = session
        self.out = out
        self.out_root = out_root
        self.application = scenario["application"]["name"]
        self.tool = TOOLS.get(self.application) or CONSOLIDATED[self.application]
        self.oracles = {name: json.loads((REPO_ROOT / spec["file"]).read_text(encoding="utf-8")) for name, spec in scenario.get("oracles", {}).items()}
        self.data = scenario.get("data", {}).get("files", {})
        self.theme = scenario["application"].get("theme", "")
        self.size = scenario["application"].get("size", [1440, 900])
        self.state_command = STATE_COMMANDS.get(self.application, self.application.replace("mne_", "") + ".status")

    def call(self, command: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        return self.session.call(self.tool, command, params or {})

    def state(self, command: str) -> Any:
        return self.call(command).get("result")

    def run_step(self, step: Dict[str, Any]) -> StepReport:
        report = StepReport(step["id"], step["goal"], step["command"])
        expectations = step.get("expect", [])
        log = self.session.log_file(self.application)
        log_offset = log.stat().st_size if log.exists() else 0
        before = {check.get("state_command", self.state_command): None for check in expectations if check["kind"] == "undo_redo"}
        for command in before:
            before[command] = self.state(command)

        started = time.monotonic()
        result = self.run_command(step, report)
        if result is not None and "until" in step:
            result = self.wait_until(step["until"], step.get("budget_s", 600) - (time.monotonic() - started), report)
        report.seconds = time.monotonic() - started
        if "budget_s" in step and report.seconds > step["budget_s"]:
            report.failures.append(f"took {report.seconds:.1f} s, the budget is {step['budget_s']} s")
        report.failures += placement_warnings(log, log_offset)
        if result is None and report.failures:
            return report
        for expectation in expectations:
            try:
                report.failures += self.check(expectation, step, result, before, report)
            except RunnerError as error:
                report.failures.append(str(error))
        return report

    def run_command(self, step: Dict[str, Any], report: StepReport) -> Any:
        reply = self.call(step["command"], substitute(step.get("params", {}), self.data, self.out))
        if "error" in reply:
            error = reply["error"]
            report.failures.append(f"{step['command']} failed: {error.get('code')}: {error.get('message')} ({error.get('hint')})")
            return None
        result = reply.get("result")
        if not step.get("wait"):
            return result
        job = result.get("job") if isinstance(result, dict) else None
        if job is None:
            report.failures.append(f"{step['command']} returned no job to wait for")
            return None
        status = self.call("app.job", {"job": str(job), "wait_s": min(3600, step.get("budget_s", 3600))}).get("result") or {}
        if status.get("state") != "done":
            report.failures.append(f"the job of {step['command']} is {status.get('state')}: {describe(status.get('error') or status.get('message'))}")
        return status.get("result")

    def wait_until(self, until: Dict[str, Any], seconds: float, report: StepReport) -> Any:
        """Polls until.command until the value at until.pointer equals until.equals (or is a number of at least
        until.min), for at most @p seconds; returns its last result, which the expectations of the step see."""
        deadline = time.monotonic() + max(0.0, seconds)
        while True:
            polled = self.call(until["command"], until.get("params", {})).get("result")
            found, value = resolve_pointer(polled, until["pointer"])
            if "min" in until:
                reached = found and isinstance(value, (int, float)) and not isinstance(value, bool) and value >= until["min"]
                wanted = f"at least {describe(until['min'])}"
            else:
                reached = found and value == until["equals"]
                wanted = describe(until["equals"])
            if reached:
                return polled
            if time.monotonic() >= deadline:
                report.failures.append(f"{until['command']} {until['pointer']} is {describe(value) if found else 'missing'}, it did not become {wanted} in time")
                return None
            time.sleep(0.2)

    def check(self, expectation: Dict[str, Any], step: Dict[str, Any], result: Any, before: Dict[str, Any], report: StepReport) -> List[str]:
        kind = expectation["kind"]
        if kind == "value":
            return check_value(expectation, result, self.oracles)
        if kind == "placement":
            return check_placement(expectation, result, self.oracles)
        if kind == "ui":
            return check_ui(expectation, self.state("ui.inspect") or {})
        if kind == "screenshot":
            return self.screenshot(expectation, report)
        if kind == "undo_redo":
            return self.undo_redo(expectation.get("state_command", self.state_command), before, tuple(expectation.get("ignore", [])))
        if kind == "error":
            return self.refused(expectation, step)
        return [f"unknown expectation {kind}"]

    def screenshot(self, expectation: Dict[str, Any], report: StepReport) -> List[str]:
        file = self.out / "screenshots" / f"{expectation['name']}.png"
        file.parent.mkdir(parents=True, exist_ok=True)
        params: Dict[str, Any] = {"file": str(file), "width": self.size[0], "height": self.size[1]}
        if "tile" in expectation:
            params.update({"tile": expectation["tile"], "width": 900, "height": 700})
        theme = expectation.get("theme", self.theme)
        if theme:
            params["theme"] = theme
        shot = self.call("ui.screenshot", params)
        if "error" in shot:
            return [f"screenshot {expectation['name']}: {shot['error'].get('message')}"]
        report.screenshots.append({"name": expectation["name"], "file": str(file.relative_to(self.out_root)), "expected_anatomy": expectation["expected_anatomy"]})
        return []

    def undo_redo(self, command: str, before: Dict[str, Any], ignore: Tuple[str, ...]) -> List[str]:
        failures: List[str] = []
        after = self.state(command)
        undone = self.call("edit.undo")
        if "error" in undone:
            return [f"undo failed: {undone['error'].get('message')}"]
        differs = differences(comparable(before[command], ignore), comparable(self.state(command), ignore))
        if differs:
            failures.append(f"undo did not return the state before the step ({command}: {'; '.join(differs[:3])})")
        redone = self.call("edit.redo")
        if "error" in redone:
            failures.append(f"redo failed: {redone['error'].get('message')}")
        else:
            differs = differences(comparable(after, ignore), comparable(self.state(command), ignore))
            if differs:
                failures.append(f"redo did not return the state after the step ({command}: {'; '.join(differs[:3])})")
        return failures

    def refused(self, expectation: Dict[str, Any], step: Dict[str, Any]) -> List[str]:
        failures: List[str] = []
        command = expectation.get("command", step["command"])
        shown = describe(expectation["params"])
        state_before = self.state(self.state_command)
        error = self.call(command, substitute(expectation["params"], self.data, self.out)).get("error")
        if not error:
            failures.append(f"{command} {shown} succeeded, expected the error {expectation['code']}")
        else:
            if error.get("code") != expectation["code"]:
                failures.append(f"{command} {shown} gave the error {error.get('code')}, expected {expectation['code']}")
            if expectation["hint_contains"] not in (error.get("hint") or ""):
                failures.append(f"the hint of {command} {shown} is '{error.get('hint')}', expected it to mention '{expectation['hint_contains']}'")
        ignore = tuple(expectation.get("ignore", []))
        differs = differences(comparable(state_before, ignore), comparable(self.state(self.state_command), ignore))
        if differs:
            failures.append(f"the refused {command} changed the state ({'; '.join(differs[:3])})")
        return failures


def prepare_data(scenario: Dict[str, Any], bin_dir: Path, out: Path) -> StepReport:
    """Runs the tools of data.prepare from the folder of the programs and its scripts with this Python; their failures
    are those of a step "prepare"."""
    report = StepReport("prepare", "Prepare the data of the scenario", "data.prepare")
    started = time.monotonic()
    data = scenario.get("data", {}).get("files", {})
    for prepare in scenario.get("data", {}).get("prepare", []):
        if "script" in prepare:
            name = prepare["script"]
            command = [sys.executable, str(REPO_ROOT / name)]
        else:
            name = prepare["tool"]
            program = next((candidate for candidate in (bin_dir / name, bin_dir / f"{name}.exe") if candidate.exists()), None)
            if program is None:
                report.failures.append(f"{name} is not in {bin_dir}: build it with the applications")
                break
            command = [str(program)]
        args = [str(substitute(arg, data, out)) for arg in prepare["args"]]
        try:
            done = subprocess.run([*command, *args], capture_output=True, text=True, timeout=600, check=False)
        except subprocess.TimeoutExpired:
            report.failures.append(f"{name} {' '.join(args)} did not end in 600 s")
            break
        if done.returncode != 0:
            report.failures.append(f"{name} {' '.join(args)} failed ({done.returncode}): {done.stderr.strip()[-300:]}")
            break
    report.seconds = time.monotonic() - started
    return report


def run_scenario(path: Path, mcp: Path, out_root: Path, timeout_s: float) -> ScenarioReport:
    scenario = json.loads(path.read_text(encoding="utf-8"))
    report = ScenarioReport(scenario["id"], scenario["title"])
    application = scenario["application"]["name"]
    if application not in TOOLS and application not in CONSOLIDATED:
        report.skipped = f"the runner does not drive {application} yet"
        return report
    program = find_program(mcp.parent, application) if application in SERVICE_OPTIONS else None
    if application in SERVICE_OPTIONS and program is None:
        report.skipped = f"{application} is not in {mcp.parent}: build it with the applications"
        return report
    missing = data_missing(scenario)
    if missing:
        report.skipped = f"missing data: {missing}"
        return report
    out = out_root / scenario["id"]
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    prepared = prepare_data(scenario, mcp.parent, out)
    if prepared.failures:
        report.steps.append(prepared)
        return report
    work = Path(tempfile.mkdtemp(prefix="mne-workflow-"))
    variables = substitute(scenario["application"].get("environment", {}), scenario.get("data", {}).get("files", {}), out)
    session = McpSession(mcp, work, out, timeout_s, variables)
    run = ScenarioRun(scenario, session, out, out_root)
    service: Optional[Service] = None
    try:
        if program is not None:
            options = [*SERVICE_OPTIONS[application], "--output", str(out), *scenario["application"].get("options", [])]
            try:
                service = Service(program, options, session, application, variables, 120.0)
            except RunnerError as error:
                report.steps.append(StepReport("start", f"Start {application}", " ".join(options), failures=[str(error)]))
        if service is not None or program is None:
            for step in scenario["steps"]:
                report.steps.append(run.run_step(step))
    finally:
        if service is not None:
            service.stop(lambda: run.call(SERVICE_QUIT[application]))
        session.close()
        log = session.log_file(run.application)
        if log.exists():
            shutil.copy(log, out / f"{run.application}.log")
        shutil.rmtree(work, ignore_errors=True)
    return report


def write_reports(reports: List[ScenarioReport], out: Path) -> None:
    document = {
        "schema": "mne-cpp.workflow-replay/1",
        "platform": f"{platform.system()} {platform.machine()}",
        "scenarios": [
            {
                "id": report.id,
                "title": report.title,
                "skipped": report.skipped,
                "passed": not report.failed and not report.skipped,
                "steps": [step.__dict__ for step in report.steps],
            }
            for report in reports
        ],
    }
    (out / "report.json").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    lines = ["# Workflow scenarios (replay)", ""]
    for report in reports:
        verdict = "skipped" if report.skipped else ("FAILED" if report.failed else "passed")
        lines += [f"## {report.id}: {verdict}", "", report.title, ""]
        if report.skipped:
            lines += [f"Skipped: {report.skipped}", ""]
            continue
        lines += ["| Step | Goal | Seconds | Result |", "|---|---|---|---|"]
        for step in report.steps:
            result = "ok" if not step.failures else "<br>".join(failure.replace("|", "\\|") for failure in step.failures)
            lines.append(f"| `{step.id}` | {step.goal} | {step.seconds:.1f} | {result} |")
        shots = [shot for step in report.steps for shot in step.screenshots]
        if shots:
            lines += ["", "### Screenshots for the figure review", ""]
            for shot in shots:
                lines += [f"**{shot['name']}**: {shot['expected_anatomy']}", "", f"![{shot['name']}]({shot['file']})", ""]
        lines.append("")
    (out / "report.md").write_text("\n".join(lines), encoding="utf-8")


def find_mcp(bin_dir: Path) -> Path:
    for candidate in (bin_dir / "mne_mcp", bin_dir / "mne_mcp.exe"):
        if candidate.is_file():
            return candidate
    raise RunnerError(f"no mne_mcp in {bin_dir}")


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--bin", type=Path, required=True, help="the folder of mne_mcp and the applications")
    parser.add_argument("--out", type=Path, required=True, help="where the report, screenshots and outputs go")
    parser.add_argument("--scenario", action="append", default=[], help="only this scenario id; may be repeated")
    parser.add_argument("--timeout", type=float, default=120, help="seconds mne_mcp waits for a reply of an application")
    arguments = parser.parse_args(argv)
    try:
        mcp = find_mcp(arguments.bin)
        files = sorted(SCENARIO_DIR.rglob(f"*{SUFFIX}"))
        if arguments.scenario:
            files = [path for path in files if f"{path.parent.name}/{path.name[: -len(SUFFIX)]}" in arguments.scenario]
            if not files:
                raise RunnerError(f"no scenario {', '.join(arguments.scenario)}")
        arguments.out.mkdir(parents=True, exist_ok=True)
        reports = []
        for path in files:
            report = run_scenario(path, mcp, arguments.out.resolve(), arguments.timeout)
            reports.append(report)
            verdict = f"skipped ({report.skipped})" if report.skipped else ("FAILED" if report.failed else "passed")
            print(f"{report.id}: {verdict}")
            for step in report.steps:
                for failure in step.failures:
                    print(f"  {step.id}: {failure}")
        write_reports(reports, arguments.out)
    except (RunnerError, OSError, ValueError) as error:
        print(f"ERROR: {error}")
        return 2
    print(f"report: {arguments.out / 'report.md'}")
    return 1 if any(report.failed for report in reports) else 0


if __name__ == "__main__":
    sys.exit(main())
