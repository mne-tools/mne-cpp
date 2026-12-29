#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Validate the workflow scenarios of src/tests/workflows (TASK 23, T23.1, D56).
"""Validate the workflow scenarios under ``src/tests/workflows`` (TASK 23, D56).

A scenario (``<app folder>/<name>.scenario.json``) describes one documented workflow of an application: the
application, the data, the MNE-Python oracles and ordered steps, each with a goal in user words, the reference
command and expectations. The replay runner runs the reference commands; the agent runner gets only the goals.
This gate checks, without building anything:

1. Every scenario is valid against ``src/tests/workflows/scenario.schema.json`` (JSON Schema 2020-12, through the
   ``jsonschema`` package).
2. The id is ``<folder>/<name>`` of the file, the folder is the application's (``mne-analyze`` for ``mne_analyze``),
   step ids and screenshot names are unique.
3. Every oracle file and its generator exist, the oracle records the MNE-Python version the scenario names, and every
   ``{"oracle": "<name>:<pointer>"}`` resolves to a value of that oracle.
4. Parameters, the arguments of ``data.prepare`` (tools of ``src/tools`` or scripts of the repository) and the
   ``application.environment`` use only ``${out}`` and ``${data:<name>}`` with a name of ``data.files``.
5. A goal is in user words: it names no command of the scenario.
6. A ``value`` expectation says what to compare (``equals``, ``min``, ``max``, ``contains`` or ``length``), and its
   tolerances go with a number or an oracle.

With ``--registry <application>=<registry.json>`` (the output of ``<application> --registry-json``), as the replay
runner calls it once the applications are built, it also checks that every command exists (the state command of an
``until`` too, and that a command an ``error`` expectation names as ``withheld`` does not), that its parameters match
the command's schema (placeholders replaced by a path) and that a job is waited for.

Usage
-----
    python3 scripts/quality/validate_workflow_scenarios.py
    python3 scripts/quality/validate_workflow_scenarios.py --registry mne_analyze=analyze.json

Exit codes
----------
    0   every scenario is valid
    1   problems were found (they are listed)
    2   a file cannot be read, or the jsonschema package is missing
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
SCENARIO_DIR = REPO_ROOT / "src" / "tests" / "workflows"
SCHEMA_FILE = SCENARIO_DIR / "scenario.schema.json"
SUFFIX = ".scenario.json"
PLACEHOLDER = re.compile(r"\$\{([^}]*)\}")
COMMAND_TOKEN = re.compile(r"\b[a-z0-9_]+(?:\.[a-z0-9_]+)+\b")
VALUE_CHECKS = ("equals", "min", "max", "finite", "contains", "length")


class ScenarioError(Exception):
    """A file that cannot be read."""


def load_json(path: Path) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise ScenarioError(f"cannot read {path}: {error}") from error


def resolve_pointer(document: Any, pointer: str) -> Tuple[bool, Any]:
    """Return (found, value) of an RFC 6901 JSON pointer."""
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


def app_folder(name: str) -> str:
    return name.replace("_", "-")


def walk_strings(value: Any) -> Iterable[str]:
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for item in value.values():
            yield from walk_strings(item)
    elif isinstance(value, list):
        for item in value:
            yield from walk_strings(item)


def oracle_references(value: Any) -> Iterable[str]:
    if isinstance(value, dict):
        if set(value) == {"oracle"} and isinstance(value["oracle"], str):
            yield value["oracle"]
            return
        for item in value.values():
            yield from oracle_references(item)
    elif isinstance(value, list):
        for item in value:
            yield from oracle_references(item)


def substitute(value: Any) -> Any:
    """Parameters with every placeholder replaced by a plausible path, for the schema check of the registry."""
    if isinstance(value, str):
        return PLACEHOLDER.sub("/tmp/x", value)
    if isinstance(value, dict):
        return {key: substitute(item) for key, item in value.items()}
    if isinstance(value, list):
        return [substitute(item) for item in value]
    return value


def schema_validator() -> Any:
    try:
        from jsonschema import Draft202012Validator  # type: ignore[import-not-found]
    except ImportError as error:
        raise ScenarioError("the jsonschema package is needed (python3 -m pip install jsonschema)") from error
    schema = load_json(SCHEMA_FILE)
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema)


def check_scenario(path: Path, scenario: Any, validator: Any, registries: Dict[str, Dict[str, Any]], root: Path) -> List[str]:
    problems: List[str] = []
    for error in sorted(validator.iter_errors(scenario), key=lambda e: list(e.absolute_path)):
        where = "/" + "/".join(str(part) for part in error.absolute_path)
        problems.append(f"schema {where}: {error.message}")
    if problems or not isinstance(scenario, dict):
        return problems

    folder = path.parent.name
    expected_id = f"{folder}/{path.name[: -len(SUFFIX)]}"
    if scenario["id"] != expected_id:
        problems.append(f"id '{scenario['id']}' is not '{expected_id}' (folder/name of the file)")
    application = scenario["application"]["name"]
    if folder != app_folder(application):
        problems.append(f"the scenario of {application} lies in '{folder}', not '{app_folder(application)}'")

    # Oracles: files, generators, versions, references
    oracles: Dict[str, Any] = {}
    for name, spec in scenario.get("oracles", {}).items():
        for key in ("file", "generator"):
            if not (root / spec[key]).is_file():
                problems.append(f"oracle '{name}': {key} {spec[key]} does not exist")
        if (root / spec["file"]).is_file():
            try:
                oracles[name] = load_json(root / spec["file"])
            except ScenarioError as error:
                problems.append(f"oracle '{name}': {error}")
                continue
            recorded = oracles[name].get("mne_version") if isinstance(oracles[name], dict) else None
            if recorded is not None and str(recorded) != spec["mne_python"]:
                problems.append(f"oracle '{name}' was made with MNE-Python {recorded}, the scenario says {spec['mne_python']}")
    for reference in oracle_references(scenario["steps"]):
        name, _, pointer = reference.partition(":")
        if name not in scenario.get("oracles", {}):
            problems.append(f"'{reference}' names no oracle of the scenario")
        elif name in oracles:
            found, _ = resolve_pointer(oracles[name], pointer)
            if not found:
                problems.append(f"'{reference}' is not in the oracle {scenario['oracles'][name]['file']}")

    data_files = scenario.get("data", {}).get("files", {})
    for name, relative in data_files.items():
        if not relative.startswith("resources/data/") and not (root / relative).exists():
            problems.append(f"data file '{name}' ({relative}) does not exist")
    for index, prepare in enumerate(scenario.get("data", {}).get("prepare", [])):
        where = f"data.prepare[{index}]"
        if "script" in prepare:
            if not (REPO_ROOT / prepare["script"]).is_file():
                problems.append(f"{where}: {prepare['script']} does not exist")
        elif not any((REPO_ROOT / "src" / "tools").glob(f"*/{prepare['tool']}/CMakeLists.txt")):
            problems.append(f"{where}: {prepare['tool']} is no tool of src/tools")
        for text in prepare["args"]:
            for placeholder in PLACEHOLDER.findall(text):
                kind, _, name = placeholder.partition(":")
                if placeholder != "out" and (kind != "data" or name not in data_files):
                    problems.append(f"{where}: ${{{placeholder}}} is neither ${{out}} nor a file of data.files")
    for variable, text in scenario["application"].get("environment", {}).items():
        for placeholder in PLACEHOLDER.findall(text):
            kind, _, name = placeholder.partition(":")
            if placeholder != "out" and (kind != "data" or name not in data_files):
                problems.append(f"application.environment {variable}: ${{{placeholder}}} is neither ${{out}} nor a file of data.files")

    commands = {step["command"] for step in scenario["steps"]}
    seen_steps: set = set()
    seen_shots: set = set()
    registry = registries.get(application)
    for step in scenario["steps"]:
        where = f"step '{step['id']}'"
        if step["id"] in seen_steps:
            problems.append(f"{where}: the id is used twice")
        seen_steps.add(step["id"])
        named = set(COMMAND_TOKEN.findall(step["goal"])) & (commands | (set(registry) if registry else set()))
        if named:
            problems.append(f"{where}: the goal names the command {sorted(named)[0]}; say what a person wants instead")
        for text in walk_strings(step.get("params", {})):
            for placeholder in PLACEHOLDER.findall(text):
                if placeholder == "out":
                    continue
                kind, _, name = placeholder.partition(":")
                if kind == "file_id":
                    if application != "mne_analyze" or text != "${" + placeholder + "}" or name not in seen_steps or name == step["id"]:
                        problems.append(f"{where}: ${{{placeholder}}} must be a whole argument referencing an earlier Analyze step")
                elif kind != "data" or name not in data_files:
                    problems.append(f"{where}: ${{{placeholder}}} is neither ${{out}} nor a file of data.files")
        for expectation in step.get("expect", []):
            kind = expectation["kind"]
            if kind == "value":
                if not any(key in expectation for key in VALUE_CHECKS):
                    problems.append(f"{where}: the value {expectation['pointer']} compares with nothing ({', '.join(VALUE_CHECKS)})")
                tolerant = any(key in expectation for key in ("abs_tol", "rel_tol"))
                equals = expectation.get("equals")
                if tolerant and not (isinstance(equals, (int, float)) and not isinstance(equals, bool)) and not isinstance(equals, dict):
                    problems.append(f"{where}: tolerances of {expectation['pointer']} need a number or an oracle to compare with")
            elif kind == "screenshot":
                if expectation["name"] in seen_shots:
                    problems.append(f"{where}: the screenshot name '{expectation['name']}' is used twice")
                seen_shots.add(expectation["name"])
            elif kind == "placement":
                if not any(key in expectation for key in ("vertex", "label", "position_mm")):
                    problems.append(f"{where}: the placement of {expectation['pointer']} names neither vertex, label nor position")
                if "position_tol_mm" in expectation and "position_mm" not in expectation:
                    problems.append(f"{where}: position_tol_mm without position_mm")

        if registry is not None:
            problems.extend(check_against_registry(where, step, registry))
    problems.extend(check_user_window(scenario, registry))
    return problems


def check_user_window(scenario: Dict[str, Any], registry: Optional[Dict[str, Any]]) -> List[str]:
    """A live MCP journey has its consent phase, checks the window after every step (ui) and refuses an acting command
    before the grant; a headless scenario has no consent phase."""
    problems: List[str] = []
    if scenario.get("session") != "user-window":
        if "consent" in scenario:
            problems.append("consent belongs to a user-window journey (\"session\": \"user-window\")")
        # The runner is the operator of a user's window and of the MNE Scan service it starts itself
        for step in scenario["steps"]:
            if step.get("as") == "operator" and scenario["application"]["name"] != "mne_scan":
                problems.append(f"step '{step['id']}': only a user-window journey or the MNE Scan service has an operator to run it (\"as\": \"operator\")")
        return problems
    if "consent" not in scenario:
        problems.append("a user-window journey needs its consent phase (consent)")
        return problems
    for step in scenario["steps"]:
        if not any(expectation["kind"] == "ui" for expectation in step.get("expect", [])):
            problems.append(f"step '{step['id']}': a user-window journey checks the window after every step (an expectation of kind ui)")
    if registry is None:
        return problems
    consent = scenario["consent"]
    calls = [item["command"] for item in consent["observe"]] + [consent["refused"]["command"]]
    if "remembered" in consent:
        calls.append(consent["remembered"]["command"])
    for command in calls:
        if command not in registry:
            problems.append(f"consent: '{command}' is no command of the registry")
    for item in consent["observe"]:
        effects = registry.get(item["command"], {}).get("effects", ["observe"])
        if set(effects) != {"observe"}:
            problems.append(f"consent.observe: '{item['command']}' changes something ({', '.join(effects)}); agents only observe before the grant")
    for command in [consent["refused"]["command"]] + ([consent["remembered"]["command"]] if "remembered" in consent else []):
        effects = registry.get(command, {}).get("effects", [])
        if command in registry and set(effects) <= {"observe"}:
            problems.append(f"consent: '{command}' only observes, which agents may before the grant; name a command that changes something")
    return problems


def check_against_registry(where: str, step: Dict[str, Any], registry: Dict[str, Any]) -> List[str]:
    from jsonschema import Draft202012Validator  # type: ignore[import-not-found]

    problems: List[str] = []
    calls: List[Tuple[str, Dict[str, Any], str]] = [(step["command"], step.get("params", {}), "")]
    if "until" in step:
        calls.append((step["until"]["command"], step["until"].get("params", {}), ""))
    for expectation in step.get("expect", []):
        if expectation["kind"] == "error":
            calls.append((expectation.get("command", step["command"]), {}, "withheld" if expectation.get("withheld", False) else "error"))
        elif expectation["kind"] == "undo_redo":
            for command in (expectation.get("state_command", ""), "edit.undo", "edit.redo"):
                if command:
                    calls.append((command, {}, ""))
        elif expectation["kind"] == "ui":
            calls.append(("ui.inspect", {}, ""))
        elif expectation["kind"] == "screenshot":
            calls.append(("ui.screenshot", {}, ""))
    for command, params, role in calls:
        entry = registry.get(command)
        # A command the application's profile withholds must not be in its registry
        if role == "withheld":
            if entry is not None:
                problems.append(f"{where}: '{command}' is in the registry, but the scenario expects it withheld")
            continue
        if entry is None:
            problems.append(f"{where}: '{command}' is no command of the registry")
            continue
        if role == "error" or command != step["command"]:
            continue
        for error in Draft202012Validator(entry.get("params", {})).iter_errors(substitute(params)):
            problems.append(f"{where}: the parameters of '{command}' do not match its schema: {error.message}")
        if entry.get("kind") == "job" and not step.get("wait", False):
            problems.append(f"{where}: '{command}' is a job; set \"wait\": true so the expectations see its result")
    return problems


def read_registries(specs: List[str]) -> Dict[str, Dict[str, Any]]:
    registries: Dict[str, Dict[str, Any]] = {}
    for spec in specs:
        application, separator, file = spec.partition("=")
        if not separator:
            raise ScenarioError(f"--registry {spec}: write <application>=<registry.json>")
        document = load_json(Path(file))
        registries[application] = {entry["id"]: entry for entry in document.get("commands", [])}
    return registries


def scenario_files(directory: Path) -> List[Path]:
    return sorted(directory.rglob(f"*{SUFFIX}"))


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--registry", action="append", default=[], metavar="APP=FILE", help="a registry exported with --registry-json")
    parser.add_argument("--dir", type=Path, default=SCENARIO_DIR, help="the folder of the scenarios")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="the repository root the paths are relative to")
    arguments = parser.parse_args(argv)
    try:
        validator = schema_validator()
        registries = read_registries(arguments.registry)
        files = scenario_files(arguments.dir)
        total = 0
        for path in files:
            problems = check_scenario(path, load_json(path), validator, registries, arguments.root)
            for problem in problems:
                print(f"ERROR: {path.relative_to(arguments.dir)}: {problem}")
            total += len(problems)
    except ScenarioError as error:
        print(f"ERROR: {error}")
        return 2
    if total:
        print(f"{total} problem(s) in {len(files)} scenario(s)")
        return 1
    steps = sum(len(load_json(path)["steps"]) for path in files)
    checked = f" against the registries of {', '.join(sorted(registries))}" if registries else ""
    print(f"OK: {len(files)} scenario(s) with {steps} steps are valid{checked}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
