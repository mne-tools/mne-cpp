#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Agent runner of the workflow scenarios (TASK 23, T23.3, D56).
"""Let an LLM agent reach the goals of the workflow scenarios over MCP (TASK 23, T23.3, D56).

The agent gets only what a person would say: the task of the scenario, the goal of each step in plain words and the
files the person has. It never sees the reference commands. It reaches the goals with the tools ``mne_mcp`` offers:
``mne_command`` (search and describe the registry) and the application's tool (``mne_app_analyze``: run a command,
the palette included), and calls ``step_done`` when a goal is reached. The replay expectations of the step decide
success, judged on what the agent did (see ``judge`` and the developer page *Writing Tests*):

- ``value`` and ``placement``: when the reference command only reads (its registry effects are ``observe``), the
  runner runs it again with the reference parameters on the state the agent left; otherwise against the result of
  the agent's last successful call of the reference command (its job's result for a job). When the agent reached the
  goal another way, there is no result to compare: *not judged*;
- ``ui``, ``screenshot`` and ``error``: as in the replay, on the state the agent left;
- ``undo_redo``: as in the replay when the agent made exactly one change in the step; otherwise *not judged*;
- ``budget_s``: the time the application worked for the step (its MCP calls and jobs, not the model's time);
- ``[placement/...]`` warnings logged during the step fail it.

A step passes when every expectation was judged and met; *not judged* is never counted as passed. Each run reports
per step: the verdict, the tool calls against the shortest path (one reference command per step), rejected commands
and whether the next call recovered, registry searches, the time and the tokens. ``report.json``, ``report.md`` (with
the screenshots and the comparison with the baseline of the previous release, ``compare_agent_report.py``) and
``summary.md`` go to ``--out``; every place where agents got stuck is written as a ready-to-file issue, filed with
``--file-issues`` (label ``agent-workflow``, deduplicated by title).

The model is one of GitHub Models (OpenAI-compatible chat completions with tool calling), ``openai/gpt-4.1`` by
default. The token is ``GITHUB_TOKEN`` (in Actions: ``permissions: models: read``), else ``gh auth token``; a
fine-grained personal access token needs the ``models:read`` permission. ``--model reference`` runs the reference
commands through the same tools instead (no model, no token): it checks the runner and the judging.

Usage
-----
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --scenario mne-analyze/inspect-files
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --runs 2 --model openai/gpt-4.1
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --model reference
    python3 scripts/workflows/run_agent.py --file-issues-from build/agent/report.json

Exit codes
----------
    0   the runs ended (agents may have failed steps: see the report), or with --strict every step passed
    1   with --strict: a step did not pass
    2   the runner could not run (no mne_mcp, no token, the model cannot be reached)
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_agent_report as baseline  # noqa: E402
import run_scenarios as replay  # noqa: E402

DEFAULT_MODEL = "openai/gpt-4.1"
DEFAULT_ENDPOINT = "https://models.github.ai/inference/chat/completions"
ISSUE_LABEL = "agent-workflow"
REFERENCE_MODEL = "reference"
READ_ONLY_EFFECTS = {"observe"}
PALETTE_COMMANDS = {"ui.commands", "ui.menus", "view.palette"}
CONTROL_TOOLS = ("mne_command",)
DONE_TOOL = "step_done"
OMITTED = "[omitted to stay within the model's input limit]"


class ModelUnavailable(Exception):
    """The model cannot answer (no access, rate limit beyond the wait, an endpoint that is not one)."""


class ContextTooLarge(Exception):
    """The request is larger than the model takes."""


# ----------------------------------------------------------------------------------------------------------------
# Models
# ----------------------------------------------------------------------------------------------------------------


def github_token() -> str:
    """GITHUB_TOKEN, else the token of the GitHub CLI; empty if there is none."""
    token = os.environ.get("GITHUB_TOKEN", "").strip()
    if token:
        return token
    try:
        completed = subprocess.run(["gh", "auth", "token"], capture_output=True, text=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return ""
    return completed.stdout.strip() if completed.returncode == 0 else ""


class ChatModel:
    """An OpenAI-compatible chat completions endpoint with tool calling (GitHub Models by default)."""

    def __init__(self, model: str, endpoint: str, token: str, temperature: float, max_wait_s: float,
                 opener: Callable[..., Any] = urllib.request.urlopen, sleep: Callable[[float], None] = time.sleep) -> None:
        self.model = model
        self.endpoint = endpoint
        self.token = token
        self.temperature = temperature
        self.max_wait_s = max_wait_s
        self.opener = opener
        self.sleep = sleep
        self.requests = 0

    def complete(self, messages: List[Dict[str, Any]], tools: List[Dict[str, Any]]) -> Dict[str, Any]:
        """One completion: {"message": the assistant message, "usage": its token counts}."""
        body = {"model": self.model, "messages": messages, "temperature": self.temperature, "max_tokens": 1024}
        if tools:
            body.update({"tools": tools, "tool_choice": "auto"})
        data = json.dumps(body).encode("utf-8")
        for attempt in range(6):
            request = urllib.request.Request(self.endpoint, data=data, method="POST", headers={
                "Authorization": f"Bearer {self.token}",
                "Content-Type": "application/json",
                "Accept": "application/json",
                "X-GitHub-Api-Version": "2022-11-28",
            })
            self.requests += 1
            try:
                with self.opener(request, timeout=300) as response:
                    kind = response.headers.get("Content-Type", "")
                    text = response.read().decode("utf-8", errors="replace")
            except urllib.error.HTTPError as error:
                detail = error.read().decode("utf-8", errors="replace")[:400]
                if error.code == 413 or "tokens_limit_reached" in detail:
                    raise ContextTooLarge(detail) from error
                if error.code == 429 or error.code >= 500:
                    wait = float(error.headers.get("Retry-After", "0") or 0) if error.headers else 0.0
                    wait = wait or min(60.0, 5.0 * 2 ** attempt)
                    if wait > self.max_wait_s or attempt == 5:
                        raise ModelUnavailable(f"HTTP {error.code} from {self.endpoint}, retry after {wait:.0f} s: {detail}") from error
                    self.sleep(wait)
                    continue
                hint = " (a token needs models:read)" if error.code in (401, 403) else ""
                raise ModelUnavailable(f"HTTP {error.code} from {self.endpoint}{hint}: {detail}") from error
            except (urllib.error.URLError, OSError) as error:
                raise ModelUnavailable(f"{self.endpoint} cannot be reached: {error}") from error
            try:
                answer = json.loads(text)
                message = answer["choices"][0]["message"]
            except (ValueError, KeyError, IndexError, TypeError) as error:
                raise ModelUnavailable(f"{self.endpoint} did not answer with a chat completion ({kind or 'no type'}: "
                                       f"{text[:80]!r}); a proxy may block it") from error
            return {"message": message, "usage": answer.get("usage") or {}}
        raise ModelUnavailable(f"{self.endpoint} kept failing")


class ReferenceModel:
    """No model: runs each step's reference command through the agent's tools, waits for its job, ends the step.

    It takes the shortest path an agent can take and checks the runner and the judging without a token.
    """

    model = REFERENCE_MODEL
    requests = 0

    def __init__(self) -> None:
        self.app_tool = ""
        self.data: Dict[str, str] = {}
        self.out = Path()
        self.step: Dict[str, Any] = {}
        self.phase = 0

    def begin_scenario(self, scenario: Dict[str, Any], app_tool: str, out: Path) -> None:
        self.app_tool = app_tool
        self.data = scenario.get("data", {}).get("files", {})
        self.out = out

    def begin_step(self, step: Dict[str, Any]) -> None:
        self.step = step
        self.phase = 0

    def complete(self, messages: List[Dict[str, Any]], tools: List[Dict[str, Any]]) -> Dict[str, Any]:
        self.phase += 1
        name, arguments = DONE_TOOL, {"summary": "ran the reference command"}
        if self.phase == 1:
            name, arguments = self.app_tool, {"command": self.step["command"], "params": replay.substitute(self.step.get("params", {}), self.data, self.out)}
        elif self.phase == 2 and self.step.get("wait"):
            try:
                job = (json.loads(messages[-1]["content"]).get("result") or {}).get("job")
            except (ValueError, AttributeError):
                job = None
            if job is not None:
                name, arguments = self.app_tool, {"command": "app.job", "params": {"job": str(job), "wait_s": 3600}}
        call = {"id": f"reference-{self.phase}", "type": "function", "function": {"name": name, "arguments": json.dumps(arguments)}}
        return {"message": {"role": "assistant", "content": None, "tool_calls": [call]}, "usage": {}}


# ----------------------------------------------------------------------------------------------------------------
# What the agent is told
# ----------------------------------------------------------------------------------------------------------------


def application_title(scenario: Dict[str, Any]) -> str:
    return {"mne_analyze": "MNE Analyze", "mne_browse": "MNE Browse", "mne_anonymize": "MNE Anonymize",
            "mne_scan": "MNE Scan", "mne_digitize": "MNE Digitize", "mne_launcher": "MNE Launcher"}.get(scenario["application"]["name"], scenario["application"]["name"])


def system_prompt(scenario: Dict[str, Any], app_tool: str, out: Path) -> str:
    """The task in user words, the files the person has and how to work; never a command of the scenario."""
    lines = [
        f"You operate {application_title(scenario)} for a person through the tools of its MCP server. "
        "The person gives you one step at a time in their own words.",
        f"Find the commands with mne_command (action 'search' with words, then 'describe' for the parameters) and run "
        f"them with {app_tool} ('command' and 'params'). A long command returns a job: wait for it before you say the "
        "step is done. When an error comes back, read its hint and try again.",
        f"When the goal of the step is reached, call {DONE_TOOL} with one sentence on what you did. The person is not "
        "there to answer questions; do only what the step asks.",
    ]
    goal = scenario.get("agent", {}).get("goal")
    if goal:
        lines += ["", f"The whole task: {goal}"]
    files = scenario.get("data", {}).get("files", {})
    if files:
        lines += ["", "The files the person has:"]
        lines += [f"- {name.replace('_', ' ')}: {replay.REPO_ROOT / path}" for name, path in files.items()]
    lines += ["", f"Write the files the task asks for into {out}."]
    return "\n".join(lines)


def step_prompt(step: Dict[str, Any], number: int, total: int, memory: List[str]) -> str:
    """The goal of a step, with what the agent did in the steps before (its own calls only)."""
    lines = []
    if memory:
        lines += ["What you did so far:"] + [f"- {line}" for line in memory[-10:]] + [""]
    lines.append(f"Step {number} of {total}: {step['goal']}")
    return "\n".join(lines)


def compact(value: Any, text_chars: int = 400, list_items: int = 30) -> Any:
    """A result small enough for the model's input: long texts and lists shortened, saying so."""
    if isinstance(value, str):
        return value if len(value) <= text_chars else value[:text_chars] + f"... ({len(value)} characters)"
    if isinstance(value, list):
        kept = [compact(item, text_chars, list_items) for item in value[:list_items]]
        return kept + ([f"... {len(value) - list_items} more"] if len(value) > list_items else [])
    if isinstance(value, dict):
        return {key: compact(item, text_chars, list_items) for key, item in value.items()}
    return value


def tool_text(reply: Dict[str, Any], max_chars: int) -> str:
    """What an MCP client shows the model of a tools/call reply, shortened to @p max_chars."""
    if reply.get("isError"):
        texts = [item.get("text", "") for item in reply.get("content", []) if item.get("type") == "text"]
        text = " ".join(texts) or json.dumps(reply.get("structuredContent", {}).get("error", {}))
    else:
        content = reply.get("structuredContent")
        if content is None:
            texts = [item.get("text", "") for item in reply.get("content", []) if item.get("type") == "text"]
            text = " ".join(texts)
        else:
            text = json.dumps(compact(content), ensure_ascii=False, separators=(",", ":"))
    return text if len(text) <= max_chars else text[:max_chars] + f"... (shortened from {len(text)} characters)"


def build_tools(listed: List[Dict[str, Any]], app_tool: str, registry: Dict[str, Dict[str, Any]], catalog: str) -> List[Dict[str, Any]]:
    """The agent's tools as chat-completion functions: mne_command and the application's tool of mne_mcp, step_done.

    ``compact`` lists the application's commands by id and label (GitHub Models takes 8000 input tokens per request on
    the free tiers); ``full`` keeps the description mne_mcp gives, every command with its description.
    """
    by_name = {tool["name"]: tool for tool in listed}
    functions: List[Dict[str, Any]] = []
    for name in CONTROL_TOOLS:
        if name in by_name:
            functions.append({"type": "function", "function": {"name": name, "description": by_name[name]["description"],
                                                                "parameters": by_name[name]["inputSchema"]}})
    tool = by_name.get(app_tool)
    if tool is None:
        raise replay.RunnerError(f"mne_mcp offers no tool {app_tool}")
    description = tool["description"]
    if catalog == "compact":
        head = description.split("\n\nCommands:")[0]
        rows = [f"- {entry_id}: {entry.get('label', '')}{' (reads only)' if is_read_only(entry) else ''}" for entry_id, entry in sorted(registry.items())]
        description = head + "\n\nCommands:\n" + "\n".join(rows)
    properties = tool["inputSchema"].get("properties", {})
    parameters = {"type": "object", "additionalProperties": False, "required": ["command"], "properties": {
        "command": {"type": "string", "description": "The command to run; see the description."},
        "params": {"type": "object", "description": properties.get("params", {}).get("description", "Its parameters.")},
        "detail": properties.get("detail", {"type": "string", "enum": ["summary", "normal", "full"]}),
    }}
    functions.append({"type": "function", "function": {"name": app_tool, "description": description, "parameters": parameters}})
    functions.append({"type": "function", "function": {"name": DONE_TOOL, "description": "Say that the goal of the current step is reached.",
                                                        "parameters": {"type": "object", "properties": {"summary": {"type": "string"}}, "required": ["summary"]}}})
    return functions


def is_read_only(entry: Optional[Dict[str, Any]]) -> bool:
    return bool(entry) and set(entry.get("effects", ["unknown"])) <= READ_ONLY_EFFECTS


def estimate_tokens(messages: List[Dict[str, Any]], tools: List[Dict[str, Any]]) -> int:
    return int(len(json.dumps(messages, ensure_ascii=False)) / 3.5 + len(json.dumps(tools, ensure_ascii=False)) / 3.5)


def trim(messages: List[Dict[str, Any]], tools: List[Dict[str, Any]], max_tokens: int, keep_last: int = 2) -> None:
    """Omits the oldest tool results of the step until the request fits."""
    for message in messages[:-keep_last] if keep_last else messages:
        if estimate_tokens(messages, tools) <= max_tokens:
            return
        if message.get("role") == "tool" and message.get("content") != OMITTED:
            message["content"] = OMITTED


# ----------------------------------------------------------------------------------------------------------------
# One step of an agent
# ----------------------------------------------------------------------------------------------------------------


@dataclass
class Call:
    """One tool call of the agent."""

    tool: str
    arguments: Dict[str, Any]
    kind: str  # search, describe, command, done, invalid
    command: str = ""
    ok: bool = True
    error: Dict[str, Any] = field(default_factory=dict)
    result: Any = None
    seconds: float = 0.0
    job_result: Any = None
    job_error: str = ""

    def short(self) -> str:
        if self.kind in ("search", "describe"):
            shown = f"mne_command {self.kind} {json.dumps(self.arguments.get('query', self.arguments.get('command', '')))}"
        elif self.kind == "command":
            shown = f"{self.command} {json.dumps(self.arguments.get('params', {}), ensure_ascii=False)}"
        else:
            shown = f"{self.tool} {json.dumps(self.arguments, ensure_ascii=False)}"
        shown = shown if len(shown) <= 300 else shown[:297] + "..."
        if not self.ok:
            shown += f" -> {self.error.get('code')}: {self.error.get('message')} (hint: {self.error.get('hint')})"
        return shown


@dataclass
class Judgement:
    kind: str
    status: str  # passed, failed, not_judged
    failures: List[str] = field(default_factory=list)
    reason: str = ""


@dataclass
class AgentStep:
    id: str
    goal: str
    reference: str
    verdict: str = "not_run"  # passed, failed, not_judged, not_run
    declared_done: bool = False
    limit: str = ""  # turns, calls, requests, context, model
    looped: bool = False
    turns: int = 0
    tool_calls: int = 0
    shortest: int = 1
    commands: int = 0
    searches: int = 0
    describes: int = 0
    palette: int = 0
    invalid: int = 0
    rejected: List[Dict[str, Any]] = field(default_factory=list)
    recovered: int = 0
    seconds: float = 0.0
    model_seconds: float = 0.0
    app_seconds: float = 0.0
    prompt_tokens: int = 0
    completion_tokens: int = 0
    summary: str = ""
    expectations: List[Dict[str, Any]] = field(default_factory=list)
    failures: List[str] = field(default_factory=list)
    screenshots: List[Dict[str, str]] = field(default_factory=list)
    last_calls: List[str] = field(default_factory=list)


@dataclass
class AgentRun:
    scenario: str
    title: str
    run: int
    skipped: str = ""
    stopped: str = ""
    shortest_path: int = 0
    steps: List[AgentStep] = field(default_factory=list)

    @property
    def passed(self) -> bool:
        return not self.skipped and bool(self.steps) and all(step.verdict == "passed" for step in self.steps)


@dataclass
class Options:
    max_turns: int = 10
    max_calls: int = 16
    max_requests: int = 0
    max_input_tokens: int = 7000
    max_result_chars: int = 2500
    catalog: str = "compact"


class AgentScenarioRun(replay.ScenarioRun):
    """The steps of one scenario reached by an agent on one application session; judged by the replay's checks."""

    def __init__(self, scenario: Dict[str, Any], session: Any, out: Path, out_root: Path, model: Any, options: Options) -> None:
        super().__init__(scenario, session, out, out_root)
        self.model = model
        self.options = options
        self.app_tool = replay.TOOLS[self.application]
        self.registry: Dict[str, Dict[str, Any]] = {}
        self.tools: List[Dict[str, Any]] = []
        self.memory: List[str] = []
        self.system = system_prompt(scenario, self.app_tool, out)

    def prepare(self) -> None:
        """Starts the application (not counted), reads its registry and the tools of mne_mcp."""
        started = self.call("app.about")
        if "error" in started:
            raise replay.RunnerError(f"{self.application} did not start: {started['error'].get('message')}")
        reply = self.session.request("tools/call", {"name": "mne_command", "arguments": {"action": "search", "query": "", "detail": "full"}})
        entries = ((reply.get("structuredContent") or {}).get("result") or {}).get("entries", [])
        self.registry = {entry["id"]: entry for entry in entries if "id" in entry}
        listed: List[Dict[str, Any]] = []
        cursor: Optional[str] = None
        while True:
            page = self.session.request("tools/list", {"cursor": cursor} if cursor else {})
            listed += page.get("tools", [])
            cursor = page.get("nextCursor")
            if not cursor:
                break
        self.tools = build_tools(listed, self.app_tool, self.registry, self.options.catalog)
        if hasattr(self.model, "begin_scenario"):
            self.model.begin_scenario(self.scenario, self.app_tool, self.out)

    # -- the agent's turns -------------------------------------------------------------------------------------

    def execute(self, name: str, raw_arguments: str) -> Tuple[Call, str]:
        """Runs one tool call of the agent through mne_mcp; returns the call and what the model is shown."""
        try:
            arguments = json.loads(raw_arguments or "{}")
            if not isinstance(arguments, dict):
                raise ValueError("not an object")
        except ValueError as error:
            call = Call(name, {}, "invalid", ok=False, error={"code": "invalid_arguments", "message": f"the arguments are not a JSON object: {error}", "hint": ""})
            return call, call.error["message"]
        if name == DONE_TOOL:
            return Call(name, arguments, "done"), "Noted."
        if name == "mne_command":
            action = arguments.get("action", "")
            kind = {"search": "search", "describe": "describe", "run": "command"}.get(action, "invalid")
        elif name == self.app_tool:
            kind = "command"
        else:
            call = Call(name, arguments, "invalid", ok=False, error={"code": "unknown_tool", "message": f"there is no tool {name}", "hint": ""})
            return call, f"There is no tool {name}; use {', '.join(tool['function']['name'] for tool in self.tools)}."
        call = Call(name, arguments, kind, command=str(arguments.get("command", "")) if kind == "command" else "")
        started = time.monotonic()
        try:
            reply = self.session.request("tools/call", {"name": name, "arguments": arguments})
        except replay.RunnerError as error:
            reply = {"isError": True, "content": [{"type": "text", "text": str(error)}],
                     "structuredContent": {"error": {"code": "invalid_request", "message": str(error), "hint": ""}}}
        call.seconds = time.monotonic() - started
        structured = reply.get("structuredContent") or {}
        if reply.get("isError") or structured.get("error"):
            call.ok = False
            call.error = structured.get("error") or {"code": "error", "message": tool_text(reply, 300), "hint": ""}
        else:
            call.result = structured.get("result")
        return call, tool_text(reply, self.options.max_result_chars)

    def run_step(self, step: Dict[str, Any], number: int = 1, total: int = 1) -> AgentStep:  # type: ignore[override]
        report = AgentStep(step["id"], step["goal"], step["command"])
        log = self.session.log_file(self.application)
        log_offset = log.stat().st_size if log.exists() else 0
        expectations = step.get("expect", [])
        before = {check.get("state_command", self.state_command): None for check in expectations if check["kind"] == "undo_redo"}
        for command in before:
            before[command] = self.state(command)
        if hasattr(self.model, "begin_step"):
            self.model.begin_step(step)

        calls: List[Call] = []
        messages: List[Dict[str, Any]] = [{"role": "system", "content": self.system},
                                          {"role": "user", "content": step_prompt(step, number, total, self.memory)}]
        started = time.monotonic()
        seen: Dict[str, int] = {}
        while not report.declared_done and not report.limit:
            if report.turns >= self.options.max_turns:
                report.limit = "turns"
                break
            if self.options.max_requests and self.model.requests >= self.options.max_requests:
                report.limit = "requests"
                break
            trim(messages, self.tools, self.options.max_input_tokens)
            asked = time.monotonic()
            try:
                answer = self.model.complete(messages, self.tools)
            except ContextTooLarge:
                trim(messages, self.tools, self.options.max_input_tokens // 2, keep_last=0)
                try:
                    answer = self.model.complete(messages, self.tools)
                except ContextTooLarge as error:
                    report.limit = "context"
                    report.failures.append(f"the request is larger than the model takes: {str(error)[:200]}")
                    break
            except ModelUnavailable as error:
                report.limit = "model"
                report.failures.append(f"the model did not answer: {error}")
                break
            finally:
                report.model_seconds += time.monotonic() - asked
            report.turns += 1
            usage = answer.get("usage") or {}
            report.prompt_tokens += int(usage.get("prompt_tokens", 0) or 0)
            report.completion_tokens += int(usage.get("completion_tokens", 0) or 0)
            message = answer["message"]
            tool_calls = message.get("tool_calls") or []
            messages.append({key: value for key, value in message.items() if key in ("role", "content", "tool_calls")} | {"role": "assistant"})
            if not tool_calls:
                report.declared_done = True
                report.summary = (message.get("content") or "").strip()[:300]
                break
            for tool_call in tool_calls:
                function = tool_call.get("function", {})
                call, shown = self.execute(function.get("name", ""), function.get("arguments", "{}"))
                messages.append({"role": "tool", "tool_call_id": tool_call.get("id", ""), "content": shown})
                if call.kind == "done":
                    report.declared_done = True
                    report.summary = str(call.arguments.get("summary", ""))[:300]
                    continue
                calls.append(call)
                key = f"{call.tool} {json.dumps(call.arguments, sort_keys=True)}"
                seen[key] = seen.get(key, 0) + 1
                report.looped = report.looped or seen[key] >= 3
            if not report.declared_done and len(calls) >= self.options.max_calls:
                report.limit = "calls"
        self.wait_for_jobs(calls, step)
        report.seconds = time.monotonic() - started
        self.measure(report, calls)
        report.failures += replay.placement_warnings(log, log_offset)
        for expectation in expectations:
            try:
                judgement = self.judge(expectation, step, calls, before, report)
            except replay.RunnerError as error:
                judgement = Judgement(expectation["kind"], "failed", [str(error)])
            report.expectations.append(asdict(judgement))
        if "budget_s" in step:
            report.expectations.append(asdict(self.judge_budget(step, calls, report)))
        report.verdict = "not_run" if report.limit in ("model", "requests") else verdict(report)
        done = [call.short() for call in calls if call.kind == "command" and call.ok and not is_read_only(self.registry.get(call.command))]
        self.memory.append(f"{step['goal']}: " + ("; ".join(done[-3:]) if done else "no change"))
        return report

    def wait_for_jobs(self, calls: List[Call], step: Dict[str, Any]) -> None:
        """Waits for the jobs the agent started and did not see end; their results are what it computed."""
        seen_done = {}
        for call in calls:
            if call.kind == "command" and call.ok and call.command == "app.job" and isinstance(call.result, dict) and call.result.get("state") in ("done", "failed", "cancelled"):
                seen_done[str((call.arguments.get("params") or {}).get("job"))] = call.result
        for call in calls:
            job = call.result.get("job") if call.kind == "command" and call.ok and isinstance(call.result, dict) and call.command != "app.job" else None
            if job is None:
                continue
            status = seen_done.get(str(job))
            if status is None:
                started = time.monotonic()
                status = self.call("app.job", {"job": str(job), "wait_s": min(3600, step.get("budget_s", 900))}).get("result") or {}
                call.seconds += time.monotonic() - started
            if status.get("state") == "done":
                call.job_result = status.get("result")
            else:
                call.job_error = f"the job of {call.command} is {status.get('state')}: {replay.describe(status.get('error') or status.get('message'))}"

    def measure(self, report: AgentStep, calls: List[Call]) -> None:
        report.tool_calls = len(calls)
        report.commands = sum(1 for call in calls if call.kind == "command")
        report.searches = sum(1 for call in calls if call.kind == "search")
        report.describes = sum(1 for call in calls if call.kind == "describe")
        report.palette = sum(1 for call in calls if call.kind == "command" and call.command in PALETTE_COMMANDS)
        report.invalid = sum(1 for call in calls if call.kind == "invalid")
        report.app_seconds = sum(call.seconds for call in calls)
        commands = [call for call in calls if call.kind == "command"]
        for index, call in enumerate(commands):
            if call.ok:
                continue
            following = commands[index + 1:]
            rejected = {"command": call.command, "code": call.error.get("code"), "message": str(call.error.get("message"))[:300],
                        "hint": str(call.error.get("hint"))[:300], "next_call_succeeded": bool(following) and following[0].ok,
                        "recovered_in_step": any(later.ok for later in following)}
            report.recovered += int(rejected["next_call_succeeded"])
            report.rejected.append(rejected)
        report.last_calls = [call.short() for call in calls[-6:]]

    # -- judging -----------------------------------------------------------------------------------------------

    def reference_result(self, step: Dict[str, Any], calls: List[Call]) -> Tuple[Optional[Any], str]:
        """The result the expectations of the reference command are judged on, or (None, why not)."""
        command = step["command"]
        commands = [call for call in calls if call.kind == "command"]
        if is_read_only(self.registry.get(command)):
            if not commands:
                return None, "the agent ran no command in this step"
            reply = self.call(command, replay.substitute(step.get("params", {}), self.data, self.out))
            if "error" in reply:
                raise replay.RunnerError(f"{command} on the state the agent left failed: {reply['error'].get('code')}: {reply['error'].get('message')}")
            return reply.get("result"), ""
        own = [call for call in commands if call.command == command and call.ok]
        if not own:
            return None, f"the agent did not run {command}; only its result holds the values"
        last = own[-1]
        if step.get("wait") or (isinstance(last.result, dict) and "job" in last.result):
            if last.job_error:
                raise replay.RunnerError(last.job_error)
            return last.job_result, ""
        return last.result, ""

    def judge(self, expectation: Dict[str, Any], step: Dict[str, Any], calls: List[Call], before: Dict[str, Any], report: AgentStep) -> Judgement:
        kind = expectation["kind"]
        if kind in ("value", "placement"):
            result, why = self.reference_result(step, calls)
            if why:
                return Judgement(kind, "not_judged", reason=why)
            check = replay.check_value if kind == "value" else replay.check_placement
            failures = check(expectation, result, self.oracles)
        elif kind == "ui":
            failures = replay.check_ui(expectation, self.state("ui.inspect") or {})
        elif kind == "screenshot":
            failures = self.screenshot(expectation, report)  # type: ignore[arg-type]
        elif kind == "error":
            failures = self.refused(expectation, step)
        elif kind == "undo_redo":
            changes = [call for call in calls if call.kind == "command" and call.ok and not is_read_only(self.registry.get(call.command))]
            if len(changes) != 1:
                return Judgement(kind, "not_judged", reason=f"the agent made {len(changes)} changes ({', '.join(call.command for call in changes) or 'none'}); one undo is compared only after one change")
            failures = self.undo_redo(expectation.get("state_command", self.state_command), before, tuple(expectation.get("ignore", [])))
        else:
            failures = [f"unknown expectation {kind}"]
        return Judgement(kind, "failed" if failures else "passed", failures)

    def judge_budget(self, step: Dict[str, Any], calls: List[Call], report: AgentStep) -> Judgement:
        if not any(call.kind == "command" and call.ok and call.command == step["command"] for call in calls):
            return Judgement("budget_s", "not_judged", reason=f"the agent did not run {step['command']}")
        if report.app_seconds > step["budget_s"]:
            return Judgement("budget_s", "failed", [f"the application worked {report.app_seconds:.1f} s, the budget is {step['budget_s']} s"])
        return Judgement("budget_s", "passed")


def verdict(report: AgentStep) -> str:
    """failed: a failure; not_judged: no failure but an expectation could not be judged; passed: everything judged met."""
    statuses = [expectation["status"] for expectation in report.expectations]
    if report.failures or "failed" in statuses:
        return "failed"
    if not statuses:
        return "passed" if report.declared_done else "failed"
    if "not_judged" in statuses:
        return "not_judged"
    return "passed"


# ----------------------------------------------------------------------------------------------------------------
# Runs, reports, stuck points
# ----------------------------------------------------------------------------------------------------------------


def run_agent_scenario(scenario: Dict[str, Any], run_number: int, out_root: Path, session_factory: Callable[[Path, Path, Dict[str, str]], Any],
                       model: Any, options: Options, bin_dir: Optional[Path] = None) -> AgentRun:
    """One run of the agent on a scenario: its data prepared as the replay does (data.prepare from @p bin_dir), the
    application started through the session of @p session_factory(work, out, environment of the application)."""
    report = AgentRun(scenario["id"], scenario["title"], run_number,
                      shortest_path=scenario.get("agent", {}).get("shortest_path", len(scenario["steps"])))
    if scenario["application"]["name"] not in replay.TOOLS:
        report.skipped = f"the runner does not drive {scenario['application']['name']} yet"
        return report
    missing = replay.data_missing(scenario)
    if missing:
        report.skipped = f"missing data: {missing}"
        return report
    out = out_root / scenario["id"] / f"run-{run_number}"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    work = out_root / ".work" / scenario["id"].replace("/", "-") / f"run-{run_number}"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    if scenario.get("data", {}).get("prepare"):
        prepared = replay.prepare_data(scenario, bin_dir or Path(), out)
        if prepared.failures:
            report.steps.append(AgentStep("prepare", prepared.goal, prepared.command, verdict="failed", failures=prepared.failures))
            return report
    files = scenario.get("data", {}).get("files", {})
    session = session_factory(work, out, replay.substitute(scenario["application"].get("environment", {}), files, out))
    run = AgentScenarioRun(scenario, session, out, out_root, model, options)
    try:
        run.prepare()
        for number, step in enumerate(scenario["steps"], start=1):
            if report.stopped:
                report.steps.append(AgentStep(step["id"], step["goal"], step["command"], failures=[f"not run: {report.stopped}"]))
                continue
            step_report = run.run_step(step, number, len(scenario["steps"]))
            report.steps.append(step_report)
            if step_report.limit in ("model", "requests"):
                report.stopped = step_report.failures[-1] if step_report.limit == "model" else "the request budget (--max-requests) is spent"
    finally:
        session.close()
        log = session.log_file(run.application)
        if log.exists():
            shutil.copy(log, out / f"{run.application}.log")
        shutil.rmtree(work, ignore_errors=True)
    return report


def stuck_reason(step: AgentStep) -> str:
    """Why agents got stuck at a step, or empty; the model's outages and the request budget are not the agent's."""
    if step.verdict == "not_run" or step.limit in ("model", "requests"):
        return ""
    if step.limit in ("turns", "calls"):
        return "the step budget ran out"
    if step.looped:
        return "the agent repeated a call"
    if step.verdict == "failed":
        return "the goal was not reached"
    if step.rejected and not any(item["recovered_in_step"] for item in step.rejected):
        return "a rejected command was not recovered"
    return ""


def stuck_points(runs: List[AgentRun], model: str, commit: str) -> List[Dict[str, Any]]:
    """Every place agents got stuck, one per scenario, step and reason, as a ready-to-file issue."""
    grouped: Dict[str, Dict[str, Any]] = {}
    totals: Dict[str, int] = {}
    for run in runs:
        totals[run.scenario] = totals.get(run.scenario, 0) + (0 if run.skipped else 1)
        for step in run.steps:
            reason = stuck_reason(step)
            if not reason:
                continue
            title = f"Agents get stuck in {run.scenario} at '{step.id}': {reason}"
            point = grouped.setdefault(title, {"title": title, "scenario": run.scenario, "step": step.id, "goal": step.goal,
                                               "reason": reason, "reference": step.reference, "occurrences": []})
            point["occurrences"].append({"run": run.run, "verdict": step.verdict, "limit": step.limit, "last_calls": step.last_calls,
                                         "rejected": step.rejected, "failures": step.failures + [failure for item in step.expectations for failure in item["failures"]]})
    for point in grouped.values():
        point["body"] = issue_body(point, totals.get(point["scenario"], 0), model, commit)
    return list(grouped.values())


def issue_body(point: Dict[str, Any], runs: int, model: str, commit: str) -> str:
    first = point["occurrences"][0]
    lines = [
        f"An agent was given only the goals of the workflow scenario `{point['scenario']}` (TASK 23, T23.3) and got stuck "
        f"at the step `{point['step']}` in {len(point['occurrences'])} of {runs} runs ({model}, {commit}).",
        "",
        f"**Goal of the step:** {point['goal']}",
        "",
        f"**What happened:** {point['reason']}" + (f" ({first['limit']} limit)" if first["limit"] else "") + f"; verdict {first['verdict']}.",
        "",
        "**The agent's last calls** (run " + str(first["run"]) + "):",
        "",
    ]
    lines += [f"{index}. `{call}`" for index, call in enumerate(first["last_calls"], start=1)] or ["(none)"]
    if first["rejected"]:
        lines += ["", "**Rejected commands:**", ""]
        lines += [f"- `{item['command']}`: {item['code']}: {item['message']} (hint: {item['hint']}); "
                  f"{'the next call recovered' if item['next_call_succeeded'] else 'the next call did not recover'}" for item in first["rejected"]]
    if first["failures"]:
        lines += ["", "**Unmet expectations:**", ""] + [f"- {failure}" for failure in first["failures"][:8]]
    lines += ["", f"**Reference** (never shown to the agent): `{point['reference']}`.", "",
              "Look at the naming, the description, the hint or the flow of the commands above, so that an agent finds "
              "the reference from the goal alone (D50, D56). Written by `scripts/workflows/run_agent.py`."]
    return "\n".join(lines)


def file_issues(points: List[Dict[str, Any]], repository: str = "", runner: Callable[..., Any] = subprocess.run) -> List[str]:
    """Files each stuck point as an issue with the label agent-workflow unless an open issue has its title."""
    repo = ["--repo", repository] if repository else []
    runner(["gh", "label", "create", ISSUE_LABEL, "--color", "5319e7", "--force",
            "--description", "An agent got stuck in a workflow scenario (TASK 23)"] + repo, capture_output=True, text=True, check=False)
    messages = []
    for point in points:
        listed = runner(["gh", "issue", "list", "--label", ISSUE_LABEL, "--state", "open", "--search", f"\"{point['title']}\" in:title",
                         "--json", "title", "--limit", "100"] + repo, capture_output=True, text=True, check=False)
        try:
            titles = {item["title"] for item in json.loads(listed.stdout or "[]")}
        except ValueError:
            titles = set()
        if listed.returncode != 0:
            messages.append(f"could not list the issues: {listed.stderr.strip()}")
            continue
        if point["title"] in titles:
            messages.append(f"open already: {point['title']}")
            continue
        created = runner(["gh", "issue", "create", "--label", ISSUE_LABEL, "--title", point["title"], "--body", point["body"]] + repo,
                         capture_output=True, text=True, check=False)
        messages.append(f"filed {created.stdout.strip()}" if created.returncode == 0 else f"could not file '{point['title']}': {created.stderr.strip()}")
    return messages


def scenario_metrics(runs: List[AgentRun]) -> Dict[str, Any]:
    """The numbers of one scenario over its runs, as the baseline keeps them."""
    ran = [run for run in runs if not run.skipped]
    steps = [step for run in ran for step in run.steps]
    rejected = sum(len(step.rejected) for step in steps)
    shortest = sum(run.shortest_path for run in ran)
    return {
        "runs": len(ran),
        "success_rate": round(sum(run.passed for run in ran) / len(ran), 3) if ran else None,
        "step_success_rate": round(sum(step.verdict == "passed" for step in steps) / len(steps), 3) if steps else None,
        "steps_not_judged": sum(step.verdict == "not_judged" for step in steps),
        "calls_per_shortest": round(sum(step.tool_calls for step in steps) / shortest, 2) if shortest else None,
        "rejected_per_run": round(rejected / len(ran), 2) if ran else None,
        "recovery_rate": round(sum(step.recovered for step in steps) / rejected, 3) if rejected else None,
        "searches_per_run": round(sum(step.searches + step.describes for step in steps) / len(ran), 2) if ran else None,
        "seconds_per_step": round(sum(step.seconds for step in steps) / len(steps), 1) if steps else None,
        "tokens_per_run": round(sum(step.prompt_tokens + step.completion_tokens for step in steps) / len(ran)) if ran else None,
        "stuck_steps": sorted({step.id for step in steps if stuck_reason(step)}),
    }


def write_reports(runs: List[AgentRun], out: Path, meta: Dict[str, Any], points: List[Dict[str, Any]], comparison: str) -> Dict[str, Any]:
    scenarios: Dict[str, List[AgentRun]] = {}
    for run in runs:
        scenarios.setdefault(run.scenario, []).append(run)
    document = {
        "schema": "mne-cpp.workflow-agent/1",
        **meta,
        "scenarios": [{"id": scenario_id, "title": group[0].title, "metrics": scenario_metrics(group),
                       "runs": [asdict(run) | {"passed": run.passed} for run in group]} for scenario_id, group in scenarios.items()],
        "stuck_points": points,
    }
    (out / "report.json").write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    for name, shots in (("report.md", True), ("summary.md", False)):
        (out / name).write_text(markdown(document, comparison, shots), encoding="utf-8")
    return document


def markdown(document: Dict[str, Any], comparison: str, screenshots: bool) -> str:
    def cell(text: Any) -> str:
        return str(text).replace("|", "\\|").replace("\n", " ")

    lines = ["# Workflow scenarios (agent)", "",
             f"Model `{document['model']}`, {document['runs']} run(s) per scenario, {document['date']}, commit `{document['commit']}`, "
             f"{document['platform']}. The agent got only the goals; the replay expectations decided (judged in agent mode as "
             "the developer page *Writing Tests* describes; *not judged* is never counted as passed).", "",
             "| Scenario | Runs passed | Steps passed | Not judged | Calls / shortest path | Rejected per run (recovery) | Searches per run | s per step | Tokens per run |",
             "|---|---|---|---|---|---|---|---|---|"]
    for scenario in document["scenarios"]:
        metrics = scenario["metrics"]
        recovery = "" if metrics["recovery_rate"] is None else f" ({metrics['recovery_rate']:.0%})"
        lines.append(f"| `{scenario['id']}` | {baseline.percent(metrics['success_rate'])} | {baseline.percent(metrics['step_success_rate'])} | "
                     f"{metrics['steps_not_judged']} | {metrics['calls_per_shortest']} | {metrics['rejected_per_run']}{recovery} | "
                     f"{metrics['searches_per_run']} | {metrics['seconds_per_step']} | {metrics['tokens_per_run']} |")
    lines += ["", comparison.strip(), ""]
    for scenario in document["scenarios"]:
        for run in scenario["runs"]:
            heading = f"## {scenario['id']}, run {run['run']}: " + ("skipped" if run["skipped"] else ("passed" if run["passed"] else "not passed"))
            lines += [heading, ""]
            if run["skipped"]:
                lines += [f"Skipped: {run['skipped']}", ""]
                continue
            if run["stopped"]:
                lines += [f"Stopped: {run['stopped']}.", ""]
            lines += ["| Step | Goal | Verdict | Calls (shortest) | Rejected (next call recovered) | Searches | s (model, app) | Tokens | Notes |",
                      "|---|---|---|---|---|---|---|---|---|"]
            for step in run["steps"]:
                notes = list(step["failures"])
                notes += [f"{item['kind']}: {failure}" for item in step["expectations"] for failure in item["failures"]]
                notes += [f"{item['kind']} not judged: {item['reason']}" for item in step["expectations"] if item["status"] == "not_judged"]
                if step["limit"]:
                    notes.insert(0, f"{step['limit']} limit")
                if step["looped"]:
                    notes.insert(0, "repeated a call")
                lines.append(f"| `{step['id']}` | {cell(step['goal'])} | {step['verdict']} | {step['tool_calls']} ({step['shortest']}) | "
                             f"{len(step['rejected'])} ({sum(item['next_call_succeeded'] for item in step['rejected'])}) | "
                             f"{step['searches'] + step['describes']} | {step['seconds']:.1f} ({step['model_seconds']:.1f}, {step['app_seconds']:.1f}) | "
                             f"{step['prompt_tokens'] + step['completion_tokens']} | {cell('<br>'.join(notes)) if notes else ''} |")
            shots = [shot for step in run["steps"] for shot in step["screenshots"]]
            if shots and screenshots:
                lines += ["", "### Screenshots for the figure review", ""]
                for shot in shots:
                    lines += [f"**{shot['name']}**: {shot['expected_anatomy']}", "", f"![{shot['name']}]({shot['file']})", ""]
            lines.append("")
    lines += ["## Stuck points", ""]
    if not document["stuck_points"]:
        lines += ["None.", ""]
    for point in document["stuck_points"]:
        lines += [f"### {point['title']}", "", point["body"], ""]
    return "\n".join(lines)


def current_commit() -> str:
    if os.environ.get("GITHUB_SHA"):
        return os.environ["GITHUB_SHA"][:10]
    try:
        completed = subprocess.run(["git", "-C", str(replay.REPO_ROOT), "rev-parse", "--short=10", "HEAD"], capture_output=True, text=True, timeout=30, check=False)
        return completed.stdout.strip() or "unknown"
    except (OSError, subprocess.TimeoutExpired):
        return "unknown"


def select_scenarios(ids: List[str]) -> List[Dict[str, Any]]:
    files = sorted(replay.SCENARIO_DIR.rglob(f"*{replay.SUFFIX}"))
    if ids:
        files = [path for path in files if f"{path.parent.name}/{path.name[: -len(replay.SUFFIX)]}" in ids]
        if not files:
            raise replay.RunnerError(f"no scenario {', '.join(ids)}")
    return [json.loads(path.read_text(encoding="utf-8")) for path in files]


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--bin", type=Path, help="the folder of mne_mcp and the applications")
    parser.add_argument("--out", type=Path, help="where the reports, screenshots and outputs go")
    parser.add_argument("--scenario", action="append", default=[], help="only this scenario id; may be repeated")
    parser.add_argument("--runs", type=int, default=1, help="runs per scenario (default 1)")
    parser.add_argument("--model", default=DEFAULT_MODEL, help=f"the model (default {DEFAULT_MODEL}); '{REFERENCE_MODEL}' runs the reference commands")
    parser.add_argument("--endpoint", default=DEFAULT_ENDPOINT, help="an OpenAI-compatible chat completions URL (default GitHub Models)")
    parser.add_argument("--temperature", type=float, default=0.2)
    parser.add_argument("--max-turns", type=int, default=10, help="model turns per step (default 10)")
    parser.add_argument("--max-calls", type=int, default=16, help="tool calls per step (default 16)")
    parser.add_argument("--max-requests", type=int, default=0, help="model requests of the whole invocation; 0 for no limit")
    parser.add_argument("--max-input-tokens", type=int, default=7000, help="estimated input tokens per request (GitHub Models free tiers: 8000)")
    parser.add_argument("--max-wait", type=float, default=120, help="longest wait for a rate limit, s")
    parser.add_argument("--catalog", choices=("compact", "full"), default="compact", help="the application's commands by id and label, or as mne_mcp describes them")
    parser.add_argument("--timeout", type=float, default=120, help="seconds mne_mcp waits for a reply of an application")
    parser.add_argument("--baseline", default="auto", help="baseline to compare with: a file, 'auto' (newest doc/release/*/agent-baseline.json) or 'none'")
    parser.add_argument("--file-issues", action="store_true", help="file the stuck points as issues (gh, label agent-workflow)")
    parser.add_argument("--file-issues-from", type=Path, help="only file the stuck points of this report.json as issues (no run)")
    parser.add_argument("--repo", default="", help="the repository of the issues (default: gh's)")
    parser.add_argument("--strict", action="store_true", help="exit 1 when a step did not pass")
    arguments = parser.parse_args(argv)
    if arguments.file_issues_from:
        try:
            points = json.loads(arguments.file_issues_from.read_text(encoding="utf-8")).get("stuck_points", [])
        except (OSError, ValueError) as error:
            print(f"ERROR: {error}")
            return 2
        for message in file_issues(points, arguments.repo) if points else ["no stuck points"]:
            print(message)
        return 0
    if arguments.bin is None or arguments.out is None:
        parser.error("--bin and --out are required unless --file-issues-from is given")
    options = Options(arguments.max_turns, arguments.max_calls, arguments.max_requests, arguments.max_input_tokens, catalog=arguments.catalog)
    try:
        mcp = replay.find_mcp(arguments.bin)
        scenarios = select_scenarios(arguments.scenario)
        if arguments.model == REFERENCE_MODEL:
            model: Any = ReferenceModel()
        else:
            token = github_token()
            if not token:
                raise replay.RunnerError("no token: set GITHUB_TOKEN (a fine-grained token needs models:read) or log in with gh")
            model = ChatModel(arguments.model, arguments.endpoint, token, arguments.temperature, arguments.max_wait)
            model.complete([{"role": "user", "content": "Reply with OK."}], [])
        out_root = arguments.out.resolve()
        out_root.mkdir(parents=True, exist_ok=True)

        def factory(work: Path, out: Path, variables: Dict[str, str]) -> Any:
            return replay.McpSession(mcp, work, out, arguments.timeout, variables)

        runs: List[AgentRun] = []
        halted = ""
        for scenario in scenarios:
            for number in range(1, arguments.runs + 1):
                if halted:
                    runs.append(AgentRun(scenario["id"], scenario["title"], number, skipped=f"not run: {halted}"))
                    continue
                run = run_agent_scenario(scenario, number, out_root, factory, model, options, mcp.parent)
                runs.append(run)
                if run.stopped:
                    halted = run.stopped
                    prefix = "::warning::" if os.environ.get("GITHUB_ACTIONS") else "WARNING: "
                    print(f"{prefix}{run.scenario} run {number} stopped: {run.stopped}; the remaining runs are not run")
                verdict_text = f"skipped ({run.skipped})" if run.skipped else ("passed" if run.passed else "not passed")
                print(f"{run.scenario} run {number}: {verdict_text}")
                for step in run.steps:
                    if step.verdict != "passed":
                        print(f"  {step.id}: {step.verdict}{' (' + step.limit + ' limit)' if step.limit else ''}")
        shutil.rmtree(out_root / ".work", ignore_errors=True)
        commit = current_commit()
        meta = {"model": model.model, "endpoint": "" if arguments.model == REFERENCE_MODEL else arguments.endpoint, "runs": arguments.runs,
                "date": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC"), "commit": commit,
                "platform": f"{platform.system()} {platform.machine()}", "requests": model.requests, "catalog": arguments.catalog}
        points = stuck_points(runs, model.model, commit)
        reference = baseline.find_baseline(arguments.baseline)
        document_metrics = {"model": model.model, "scenarios": {}}
        grouped: Dict[str, List[AgentRun]] = {}
        for run in runs:
            grouped.setdefault(run.scenario, []).append(run)
        document_metrics["scenarios"] = {scenario_id: scenario_metrics(group) for scenario_id, group in grouped.items()}
        comparison = baseline.compare_markdown(document_metrics, reference)
        write_reports(runs, out_root, meta, points, comparison)
        print(comparison)
        if arguments.file_issues:
            for message in file_issues(points, arguments.repo):
                print(message)
    except (replay.RunnerError, ModelUnavailable, OSError, ValueError) as error:
        print(f"ERROR: {error}")
        return 2
    print(f"report: {arguments.out / 'report.md'}")
    return 1 if arguments.strict and any(not run.passed for run in runs if not run.skipped) else 0


if __name__ == "__main__":
    sys.exit(main())
