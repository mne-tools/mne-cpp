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
"""Let an agent reach the goals of the workflow scenarios over MCP (TASK 23, T23.3, D56).

The agent gets only what a person would say: the task of the scenario, the goal of each step in plain words and the
files the person has. It never sees the reference commands. It reaches the goals with the tools of ``mne_mcp`` alone
(the MCP server ``mne``: ``mne_command`` to search and describe the registry, the application's tool, e.g.
``mne_app_analyze``, to run a command, the palette included); no shell, no files of its own.

Backends (``--backend``)
------------------------
- ``copilot`` (default): the GitHub Copilot CLI (``copilot``, npm package ``@github/copilot``) in its programmatic mode,
  one invocation per step, all steps of a run in one Copilot session (``--session-id``)::

      copilot -p "<task, files, what was done so far, the goal of the step>" --model <model> --output-format json
              --no-ask-user --no-auto-update --no-custom-instructions --disable-builtin-mcps
              --additional-mcp-config @<run>/mcp-config.json --allow-tool=mne --deny-tool=shell --deny-tool=write
              --deny-tool=read --deny-tool=url --deny-tool=memory --disallow-temp-dir --secret-env-vars=...
              --session-id <uuid> --share <transcript>.md --usage-output-file <usage>.json --log-dir <logs>

  The MCP configuration holds only the server ``mne``: the built ``mne_mcp`` with ``--log`` (one JSON line per tool
  call) and the folders and environment of the run. The token comes from ``COPILOT_TOKEN`` (the repository secret in
  Actions), ``COPILOT_GITHUB_TOKEN``, ``GH_TOKEN`` or ``gh auth token``, and reaches only the Copilot CLI (as
  ``COPILOT_GITHUB_TOKEN``, with an empty ``COPILOT_HOME`` of the run); the CLI accepts a fine-grained personal
  access token with the "Copilot Requests" permission or an OAuth token of the Copilot CLI or the GitHub CLI, not a
  classic one (``ghp_``). Without a token the CLI uses its own login (``copilot login``) and every other MCP server
  it knows is disabled for the run. Each step has a time budget (``--step-timeout`` plus the step's ``budget_s``),
  a turn budget (``--max-turns``) and a call budget (``--max-calls``); the CLI is stopped when one runs out.
- ``replay-check``: no model. Per step it starts the ``mne_mcp`` of the same MCP configuration as a client would,
  runs the step's reference command (and waits for its job) and ends. It checks the plumbing deterministically: the
  configuration, the call log, the metrics, the judging and the reports.

Modes (``--mode``)
------------------
- ``headless`` (default): the runner's own ``mne_mcp`` starts the application headless, as the replay does.
- ``window``: the runner starts the application with its window (``--control``), lets agents act as its operator would
  (``control.grant``) and attaches a screenshot of the window after every step to the report. Windows appear on the
  screen: meant for the maintainer's local run; set ``QT_QPA_PLATFORM=offscreen`` to keep them off screen.

What is measured
----------------
The calls come from ``mne_mcp``'s call log (``mne_mcp --log``), whichever agent made them. The replay expectations of
the step decide success, judged on what the agent did (see ``judge`` and the developer page *Writing Tests*):

- ``value`` and ``placement``: when the reference command only reads (its registry effects are ``observe``), the
  runner runs it again with the reference parameters on the state the agent left; otherwise against the result of
  the agent's last successful call of the reference command (its job's result for a job). When the agent reached the
  goal another way, there is no result to compare: *not judged*;
- ``ui``, ``screenshot`` and ``error``: as in the replay, on the state the agent left;
- ``undo_redo``: as in the replay when the agent made exactly one change in the step; otherwise *not judged*;
- ``budget_s``: the time the application worked for the step (its MCP calls and jobs, not the agent's time);
- ``[placement/...]`` warnings logged during the step fail it.

A step passes when every expectation was judged and met; *not judged* is never counted as passed. Each run reports
per step: the verdict, the tool calls against the shortest path (one reference command per step), rejected commands
and whether the next call recovered, registry searches, the time and the tokens, and the agent's transcript.
``report.json``, ``report.md`` (with the screenshots and the comparison with the baseline of the previous release,
``compare_agent_report.py``) and ``summary.md`` go to ``--out``; every place where agents got stuck is written as a
ready-to-file issue, filed with ``--file-issues`` (label ``agent-workflow``, deduplicated by title).

Usage
-----
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --scenario mne-analyze/inspect-files
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --runs 2 --model claude-sonnet-5
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --mode window --runs 1
    python3 scripts/workflows/run_agent.py --bin out/Release/bin --out build/agent --backend replay-check
    python3 scripts/workflows/run_agent.py --file-issues-from build/agent/report.json

Exit codes
----------
    0   the runs ended (agents may have failed steps: see the report), with --skip-without-token and no token, or with
        --strict every step passed
    1   with --strict: a step did not pass
    2   the runner could not run (no mne_mcp, no Copilot CLI, the model cannot be reached)
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import socket
import subprocess
import sys
import time
import uuid
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Dict, List, Mapping, Optional, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_agent_report as baseline  # noqa: E402
import run_scenarios as replay  # noqa: E402

BACKENDS = ("copilot", "replay-check")
DEFAULT_MODEL = "claude-sonnet-5"
# The Copilot CLI the workflow installs (npm install -g @github/copilot@<version>); its JSON events were read against it
COPILOT_VERSION = "1.0.127"
MCP_SERVER = "mne"
HEADLESS, WINDOW = "headless", "window"
ISSUE_LABEL = "agent-workflow"
READ_ONLY_EFFECTS = {"observe"}
PALETTE_COMMANDS = {"ui.commands", "ui.menus", "view.palette"}
CONTROL_TOOL = "mne_command"
# The runner's gateway keeps the application it started for the whole scenario, while the agent's gateways come and go
IDLE_S = 86400
# Where the Copilot token comes from, in this order (then gh auth token); none of them reaches mne_mcp or the applications
TOKEN_VARIABLES = ("COPILOT_TOKEN", "COPILOT_GITHUB_TOKEN", "GH_TOKEN")
SECRET_VARIABLES = ("COPILOT_TOKEN", "COPILOT_GITHUB_TOKEN", "GH_TOKEN", "GITHUB_TOKEN")
# The Copilot CLI's own tools the agent may not use: it works through mne_mcp only
DENIED_TOOLS = ("shell", "write", "read", "url", "memory")
# What mne_mcp and the applications it may start need of the runner's environment; the MCP configuration names it
PASSTHROUGH = ("PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "TMPDIR", "TEMP", "TMP", "SYSTEMROOT", "QT_QPA_PLATFORM", "SDL_VIDEODRIVER",
               "DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "DYLD_FRAMEWORK_PATH", "DYLD_LIBRARY_PATH", "LD_LIBRARY_PATH")
# The executable of an application of a scenario and the name its instance file gives, where they differ
EXECUTABLES = {"mne_anonymize": "mne_anonymize_gui", "mne_launcher": "mne_launcher_gui"}
INSTANCE_NAMES = {"mne_anonymize": "mne_anonymize_gui"}


class BackendUnavailable(Exception):
    """The agent cannot work at all (no Copilot CLI, no access, no mne_mcp to start)."""


# ----------------------------------------------------------------------------------------------------------------
# What the agent is told
# ----------------------------------------------------------------------------------------------------------------


def application_title(scenario: Dict[str, Any]) -> str:
    return {"mne_analyze": "MNE Analyze", "mne_inspect": "MNE Inspect", "mne_browse": "MNE Browse", "mne_anonymize": "MNE Anonymize",
            "mne_scan": "MNE Scan", "mne_digitize": "MNE Digitize", "mne_launcher": "MNE Launcher"}.get(scenario["application"]["name"], scenario["application"]["name"])


def system_prompt(scenario: Dict[str, Any], app_tool: str, out: Path) -> str:
    """The task in user words, the files the person has and how to work; never a command of the scenario."""
    lines = [
        f"You operate {application_title(scenario)} for a person through the tools of the MCP server '{MCP_SERVER}'. "
        "The person gives you one step at a time in their own words.",
        f"Find the commands with {CONTROL_TOOL} (action 'search' with words, then 'describe' for the parameters) and run "
        f"them with {app_tool} ('command' and 'params'). A long command returns a job: wait for it before you say the "
        "step is done. When an error comes back, read its hint and try again.",
        "Use only the tools of that MCP server: no shell and no files of your own. The person is not there to answer "
        "questions; do only what the step asks, and when its goal is reached, stop and say in one sentence what you did.",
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


def agent_prompt(scenario: Dict[str, Any], step: Dict[str, Any], number: int, memory: List[str], app_tool: str, out: Path) -> str:
    """Everything the agent is told for one step: the task, the files, what it did so far and the goal of the step."""
    return system_prompt(scenario, app_tool, out) + "\n\n" + step_prompt(step, number, len(scenario["steps"]), memory)


# ----------------------------------------------------------------------------------------------------------------
# The MCP configuration and the call log of mne_mcp
# ----------------------------------------------------------------------------------------------------------------


def mcp_config(mcp: Path, settings: Path, out: Path, log: Path, variables: Mapping[str, str], timeout_s: float, tools: List[str],
               environment: Mapping[str, str] = os.environ) -> Dict[str, Any]:
    """The MCP configuration of the agent: only the server ``mne``, the built mne_mcp writing its call log to @p log,
    reading in the repository, writing into @p out, with the settings folder of the run (where the application's
    instance file is) and the scenario's variables; the environment it gets is named in full, without any token."""
    env = {name: environment[name] for name in PASSTHROUGH if environment.get(name)}
    env.update({"MNE_CPP_UPDATE_CHECK": "0", "MNE_CPP_SETTINGS_DIR": str(settings), **variables})
    args = ["--no-tools", "--read-root", str(replay.REPO_ROOT), "--write-root", str(out), "--timeout", str(int(timeout_s)),
            "--idle", str(IDLE_S), "--log", str(log)]
    return {"mcpServers": {MCP_SERVER: {"type": "local", "command": str(mcp), "args": args, "env": env, "tools": tools}}}


def read_json_lines(path: Path, offset: int) -> Tuple[List[Dict[str, Any]], int]:
    """The complete JSON lines of @p path from byte @p offset on, and the offset after the last of them; a line still
    being written stays for the next read."""
    if not path.exists():
        return [], offset
    with open(path, "rb") as stream:
        stream.seek(offset)
        data = stream.read()
    end = data.rfind(b"\n")
    if end < 0:
        return [], offset
    entries = []
    for line in data[:end].splitlines():
        try:
            entry = json.loads(line)
        except ValueError:
            continue
        if isinstance(entry, dict):
            entries.append(entry)
    return entries, offset + end + 1


def file_size(path: Path) -> int:
    return path.stat().st_size if path.exists() else 0


def with_ending(stem: Path, ending: str) -> Path:
    """@p stem with @p ending appended (a step id may hold dots, which Path.with_suffix would take for a suffix)."""
    return stem.parent / (stem.name + ending)


# ----------------------------------------------------------------------------------------------------------------
# Backends
# ----------------------------------------------------------------------------------------------------------------


@dataclass
class StepContext:
    """What a backend needs to let its agent work on one step."""

    scenario: Dict[str, Any]
    step: Dict[str, Any]
    number: int
    prompt: str
    app_tool: str
    out: Path
    cwd: Path
    config: Dict[str, Any]
    config_file: Path
    transcripts: Path
    timeout_s: float
    max_turns: int
    watch: Callable[[], str]
    data: Dict[str, str] = field(default_factory=dict)
    file_ids: Dict[str, str] = field(default_factory=dict)


@dataclass
class BackendStep:
    """What the agent said and spent in a step; its tool calls are in mne_mcp's call log."""

    declared_done: bool = False
    summary: str = ""
    limit: str = ""  # turns, calls, time, model
    failure: str = ""
    turns: int = 0
    prompt_tokens: int = 0
    completion_tokens: int = 0
    model_seconds: float = 0.0
    other_tools: List[str] = field(default_factory=list)
    transcript: str = ""
    exit_code: Optional[int] = None


def copilot_token(environment: Mapping[str, str] = os.environ, runner: Callable[..., Any] = subprocess.run) -> Tuple[str, str]:
    """The token for the Copilot CLI and where it came from: COPILOT_TOKEN, COPILOT_GITHUB_TOKEN, GH_TOKEN, else the
    GitHub CLI's (gh auth token); empty when there is none."""
    for name in TOKEN_VARIABLES:
        value = environment.get(name, "").strip()
        if value:
            return value, name
    try:
        completed = runner(["gh", "auth", "token"], capture_output=True, text=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return "", ""
    token = completed.stdout.strip() if completed.returncode == 0 else ""
    return (token, "gh auth token") if token else ("", "")


def configured_servers(home: Path, cwd: Path) -> List[str]:
    """The MCP servers the Copilot CLI would also load: those of <home>/mcp-config.json and of the workspace files from
    @p cwd up to the repository root (read only when the folder is trusted); ``mne`` excepted."""
    files = [home / "mcp-config.json"]
    for folder in [cwd, *cwd.parents]:
        files += [folder / ".mcp.json", folder / ".github" / "mcp.json"]
        if (folder / ".git").exists():
            break
    names = set()
    for file in files:
        try:
            servers = json.loads(file.read_text(encoding="utf-8")).get("mcpServers", {})
        except (OSError, ValueError, AttributeError):
            continue
        if isinstance(servers, dict):
            names.update(servers)
    return sorted(name for name in names if name != MCP_SERVER)


def stop_process(process: Any) -> None:
    process.terminate()
    try:
        process.wait(timeout=15)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=15)


def summarize_copilot_events(events: List[Dict[str, Any]]) -> Dict[str, Any]:
    """Turns, tokens, model time, the last message, tools outside mne_mcp and errors of the Copilot CLI's JSON events
    (``--output-format json``: ``assistant.turn_start``, ``assistant.usage``, ``assistant.message``,
    ``tool.execution_start``, ``session.error``; read against the CLI version of COPILOT_VERSION)."""
    summary: Dict[str, Any] = {"turns": 0, "prompt_tokens": 0, "completion_tokens": 0, "model_seconds": 0.0, "message": "", "other_tools": [], "errors": []}
    for event in events:
        kind = event.get("type")
        data = event.get("data") if isinstance(event.get("data"), dict) else {}
        if kind == "assistant.turn_start" and not event.get("agentId"):
            summary["turns"] += 1
        elif kind == "assistant.usage":
            summary["prompt_tokens"] += int(data.get("inputTokens") or 0)
            summary["completion_tokens"] += int(data.get("outputTokens") or 0)
            summary["model_seconds"] += float(data.get("duration") or 0) / 1000.0
        elif kind == "assistant.message" and isinstance(data.get("content"), str) and data["content"].strip() and not event.get("agentId"):
            summary["message"] = data["content"].strip()
        elif kind == "tool.execution_start" and data.get("mcpServerName") != MCP_SERVER:
            name = str(data.get("toolName") or "?")
            if name not in summary["other_tools"]:
                summary["other_tools"].append(name)
        elif kind == "session.error":
            summary["errors"].append(str(data.get("message") or data)[:300])
    return summary


class CopilotBackend:
    """The GitHub Copilot CLI in its programmatic mode (``copilot -p``), one invocation per step in one session per run."""

    name = "copilot"

    def __init__(self, executable: str, model: str, token: str = "", home: Optional[Path] = None, extra_arguments: Optional[List[str]] = None,
                 popen: Callable[..., Any] = subprocess.Popen, poll_s: float = 0.25, environment: Mapping[str, str] = os.environ) -> None:
        self.executable = executable
        self.model_name = model
        self.model = f"copilot/{model}"
        self.token = token
        self.home = home
        self.extra_arguments = list(extra_arguments or [])
        self.popen = popen
        self.poll_s = poll_s
        self.base_environment = dict(environment)
        self.requests = 0
        self.session_id = ""

    def version(self) -> str:
        try:
            completed = subprocess.run([self.executable, "--version"], capture_output=True, text=True, timeout=60, check=False, env=self.environment())
        except (OSError, subprocess.TimeoutExpired):
            return ""
        return completed.stdout.strip().splitlines()[0] if completed.returncode == 0 and completed.stdout.strip() else ""

    def environment(self) -> Dict[str, str]:
        """The CLI's environment: the runner's without any token, the token as COPILOT_GITHUB_TOKEN, its own home."""
        env = {name: value for name, value in self.base_environment.items() if name not in SECRET_VARIABLES}
        if self.token:
            env["COPILOT_GITHUB_TOKEN"] = self.token
        if self.home is not None:
            env["COPILOT_HOME"] = str(self.home)
        env["COPILOT_AUTO_UPDATE"] = "false"
        return env

    def begin_scenario(self, scenario: Dict[str, Any], out: Path) -> None:
        self.session_id = str(uuid.uuid4())

    def command(self, context: StepContext, stem: Path) -> List[str]:
        """The command line of one step: the prompt, the model, JSON events, only the MCP server mne, its tools allowed and
        the CLI's shell, file, URL and memory tools denied, the run's session, a transcript and the usage."""
        arguments = [self.executable, "-p", context.prompt, "--model", self.model_name, "--output-format", "json",
                     "--no-ask-user", "--no-auto-update", "--no-custom-instructions", "--disable-builtin-mcps",
                     "--additional-mcp-config", f"@{context.config_file}", f"--allow-tool={MCP_SERVER}",
                     *[f"--deny-tool={tool}" for tool in DENIED_TOOLS], "--disallow-temp-dir", f"--secret-env-vars={','.join(SECRET_VARIABLES)}",
                     "--session-id", self.session_id, "--share", str(with_ending(stem, ".md")), "--usage-output-file", str(with_ending(stem, ".usage.json")),
                     "--log-dir", str(stem.parent / "copilot-logs")]
        home = self.home or Path(self.base_environment.get("COPILOT_HOME") or Path.home() / ".copilot")
        arguments += [f"--disable-mcp-server={name}" for name in configured_servers(home, context.cwd)]
        return arguments + self.extra_arguments

    def redact(self, text: str) -> str:
        return text.replace(self.token, "***") if self.token else text

    def run_step(self, context: StepContext) -> BackendStep:
        stem = context.transcripts / f"{context.number:02d}-{context.step['id']}"
        stem.parent.mkdir(parents=True, exist_ok=True)
        events_file, errors_file = with_ending(stem, ".jsonl"), with_ending(stem, ".stderr.txt")
        started = time.monotonic()
        limit = ""
        events: List[Dict[str, Any]] = []
        offset = 0
        with open(events_file, "w", encoding="utf-8") as stdout, open(errors_file, "w", encoding="utf-8") as stderr:
            try:
                process = self.popen(self.command(context, stem), cwd=str(context.cwd), env=self.environment(), stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr)
            except OSError as error:
                raise BackendUnavailable(f"{self.executable} cannot be started: {error}") from error
            while process.poll() is None:
                time.sleep(self.poll_s)
                read, offset = read_json_lines(events_file, offset)
                events += read
                turns = summarize_copilot_events(events)["turns"]
                if time.monotonic() - started > context.timeout_s:
                    limit = "time"
                else:
                    limit = context.watch() or ("turns" if context.max_turns and turns > context.max_turns else "")
                if limit:
                    stop_process(process)
                    break
            exit_code = process.wait()
        read, offset = read_json_lines(events_file, offset)
        events += read
        summary = summarize_copilot_events(events)
        self.requests += summary["turns"]
        outcome = BackendStep(declared_done=exit_code == 0 and not limit, summary=summary["message"][:300], limit=limit, turns=summary["turns"],
                              prompt_tokens=summary["prompt_tokens"], completion_tokens=summary["completion_tokens"], model_seconds=summary["model_seconds"],
                              other_tools=summary["other_tools"], transcript=str(with_ending(stem, ".md")), exit_code=exit_code)
        if exit_code != 0 and not limit:
            said = summary["errors"][-1:] or [line for line in errors_file.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()][-3:]
            reason = self.redact(f"the Copilot CLI ended with exit code {exit_code}: {' '.join(said)[:400] or 'no message'}")
            if summary["turns"] == 0:
                # Not one model turn: no access, no model, no network - not the agent's doing
                outcome.limit, outcome.failure = "model", reason
            else:
                outcome.failure = reason
        return outcome


class StdioMcpClient:
    """An MCP client of its own on an mne_mcp process, started with exactly the command, arguments and environment of an
    MCP configuration (what the Copilot CLI does with it)."""

    def __init__(self, command: str, args: List[str], env: Dict[str, str], cwd: Path) -> None:
        self.stderr = open(cwd / "mcp-client.stderr.txt", "a", encoding="utf-8")
        try:
            self.process = subprocess.Popen([command, *args], cwd=str(cwd), env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.stderr, text=True)
        except OSError as error:
            self.stderr.close()
            raise BackendUnavailable(f"{command} cannot be started: {error}") from error
        self.counter = 0
        self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "mne-cpp-replay-check", "version": "1"}})
        assert self.process.stdin is not None
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
        self.process.stdin.flush()

    def request(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        assert self.process.stdin is not None and self.process.stdout is not None
        self.counter += 1
        try:
            self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.counter, "method": method, "params": params}) + "\n")
            self.process.stdin.flush()
        except OSError as error:
            raise BackendUnavailable(f"mne_mcp ended: {error}") from error
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise BackendUnavailable("mne_mcp ended")
            message = json.loads(line)
            if message.get("id") == self.counter:
                if "error" in message:
                    raise BackendUnavailable(f"{method}: {message['error']}")
                return message["result"]

    def call_tool(self, name: str, arguments: Dict[str, Any]) -> Dict[str, Any]:
        return self.request("tools/call", {"name": name, "arguments": arguments})

    def close(self) -> None:
        try:
            if self.process.stdin:
                self.process.stdin.close()
            self.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait(timeout=30)
        self.stderr.close()


class ReplayCheckBackend:
    """No model: runs each step's reference command through an mne_mcp of the agent's MCP configuration and waits for
    its job. It takes the shortest path and checks the plumbing (configuration, call log, metrics, judging, reports)."""

    name = "replay-check"
    model = "replay-check"

    def __init__(self, client_factory: Optional[Callable[[str, List[str], Dict[str, str], Path], Any]] = None) -> None:
        self.client_factory = client_factory or StdioMcpClient
        self.requests = 0

    def begin_scenario(self, scenario: Dict[str, Any], out: Path) -> None:
        pass

    def run_step(self, context: StepContext) -> BackendStep:
        server = context.config["mcpServers"][MCP_SERVER]
        if "*" not in server.get("tools", ["*"]) and context.app_tool not in server["tools"]:
            return BackendStep(limit="model", failure=f"the MCP configuration does not offer {context.app_tool}")
        step = context.step
        client = self.client_factory(server["command"], server["args"], server["env"], context.cwd)
        try:
            try:
                params = replay.substitute(step.get("params", {}), context.data, context.out, context.file_ids)
            except replay.RunnerError as error:
                return BackendStep(failure=str(error))
            reply = client.call_tool(context.app_tool, {"command": step["command"], "params": params})
            result = (reply.get("structuredContent") or {}).get("result")
            job = result.get("job") if step.get("wait") and isinstance(result, dict) else None
            if job is not None and not context.watch():
                client.call_tool(context.app_tool, {"command": "app.job", "params": {"job": str(job), "wait_s": min(3600, step.get("budget_s", 900))}})
        except BackendUnavailable as error:
            return BackendStep(limit="model", failure=str(error))
        finally:
            client.close()
        self.requests += 1
        return BackendStep(declared_done=True, summary="ran the reference command (replay-check)", turns=1)


# ----------------------------------------------------------------------------------------------------------------
# One step of an agent
# ----------------------------------------------------------------------------------------------------------------


@dataclass
class Call:
    """One tool call of the agent, as mne_mcp logged it."""

    tool: str
    arguments: Dict[str, Any]
    kind: str  # search, describe, command, other
    command: str = ""
    ok: bool = True
    error: Dict[str, Any] = field(default_factory=dict)
    result: Any = None
    seconds: float = 0.0
    job_result: Any = None
    job_error: str = ""

    def short(self) -> str:
        if self.kind in ("search", "describe"):
            shown = f"{CONTROL_TOOL} {self.kind} {json.dumps(self.arguments.get('query', self.arguments.get('command', '')))}"
        elif self.kind == "command":
            shown = f"{self.command} {json.dumps(self.arguments.get('params', {}), ensure_ascii=False)}"
        else:
            shown = f"{self.tool} {json.dumps(self.arguments, ensure_ascii=False)}"
        shown = shown if len(shown) <= 300 else shown[:297] + "..."
        if not self.ok:
            shown += f" -> {self.error.get('code')}: {self.error.get('message')} (hint: {self.error.get('hint')})"
        return shown


def call_from_log(entry: Dict[str, Any], app_tool: str) -> Call:
    """A call of mne_mcp's call log: what kind it is for the metrics, its command, outcome and time."""
    tool = str(entry.get("tool", ""))
    arguments = entry.get("arguments") if isinstance(entry.get("arguments"), dict) else {}
    if tool == CONTROL_TOOL:
        kind = {"search": "search", "describe": "describe", "run": "command"}.get(str(arguments.get("action", "")), "other")
    elif tool == app_tool:
        kind = "command"
    else:
        kind = "other"
    command = str(arguments.get("command") or entry.get("command") or "") if kind == "command" else ""
    error = entry.get("error") if isinstance(entry.get("error"), dict) else {}
    return Call(tool, arguments, kind, command=command, ok=bool(entry.get("ok")), error=error, result=entry.get("result"),
                seconds=float(entry.get("seconds") or 0.0))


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
    limit: str = ""  # turns, calls, time, model
    looped: bool = False
    turns: int = 0
    tool_calls: int = 0
    shortest: int = 1
    commands: int = 0
    searches: int = 0
    describes: int = 0
    palette: int = 0
    other: int = 0
    rejected: List[Dict[str, Any]] = field(default_factory=list)
    recovered: int = 0
    seconds: float = 0.0
    model_seconds: float = 0.0
    app_seconds: float = 0.0
    prompt_tokens: int = 0
    completion_tokens: int = 0
    summary: str = ""
    other_tools: List[str] = field(default_factory=list)
    transcript: str = ""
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
    mode: str = HEADLESS
    max_turns: int = 12
    max_calls: int = 16
    step_timeout_s: float = 600.0
    timeout_s: float = 120.0
    tools: str = "scenario"  # scenario: mne_command and the application's tool; all: every tool of mne_mcp
    step_screenshots: Optional[bool] = None  # None: in window mode


def measure(report: AgentStep, calls: List[Call]) -> None:
    """The numbers of a step from the agent's calls: calls by kind, application time, rejected commands and whether
    the next command recovered, the last calls."""
    report.tool_calls = len(calls)
    report.commands = sum(1 for call in calls if call.kind == "command")
    report.searches = sum(1 for call in calls if call.kind == "search")
    report.describes = sum(1 for call in calls if call.kind == "describe")
    report.palette = sum(1 for call in calls if call.kind == "command" and call.command in PALETTE_COMMANDS)
    report.other = sum(1 for call in calls if call.kind == "other")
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


def is_read_only(entry: Optional[Dict[str, Any]]) -> bool:
    return bool(entry) and set(entry.get("effects", ["unknown"])) <= READ_ONLY_EFFECTS


def grant_agents(settings: Path, pid: int, connect: Callable[..., Any] = socket.create_connection) -> None:
    """Lets agents act in the application of process @p pid, as its operator: control.hello as an operator client with
    the token of its instance file, then control.grant."""
    files = sorted((settings / "instances").glob(f"*-{pid}.json"))
    if not files:
        raise replay.RunnerError(f"no instance file of process {pid} in {settings / 'instances'}")
    instance = json.loads(files[0].read_text(encoding="utf-8"))
    with connect((instance["host"], instance["port"]), timeout=30) as connection:
        stream = connection.makefile("rwb")
        requests = [("control.hello", {"token": instance["token"], "client": {"name": "run_agent.py (operator)", "kind": "operator"}}), ("control.grant", {})]
        for number, (method, params) in enumerate(requests, start=1):
            stream.write((json.dumps({"jsonrpc": "2.0", "id": number, "method": method, "params": params}) + "\n").encode("utf-8"))
            stream.flush()
            while True:
                line = stream.readline()
                if not line:
                    raise replay.RunnerError(f"{method}: the application closed the control channel")
                reply = json.loads(line)
                if reply.get("id") == number:
                    break
            if "error" in reply:
                raise replay.RunnerError(f"{method}: {reply['error']}")


class AgentScenarioRun(replay.ScenarioRun):
    """The steps of one scenario reached by an agent on one application session; judged by the replay's checks."""

    def __init__(self, scenario: Dict[str, Any], session: Any, out: Path, out_root: Path, backend: Any, options: Options, work: Path, mcp: Path,
                 variables: Dict[str, str], bin_dir: Optional[Path] = None) -> None:
        super().__init__(scenario, session, out, out_root)
        self.backend = backend
        self.options = options
        self.work = work
        self.bin_dir = bin_dir or mcp.parent
        self.variables = variables
        self.app_tool = replay.TOOLS[self.application]
        self.registry: Dict[str, Dict[str, Any]] = {}
        self.memory: List[str] = []
        self.service: Optional[Any] = None
        self.cwd = work / "agent"
        self.cwd.mkdir(parents=True, exist_ok=True)
        self.call_log = out / "mne_mcp-calls.jsonl"
        self.transcripts = out / "transcripts"
        tools = ["*"] if options.tools == "all" else [CONTROL_TOOL, self.app_tool]
        settings = getattr(session, "settings", work / "settings")
        self.config = mcp_config(mcp, settings, out, self.call_log, variables, options.timeout_s, tools)
        self.config_file = work / "mcp-config.json"
        self.config_file.write_text(json.dumps(self.config, indent=2) + "\n", encoding="utf-8")
        self.watch_offset = 0
        self.watched = 0

    @property
    def step_screenshots(self) -> bool:
        return self.options.mode == WINDOW if self.options.step_screenshots is None else self.options.step_screenshots

    def prepare(self) -> None:
        """Starts the application (not counted): headless through the runner's mne_mcp, or with its window and agents
        granted; reads its registry."""
        if self.options.mode == WINDOW:
            self.start_window()
        started = self.call("app.about")
        if "error" in started:
            raise replay.RunnerError(f"{self.application} did not start: {started['error'].get('message')}")
        reply = self.session.request("tools/call", {"name": CONTROL_TOOL, "arguments": {"action": "search", "query": "", "detail": "full"}})
        entries = ((reply.get("structuredContent") or {}).get("result") or {}).get("entries", [])
        self.registry = {entry["id"]: entry for entry in entries if "id" in entry}
        self.backend.begin_scenario(self.scenario, self.out)

    def start_window(self) -> None:
        name = EXECUTABLES.get(self.application, self.application)
        program = replay.find_program(self.bin_dir, name)
        if program is None:
            raise replay.RunnerError(f"{name} is not in {self.bin_dir}: build it with the applications")
        options = ["--control", "--size", f"{self.size[0]}x{self.size[1]}"] + (["--dark"] if self.theme == "dark" else [])
        self.service = replay.Service(program, options, self.session, INSTANCE_NAMES.get(self.application, self.application), self.variables, 120.0)
        grant_agents(self.session.settings, self.service.process.pid)

    def finish(self) -> None:
        if self.service is not None:
            self.service.stop(lambda: self.call("app.quit"))

    def watch(self) -> str:
        """Called while the agent works: "calls" once it made more tool calls than a step may take."""
        entries, self.watch_offset = read_json_lines(self.call_log, self.watch_offset)
        self.watched += len(entries)
        return "calls" if self.options.max_calls and self.watched > self.options.max_calls else ""

    def run_step(self, step: Dict[str, Any], number: int = 1, total: int = 1) -> AgentStep:  # type: ignore[override]
        report = AgentStep(step["id"], step["goal"], step["command"])
        log = self.session.log_file(self.application)
        log_offset = log.stat().st_size if log.exists() else 0
        expectations = step.get("expect", [])
        before = {check.get("state_command", self.state_command): None for check in expectations if check["kind"] == "undo_redo"}
        for command in before:
            before[command] = self.state(command)

        offset = file_size(self.call_log)
        self.watch_offset, self.watched = offset, 0
        context = StepContext(self.scenario, step, number, agent_prompt(self.scenario, step, number, self.memory, self.app_tool, self.out), self.app_tool,
                              self.out, self.cwd, self.config, self.config_file, self.transcripts, self.options.step_timeout_s + float(step.get("budget_s", 0)),
                              self.options.max_turns, self.watch, self.data, self.file_ids.copy())
        started = time.monotonic()
        try:
            outcome = self.backend.run_step(context)
        except BackendUnavailable as error:
            outcome = BackendStep(limit="model", failure=str(error))
        entries, _ = read_json_lines(self.call_log, offset)
        calls = [call_from_log(entry, self.app_tool) for entry in entries]
        report.declared_done, report.summary, report.limit, report.turns = outcome.declared_done, outcome.summary, outcome.limit, outcome.turns
        report.prompt_tokens, report.completion_tokens, report.other_tools = outcome.prompt_tokens, outcome.completion_tokens, outcome.other_tools
        if outcome.transcript and Path(outcome.transcript).exists():
            report.transcript = str(Path(outcome.transcript).relative_to(self.out_root))
        if outcome.failure:
            report.failures.append(outcome.failure)
        seen: Dict[str, int] = {}
        for call in calls:
            key = f"{call.tool} {json.dumps(call.arguments, sort_keys=True)}"
            seen[key] = seen.get(key, 0) + 1
            report.looped = report.looped or seen[key] >= 3
        self.wait_for_jobs(calls, step)
        report.seconds = time.monotonic() - started
        measure(report, calls)
        report.model_seconds = outcome.model_seconds
        if not report.model_seconds and outcome.exit_code is not None:
            # A CLI that reports no model time: the agent's own time is what the application did not take
            report.model_seconds = max(0.0, report.seconds - report.app_seconds)
        report.failures += replay.placement_warnings(log, log_offset)
        if report.limit != "model":
            for expectation in expectations:
                try:
                    judgement = self.judge(expectation, step, calls, before, report)
                except replay.RunnerError as error:
                    judgement = Judgement(expectation["kind"], "failed", [str(error)])
                report.expectations.append(asdict(judgement))
            if "budget_s" in step:
                report.expectations.append(asdict(self.judge_budget(step, calls, report)))
        report.verdict = "not_run" if report.limit == "model" else verdict(report)
        if report.verdict == "passed":
            for call in reversed(calls):
                if call.kind == "command" and call.command == step["command"] and call.ok:
                    self.remember_file(step, call.job_result if step.get("wait") else call.result)
                    break
        if self.step_screenshots and report.limit != "model":
            self.screenshot_step(step, number, report)
        done = [call.short() for call in calls if call.kind == "command" and call.ok and not is_read_only(self.registry.get(call.command))]
        self.memory.append(f"{step['goal']}: " + ("; ".join(done[-3:]) if done else "no change"))
        return report

    def screenshot_step(self, step: Dict[str, Any], number: int, report: AgentStep) -> None:
        file = self.out / "screenshots" / f"step-{number:02d}-{step['id']}.png"
        file.parent.mkdir(parents=True, exist_ok=True)
        shot = self.call("ui.screenshot", {"file": str(file), "width": self.size[0], "height": self.size[1]})
        if "error" in shot:
            report.failures.append(f"the screenshot after the step failed: {shot['error'].get('message')}")
            return
        report.screenshots.append({"name": f"after {step['id']}", "file": str(file.relative_to(self.out_root)), "expected_anatomy": "The window after the agent's step."})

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

    # -- judging -----------------------------------------------------------------------------------------------

    def reference_result(self, step: Dict[str, Any], calls: List[Call]) -> Tuple[Optional[Any], str]:
        """The result the expectations of the reference command are judged on, or (None, why not)."""
        command = step["command"]
        commands = [call for call in calls if call.kind == "command"]
        if is_read_only(self.registry.get(command)):
            if not commands:
                return None, "the agent ran no command in this step"
            reply = self.call(command, replay.substitute(step.get("params", {}), self.data, self.out, self.file_ids))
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
                       backend: Any, options: Options, mcp: Path, bin_dir: Optional[Path] = None) -> AgentRun:
    """One run of the agent on a scenario: its data prepared as the replay does (data.prepare from @p bin_dir), the
    runner's session of @p session_factory(work, out, environment of the application) for starting and judging, the
    agent's own mne_mcp (@p mcp) from the MCP configuration of the run."""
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
        prepared = replay.prepare_data(scenario, bin_dir or mcp.parent, out)
        if prepared.failures:
            report.steps.append(AgentStep("prepare", prepared.goal, prepared.command, verdict="failed", failures=prepared.failures))
            return report
    files = scenario.get("data", {}).get("files", {})
    variables = replay.substitute(scenario["application"].get("environment", {}), files, out)
    session = session_factory(work, out, variables)
    run = AgentScenarioRun(scenario, session, out, out_root, backend, options, work, mcp, variables, bin_dir)
    try:
        try:
            run.prepare()
        except replay.RunnerError as error:
            report.steps.append(AgentStep("start", f"Start {scenario['application']['name']}", "app.about", verdict="failed", failures=[str(error)]))
            return report
        for number, step in enumerate(scenario["steps"], start=1):
            if report.stopped:
                report.steps.append(AgentStep(step["id"], step["goal"], step["command"], failures=[f"not run: {report.stopped}"]))
                continue
            step_report = run.run_step(step, number, len(scenario["steps"]))
            report.steps.append(step_report)
            if step_report.limit == "model":
                report.stopped = step_report.failures[0] if step_report.failures else "the agent cannot work"
    finally:
        try:
            run.finish()
        finally:
            session.close()
            log = session.log_file(run.application)
            if log.exists():
                shutil.copy(log, out / f"{run.application}.log")
            # The configuration without the work folder's paths stays with the report, to repeat a step by hand
            (out / "mcp-config.json").write_text(json.dumps(run.config, indent=2) + "\n", encoding="utf-8")
            shutil.rmtree(work, ignore_errors=True)
    return report


def stuck_reason(step: AgentStep) -> str:
    """Why agents got stuck at a step, or empty; outages of the model or the CLI are not the agent's."""
    if step.verdict == "not_run" or step.limit == "model":
        return ""
    if step.limit in ("turns", "calls", "time"):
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
        "schema": "mne-cpp.workflow-agent/2",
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
             f"Agent `{document['model']}` ({document['backend']}, {document['mode']} mode), {document['runs']} run(s) per scenario, "
             f"{document['date']}, commit `{document['commit']}`, {document['platform']}. The agent got only the goals and the tools of "
             "`mne_mcp`; the replay expectations decided (judged in agent mode as the developer page *Writing Tests* describes; "
             "*not judged* is never counted as passed).", "",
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
            lines += ["| Step | Goal | Verdict | Calls (shortest) | Rejected (next call recovered) | Searches | s (agent, app) | Tokens | Notes |",
                      "|---|---|---|---|---|---|---|---|---|"]
            for step in run["steps"]:
                notes = list(step["failures"])
                notes += [f"{item['kind']}: {failure}" for item in step["expectations"] for failure in item["failures"]]
                notes += [f"{item['kind']} not judged: {item['reason']}" for item in step["expectations"] if item["status"] == "not_judged"]
                if step["limit"]:
                    notes.insert(0, f"{step['limit']} limit")
                if step["looped"]:
                    notes.insert(0, "repeated a call")
                if step["other_tools"]:
                    notes.append(f"tools outside mne_mcp: {', '.join(step['other_tools'])}")
                if step["transcript"] and screenshots:
                    notes.append(f"[transcript]({step['transcript']})")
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
    return [json.loads(path.read_text(encoding="utf-8")) for path in replay.scenario_files(ids)]


def notice(message: str) -> None:
    print(f"::notice::{message}" if os.environ.get("GITHUB_ACTIONS") else f"NOTE: {message}")


def skip_without_token(out: Optional[Path]) -> int:
    message = ("Skipped: no token for the GitHub Copilot CLI (the repository secret COPILOT_TOKEN, a fine-grained personal access "
               "token with the Copilot Requests permission). The agent runs of the workflow scenarios (T23.3) need one; locally "
               "they run with the maintainer's Copilot login (doc/website/docs/development/writingtest.mdx).")
    notice(message)
    if out is not None:
        out.mkdir(parents=True, exist_ok=True)
        (out / "summary.md").write_text(f"# Workflow scenarios (agent)\n\n{message}\n", encoding="utf-8")
    return 0


def make_backend(arguments: argparse.Namespace, token: str, out_root: Path) -> Any:
    if arguments.backend == "replay-check":
        return ReplayCheckBackend()
    executable = shutil.which(arguments.copilot)
    if executable is None:
        raise BackendUnavailable(f"no Copilot CLI '{arguments.copilot}': npm install -g @github/copilot@{COPILOT_VERSION} (or --copilot <path>)")
    # With a token the CLI gets a home of its own, so nothing of a local configuration (other MCP servers, plugins,
    # saved approvals) reaches the agent; without one it keeps its login
    home = None
    if token:
        home = out_root / ".copilot-home"
        shutil.rmtree(home, ignore_errors=True)
        home.mkdir(parents=True)
    return CopilotBackend(executable, arguments.model, token, home, arguments.copilot_arg)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--bin", type=Path, help="the folder of mne_mcp and the applications")
    parser.add_argument("--out", type=Path, help="where the reports, transcripts, screenshots and outputs go")
    parser.add_argument("--scenario", action="append", default=[], help="only this scenario id; may be repeated")
    parser.add_argument("--runs", type=int, default=1, help="runs per scenario (default 1)")
    parser.add_argument("--backend", choices=BACKENDS, default="copilot", help="copilot (the GitHub Copilot CLI, default) or replay-check (no model)")
    parser.add_argument("--model", default=DEFAULT_MODEL, help=f"the model of the Copilot CLI (default {DEFAULT_MODEL}; copilot's /model lists them)")
    parser.add_argument("--mode", choices=(HEADLESS, WINDOW), default=HEADLESS, help="the application headless (default) or with its window")
    parser.add_argument("--copilot", default="copilot", help="the Copilot CLI executable (default: copilot on the PATH)")
    parser.add_argument("--copilot-arg", action="append", default=[], help="one more argument for the Copilot CLI, e.g. --copilot-arg=--reasoning-effort=low; may be repeated")
    parser.add_argument("--tools", choices=("scenario", "all"), default="scenario", help="the tools of mne_mcp the agent sees: mne_command and the application's (default) or all")
    parser.add_argument("--max-turns", type=int, default=12, help="model turns per step (default 12)")
    parser.add_argument("--max-calls", type=int, default=16, help="tool calls per step (default 16)")
    parser.add_argument("--step-timeout", type=float, default=600, help="seconds per step, plus the step's own budget (default 600)")
    parser.add_argument("--timeout", type=float, default=120, help="seconds mne_mcp waits for a reply of an application")
    parser.add_argument("--step-screenshots", action=argparse.BooleanOptionalAction, default=None, help="a screenshot after every step (default: in window mode)")
    parser.add_argument("--skip-without-token", action="store_true", help="with the copilot backend: say so and exit 0 when there is no token")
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
    token, source = copilot_token() if arguments.backend == "copilot" else ("", "")
    if arguments.backend == "copilot" and not token:
        if arguments.skip_without_token:
            return skip_without_token(arguments.out)
        notice("no Copilot token (COPILOT_TOKEN, COPILOT_GITHUB_TOKEN, GH_TOKEN, gh auth token): the Copilot CLI uses its own login")
    if token.startswith("ghp_"):
        print("WARNING: the Copilot CLI does not take a classic personal access token (ghp_); use a fine-grained one with Copilot Requests")
    # No child but the Copilot CLI gets a token: not mne_mcp, not the applications
    hidden = {name: os.environ.pop(name) for name in SECRET_VARIABLES if name in os.environ}
    options = Options(arguments.mode, arguments.max_turns, arguments.max_calls, arguments.step_timeout, arguments.timeout, arguments.tools, arguments.step_screenshots)
    try:
        mcp = replay.find_mcp(arguments.bin).resolve()
        scenarios = select_scenarios(arguments.scenario)
        out_root = arguments.out.resolve()
        out_root.mkdir(parents=True, exist_ok=True)
        backend = make_backend(arguments, token, out_root)
        agent_version = backend.version() if hasattr(backend, "version") else ""
        if source:
            print(f"Copilot token from {source}")

        def factory(work: Path, out: Path, variables: Dict[str, str]) -> Any:
            return replay.McpSession(mcp, work, out, arguments.timeout, variables, ["--idle", str(IDLE_S)])

        runs: List[AgentRun] = []
        halted = ""
        for scenario in scenarios:
            for number in range(1, arguments.runs + 1):
                if halted:
                    runs.append(AgentRun(scenario["id"], scenario["title"], number, skipped=f"not run: {halted}"))
                    continue
                run = run_agent_scenario(scenario, number, out_root, factory, backend, options, mcp)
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
        shutil.rmtree(out_root / ".copilot-home", ignore_errors=True)
        commit = current_commit()
        meta = {"backend": backend.name, "model": backend.model, "mode": arguments.mode, "runs": arguments.runs,
                "agent_version": agent_version, "tools": arguments.tools,
                "date": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC"), "commit": commit,
                "platform": f"{platform.system()} {platform.machine()}", "requests": backend.requests}
        points = stuck_points(runs, backend.model, commit)
        reference = baseline.find_baseline(arguments.baseline)
        grouped: Dict[str, List[AgentRun]] = {}
        for run in runs:
            grouped.setdefault(run.scenario, []).append(run)
        document_metrics = {"model": backend.model, "scenarios": {scenario_id: scenario_metrics(group) for scenario_id, group in grouped.items()}}
        comparison = baseline.compare_markdown(document_metrics, reference)
        write_reports(runs, out_root, meta, points, comparison)
        print(comparison)
        os.environ.update(hidden)
        if arguments.file_issues:
            for message in file_issues(points, arguments.repo):
                print(message)
    except (replay.RunnerError, BackendUnavailable, OSError, ValueError) as error:
        print(f"ERROR: {error}")
        return 2
    finally:
        os.environ.update(hidden)
    print(f"report: {arguments.out / 'report.md'}")
    return 1 if arguments.strict and any(not run.passed for run in runs if not run.skipped) else 0


if __name__ == "__main__":
    sys.exit(main())
