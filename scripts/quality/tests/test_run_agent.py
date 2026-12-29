#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests of the agent runner of the workflow scenarios (scripts/workflows/run_agent.py, T23.3).
"""Tests of ``scripts/workflows/run_agent.py`` and ``compare_agent_report.py`` (TASK 23, T23.3).

No network, no model and no application: a fake mne_mcp plays a tiny MNE Analyze, a scripted agent plays tool calls
through it and logs them as ``mne_mcp --log`` does, the replay-check backend drives it through a fake MCP client, and
the Copilot backend runs against a fake process that writes the CLI's JSON events. ``fixtures/agent_runner`` holds a
call log recorded from the real mne_mcp (``mne_mcp-calls.jsonl``) and Copilot CLI events written after the
session-events schema of the pinned CLI version (``copilot-events.jsonl``; not recorded: that needs a login).
"""

from __future__ import annotations

import argparse
import contextlib
import copy
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple
from unittest import mock

_REPO_ROOT = Path(__file__).resolve().parents[3]
_WORKFLOWS = _REPO_ROOT / "scripts" / "workflows"
_FIXTURES = Path(__file__).resolve().parent / "fixtures" / "agent_runner"
sys.path.insert(0, str(_WORKFLOWS))


def _load(name: str) -> Any:
    spec = importlib.util.spec_from_file_location(name, _WORKFLOWS / f"{name}.py")
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


replay = _load("run_scenarios")
comparison = _load("compare_agent_report")
agent = _load("run_agent")

DATA = "src/tests/workflows/scenario.schema.json"
SCENARIO: Dict[str, Any] = {
    "id": "mne-analyze/fake",
    "title": "Open, inspect and fit",
    "application": {"name": "mne_analyze"},
    "data": {"files": {"raw": DATA}},
    "agent": {"goal": "Open the recording, look at it and fit dipoles."},
    "steps": [
        {"id": "open", "goal": "Open the raw recording", "command": "analyze.file.open", "params": {"file": "${data:raw}"},
         "expect": [{"kind": "value", "pointer": "/kind", "equals": "raw"}, {"kind": "ui", "step": "data"},
                    {"kind": "undo_redo", "state_command": "analyze.status"}]},
        {"id": "inspect", "goal": "See how many samples the recording has", "command": "analyze.file.contents", "params": {"structure": False},
         "budget_s": 10, "expect": [{"kind": "value", "pointer": "/facts/0/value", "contains": "6007 samples"}]},
        {"id": "fit", "goal": "Fit dipoles to the response", "command": "analyze.dipoles.fit", "params": {"condition": 0}, "wait": True,
         "expect": [{"kind": "value", "pointer": "/count", "equals": 7},
                    {"kind": "error", "params": {"condition": 9}, "code": "invalid_params", "hint_contains": "condition"}]},
    ],
}
REGISTRY = {
    "analyze.file.open": ["configure"], "analyze.file.contents": ["observe"], "analyze.status": ["observe"], "ui.inspect": ["observe"],
    "analyze.dipoles.fit": ["configure"], "app.job": ["observe"], "app.about": ["observe"], "edit.undo": ["configure"],
    "edit.redo": ["configure"], "ui.commands": ["observe"],
}
MCP = Path("/opt/mne/bin/mne_mcp")


class FakeSession(replay.McpSession):
    """mne_mcp with a tiny MNE Analyze: files to open, a report, a dipole fit as a job, undo and redo."""

    def __init__(self, folder: Path) -> None:  # noqa: D107 - no process
        self.folder = folder
        self.settings = folder / "settings"
        self.files: List[str] = []
        self.undone: List[str] = []
        self.calls: List[Tuple[str, Dict[str, Any]]] = []
        self.variables: Dict[str, str] = {}

    def request(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        assert method == "tools/call"
        name, arguments = params["name"], params["arguments"]
        if name == "mne_command" and arguments.get("action") == "search":
            words = arguments.get("query", "").split()
            entries = [{"id": key, "label": key.split(".")[-1].title(), "effects": effects} for key, effects in REGISTRY.items()
                       if all(word in key for word in words)]
            return self.reply({"result": {"entries": entries}})
        if name == "mne_command" and arguments.get("action") == "describe":
            return self.reply({"result": {"id": arguments["command"], "params": {"properties": {"file": {"type": "string"}}, "required": ["file"]}}})
        command = arguments.get("command", "")
        self.calls.append((command, arguments.get("params") or {}))
        return self.run(command, arguments.get("params") or {})

    @staticmethod
    def reply(content: Dict[str, Any]) -> Dict[str, Any]:
        failed = "error" in content
        text = json.dumps(content) if not failed else f"failed ({content['error']['code']}): {content['error']['message']}. Hint: {content['error']['hint']}"
        return {"isError": failed, "content": [{"type": "text", "text": text}], "structuredContent": content}

    def error(self, code: str, message: str, hint: str) -> Dict[str, Any]:
        return self.reply({"error": {"code": code, "message": message, "hint": hint}})

    def run(self, command: str, params: Dict[str, Any]) -> Dict[str, Any]:
        if command == "app.about":
            return self.reply({"result": {"application": "mne_analyze"}})
        if command == "analyze.file.open":
            if set(params) - {"file", "kind"} or "file" not in params:
                return self.error("invalid_params", "the parameters of 'analyze.file.open' do not match its schema", "Read the entry's 'params' schema.")
            self.files.append(params["file"])
            self.undone.clear()
            return self.reply({"result": {"kind": "raw", "ids": [f"f{len(self.files)}"]}})
        if command == "analyze.file.contents":
            if not self.files:
                return self.error("invalid_state", "no file is open", "Open one first.")
            return self.reply({"result": {"kind": "raw", "facts": [{"value": "6007 samples"}]}})
        if command == "analyze.status":
            return self.reply({"result": {"files": list(self.files), "step": "data"}})
        if command == "ui.inspect":
            return self.reply({"result": {"state": {"step": "data"}, "tiles": [{"id": "files"}]}})
        if command == "ui.screenshot":
            Path(params["file"]).write_bytes(b"\x89PNG")
            return self.reply({"result": {"file": params["file"]}})
        if command == "edit.undo":
            if not self.files:
                return self.error("invalid_state", "nothing to undo", "")
            self.undone.append(self.files.pop())
            return self.reply({"result": {}})
        if command == "edit.redo":
            self.files.append(self.undone.pop())
            return self.reply({"result": {}})
        if command == "analyze.dipoles.fit":
            if params.get("condition") != 0:
                return self.error("invalid_params", "there is no such condition", "The valid condition is 0.")
            return self.reply({"result": {"job": 1}})
        if command == "ui.commands":
            return self.reply({"result": {"commands": [{"id": "file.open", "label": "Open File"}]}})
        if command == "app.job":
            return self.reply({"result": {"state": "done", "result": {"count": 7}}})
        return self.error("unknown_command", f"no method '{command}'", "control.registry lists the methods")

    def log_file(self, application: str) -> Path:
        return self.folder / f"{application}.log"

    def close(self) -> None:
        pass


def log_entry(name: str, arguments: Dict[str, Any], reply: Dict[str, Any]) -> Dict[str, Any]:
    """A line of mne_mcp's call log for a reply (the format of mne_mcp --log)."""
    structured = reply.get("structuredContent") or {}
    failed = bool(reply.get("isError")) or "error" in structured
    entry: Dict[str, Any] = {"time": "2026-12-16T12:00:00.000Z", "tool": name, "arguments": arguments, "seconds": 0.01, "ok": not failed}
    if failed:
        entry["error"] = structured["error"]
    elif "result" in structured:
        entry["result"] = structured["result"]
    return entry


def call_log_of(config: Dict[str, Any]) -> Path:
    args = config["mcpServers"]["mne"]["args"]
    return Path(args[args.index("--log") + 1])


class ScriptedBackend:
    """An agent playing scripted tool calls per step through the fake mne_mcp and logging them as mne_mcp --log does;
    it stops when the runner's watch says a budget ran out."""

    name = "scripted"
    model = "scripted/agent"

    def __init__(self, sessions: List[FakeSession], script: Dict[str, List[Tuple[str, Dict[str, Any]]]]) -> None:
        self.sessions = sessions
        self.script = script
        self.requests = 0
        self.prompts: List[str] = []
        self.configs: List[Dict[str, Any]] = []

    def begin_scenario(self, scenario: Dict[str, Any], out: Path) -> None:
        pass

    def run_step(self, context: Any) -> Any:
        self.prompts.append(context.prompt)
        self.configs.append(context.config)
        log = call_log_of(context.config)
        calls = self.script.get(context.step["id"], [])
        for number, (name, arguments) in enumerate(calls, start=1):
            reply = self.sessions[-1].request("tools/call", {"name": name, "arguments": arguments})
            with open(log, "a", encoding="utf-8") as stream:
                stream.write(json.dumps(log_entry(name, arguments, reply)) + "\n")
            limit = context.watch()
            if limit:
                return agent.BackendStep(limit=limit, turns=number)
        self.requests += len(calls) + 1
        return agent.BackendStep(declared_done=True, summary="done", turns=len(calls) + 1, prompt_tokens=100 * (len(calls) + 1),
                                 completion_tokens=10 * (len(calls) + 1))


def app(command: str, params: Dict[str, Any] | None = None) -> Tuple[str, Dict[str, Any]]:
    return ("mne_app_analyze", {"command": command, "params": params or {}})


RAW = str(_REPO_ROOT / DATA)
GOOD_SCRIPT = {
    "open": [("mne_command", {"action": "search", "query": "file open"}), ("mne_command", {"action": "describe", "command": "analyze.file.open"}),
             app("analyze.file.open", {"file": RAW})],
    "inspect": [app("analyze.file.contents")],
    "fit": [app("analyze.dipoles.fit", {"condition": 0}), app("app.job", {"job": "1"})],
}


class RunnerTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.sessions: List[FakeSession] = []

    def tearDown(self) -> None:
        self.folder.cleanup()

    def factory(self, work: Path, out: Path, variables: Dict[str, str]) -> FakeSession:
        session = FakeSession(work)
        session.variables = variables
        self.sessions.append(session)
        return session

    def run_scenario(self, backend: Any, options: Any = None, scenario: Optional[Dict[str, Any]] = None, number: int = 1) -> Any:
        return agent.run_agent_scenario(scenario or SCENARIO, number, self.root, self.factory, backend, options or agent.Options(), MCP)

    def scripted(self, script: Dict[str, List[Any]], options: Any = None) -> Tuple[Any, ScriptedBackend]:
        backend = ScriptedBackend(self.sessions, script)
        return self.run_scenario(backend, options), backend


class AgentRunnerTest(RunnerTestCase):
    def test_prepared_data_and_environment(self) -> None:
        """The data is prepared as the replay does it, the application and the agent's mne_mcp get the scenario's
        environment; a failed preparation is a failed step and starts nothing."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["application"]["environment"] = {"MNE_LAUNCHER_ROOT": "${out}/root"}
        scenario["data"] = {"prepare": [{"script": "scripts/release/make_manifest.py", "args": ["demo", "--out", "${out}/channels", "--installable", "runtime"]}]}
        backend = ScriptedBackend(self.sessions, GOOD_SCRIPT)
        self.run_scenario(backend, scenario=scenario)
        out = self.root / SCENARIO["id"] / "run-1"
        self.assertEqual(self.sessions[0].variables, {"MNE_LAUNCHER_ROOT": str(out / "root")})
        self.assertEqual(backend.configs[0]["mcpServers"]["mne"]["env"]["MNE_LAUNCHER_ROOT"], str(out / "root"))
        self.assertTrue((out / "channels" / "policy.json").is_file())
        scenario["data"]["prepare"][0]["args"] = ["nothing"]
        failed = self.run_scenario(ScriptedBackend(self.sessions, GOOD_SCRIPT), scenario=scenario, number=2)
        self.assertEqual(len(self.sessions), 1)
        self.assertEqual(failed.steps[0].id, "prepare")
        self.assertIn("failed (2)", failed.steps[0].failures[0])
        self.assertFalse(failed.passed)

    def test_success_with_registry_search(self) -> None:
        run, backend = self.scripted(GOOD_SCRIPT)
        self.assertTrue(run.passed, [(step.id, step.verdict, step.expectations, step.failures) for step in run.steps])
        opened, inspected, fitted = run.steps
        self.assertEqual((opened.tool_calls, opened.shortest, opened.searches, opened.describes, opened.commands), (3, 1, 1, 1, 1))
        self.assertEqual((opened.turns, opened.prompt_tokens, opened.completion_tokens), (4, 400, 40))
        self.assertTrue(opened.declared_done)
        self.assertEqual([item["status"] for item in opened.expectations], ["passed", "passed", "passed"])
        self.assertEqual([item["kind"] for item in inspected.expectations], ["value", "budget_s"])
        self.assertEqual(fitted.tool_calls, 2)
        self.assertEqual(agent.stuck_points([run], backend.model, "abc"), [])
        # the read-only reference was asked again by the runner, the job's result came from the agent's own wait
        self.assertIn(("analyze.file.contents", {"structure": False}), self.sessions[0].calls)
        # the call log and the MCP configuration stay with the report
        out = self.root / SCENARIO["id"] / "run-1"
        self.assertEqual(len((out / "mne_mcp-calls.jsonl").read_text(encoding="utf-8").splitlines()), 6)
        self.assertEqual(list(json.loads((out / "mcp-config.json").read_text(encoding="utf-8"))["mcpServers"]), ["mne"])

    def test_rejected_command_then_recovery(self) -> None:
        script = dict(GOOD_SCRIPT, open=[app("analyze.file.open", {"path": RAW}), app("analyze.file.open", {"file": RAW})])
        run, _ = self.scripted(script)
        opened = run.steps[0]
        self.assertEqual(opened.verdict, "passed")
        self.assertEqual(len(opened.rejected), 1)
        self.assertEqual(opened.rejected[0]["code"], "invalid_params")
        self.assertTrue(opened.rejected[0]["next_call_succeeded"])
        self.assertEqual(opened.recovered, 1)
        metrics = agent.scenario_metrics([run])
        self.assertEqual(metrics["rejected_per_run"], 1.0)
        self.assertEqual(metrics["recovery_rate"], 1.0)

    def test_stuck_at_the_call_limit_is_never_passed(self) -> None:
        script = dict(GOOD_SCRIPT, open=[("mne_command", {"action": "search", "query": "load recording"})] * 8)
        run, backend = self.scripted(script, agent.Options(max_calls=4))
        opened = run.steps[0]
        self.assertEqual(opened.limit, "calls")
        self.assertEqual(opened.tool_calls, 5)
        self.assertTrue(opened.looped)
        self.assertFalse(opened.declared_done)
        statuses = {item["kind"]: item["status"] for item in opened.expectations}
        self.assertEqual(statuses, {"value": "not_judged", "ui": "passed", "undo_redo": "not_judged"})
        self.assertEqual(opened.verdict, "not_judged")
        self.assertFalse(run.passed)
        self.assertEqual(run.steps[1].verdict, "failed")  # nothing was opened to inspect
        points = agent.stuck_points([run], backend.model, "abc")
        self.assertEqual(points[0]["title"], "Agents get stuck in mne-analyze/fake at 'open': the step budget ran out")
        self.assertIn("Open the raw recording", points[0]["body"])
        self.assertIn('mne_command search "load recording"', points[0]["body"])
        self.assertIn("`analyze.file.open`", points[0]["body"])
        metrics = agent.scenario_metrics([run])
        self.assertEqual((metrics["success_rate"], metrics["steps_not_judged"]), (0.0, 1))
        self.assertIn("open", metrics["stuck_steps"])

    def test_another_way_is_not_judged_and_two_changes_skip_undo(self) -> None:
        script = dict(GOOD_SCRIPT, open=[app("analyze.file.open", {"file": RAW}), app("analyze.file.open", {"file": RAW, "kind": "raw"})])
        run, _ = self.scripted(script)
        undo = [item for item in run.steps[0].expectations if item["kind"] == "undo_redo"][0]
        self.assertEqual(undo["status"], "not_judged")
        self.assertIn("2 changes", undo["reason"])
        script = dict(GOOD_SCRIPT, fit=[app("ui.commands")])
        run, _ = self.scripted(script)
        value = run.steps[2].expectations[0]
        self.assertEqual((value["status"], run.steps[2].palette), ("not_judged", 1))
        self.assertIn("did not run analyze.dipoles.fit", value["reason"])

    def test_an_agent_that_cannot_work_stops_the_run(self) -> None:
        backend = ScriptedBackend(self.sessions, GOOD_SCRIPT)

        def unavailable(context: Any) -> Any:
            raise agent.BackendUnavailable("the Copilot CLI ended with exit code 1: not authorized")

        backend.run_step = unavailable  # type: ignore[method-assign]
        run = self.run_scenario(backend)
        self.assertEqual(run.steps[0].limit, "model")
        self.assertIn("not authorized", run.stopped)
        self.assertEqual([step.verdict for step in run.steps], ["not_run", "not_run", "not_run"])
        self.assertFalse(run.passed)
        self.assertEqual(agent.stuck_points([run], backend.model, "abc"), [])

    def test_window_mode_screenshots_every_step(self) -> None:
        """In window mode the runner starts the application with its window and grants agents as its operator (here
        stubbed); a screenshot of the window after every step goes into the report."""
        with mock.patch.object(agent.AgentScenarioRun, "start_window") as start:
            run, _ = self.scripted(GOOD_SCRIPT, agent.Options(mode=agent.WINDOW))
        start.assert_called_once()
        self.assertTrue(run.passed)
        shots = [shot for step in run.steps for shot in step.screenshots]
        self.assertEqual([shot["name"] for shot in shots], ["after open", "after inspect", "after fit"])
        self.assertTrue((self.root / shots[0]["file"]).is_file())
        headless, _ = self.scripted(GOOD_SCRIPT)
        self.assertEqual([shot for step in headless.steps for shot in step.screenshots], [])


class PromptAndConfigurationTest(RunnerTestCase):
    def test_goals_only_prompt(self) -> None:
        _, backend = self.scripted(GOOD_SCRIPT)
        references = {step["command"] for step in SCENARIO["steps"]}
        first = backend.prompts[0]
        for reference in references:
            self.assertNotIn(reference, first)
        self.assertIn(RAW, first)
        self.assertIn("Step 1 of 3: Open the raw recording", first)
        self.assertIn("mne_app_analyze", first)
        for path in sorted(replay.SCENARIO_DIR.rglob("*.scenario.json")):
            scenario = json.loads(path.read_text(encoding="utf-8"))
            names = {step["command"] for step in scenario["steps"]} | {check["command"] for step in scenario["steps"]
                                                                        for check in step.get("expect", []) if "command" in check}
            text = "".join(agent.agent_prompt(scenario, step, number, [], "mne_app_analyze", Path("out"))
                           for number, step in enumerate(scenario["steps"], start=1))
            leaked = sorted(name for name in names if name in text)
            self.assertEqual(leaked, [], f"{path.name} tells the agent its reference commands")

    def test_mcp_configuration_has_only_mne_mcp(self) -> None:
        environment = {"PATH": "/usr/bin", "HOME": "/home/me", "QT_QPA_PLATFORM": "offscreen", "COPILOT_TOKEN": "secret",
                       "GH_TOKEN": "secret", "GITHUB_TOKEN": "secret", "UNRELATED": "x"}
        config = agent.mcp_config(MCP, Path("/w/settings"), Path("/w/out"), Path("/w/out/calls.jsonl"), {"MNE_CPP_POLICY": "/w/policy.json"}, 120,
                                  ["mne_command", "mne_app_analyze"], environment)
        self.assertEqual(list(config["mcpServers"]), ["mne"])
        server = config["mcpServers"]["mne"]
        self.assertEqual((server["type"], server["command"], server["tools"]), ("local", str(MCP), ["mne_command", "mne_app_analyze"]))
        self.assertEqual(server["args"][server["args"].index("--log") + 1], "/w/out/calls.jsonl")
        self.assertEqual(server["args"][server["args"].index("--write-root") + 1], "/w/out")
        self.assertIn("--no-tools", server["args"])
        self.assertEqual(server["env"], {"PATH": "/usr/bin", "HOME": "/home/me", "QT_QPA_PLATFORM": "offscreen", "MNE_CPP_UPDATE_CHECK": "0",
                                         "MNE_CPP_SETTINGS_DIR": "/w/settings", "MNE_CPP_POLICY": "/w/policy.json"})
        _, backend = self.scripted(GOOD_SCRIPT)
        self.assertEqual(backend.configs[0]["mcpServers"]["mne"]["tools"], ["mne_command", "mne_app_analyze"])
        _, everything = self.scripted(GOOD_SCRIPT, agent.Options(tools="all"))
        self.assertEqual(everything.configs[0]["mcpServers"]["mne"]["tools"], ["*"])


class RecordedLogTest(unittest.TestCase):
    """The call log recorded from the real mne_mcp --log on a headless MNE Analyze it started (16 Dec 2026; the path of
    the repository replaced by /repo): app.about, a registry search and describe, analyze.file.open refused for a
    wrong parameter, then opened, app.quit - read as the runner reads it."""

    RECORDED = _FIXTURES / "mne_mcp-calls.jsonl"

    def test_metrics_from_the_recorded_log(self) -> None:
        entries, offset = agent.read_json_lines(self.RECORDED, 0)
        self.assertEqual(offset, self.RECORDED.stat().st_size)
        for entry in entries:
            self.assertTrue({"time", "tool", "arguments", "seconds", "ok"} <= set(entry), entry)
            self.assertEqual("error" in entry, not entry["ok"])
        calls = [agent.call_from_log(entry, "mne_app_analyze") for entry in entries]
        step = agent.AgentStep("open", "Open the raw recording", "analyze.file.open")
        agent.measure(step, calls)
        self.assertEqual(step.tool_calls, len(entries))
        self.assertEqual((step.searches, step.describes), (1, 1))
        self.assertEqual(step.commands, sum(1 for call in calls if call.kind == "command"))
        self.assertEqual(len(step.rejected), 1)
        self.assertEqual(step.rejected[0]["code"], "invalid_params")
        self.assertTrue(step.rejected[0]["next_call_succeeded"])
        self.assertEqual(step.recovered, 1)
        self.assertAlmostEqual(step.app_seconds, sum(entry["seconds"] for entry in entries))
        opened = [call for call in calls if call.command == "analyze.file.open" and call.ok]
        self.assertTrue(opened and isinstance(opened[-1].result, dict))

    def test_a_line_being_written_waits(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            log = Path(folder) / "calls.jsonl"
            log.write_text('{"tool": "a", "ok": true}\n{"tool": "b", "o', encoding="utf-8")
            entries, offset = agent.read_json_lines(log, 0)
            self.assertEqual([entry["tool"] for entry in entries], ["a"])
            with open(log, "a", encoding="utf-8") as stream:
                stream.write('k": false}\n')
            entries, _ = agent.read_json_lines(log, offset)
            self.assertEqual([entry["tool"] for entry in entries], ["b"])


class FakeClient:
    """An MCP client on the fake mne_mcp: started with the command, arguments and environment of the MCP
    configuration, logging its calls where --log says."""

    started: List[Tuple[str, List[str], Dict[str, str]]] = []

    def __init__(self, session: FakeSession, command: str, args: List[str], env: Dict[str, str], cwd: Path) -> None:
        FakeClient.started.append((command, args, env))
        self.session = session
        self.log = Path(args[args.index("--log") + 1])
        self.closed = False

    def call_tool(self, name: str, arguments: Dict[str, Any]) -> Dict[str, Any]:
        reply = self.session.request("tools/call", {"name": name, "arguments": arguments})
        with open(self.log, "a", encoding="utf-8") as stream:
            stream.write(json.dumps(log_entry(name, arguments, reply)) + "\n")
        return reply

    def close(self) -> None:
        self.closed = True


class ReplayCheckTest(RunnerTestCase):
    def test_reference_commands_through_the_agents_configuration(self) -> None:
        FakeClient.started = []
        backend = agent.ReplayCheckBackend(lambda command, args, env, cwd: FakeClient(self.sessions[-1], command, args, env, cwd))
        run = self.run_scenario(backend)
        self.assertTrue(run.passed, [(step.id, step.verdict, step.expectations, step.failures) for step in run.steps])
        self.assertEqual([step.tool_calls for step in run.steps], [1, 1, 2])
        self.assertEqual(len(FakeClient.started), 3)
        command, args, env = FakeClient.started[0]
        self.assertEqual(command, str(MCP))
        self.assertEqual(env["MNE_CPP_SETTINGS_DIR"], str(self.sessions[0].settings))
        self.assertFalse(set(env) & set(agent.SECRET_VARIABLES))
        self.assertEqual([call[0] for call in self.sessions[0].calls if call[0] in ("analyze.file.open", "analyze.dipoles.fit", "app.job")],
                         ["analyze.file.open", "analyze.dipoles.fit", "app.job", "analyze.dipoles.fit"])  # the last one: the error check
        self.assertEqual(backend.requests, 3)
        metrics = agent.scenario_metrics([run])
        self.assertEqual((metrics["success_rate"], metrics["calls_per_shortest"], metrics["searches_per_run"]), (1.0, 1.33, 0.0))

    def test_a_configuration_without_the_applications_tool(self) -> None:
        context = agent.StepContext(SCENARIO, SCENARIO["steps"][0], 1, "", "mne_app_analyze", self.root, self.root,
                                    {"mcpServers": {"mne": {"command": "x", "args": [], "env": {}, "tools": ["mne_command"]}}}, self.root / "c.json",
                                    self.root, 10, 10, lambda: "")
        outcome = agent.ReplayCheckBackend(lambda *args: self.fail("no client may start")).run_step(context)
        self.assertEqual(outcome.limit, "model")
        self.assertIn("does not offer mne_app_analyze", outcome.failure)


class FakeProcess:
    """The Copilot CLI: writes the recorded events to its standard output and ends with @p code, or runs until stopped."""

    def __init__(self, events: str, code: Optional[int], stderr_text: str = "", **kwargs: Any) -> None:
        kwargs["stdout"].write(events)
        kwargs["stdout"].flush()
        kwargs["stderr"].write(stderr_text)
        kwargs["stderr"].flush()
        self.code = code
        self.terminated = False

    def poll(self) -> Optional[int]:
        return self.code

    def wait(self, timeout: Optional[float] = None) -> int:
        return self.code if self.code is not None else -15

    def terminate(self) -> None:
        self.terminated = True
        self.code = -15

    def kill(self) -> None:
        self.code = -9


class CopilotBackendTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.config_file = self.root / "work" / "mcp-config.json"
        self.config_file.parent.mkdir()
        self.config_file.write_text("{}", encoding="utf-8")
        (self.root / "work" / "agent").mkdir()

    def tearDown(self) -> None:
        self.folder.cleanup()

    def context(self, timeout_s: float = 60, watch: Any = lambda: "") -> Any:
        return agent.StepContext(SCENARIO, SCENARIO["steps"][0], 1, "Step 1 of 3: Open the raw recording", "mne_app_analyze", self.root / "out",
                                 self.root / "work" / "agent", {"mcpServers": {"mne": {}}}, self.config_file, self.root / "out" / "transcripts",
                                 timeout_s, 12, watch)

    def backend(self, popen: Any = None, token: str = "github_pat_secret", environment: Optional[Dict[str, str]] = None) -> Any:
        home = self.root / "home"
        home.mkdir(exist_ok=True)
        environment = environment or {"PATH": "/usr/bin", "GH_TOKEN": "other", "GITHUB_TOKEN": "workflow", "COPILOT_TOKEN": token}
        backend = agent.CopilotBackend("/usr/local/bin/copilot", "claude-sonnet-5", token, home, ["--reasoning-effort=low"], popen=popen or FakeProcess,
                                       poll_s=0.01, environment=environment)
        backend.begin_scenario(SCENARIO, self.root / "out")
        return backend

    def test_command_line_offers_only_mne_mcp(self) -> None:
        backend = self.backend()
        (self.root / "home" / "mcp-config.json").write_text(json.dumps({"mcpServers": {"github": {}, "mne": {}, "jira": {}}}), encoding="utf-8")
        command = backend.command(self.context(), self.root / "out" / "transcripts" / "01-open")
        self.assertEqual(command[:3], ["/usr/local/bin/copilot", "-p", "Step 1 of 3: Open the raw recording"])
        self.assertEqual(command[command.index("--model") + 1], "claude-sonnet-5")
        self.assertEqual(command[command.index("--output-format") + 1], "json")
        self.assertEqual(command[command.index("--additional-mcp-config") + 1], f"@{self.config_file}")
        self.assertEqual(command[command.index("--session-id") + 1], backend.session_id)
        for flag in ("--disable-builtin-mcps", "--no-ask-user", "--no-custom-instructions", "--no-auto-update", "--allow-tool=mne",
                     "--deny-tool=shell", "--deny-tool=write", "--deny-tool=read", "--deny-tool=url", "--disable-mcp-server=github",
                     "--disable-mcp-server=jira", "--reasoning-effort=low"):
            self.assertIn(flag, command)
        self.assertNotIn("--disable-mcp-server=mne", command)
        for broad in ("--allow-all", "--yolo", "--allow-all-tools", "--allow-all-paths", "--allow-all-urls", "--trust-folder"):
            self.assertNotIn(broad, command)
        self.assertEqual([argument for argument in command if argument.startswith("--allow-tool")], ["--allow-tool=mne"])
        self.assertFalse(any("github_pat_secret" in argument for argument in command))

    def test_environment_carries_only_the_copilot_token(self) -> None:
        env = self.backend().environment()
        self.assertEqual(env["COPILOT_GITHUB_TOKEN"], "github_pat_secret")
        self.assertEqual(env["COPILOT_HOME"], str(self.root / "home"))
        self.assertEqual(env["COPILOT_AUTO_UPDATE"], "false")
        for name in ("GH_TOKEN", "GITHUB_TOKEN", "COPILOT_TOKEN"):
            self.assertNotIn(name, env)

    def test_events_give_turns_tokens_and_the_answer(self) -> None:
        events = (_FIXTURES / "copilot-events.jsonl").read_text(encoding="utf-8")
        started: List[Dict[str, Any]] = []

        def popen(command: List[str], **kwargs: Any) -> FakeProcess:
            started.append({"command": command, **kwargs})
            return FakeProcess(events, 0, **kwargs)

        backend = self.backend(popen)
        outcome = backend.run_step(self.context())
        self.assertTrue(outcome.declared_done)
        self.assertEqual((outcome.turns, outcome.prompt_tokens, outcome.completion_tokens), (3, 17600, 250))
        self.assertAlmostEqual(outcome.model_seconds, 5.0)
        self.assertEqual(outcome.summary, "I opened the raw recording in MNE Analyze.")
        self.assertEqual(outcome.other_tools, ["report_intent"])
        self.assertEqual(backend.requests, 3)
        self.assertEqual(started[0]["cwd"], str(self.root / "work" / "agent"))
        self.assertTrue((self.root / "out" / "transcripts" / "01-open.jsonl").is_file())

    def test_a_cli_without_access_is_an_outage(self) -> None:
        backend = self.backend(lambda command, **kwargs: FakeProcess("", 1, "Error: not authorized for github_pat_secret\n", **kwargs))
        outcome = backend.run_step(self.context())
        self.assertEqual(outcome.limit, "model")
        self.assertIn("exit code 1", outcome.failure)
        self.assertIn("not authorized", outcome.failure)
        self.assertNotIn("github_pat_secret", outcome.failure)
        self.assertFalse(outcome.declared_done)

    def test_budgets_stop_the_cli(self) -> None:
        processes: List[FakeProcess] = []

        def popen(command: List[str], **kwargs: Any) -> FakeProcess:
            processes.append(FakeProcess("", None, **kwargs))
            return processes[-1]

        outcome = self.backend(popen).run_step(self.context(timeout_s=0.05))
        self.assertEqual(outcome.limit, "time")
        self.assertTrue(processes[0].terminated)
        self.assertFalse(outcome.declared_done)
        outcome = self.backend(popen).run_step(self.context(watch=lambda: "calls"))
        self.assertEqual(outcome.limit, "calls")
        self.assertTrue(processes[1].terminated)

    def test_events_of_a_failing_tool_and_a_session_error(self) -> None:
        summary = agent.summarize_copilot_events([
            {"type": "assistant.turn_start", "data": {}}, {"type": "assistant.turn_start", "agentId": "sub", "data": {}},
            {"type": "tool.execution_start", "data": {"toolName": "bash", "shellToolInfo": {}}},
            {"type": "session.error", "data": {"message": "quota exceeded"}}])
        self.assertEqual((summary["turns"], summary["other_tools"], summary["errors"]), (1, ["bash"], ["quota exceeded"]))


class SelectionAndTokenTest(unittest.TestCase):
    def test_one_missing_scenario_rejects_the_entire_agent_selection(self) -> None:
        with self.assertRaisesRegex(agent.replay.RunnerError, "no scenario mne-analyze/missing"):
            agent.select_scenarios(["mne-analyze/compare-branches", "mne-analyze/missing"])

    def test_token_sources_in_order(self) -> None:
        class Done:
            def __init__(self, stdout: str, returncode: int) -> None:
                self.stdout, self.returncode = stdout, returncode

        self.assertEqual(agent.copilot_token({"GH_TOKEN": "b", "COPILOT_TOKEN": "a"}, lambda *a, **k: Done("c", 0)), ("a", "COPILOT_TOKEN"))
        self.assertEqual(agent.copilot_token({"GH_TOKEN": " b "}, lambda *a, **k: Done("c", 0)), ("b", "GH_TOKEN"))
        # GITHUB_TOKEN is the workflow's own token: never taken for Copilot
        self.assertEqual(agent.copilot_token({"GITHUB_TOKEN": "w"}, lambda *a, **k: Done("c\n", 0)), ("c", "gh auth token"))
        self.assertEqual(agent.copilot_token({}, lambda *a, **k: Done("", 1)), ("", ""))

        def missing(*args: Any, **kwargs: Any) -> Any:
            raise OSError("no gh")

        self.assertEqual(agent.copilot_token({}, missing), ("", ""))

    def test_backend_selection(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            self.assertIsInstance(agent.make_backend(argparse.Namespace(backend="replay-check"), "", root), agent.ReplayCheckBackend)
            arguments = argparse.Namespace(backend="copilot", copilot=sys.executable, model="gpt-6-astra", copilot_arg=[])
            with_token = agent.make_backend(arguments, "github_pat_x", root)
            self.assertIsInstance(with_token, agent.CopilotBackend)
            self.assertEqual((with_token.model, with_token.home), ("copilot/gpt-6-astra", root / ".copilot-home"))
            # Without a token the CLI keeps its own login and home
            self.assertIsNone(agent.make_backend(arguments, "", root).home)
            arguments.copilot = str(root / "no-copilot")
            with self.assertRaisesRegex(agent.BackendUnavailable, "npm install -g @github/copilot@"):
                agent.make_backend(arguments, "github_pat_x", root)

    def test_skip_without_token(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(agent, "copilot_token", return_value=("", "")):
            out = Path(folder) / "agent"
            with contextlib.redirect_stdout(io.StringIO()) as printed:
                code = agent.main(["--bin", str(Path(folder) / "no-build"), "--out", str(out), "--skip-without-token"])
            self.assertEqual(code, 0)
            self.assertIn("COPILOT_TOKEN", (out / "summary.md").read_text(encoding="utf-8"))
            self.assertIn("Skipped", printed.getvalue())
            self.assertFalse((out / "report.json").exists())

    def test_no_copilot_cli_cannot_run(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(agent, "copilot_token", return_value=("github_pat_x", "COPILOT_TOKEN")):
            bin_dir = Path(folder) / "bin"
            bin_dir.mkdir()
            (bin_dir / "mne_mcp").write_text("", encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()) as printed:
                code = agent.main(["--bin", str(bin_dir), "--out", str(Path(folder) / "agent"), "--copilot", str(Path(folder) / "no-copilot"),
                                   "--scenario", "mne-analyze/inspect-files"])
            self.assertEqual(code, 2)
            self.assertIn("no Copilot CLI", printed.getvalue())


class GrantTest(unittest.TestCase):
    def test_grant_as_the_operator(self) -> None:
        class Connection:
            def __init__(self) -> None:
                self.written = io.BytesIO()
                self.replies = io.BytesIO(b'{"jsonrpc":"2.0","method":"registry.changed"}\n{"jsonrpc":"2.0","id":1,"result":{}}\n'
                                          b'{"jsonrpc":"2.0","id":2,"result":{"agents_may_act":true}}\n')

            def makefile(self, mode: str) -> Any:
                connection = self

                class Stream:
                    def write(self, data: bytes) -> None:
                        connection.written.write(data)

                    def flush(self) -> None:
                        pass

                    def readline(self) -> bytes:
                        return connection.replies.readline()

                return Stream()

            def __enter__(self) -> "Connection":
                return self

            def __exit__(self, *args: Any) -> None:
                pass

        connections: List[Any] = []

        def connect(address: Tuple[str, int], timeout: float) -> Connection:
            connections.append((address, Connection()))
            return connections[-1][1]

        with tempfile.TemporaryDirectory() as folder:
            settings = Path(folder)
            (settings / "instances").mkdir()
            (settings / "instances" / "mne_analyze-4242.json").write_text(json.dumps({"host": "127.0.0.1", "port": 5000, "token": "t0k"}), encoding="utf-8")
            agent.grant_agents(settings, 4242, connect)
            with self.assertRaises(replay.RunnerError):
                agent.grant_agents(settings, 1, connect)
        self.assertEqual(connections[0][0], ("127.0.0.1", 5000))
        sent = [json.loads(line) for line in connections[0][1].written.getvalue().splitlines()]
        self.assertEqual([message["method"] for message in sent], ["control.hello", "control.grant"])
        self.assertEqual(sent[0]["params"]["client"]["kind"], "operator")
        self.assertEqual(sent[0]["params"]["token"], "t0k")


class BaselineTest(unittest.TestCase):
    NOW = {"model": "copilot/claude-sonnet-5", "scenarios": {
        "app/a": {"success_rate": 1.0, "step_success_rate": 0.9, "steps_not_judged": 1, "calls_per_shortest": 2.5, "rejected_per_run": 1.0,
                  "recovery_rate": 1.0, "searches_per_run": 4.0, "seconds_per_step": 3.0, "tokens_per_run": 9000, "stuck_steps": ["b"]},
        "app/new": {"success_rate": 0.5, "stuck_steps": []}}}
    THEN = {"version": "3.0.0", "model": "copilot/claude-sonnet-5", "runs": 2, "scenarios": {
        "app/a": {"success_rate": 0.5, "step_success_rate": 0.9, "steps_not_judged": 0, "calls_per_shortest": 3.0, "rejected_per_run": 2.0,
                  "recovery_rate": 0.5, "searches_per_run": 4.0, "seconds_per_step": 2.0, "tokens_per_run": 8000, "stuck_steps": ["c"]}}}

    def test_deltas(self) -> None:
        rows = {(row["scenario"], row["metric"]): row for row in comparison.compare(self.NOW, self.THEN)}
        self.assertEqual(rows[("app/a", "success_rate")]["delta"], "+50 pp (better)")
        self.assertEqual(rows[("app/a", "step_success_rate")]["delta"], "=")
        self.assertEqual(rows[("app/a", "calls_per_shortest")]["delta"], "-0.50 (better)")
        self.assertEqual(rows[("app/a", "tokens_per_run")]["delta"], "+1000 (worse)")
        self.assertEqual(rows[("app/a", "steps_not_judged")]["delta"], "+1 (worse)")
        self.assertEqual(rows[("app/a", "stuck_steps")]["delta"], "new: b; solved: c")
        self.assertEqual(rows[("app/new", "success_rate")]["delta"], "new scenario")
        text = comparison.compare_markdown(self.NOW, (Path("doc/release/v3.0.0/agent-baseline.json"), self.THEN))
        self.assertIn("baseline of 3.0.0", text)
        self.assertIn("| `app/a` | runs passed | 100% | 50% | +50 pp (better) |", text)
        self.assertIn("No agent baseline", comparison.compare_markdown(self.NOW, None))

    def test_newest_release_and_written_baseline(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for version in ("v2.4.0", "v3.0.0", "v3.10.0", "v3.9.1"):
                (root / version).mkdir()
                (root / version / comparison.BASELINE_NAME).write_text(json.dumps({"version": version}), encoding="utf-8")
            path, found = comparison.find_baseline("auto", root)
            self.assertEqual(found["version"], "v3.10.0")
            self.assertIsNone(comparison.find_baseline("none", root))
            report = {"model": "m", "runs": 2, "date": "d", "commit": "c", "scenarios": [{"id": "app/a", "metrics": {"success_rate": 1.0}}]}
            (root / "report.json").write_text(json.dumps(report), encoding="utf-8")
            target = root / "v3.11.0" / comparison.BASELINE_NAME
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(comparison.main(["--report", str(root / "report.json"), "--write-baseline", str(target)]), 0)
            written = json.loads(target.read_text(encoding="utf-8"))
            self.assertEqual((written["schema"], written["version"], written["scenarios"]["app/a"]["success_rate"]), (comparison.SCHEMA, "3.11.0", 1.0))

    def test_a_written_report_compares(self) -> None:
        """The report of a run is what compare_agent_report.py reads."""
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            sessions: List[FakeSession] = []

            def factory(work: Path, out: Path, variables: Dict[str, str]) -> FakeSession:
                sessions.append(FakeSession(work))
                return sessions[-1]

            backend = ScriptedBackend(sessions, GOOD_SCRIPT)
            run = agent.run_agent_scenario(SCENARIO, 1, root, factory, backend, agent.Options(), MCP)
            meta = {"backend": backend.name, "model": backend.model, "mode": agent.HEADLESS, "runs": 1, "date": "d", "commit": "c", "platform": "p"}
            agent.write_reports([run], root, meta, agent.stuck_points([run], backend.model, "c"), "")
            report = json.loads((root / "report.json").read_text(encoding="utf-8"))
            metrics = comparison.metrics_of_report(report)
            self.assertEqual((metrics["model"], metrics["scenarios"]["mne-analyze/fake"]["success_rate"]), ("scripted/agent", 1.0))
            self.assertIn("(scripted, headless mode)", (root / "report.md").read_text(encoding="utf-8"))


class IssuesTest(unittest.TestCase):
    def test_dedupe_by_title(self) -> None:
        commands: List[List[str]] = []

        class Done:
            def __init__(self, stdout: str = "", returncode: int = 0) -> None:
                self.stdout, self.returncode, self.stderr = stdout, returncode, ""

        def runner(command: List[str], **kwargs: Any) -> Done:
            commands.append(command)
            if command[:3] == ["gh", "issue", "list"]:
                return Done(json.dumps([{"title": "Agents get stuck in a at 'x': the goal was not reached"}]))
            return Done("https://github.com/o/r/issues/1")

        points = [{"title": "Agents get stuck in a at 'x': the goal was not reached", "body": "b"},
                  {"title": "Agents get stuck in a at 'y': the agent repeated a call", "body": "b"}]
        messages = agent.file_issues(points, "o/r", runner)
        created = [command for command in commands if command[:3] == ["gh", "issue", "create"]]
        self.assertEqual(len(created), 1)
        self.assertIn("agent-workflow", created[0])
        self.assertIn("Agents get stuck in a at 'y': the agent repeated a call", created[0])
        self.assertTrue(messages[0].startswith("open already"))


if __name__ == "__main__":
    unittest.main()
