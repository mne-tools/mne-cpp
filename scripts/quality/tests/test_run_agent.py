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

A fake model plays a scripted sequence of tool calls and a fake MCP transport plays mne_mcp with a tiny MNE Analyze,
so no token, network or application is needed.
"""

from __future__ import annotations

import contextlib
import copy
import importlib.util
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, Dict, List, Tuple

_REPO_ROOT = Path(__file__).resolve().parents[3]
_WORKFLOWS = _REPO_ROOT / "scripts" / "workflows"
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
        {"id": "inspect", "goal": "See how many samples the recording has", "command": "analyze.file.inspect", "params": {"structure": False},
         "budget_s": 10, "expect": [{"kind": "value", "pointer": "/facts/0/value", "contains": "6007 samples"}]},
        {"id": "fit", "goal": "Fit dipoles to the response", "command": "analyze.dipoles.fit", "params": {"condition": 0}, "wait": True,
         "expect": [{"kind": "value", "pointer": "/count", "equals": 7},
                    {"kind": "error", "params": {"condition": 9}, "code": "invalid_params", "hint_contains": "condition"}]},
    ],
}
REGISTRY = {
    "analyze.file.open": ["configure"], "analyze.file.inspect": ["observe"], "analyze.status": ["observe"], "ui.inspect": ["observe"],
    "analyze.dipoles.fit": ["configure"], "app.job": ["observe"], "app.about": ["observe"], "edit.undo": ["configure"],
    "edit.redo": ["configure"], "ui.commands": ["observe"],
}


class FakeSession(replay.McpSession):
    """mne_mcp with a tiny MNE Analyze: files to open, a report, a dipole fit as a job, undo and redo."""

    def __init__(self, folder: Path) -> None:  # noqa: D107 - no process
        self.folder = folder
        self.files: List[str] = []
        self.undone: List[str] = []
        self.calls: List[Tuple[str, Dict[str, Any]]] = []
        self.variables: Dict[str, str] = {}

    def request(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        if method == "tools/list":
            return {"tools": [
                {"name": "mne_command", "description": "Searches, describes and runs any entry of an application's command registry.",
                 "inputSchema": {"type": "object", "properties": {"action": {"type": "string", "enum": ["search", "describe", "run"]},
                                                                  "query": {"type": "string"}, "command": {"type": "string"}, "params": {"type": "object"}}}},
                {"name": "mne_app_analyze", "description": "Runs a command of MNE Analyze.\n\nCommands:\n- analyze.file.open: Open file.",
                 "inputSchema": {"type": "object", "properties": {"command": {"type": "string"}, "params": {"type": "object", "description": "Its parameters."}}}},
                {"name": "mne_instances", "description": "Lists the running applications.", "inputSchema": {"type": "object"}},
            ]}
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
        if command == "analyze.file.inspect":
            if not self.files:
                return self.error("invalid_state", "no file is open", "Open one first.")
            return self.reply({"result": {"kind": "raw", "facts": [{"value": "6007 samples"}]}})
        if command == "analyze.status":
            return self.reply({"result": {"files": list(self.files), "step": "data"}})
        if command == "ui.inspect":
            return self.reply({"result": {"state": {"step": "data"}, "tiles": [{"id": "files"}]}})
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


class FakeModel:
    """Plays a scripted turn after turn per step; the last turn repeats when the script ends (a stuck agent)."""

    model = "fake/model"

    def __init__(self, script: Dict[str, List[Any]]) -> None:
        self.script = script
        self.turns: List[Any] = []
        self.requests = 0
        self.prompts: List[List[Dict[str, Any]]] = []

    def begin_step(self, step: Dict[str, Any]) -> None:
        self.turns = list(self.script.get(step["id"], [[("step_done", {"summary": "done"})]]))

    def complete(self, messages: List[Dict[str, Any]], tools: List[Dict[str, Any]]) -> Dict[str, Any]:
        self.requests += 1
        self.prompts.append([dict(message) for message in messages])
        turn = self.turns.pop(0) if len(self.turns) > 1 else self.turns[0]
        if isinstance(turn, str):
            return {"message": {"role": "assistant", "content": turn}, "usage": {"prompt_tokens": 100, "completion_tokens": 10}}
        calls = [{"id": f"c{self.requests}-{index}", "type": "function", "function": {"name": name, "arguments": json.dumps(arguments)}}
                 for index, (name, arguments) in enumerate(turn)]
        return {"message": {"role": "assistant", "content": None, "tool_calls": calls}, "usage": {"prompt_tokens": 100, "completion_tokens": 10}}


def app(command: str, params: Dict[str, Any] | None = None) -> Tuple[str, Dict[str, Any]]:
    return ("mne_app_analyze", {"command": command, "params": params or {}})


DONE = [("step_done", {"summary": "done"})]
RAW = str(_REPO_ROOT / DATA)
GOOD_SCRIPT = {
    "open": [[("mne_command", {"action": "search", "query": "file open"})], [("mne_command", {"action": "describe", "command": "analyze.file.open"})],
             [app("analyze.file.open", {"file": RAW})], DONE],
    "inspect": [[app("analyze.file.inspect")], DONE],
    "fit": [[app("analyze.dipoles.fit", {"condition": 0})], [app("app.job", {"job": "1"})], DONE],
}


class AgentRunnerTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.sessions: List[FakeSession] = []

    def tearDown(self) -> None:
        self.folder.cleanup()

    def run_scenario(self, script: Dict[str, List[Any]], options: Any = None) -> Tuple[Any, FakeModel]:
        model = FakeModel(script)

        def factory(work: Path, out: Path, variables: Dict[str, str]) -> FakeSession:
            session = FakeSession(work)
            session.variables = variables
            self.sessions.append(session)
            return session

        return agent.run_agent_scenario(SCENARIO, 1, self.root, factory, model, options or agent.Options()), model

    def test_prepared_data_and_environment(self) -> None:
        """The data is prepared as the replay does it, the application gets the scenario's environment; a failed
        preparation is a failed step and starts nothing."""
        scenario = copy.deepcopy(SCENARIO)
        scenario["application"]["environment"] = {"MNE_LAUNCHER_ROOT": "${out}/root"}
        scenario["data"] = {"prepare": [{"script": "scripts/release/make_manifest.py", "args": ["demo", "--out", "${out}/channels", "--installable", "runtime"]}]}
        sessions: List[FakeSession] = []

        def factory(work: Path, out: Path, variables: Dict[str, str]) -> FakeSession:
            session = FakeSession(work)
            session.variables = variables
            sessions.append(session)
            return session

        agent.run_agent_scenario(scenario, 1, self.root, factory, FakeModel(GOOD_SCRIPT), agent.Options())
        out = self.root / SCENARIO["id"] / "run-1"
        self.assertEqual(sessions[0].variables, {"MNE_LAUNCHER_ROOT": str(out / "root")})
        self.assertTrue((out / "channels" / "policy.json").is_file())
        scenario["data"]["prepare"][0]["args"] = ["nothing"]
        failed = agent.run_agent_scenario(scenario, 2, self.root, factory, FakeModel(GOOD_SCRIPT), agent.Options())
        self.assertEqual(len(sessions), 1)
        self.assertEqual(failed.steps[0].id, "prepare")
        self.assertIn("failed (2)", failed.steps[0].failures[0])
        self.assertFalse(failed.passed)

    def test_success_with_registry_search(self) -> None:
        run, model = self.run_scenario(GOOD_SCRIPT)
        self.assertTrue(run.passed, [(step.id, step.verdict, step.expectations, step.failures) for step in run.steps])
        opened, inspected, fitted = run.steps
        self.assertEqual((opened.tool_calls, opened.shortest, opened.searches, opened.describes, opened.commands), (3, 1, 1, 1, 1))
        self.assertEqual((opened.turns, opened.prompt_tokens, opened.completion_tokens), (4, 400, 40))
        self.assertTrue(opened.declared_done)
        self.assertEqual([item["status"] for item in opened.expectations], ["passed", "passed", "passed"])
        self.assertEqual([item["kind"] for item in inspected.expectations], ["value", "budget_s"])
        self.assertEqual(fitted.tool_calls, 2)
        self.assertEqual(agent.stuck_points([run], model.model, "abc"), [])
        # the read-only reference was asked again by the runner, the job's result came from the agent's own wait
        self.assertIn(("analyze.file.inspect", {"structure": False}), self.sessions[0].calls)

    def test_rejected_command_then_recovery(self) -> None:
        script = dict(GOOD_SCRIPT, open=[[app("analyze.file.open", {"path": RAW})], [app("analyze.file.open", {"file": RAW})], DONE])
        run, _ = self.run_scenario(script)
        opened = run.steps[0]
        self.assertEqual(opened.verdict, "passed")
        self.assertEqual(len(opened.rejected), 1)
        self.assertEqual(opened.rejected[0]["code"], "invalid_params")
        self.assertTrue(opened.rejected[0]["next_call_succeeded"])
        self.assertEqual(opened.recovered, 1)
        metrics = agent.scenario_metrics([run])
        self.assertEqual(metrics["rejected_per_run"], 1.0)
        self.assertEqual(metrics["recovery_rate"], 1.0)

    def test_stuck_at_the_turn_limit_is_never_passed(self) -> None:
        script = dict(GOOD_SCRIPT, open=[[("mne_command", {"action": "search", "query": "load recording"})]])
        run, model = self.run_scenario(script, agent.Options(max_turns=4))
        opened = run.steps[0]
        self.assertEqual(opened.limit, "turns")
        self.assertEqual(opened.turns, 4)
        self.assertTrue(opened.looped)
        self.assertFalse(opened.declared_done)
        statuses = {item["kind"]: item["status"] for item in opened.expectations}
        self.assertEqual(statuses, {"value": "not_judged", "ui": "passed", "undo_redo": "not_judged"})
        self.assertEqual(opened.verdict, "not_judged")
        self.assertFalse(run.passed)
        self.assertEqual(run.steps[1].verdict, "failed")  # nothing was opened to inspect
        points = agent.stuck_points([run], model.model, "abc")
        self.assertEqual(points[0]["title"], "Agents get stuck in mne-analyze/fake at 'open': the step budget ran out")
        self.assertIn("Open the raw recording", points[0]["body"])
        self.assertIn('mne_command search "load recording"', points[0]["body"])
        self.assertIn("`analyze.file.open`", points[0]["body"])
        metrics = agent.scenario_metrics([run])
        self.assertEqual((metrics["success_rate"], metrics["steps_not_judged"]), (0.0, 1))
        self.assertIn("open", metrics["stuck_steps"])

    def test_another_way_is_not_judged_and_two_changes_skip_undo(self) -> None:
        script = dict(GOOD_SCRIPT, open=[[app("analyze.file.open", {"file": RAW}), app("analyze.file.open", {"file": RAW, "kind": "raw"})], DONE])
        run, _ = self.run_scenario(script)
        undo = [item for item in run.steps[0].expectations if item["kind"] == "undo_redo"][0]
        self.assertEqual(undo["status"], "not_judged")
        self.assertIn("2 changes", undo["reason"])
        script = dict(GOOD_SCRIPT, fit=[[app("ui.commands")], DONE])
        run, _ = self.run_scenario(script)
        value = run.steps[2].expectations[0]
        self.assertEqual((value["status"], run.steps[2].palette), ("not_judged", 1))
        self.assertIn("did not run analyze.dipoles.fit", value["reason"])

    def test_a_model_that_stops_answering_stops_the_run(self) -> None:
        model = FakeModel(GOOD_SCRIPT)

        def unavailable(messages: Any, tools: Any) -> Any:
            raise agent.ModelUnavailable("HTTP 429, retry after 86400 s")

        model.complete = unavailable  # type: ignore[method-assign]
        run = agent.run_agent_scenario(SCENARIO, 1, self.root, lambda work, out, variables: FakeSession(work), model, agent.Options())
        self.assertEqual(run.steps[0].limit, "model")
        self.assertIn("86400", run.stopped)
        self.assertEqual([step.verdict for step in run.steps], ["not_run", "not_run", "not_run"])
        self.assertFalse(run.passed)
        self.assertEqual(agent.stuck_points([run], model.model, "abc"), [])

    def test_goals_only_prompt(self) -> None:
        run, model = self.run_scenario(GOOD_SCRIPT)
        references = {step["command"] for step in SCENARIO["steps"]}
        first = model.prompts[0]
        self.assertEqual([message["role"] for message in first], ["system", "user"])
        for message in first:
            for reference in references:
                self.assertNotIn(reference, message["content"])
        self.assertIn(RAW, first[0]["content"])
        self.assertIn("Open the raw recording", first[1]["content"])
        for path in sorted(replay.SCENARIO_DIR.rglob("*.scenario.json")):
            scenario = json.loads(path.read_text(encoding="utf-8"))
            names = {step["command"] for step in scenario["steps"]} | {check["command"] for step in scenario["steps"]
                                                                        for check in step.get("expect", []) if "command" in check}
            text = agent.system_prompt(scenario, "mne_app_analyze", Path("out"))
            text += "".join(agent.step_prompt(step, 1, 1, []) for step in scenario["steps"])
            leaked = sorted(name for name in names if name in text)
            self.assertEqual(leaked, [], f"{path.name} tells the agent its reference commands")

    def test_compact_catalog_and_tool_results(self) -> None:
        listed = FakeSession(self.root).request("tools/list", {})["tools"]
        registry = {key: {"id": key, "label": key, "effects": effects} for key, effects in REGISTRY.items()}
        tools = agent.build_tools(listed, "mne_app_analyze", registry, "compact")
        self.assertEqual([tool["function"]["name"] for tool in tools], ["mne_command", "mne_app_analyze", "step_done"])
        description = tools[1]["function"]["description"]
        self.assertIn("- analyze.file.inspect: analyze.file.inspect (reads only)", description)
        self.assertNotIn("Open file.", description)
        long = agent.tool_text({"structuredContent": {"result": {"text": "x" * 5000, "items": list(range(100))}}}, 2500)
        self.assertLess(len(long), 2600)
        self.assertIn("70 more", long)

    def test_trim_keeps_the_request_within_the_limit(self) -> None:
        messages = [{"role": "system", "content": "s"}, {"role": "user", "content": "u"}]
        messages += [{"role": "tool", "tool_call_id": str(index), "content": "y" * 4000} for index in range(6)]
        agent.trim(messages, [], 4000)
        self.assertLessEqual(agent.estimate_tokens(messages, []), 4000)
        self.assertEqual(messages[-1]["content"], "y" * 4000)
        self.assertEqual(messages[2]["content"], agent.OMITTED)


class ChatModelTest(unittest.TestCase):
    class Response:
        def __init__(self, body: str, kind: str = "application/json") -> None:
            self.body = body.encode()
            self.headers = {"Content-Type": kind}

        def __enter__(self) -> "ChatModelTest.Response":
            return self

        def __exit__(self, *args: Any) -> None:
            pass

        def read(self) -> bytes:
            return self.body

    def test_request_and_a_proxy_that_is_no_model(self) -> None:
        sent: List[Any] = []

        def opener(request: Any, timeout: float) -> Any:
            sent.append(json.loads(request.data))
            return self.Response(json.dumps({"choices": [{"message": {"role": "assistant", "content": "OK"}}], "usage": {"prompt_tokens": 3}}))

        model = agent.ChatModel("openai/gpt-4.1", agent.DEFAULT_ENDPOINT, "token", 0.2, 10, opener=opener)
        answer = model.complete([{"role": "user", "content": "hi"}], [{"type": "function", "function": {"name": "f"}}])
        self.assertEqual(answer["message"]["content"], "OK")
        self.assertEqual((sent[0]["model"], sent[0]["tool_choice"]), ("openai/gpt-4.1", "auto"))
        proxy = agent.ChatModel("openai/gpt-4.1", agent.DEFAULT_ENDPOINT, "token", 0.2, 10, opener=lambda request, timeout: self.Response("OK", "text/plain"))
        with self.assertRaisesRegex(agent.ModelUnavailable, "proxy"):
            proxy.complete([{"role": "user", "content": "hi"}], [])


class BaselineTest(unittest.TestCase):
    NOW = {"model": "openai/gpt-4.1", "scenarios": {
        "app/a": {"success_rate": 1.0, "step_success_rate": 0.9, "steps_not_judged": 1, "calls_per_shortest": 2.5, "rejected_per_run": 1.0,
                  "recovery_rate": 1.0, "searches_per_run": 4.0, "seconds_per_step": 3.0, "tokens_per_run": 9000, "stuck_steps": ["b"]},
        "app/new": {"success_rate": 0.5, "stuck_steps": []}}}
    THEN = {"version": "3.0.0", "model": "openai/gpt-4.1", "runs": 2, "scenarios": {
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
