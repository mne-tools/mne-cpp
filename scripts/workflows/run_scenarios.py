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
  ``finite: true`` requires a numeric score, ``equals: null`` requires an explicitly withheld observation;
- ``placement``: hemisphere, vertex, label, position and coordinate frame; any ``[placement/...]`` warning the
  application logs during the step fails it;
- ``ui``: what ``ui.inspect`` reports (step, panel, visible and hidden tiles, the tile with the focus);
- ``screenshot``: ``ui.screenshot`` written next to the report with its expected anatomy, for the figure review;
- ``undo_redo``: ``edit.undo`` returns the state before the step, ``edit.redo`` the state after it;
- ``error``: invalid input gives the structured error with a hint and changes nothing: neither the state nor what the
  window shows (its step, side panel, tiles shown and hidden, the tile with the focus, a dialog or form);
- ``budget_s``: the step, its job included, ends in time.

A step with ``until`` polls a state command after its command until a value is reached (the end of a replay) or a
number has grown to a least value (the blocks a replay has processed); its expectations then see that command's last
result.

MNE Scan has no tool of its own: its acquisition service is served by the consolidated tools of mne_mcp, and the
gateway starts it with agents observing only (D23). The runner, standing in for the operator, starts the service
itself with ``mne_scan --headless --control --grant-agents --window``: the operator's grant for the session lets agents
act from the start (D67; the scenarios use simulated devices and file replays), and the service draws its window
without showing it, so ``ui.inspect`` and ``ui.screenshot`` work. Every command then runs through ``mne_command``
(action ``run``) of mne_mcp, which reaches the running service, and the service ends with ``scan.quit``.

A scenario with ``"session": "user-window"`` is a live MCP journey: the runner starts the application with its window
and ``--control`` as a user does, without a grant (MNE Scan: its service with ``--headless --control --window``). Its
``consent`` phase checks that the agent sees the instance with access ``observe``, that observing works, that an acting
command is refused (``forbidden``, worded by what it does) without changing anything and that the agent cannot grant
itself; then the runner grants as the operator: over an operator client of the control channel, through the window's
grant dialog (``ui.invoke`` of ``app.grant_agents`` and ``dialog.confirm.grant``) or ``control.grant``, never through the
agent. Every step then also gets a screenshot before and after it; a step that changes something but leaves the window
as it was fails, unless it says why (``unchanged_view``). A step with ``"as": "operator"`` runs over the operator's
client instead of the agent's, for what only the person at the window decides (MNE Scan's recording folder, a
stimulation protocol confirmed with limits, its emergency stop); the runner is the operator of the MNE Scan service it
starts for a headless scenario too. With ``consent.remembered`` the runner then remembers the
grant (``dialog.alternative.grant``), starts a second instance that lets agents act without a new grant, and revokes it
always, after which agents observe again and ``agents.act.<program>`` of ``settings.json`` is gone.

An Analyze step can use ``${file_id:step-id}`` as an entire parameter value to bind the single file ID
returned by a successful earlier command or completed job. Missing and ambiguous IDs fail before dispatch.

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
import socket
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
# How the runner starts them: MNE Scan's acquisition service with the operator's grant for the session, with its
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
# A live MCP journey (session "user-window"): the application as a user starts it, with its window and the control
# channel but no grant; the program and the name of its instance where they differ from the application's
USER_WINDOW = "user-window"
# How long a window may take to show what a step changed
VISIBLE_WAIT_S = 3.0
WINDOW_PROGRAMS = {"mne_anonymize": "mne_anonymize_gui", "mne_launcher": "mne_launcher_gui"}
INSTANCE_NAMES = {"mne_anonymize": "mne_anonymize_gui"}
# MNE Scan's acquisition service as a user starts it, with its window drawn for ui.inspect and ui.screenshot
USER_OPTIONS = {"mne_scan": ["--headless", "--control", "--window"]}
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
        environment = dict(os.environ, MNE_CPP_UPDATE_CHECK="0", MNE_CPP_OPEN_URLS="0", MNE_CPP_SETTINGS_DIR=str(self.settings), **(variables or {}))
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
        variables = {**os.environ, "MNE_CPP_UPDATE_CHECK": "0", "MNE_CPP_OPEN_URLS": "0", "MNE_CPP_SETTINGS_DIR": str(session.settings), **environment}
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


class OperatorClient:
    """The operator of an application, which the runner stands in for: a client of its control channel of kind
    "operator" (control.hello with the token of its instance file), as the application's own window is."""

    def __init__(self, settings: Path, pid: int, timeout_s: float = 120.0) -> None:
        files = sorted((settings / "instances").glob(f"*-{pid}.json"))
        if not files:
            raise RunnerError(f"no instance file of process {pid} in {settings / 'instances'}")
        instance = json.loads(files[0].read_text(encoding="utf-8"))
        self.connection = socket.create_connection((instance["host"], instance["port"]), timeout=timeout_s)
        self.stream = self.connection.makefile("rwb")
        self.counter = 0
        hello = self.call("control.hello", {"token": instance["token"], "client": {"name": "run_scenarios.py (operator)", "kind": "operator"}})
        if "error" in hello:
            raise RunnerError(f"the operator's hello was refused: {hello['error']}")

    def call(self, method: str, params: Optional[Dict[str, Any]] = None) -> Dict[str, Any]:
        """Runs @p method as the operator; returns {"result": ...} or {"error": {...}}."""
        self.counter += 1
        self.stream.write((json.dumps({"jsonrpc": "2.0", "id": self.counter, "method": method, "params": params or {}}) + "\n").encode("utf-8"))
        self.stream.flush()
        while True:
            line = self.stream.readline()
            if not line:
                raise RunnerError(f"{method}: the application closed the operator's control channel")
            reply = json.loads(line)
            if reply.get("id") == self.counter:
                break
        if "error" in reply:
            error = reply["error"]
            data = error.get("data") if isinstance(error.get("data"), dict) else {}
            return {"error": {"code": data.get("code", error.get("code")), "message": error.get("message"), "hint": data.get("hint", "")}}
        return {"result": reply.get("result")}

    def close(self) -> None:
        try:
            self.stream.close()
            self.connection.close()
        except OSError:
            pass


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


def substitute(value: Any, data: Dict[str, str], out: Path, file_ids: Optional[Dict[str, str]] = None) -> Any:
    if isinstance(value, str):
        def replace(match: "re.Match[str]") -> str:
            name = match.group(1)
            if name == "out":
                return str(out)
            if name.startswith("file_id:"):
                source = name.partition(":")[2]
                if match.group(0) != value or not file_ids or source not in file_ids:
                    raise RunnerError(f"{value}: expected a single Analyze file ID from an earlier successful step")
                return file_ids[source]
            return str(REPO_ROOT / data[name.partition(":")[2]])
        expanded = PLACEHOLDER.sub(replace, value)
        # A file ID can be the absolute path returned by the application. Keep path suffixes in
        # the same native spelling as their root, without rewriting opaque IDs, URLs or labels.
        if os.name == "nt" and value.startswith(("${out}/", "${data:")) and Path(expanded).is_absolute():
            return str(Path(expanded))
        return expanded
    if isinstance(value, dict):
        return {key: substitute(item, data, out, file_ids) for key, item in value.items()}
    if isinstance(value, list):
        return [substitute(item, data, out, file_ids) for item in value]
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
        return got is want
    if isinstance(want, (int, float)) and isinstance(got, (int, float)):
        if not abs_tol and not rel_tol:
            return got == want  # Keep integer sample clocks exact above 2**53.
        return math.isclose(float(got), float(want), rel_tol=rel_tol, abs_tol=abs_tol)
    return got == want


def describe(value: Any) -> str:
    text = json.dumps(value)
    return text if len(text) < 120 else text[:117] + "..."


def contains_text(text: str, expected: str) -> bool:
    """Match portable path fragments in native Windows paths, including paths in recovery hints."""
    if expected in text:
        return True
    if os.name != "nt" or "/" not in expected or "://" in expected:
        return False
    return any(expected in path.replace("\\", "/") for path in re.findall(r"(?:[a-zA-Z]:[\\/]|\\\\)[^\r\n]*", text))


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
    numeric = type(got) is int or (isinstance(got, float) and math.isfinite(got))
    if expectation.get("finite") and not numeric:
        failures.append(f"{pointer} is {describe(got)}, expected a finite number")
    if "min" in expectation and not (numeric and got >= expectation["min"]):
        failures.append(f"{pointer} is {describe(got)}, expected at least {expectation['min']}")
    if "max" in expectation and not (numeric and got <= expectation["max"]):
        failures.append(f"{pointer} is {describe(got)}, expected at most {expectation['max']}")
    if "contains" in expectation:
        text = got if isinstance(got, str) else json.dumps(got)
        if not contains_text(text, expectation["contains"]):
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
    control = inspected.get("control", {}) if isinstance(inspected, dict) else {}
    if "badge" in expectation:
        badge = control.get("badge", "") if isinstance(control, dict) else ""
        if (expectation["badge"] == "" and badge) or expectation["badge"] not in (badge or ""):
            failures.append(f"the status bar shows the agents badge {describe(badge)}, expected {describe(expectation['badge'])}")
    if "banners" in expectation:
        banners = inspected.get("banners", []) if isinstance(inspected, dict) else []
        titles = [banner.get("title", "") for banner in banners if isinstance(banner, dict)]
        if titles != expectation["banners"]:
            failures.append(f"the window shows the banners {describe(titles)}, expected {describe(expectation['banners'])}")
    if "dialog" in expectation:
        dialog = inspected.get("dialog") if isinstance(inspected, dict) else None
        shown = dialog.get("id", "") if isinstance(dialog, dict) else ""
        if shown != expectation["dialog"]:
            failures.append(f"the window shows the dialog {describe(shown)}, expected {describe(expectation['dialog'])}")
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


def window_layout(inspected: Any) -> Optional[Dict[str, Any]]:
    """What a window shows of its layout (ui.inspect): its step and side panel, the tiles shown and hidden, the tile
    with the focus, a dialog or form; none without a window."""
    if not isinstance(inspected, dict) or "tiles" not in inspected:
        return None
    state = inspected.get("state", {})
    state = state if isinstance(state, dict) else {}
    dialog = inspected.get("dialog")
    return {"step": state.get("step"), "side_panel": state.get("side_panel"),
            "tiles": [tile.get("id") for tile in inspected.get("tiles", []) if isinstance(tile, dict) and not tile.get("hidden", False)],
            "hidden": sorted(tile.get("id") for tile in inspected.get("tiles", []) if isinstance(tile, dict) and tile.get("hidden", False)),
            "focused": inspected.get("focused"), "dialog": dialog.get("id") if isinstance(dialog, dict) else dialog, "form": inspected.get("form")}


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
        # A live MCP journey: a screenshot before and after every step that changes something
        self.user_window = scenario.get("session") == USER_WINDOW
        self.effects: Dict[str, List[str]] = {}
        # The operator's client of a user-window journey, for its steps "as": "operator"
        self.operator: Optional["OperatorClient"] = None
        self.file_ids: Dict[str, str] = {}

    def remember_file(self, step: Dict[str, Any], result: Any) -> None:
        """Keep only an unambiguous Analyze file ID, never an arbitrary result string or an output path."""
        if self.application != "mne_analyze" or not isinstance(result, dict):
            return
        ids = result.get("ids", [result.get("id")])
        if isinstance(ids, list) and len(ids) == 1 and isinstance(ids[0], str) and re.fullmatch(r"f[0-9]+", ids[0]):
            self.file_ids[step["id"]] = ids[0]

    def read_effects(self) -> None:
        """The effects of every command of the running instance (mne_command search), to tell steps that change
        something from those that observe."""
        reply = self.session.request("tools/call", {"name": "mne_command", "arguments": {"action": "search", "query": "", "detail": "full"}})
        entries = ((reply.get("structuredContent") or {}).get("result") or {}).get("entries", [])
        self.effects = {entry["id"]: list(entry.get("effects", [])) for entry in entries if "id" in entry}

    def changes(self, command: str) -> bool:
        if command in ("ui.inspect", "ui.screenshot", "ui.commands", "ui.menus", "ui.tiles.list"):
            return False
        return set(self.effects.get(command, ["unknown"])) != {"observe"}

    def window_shot(self, name: str) -> Tuple[Optional[Path], str]:
        """A screenshot of the whole window into screenshots/steps; the file and an error."""
        file = self.out / "screenshots" / "steps" / f"{name}.png"
        file.parent.mkdir(parents=True, exist_ok=True)
        shot = self.call("ui.screenshot", {"file": str(file), "width": self.size[0], "height": self.size[1]})
        if "error" in shot:
            return None, f"screenshot {name}: {shot['error'].get('message')}"
        return file, ""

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

        watched = self.user_window and self.changes(step["command"])
        shot_before: Optional[Path] = None
        if watched:
            shot_before, failed = self.window_shot(f"{step['id']}-before")
            report.failures += [failed] if failed else []
        started = time.monotonic()
        result = self.run_command(step, report)
        if result is not None and "until" in step:
            result = self.wait_until(step["until"], step.get("budget_s", 600) - (time.monotonic() - started), report)
        report.seconds = time.monotonic() - started
        if watched and result is not None:
            # The window after the step shows what its ui expectations say (it follows the service a moment later)
            self.settle_ui(expectations)
            report.failures += self.visible_change(step, shot_before, report)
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
        if not report.failures:
            self.remember_file(step, result)
        return report

    def settle_ui(self, expectations: List[Dict[str, Any]]) -> None:
        """Waits up to VISIBLE_WAIT_S until the window shows what the ui expectations of the step say; they are checked
        (and fail) later."""
        checks = [expectation for expectation in expectations if expectation["kind"] == "ui"]
        deadline = time.monotonic() + VISIBLE_WAIT_S
        while checks and time.monotonic() < deadline:
            inspected = self.state("ui.inspect") or {}
            if not any(check_ui(check, inspected) for check in checks):
                return
            time.sleep(0.2)

    def visible_change(self, step: Dict[str, Any], before: Optional[Path], report: StepReport) -> List[str]:
        """The window after a step that changes something, for the figure review; the step fails when the window looks
        exactly as before it, unless the step says why (unchanged_view)."""
        after, failed = self.window_shot(f"{step['id']}-after")
        if after is None:
            return [failed]
        report.screenshots.append({"name": f"after {step['id']}", "file": str(after.relative_to(self.out_root)), "expected_anatomy": f"The window after: {step['goal']}"})
        if before is None or "unchanged_view" in step:
            return []
        # A window may show the change a moment later, e.g. once a catalog is fetched in the background
        deadline = time.monotonic() + VISIBLE_WAIT_S
        while before.read_bytes() == after.read_bytes() and time.monotonic() < deadline:
            time.sleep(0.5)
            self.window_shot(f"{step['id']}-after")
        if before.read_bytes() == after.read_bytes():
            return [f"{step['command']} reported success, but the window looks exactly as before it (nothing visible changed; "
                    "a step that changes nothing on screen says why in unchanged_view)"]
        return []

    def run_command(self, step: Dict[str, Any], report: StepReport) -> Any:
        try:
            params = substitute(step.get("params", {}), self.data, self.out, self.file_ids)
        except RunnerError as error:
            report.failures.append(str(error))
            return None
        if step.get("as") == "operator":
            if self.operator is None:
                report.failures.append(f"{step['command']} runs as the operator, which only a user-window journey has")
                return None
            reply = self.operator.call(step["command"], params)
        else:
            reply = self.call(step["command"], params)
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
        reply = self.call("app.job", {"job": str(job), "wait_s": min(3600, step.get("budget_s", 3600))})
        status = reply.get("result") or {}
        if status.get("state") != "done":
            error = reply.get("error") or status.get("error") or status.get("message")
            # A long recovery hint can precede the cause in the serialized object. Keep them separate.
            if isinstance(error, dict) and error.get("message"):
                detail = f"{error.get('code', 'error')}: {error['message']}"
                if error.get("hint"):
                    detail += f" ({error['hint']})"
            else:
                detail = describe(error)
            report.failures.append(f"the job of {step['command']} is {status.get('state', 'unavailable')}: {detail}")
            return None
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
                reached = found and near(value, until["equals"], 0.0, 0.0)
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
            # The window shows what the service published a moment later, e.g. a banner after the status it pushes
            deadline = time.monotonic() + VISIBLE_WAIT_S
            failures = check_ui(expectation, self.state("ui.inspect") or {})
            while failures and time.monotonic() < deadline:
                time.sleep(0.2)
                failures = check_ui(expectation, self.state("ui.inspect") or {})
            return failures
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
        layout_before = window_layout(self.state("ui.inspect"))
        error = self.call(command, substitute(expectation["params"], self.data, self.out)).get("error")
        if not error:
            failures.append(f"{command} {shown} succeeded, expected the error {expectation['code']}")
        else:
            if error.get("code") != expectation["code"]:
                failures.append(f"{command} {shown} gave the error {error.get('code')}, expected {expectation['code']}")
            if not contains_text(error.get("hint") or "", expectation["hint_contains"]):
                failures.append(f"the hint of {command} {shown} is '{error.get('hint')}', expected it to mention '{expectation['hint_contains']}'")
        ignore = tuple(expectation.get("ignore", []))
        differs = differences(comparable(state_before, ignore), comparable(self.state(self.state_command), ignore))
        if differs:
            failures.append(f"the refused {command} changed the state ({'; '.join(differs[:3])})")
        if layout_before is not None:
            moved = differences(layout_before, window_layout(self.state("ui.inspect")))
            if moved:
                failures.append(f"the refused {command} changed what the window shows ({'; '.join(moved[:3])})")
        return failures


# What an agent tries to grant itself, which every application refuses (EffectConsent)
SELF_GRANTS = {
    "frame": [{"command": "app.grant_agents", "params": {}}, {"command": "app.agents", "params": {"remember": True}},
              {"command": "ui.invoke", "params": {"command": "dialog.alternative.grant"}}],
    "mne_scan": [{"command": "control.grant", "params": {"always": True}}],
}


class UserWindow:
    """The application as a user runs it, with its window and the control channel but no grant, and its operator, whom
    the runner stands in for over an operator client of the control channel."""

    def __init__(self, run: "ScenarioRun", program: Path, options: List[str], instance: str, environment: Dict[str, str]) -> None:
        self.run = run
        self.program = program
        self.options = options
        self.instance = instance
        self.environment = environment
        self.how = run.scenario["consent"].get("grant", "control" if run.application in CONSOLIDATED else "dialog")
        self.service: Optional[Service] = None
        self.operator: Optional[OperatorClient] = None

    def start(self) -> None:
        self.service = Service(self.program, self.options, self.run.session, self.instance, self.environment, 120.0)
        self.operator = OperatorClient(self.run.session.settings, self.service.process.pid)
        self.run.operator = self.operator

    def stop(self) -> None:
        """Quits as the user would (app.quit, MNE Scan scan.quit), discarding unsaved changes when the window asks."""
        if self.service is None:
            return
        operator, service = self.operator, self.service

        def quit_call() -> None:
            if operator is None:
                raise RunnerError("no operator")
            operator.call(SERVICE_QUIT.get(self.run.application, "app.quit"))
            deadline = time.monotonic() + 5
            while service.process.poll() is None and time.monotonic() < deadline:
                time.sleep(0.2)
            if service.process.poll() is None:
                operator.call("ui.invoke", {"command": "dialog.confirm.close", "wait_s": 0})

        try:
            service.stop(quit_call if operator is not None else None)
        except (RunnerError, OSError):
            service.stop(None)
        if operator is not None:
            operator.close()
        self.service, self.operator = None, None
        self.run.operator = None

    def access(self, want: Optional[str] = None, timeout_s: float = 15.0) -> str:
        """The access mne_mcp reports for the instance ("observe" or "act"), waited for until it is @p want."""
        deadline = time.monotonic() + timeout_s
        while True:
            listed = self.run.session.instances(self.instance)
            access = str(listed[0].get("access", "")) if listed else ""
            if want is None or access == want or time.monotonic() >= deadline:
                return access
            time.sleep(0.2)

    def remembered(self) -> bool:
        """Whether agents.act.<program> of the settings remembers the grant."""
        file = self.run.session.settings / "settings.json"
        if not file.exists():
            return False
        settings = json.loads(file.read_text(encoding="utf-8"))
        return bool(((settings.get("agents") or {}).get("act") or {}).get(self.instance, False))

    def decide(self, grant: bool, always: bool) -> List[str]:
        """The operator grants (or revokes) for this session or always: through the window's dialog as a click would,
        or control.grant (control.revoke) of the operator client."""
        assert self.operator is not None
        verb = "grant" if grant else "revoke"
        if self.how == "control":
            reply = self.operator.call(f"control.{verb}", {"always": True} if always else {})
            return [f"the operator's control.{verb}: {reply['error']}"] if "error" in reply else []
        opened = self.operator.call("ui.invoke", {"command": f"app.{verb}_agents", "wait_s": 0})
        if "error" in opened:
            return [f"the operator's app.{verb}_agents: {opened['error']}"]
        dialog = ((opened.get("result") or {}).get("dialog") or {})
        if (dialog.get("id") if isinstance(dialog, dict) else None) != verb:
            # Revoking a grant of this session only asks nothing
            return [] if not grant and not always else [f"app.{verb}_agents opened no dialog '{verb}' ({describe(dialog)})"]
        chosen = self.operator.call("ui.invoke", {"command": f"dialog.{'alternative' if always else 'confirm'}.{verb}", "wait_s": 0})
        return [f"the operator's choice in the dialog '{verb}': {chosen['error']}"] if "error" in chosen else []


def self_grants(run: "ScenarioRun") -> List[Dict[str, Any]]:
    return run.scenario["consent"].get("self_grant", SELF_GRANTS.get(run.application, SELF_GRANTS["frame"]))


def refused_to_agent(run: "ScenarioRun", command: str, params: Dict[str, Any], what: str) -> List[str]:
    reply = run.call(command, params)
    if "error" not in reply:
        return [f"{what}: the agent's {command} {describe(params)} succeeded"]
    error = reply["error"]
    if error.get("code") != "forbidden":
        return [f"{what}: the agent's {command} gave {error.get('code')} ({error.get('message')}), expected forbidden"]
    if not error.get("hint"):
        return [f"{what}: the refusal of {command} has no hint"]
    return []


def consent_phase(run: "ScenarioRun", window: UserWindow) -> StepReport:
    """Agents observe a user's window until its operator lets them act, and cannot grant themselves; then the operator
    grants for this session."""
    consent = run.scenario["consent"]
    report = StepReport("consent", "Agents observe the window until its operator lets them act", "control.grant")
    started = time.monotonic()
    failures = report.failures
    access = window.access()
    if access != "observe":
        failures.append(f"mne_instances lists the user's {window.instance} with access {describe(access)}, expected observe")
    for item in consent.get("observe", []):
        reply = run.call(item["command"], substitute(item.get("params", {}), run.data, run.out))
        if "error" in reply:
            failures.append(f"observing with {item['command']} failed: {reply['error'].get('code')}: {reply['error'].get('message')}")
            continue
        for expectation in item.get("expect", []):
            failures += check_value(expectation, reply.get("result"), run.oracles)
    refused = consent["refused"]
    state_before = run.state(run.state_command)
    params = substitute(refused.get("params", {}), run.data, run.out)
    error = run.call(refused["command"], params).get("error")
    if not error:
        failures.append(f"{refused['command']} {describe(params)} succeeded before the operator's grant")
    else:
        if error.get("code") != "forbidden":
            failures.append(f"{refused['command']} before the grant gave {error.get('code')}, expected forbidden")
        if refused["says"] not in (error.get("message") or ""):
            failures.append(f"the refusal of {refused['command']} reads '{error.get('message')}', expected it to say '{refused['says']}'")
        if not error.get("hint"):
            failures.append(f"the refusal of {refused['command']} has no hint")
    differs = differences(comparable(state_before), comparable(run.state(run.state_command)))
    if differs:
        failures.append(f"the refused {refused['command']} changed the state ({'; '.join(differs[:3])})")
    for item in self_grants(run):
        failures += refused_to_agent(run, item["command"], item.get("params", {}), "an agent granting itself")
    if window.access() != "observe" or window.remembered():
        failures.append("the agent's own grant changed what agents may do")
    # The operator grants for this session
    failures += window.decide(grant=True, always=False)
    if window.access("act") != "act":
        failures.append("after the operator's grant mne_instances does not list the instance with access act")
    if run.application not in CONSOLIDATED:
        failures += check_ui({"badge": "Agents may act", "dialog": ""}, run.state("ui.inspect") or {})
    report.seconds = time.monotonic() - started
    return report


def remembered_phase(run: "ScenarioRun", window: UserWindow) -> StepReport:
    """The operator always lets agents act: a second instance needs no grant (but for stimulation), the agent cannot
    change it, and revoked always, agents observe again and the settings forget it."""
    check = run.scenario["consent"]["remembered"]
    report = StepReport("remembered", "The operator always lets agents act; a new window needs no grant, until it is revoked always", "control.grant")
    started = time.monotonic()
    failures = report.failures
    failures += window.decide(grant=True, always=True)
    if not window.remembered():
        failures.append(f"agents.act.{window.instance} of settings.json does not remember the grant")
    forget = {"command": "control.revoke", "params": {"always": True}} if run.application in CONSOLIDATED else {"command": "app.agents", "params": {"remember": False}}
    failures += refused_to_agent(run, forget["command"], forget["params"], "an agent forgetting the remembered grant")
    params = substitute(check.get("params", {}), run.data, run.out)
    window.stop()
    try:
        window.start()
    except RunnerError as error:
        failures.append(f"the second instance did not start: {error}")
        return report
    if window.access("act") != "act":
        failures.append("the second instance does not let agents act without a new grant")
    reply = run.call(check["command"], params)
    if "error" in reply:
        failures.append(f"{check['command']} in the second instance failed: {reply['error'].get('code')}: {reply['error'].get('message')}")
    if run.application not in CONSOLIDATED:
        failures += check_ui({"badge": "always"}, run.state("ui.inspect") or {})
    failures += window.decide(grant=False, always=True)
    if window.remembered():
        failures.append("revoked always, settings.json still remembers the grant")
    if window.access("observe") != "observe":
        failures.append("revoked always, agents still may act")
    failures += refused_to_agent(run, check["command"], params, "after revoking always")
    report.seconds = time.monotonic() - started
    return report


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
    user_window = scenario.get("session") == USER_WINDOW
    if user_window:
        program = find_program(mcp.parent, WINDOW_PROGRAMS.get(application, application))
    else:
        program = find_program(mcp.parent, application) if application in SERVICE_OPTIONS else None
    if (user_window or application in SERVICE_OPTIONS) and program is None:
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
    if user_window:
        assert program is not None
        try:
            run_user_window(run, program, variables, report)
        finally:
            session.close()
            log = session.log_file(INSTANCE_NAMES.get(application, application))
            if log.exists():
                shutil.copy(log, out / f"{application}.log")
            shutil.rmtree(work, ignore_errors=True)
        return report
    try:
        if program is not None:
            options = [*SERVICE_OPTIONS[application], "--output", str(out), *scenario["application"].get("options", [])]
            try:
                service = Service(program, options, session, application, variables, 120.0)
                # The runner is the operator of the service it starts, for the steps only the operator runs
                run.operator = OperatorClient(session.settings, service.process.pid)
            except RunnerError as error:
                report.steps.append(StepReport("start", f"Start {application}", " ".join(options), failures=[str(error)]))
        if service is not None or program is None:
            for step in scenario["steps"]:
                report.steps.append(run.run_step(step))
    finally:
        if run.operator is not None:
            run.operator.close()
            run.operator = None
        if service is not None:
            service.stop(lambda: run.call(SERVICE_QUIT[application]))
        session.close()
        log = session.log_file(run.application)
        if log.exists():
            shutil.copy(log, out / f"{run.application}.log")
        shutil.rmtree(work, ignore_errors=True)
    return report


def run_user_window(run: ScenarioRun, program: Path, variables: Dict[str, str], report: ScenarioReport) -> None:
    """A live MCP journey: the window as a user starts it, the consent phase, the steps, and the remembered grant."""
    application = run.application
    size = f"{run.size[0]}x{run.size[1]}"
    options = list(USER_OPTIONS.get(application, ["--control", "--size", size]))
    if application in SERVICE_OPTIONS:
        options += ["--output", str(run.out)]
    elif run.theme == "dark":
        options.append("--dark")
    options += substitute(run.scenario["application"].get("options", []), run.data, run.out)
    window = UserWindow(run, program, options, INSTANCE_NAMES.get(application, application), variables)
    try:
        try:
            window.start()
        except (RunnerError, OSError) as error:
            report.steps.append(StepReport("start", f"Start {application} with its window", " ".join(options), failures=[str(error)]))
            return
        run.read_effects()
        consent = consent_phase(run, window)
        report.steps.append(consent)
        if consent.failures and window.access() != "act":
            return
        for step in run.scenario["steps"]:
            report.steps.append(run.run_step(step))
        if "remembered" in run.scenario["consent"]:
            report.steps.append(remembered_phase(run, window))
    finally:
        window.stop()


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


def scenario_files(ids: List[str]) -> List[Path]:
    """Use the same set of requested journeys in deterministic and agent runs, or reject the selection."""
    files = sorted(SCENARIO_DIR.rglob(f"*{SUFFIX}"))
    if not ids:
        return files
    available = {f"{path.parent.name}/{path.name[: -len(SUFFIX)]}": path for path in files}
    requested = set(ids)
    unknown = requested.difference(available)
    if unknown:
        raise RunnerError(f"no scenario {', '.join(sorted(unknown))}")
    return [path for name, path in available.items() if name in requested]


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--bin", type=Path, required=True, help="the folder of mne_mcp and the applications")
    parser.add_argument("--out", type=Path, required=True, help="where the report, screenshots and outputs go")
    parser.add_argument("--scenario", action="append", default=[], help="only this scenario id; may be repeated; unknown ids fail before replay")
    parser.add_argument("--timeout", type=float, default=120, help="seconds mne_mcp waits for a reply of an application")
    arguments = parser.parse_args(argv)
    try:
        mcp = find_mcp(arguments.bin)
        files = scenario_files(arguments.scenario)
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
