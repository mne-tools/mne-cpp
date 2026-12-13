#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    The parity matrix of MNE-CPP against MNE-Python, mne-bids and mne-connectivity (T24.1, D58).
"""The parity matrix: every public API of MNE-Python against MNE-CPP (T24.1, decision D58).

Inputs (data, not code):

* ``doc/parity/mne_python_inventory.json``  every public class, function and core-class method of the pinned
  MNE-Python, mne-bids and mne-connectivity (written by ``parity_inventory.py`` in the reference environment);
* ``doc/parity/mne_python_parity.json``     the human judgement, valid against ``mne_python_parity.schema.json``:
  per API (``entries``) or per group (``rules``) its area, the MNE-CPP commands and library API that do the same, the
  oracle tests that compare them with MNE-Python, documented differences, or why it is out of scope;
* ``doc/parity/command_registries.json``    the command ids of the applications (``<app> --registry-json``);
* ``doc/api_registry.json``                 the library API; a class whose ``mne_python`` or ``python_equiv`` names an
  API is joined to that row, so the registry stays the one place that maps classes to MNE-Python;
* ``src/tests``, ``scripts/parity/fixtures.json`` and ``src/tests/workflows``  the oracle tests, their generators and
  fixtures, and the workflow scenarios.

The status of a row is computed, never written by hand:

* ``parity``        a command or library API, and an oracle test that compares it with MNE-Python;
* ``partial``       a command or library API without an oracle, or with documented differences;
* ``missing``       neither;
* ``out-of-scope``  with the reason the data gives (dataset fetchers, matplotlib-only helpers, Python utilities).

An oracle test is a registered test whose sources state values of MNE-Python (``audit_parity_baseline.py``) or
whose generator ``scripts/parity/fixtures.json`` lists, and which names the API (for a method: the method); a workflow
scenario (``scenario:<id>``) is an oracle of the commands it runs.

``--check`` (Quality job) fails on drift: an API classified nowhere, an entry or rule that names no API of the
inventory, a command, library API or oracle that does not exist or does not compare the API with MNE-Python, an
out-of-scope API that MNE-CPP maps, an API that ``doc/api_registry.json`` calls implemented and the matrix missing,
a committed inventory that differs from the installed pinned MNE-Python, stale outputs, and on the ratchet of
``scripts/quality/parity_matrix_policy.json``: the share at parity, overall and per area, may not fall below its
floor, and a floor must be raised when the share rises above it by more than the slack.

Usage::

    python3 scripts/parity/parity_matrix.py                    # write the matrix and its page
    python3 scripts/parity/parity_matrix.py --check            # CI: drift, stale outputs, ratchet
    python3 scripts/parity/parity_matrix.py --update-commands --registry mne_analyze=analyze.json ...
    python3 scripts/parity/parity_matrix.py --check-commands --registry mne_analyze=analyze.json ...
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import re
import sys
from collections import OrderedDict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Set, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "scripts" / "quality"))
import audit_parity_baseline  # noqa: E402
import release_paths  # noqa: E402

PARITY_DIR = REPO_ROOT / "doc" / "parity"
DATA_FILE = PARITY_DIR / "mne_python_parity.json"
SCHEMA_FILE = PARITY_DIR / "mne_python_parity.schema.json"
INVENTORY_FILE = PARITY_DIR / "mne_python_inventory.json"
COMMANDS_FILE = PARITY_DIR / "command_registries.json"
POLICY_FILE = REPO_ROOT / "scripts" / "quality" / "parity_matrix_policy.json"
API_REGISTRY = REPO_ROOT / "doc" / "api_registry.json"
FIXTURES_FILE = REPO_ROOT / "scripts" / "parity" / "fixtures.json"
OUT_DIR = release_paths.release_dir(REPO_ROOT)
OUT_JSON = OUT_DIR / "parity-matrix.json"
OUT_MD = OUT_DIR / "parity-matrix.md"
PAGE = REPO_ROOT / "doc" / "website" / "docs" / "development" / "parity-matrix.mdx"

PARITY = "parity"
PARTIAL = "partial"
MISSING = "missing"
OUT_OF_SCOPE = "out-of-scope"
STATUSES = [PARITY, PARTIAL, MISSING, OUT_OF_SCOPE]
ORACLE_EVIDENCE = {"cross-validated-static", "cross-validated-live"}
COMMANDS_SCHEMA = "mne-cpp.parity-commands/1"
REPO_URL = "https://github.com/mne-tools/mne-cpp/blob/staging/"


# ---------------------------------------------------------------------------
# What exists in MNE-CPP.
# ---------------------------------------------------------------------------
@dataclass
class Context:
    """Everything a row can name, and how to tell whether it exists."""

    commands: Dict[str, Set[str]] = field(default_factory=dict)        # application -> command ids
    tools: Set[str] = field(default_factory=set)                       # CLI tools under src/tools
    classes: Dict[str, str] = field(default_factory=dict)              # registry class -> header text
    headers: str = ""                                                  # every library header, for free functions
    class_python: Dict[str, List[str]] = field(default_factory=dict)   # MNE-Python API -> registry classes
    registry_status: Dict[str, str] = field(default_factory=dict)      # MNE-Python API -> api_registry parity status
    tests: Dict[str, str] = field(default_factory=dict)                # registered test -> evidence level
    test_texts: Dict[str, str] = field(default_factory=dict)           # test -> its sources (lazily filled)
    test_dir: Optional[Path] = None
    fixtures: Dict[str, Dict[str, Any]] = field(default_factory=dict)  # test -> {generators, fixtures}
    scenarios: Dict[str, Dict[str, Any]] = field(default_factory=dict)  # scenario id -> {application, commands}

    def test_text(self, test: str) -> str:
        if test not in self.test_texts:
            self.test_texts[test] = (audit_parity_baseline.test_text(self.test_dir, test)
                                     if self.test_dir is not None else "")
        return self.test_texts[test]


def registry_python_names(text: Optional[str]) -> List[str]:
    """The MNE-Python APIs of a registry ``mne_python`` field such as ``mne.beamformer.make_lcmv / apply_lcmv``."""
    if not text:
        return []
    names: List[str] = []
    prefix = ""
    for part in re.split(r"[/,]", re.sub(r"\([^)]*\)", " ", text)):
        tokens = part.split()
        if not tokens or not re.fullmatch(r"[A-Za-z_][\w.]*", tokens[0]):
            continue
        token = tokens[0]
        if "." in token:
            prefix = token.rsplit(".", 1)[0]
            names.append(token)
        elif prefix:
            names.append(f"{prefix}.{token}")
    return names


def load_commands(path: Path = COMMANDS_FILE) -> Dict[str, Set[str]]:
    data = json.loads(path.read_text(encoding="utf-8"))
    return {app: set(commands) for app, commands in data["applications"].items()}


def context_from_repo(root: Path = REPO_ROOT) -> Context:
    registry = json.loads((root / "doc" / "api_registry.json").read_text(encoding="utf-8"))
    libs = root / "src" / "libs" / "mne"
    classes: Dict[str, str] = {}
    class_python: Dict[str, List[str]] = {}
    for cls in registry.get("classes", []):
        header = libs / cls["header"]
        classes[cls["name"]] = header.read_text(encoding="utf-8", errors="replace") if header.is_file() else ""
        for key in ("mne_python", "python_equiv"):
            for python in registry_python_names(cls.get(key)):
                if cls["name"] not in class_python.setdefault(python, []):
                    class_python[python].append(cls["name"])
    registry_status = {rec["python"].strip(): rec.get("status", "")
                       for rec in registry.get("parity", {}).get("records", []) if rec.get("python")}
    headers = "\n".join(path.read_text(encoding="utf-8", errors="replace")
                        for path in sorted((root / "src" / "libs").rglob("*.h")))
    tools = {path.parent.name for path in (root / "src" / "tools").glob("*/*/CMakeLists.txt")}
    test_dir = root / "src" / "tests"
    registered = audit_parity_baseline.registered_tests(test_dir)
    evidence = audit_parity_baseline.test_evidence(test_dir)
    tests = {name: evidence.get(name, "tested") for name in registered}
    fixtures_file = root / "scripts" / "parity" / "fixtures.json"
    fixtures = json.loads(fixtures_file.read_text(encoding="utf-8"))["tests"] if fixtures_file.is_file() else {}
    scenarios: Dict[str, Dict[str, Any]] = {}
    for path in sorted((test_dir / "workflows").glob("*/*.scenario.json")):
        scenario = json.loads(path.read_text(encoding="utf-8"))
        application = scenario["application"]
        scenarios[scenario["id"]] = {
            "application": application["name"] if isinstance(application, dict) else application,
            "commands": sorted({step["command"] for step in scenario.get("steps", []) if step.get("command")}),
            "file": path.relative_to(root).as_posix(),
        }
    return Context(commands=load_commands(root / "doc" / "parity" / "command_registries.json"), tools=tools,
                   classes=classes, headers=headers, class_python=class_python, registry_status=registry_status,
                   tests=tests, test_dir=test_dir, fixtures=fixtures, scenarios=scenarios)


# ---------------------------------------------------------------------------
# Validation of what a row names.
# ---------------------------------------------------------------------------
def check_command(command: str, context: Context) -> Optional[str]:
    """Why @p command (``<application>:<id>`` or ``cli:<tool>``) does not exist, or None."""
    app, sep, ident = command.partition(":")
    if not sep or not ident:
        return f"command '{command}' is neither <application>:<command id> nor cli:<tool>"
    if app == "cli":
        return None if ident in context.tools else f"'{ident}' is no tool under src/tools"
    if app not in context.commands:
        return f"'{app}' has no command registry in {COMMANDS_FILE.name}"
    return None if ident in context.commands[app] else f"'{ident}' is no command of {app}"


def check_api(api: str, context: Context) -> Optional[str]:
    """Why @p api (``Class``, ``Class::member`` or ``function()``) does not exist, or None."""
    if api.endswith("()"):
        name = api[:-2].split("::")[-1]
        if re.search(r"\b" + re.escape(name) + r"\s*\(", context.headers):
            return None
        return f"no library header declares {api}"
    cls, sep, member = api.partition("::")
    if cls not in context.classes:
        return f"'{cls}' is no class of doc/api_registry.json"
    if sep and not re.search(r"\b" + re.escape(member) + r"\b", context.classes[cls]):
        return f"the header of {cls} has no member '{member}'"
    return None


def short_name(python: str) -> str:
    return python.rsplit(".", 1)[-1]


def check_oracle(oracle: str, python: str, commands: List[str], context: Context) -> Optional[str]:
    """Why @p oracle does not compare @p python with MNE-Python, or None."""
    if oracle.startswith("scenario:"):
        scenario = context.scenarios.get(oracle.split(":", 1)[1])
        if scenario is None:
            return f"'{oracle}' is no workflow scenario under src/tests/workflows"
        used = {f"{scenario['application']}:{ident}" for ident in scenario["commands"]}
        if not used & set(commands):
            return f"'{oracle}' runs none of the commands of {python}"
        return None
    if oracle not in context.tests:
        return f"'{oracle}' is no registered test (src/tests/CMakeLists.txt)"
    if context.tests[oracle] not in ORACLE_EVIDENCE and not context.fixtures.get(oracle, {}).get("generators"):
        return f"'{oracle}' does not compare with MNE-Python (no generator, no values stated as MNE-Python's)"
    if not re.search(r"\b" + re.escape(short_name(python)) + r"\b", context.test_text(oracle)):
        return f"'{oracle}' does not name {short_name(python)}"
    return None


# ---------------------------------------------------------------------------
# Joining the inventory with the judgement.
# ---------------------------------------------------------------------------
def _patterns(rule: Dict[str, Any]) -> List[str]:
    match = rule["match"]
    return [match] if isinstance(match, str) else list(match)


def rule_matches(rule: Dict[str, Any], python: str) -> bool:
    return any(fnmatch.fnmatchcase(python, pattern) for pattern in _patterns(rule))


def default_area(api: Dict[str, Any], namespace_areas: Dict[str, str]) -> Optional[str]:
    """Area of the longest namespace prefix of @p api in ``namespace_areas``."""
    namespace = api["namespace"]
    while namespace:
        if namespace in namespace_areas:
            return namespace_areas[namespace]
        namespace = namespace.rpartition(".")[0]
    return None


def resolve(inventory: List[Dict[str, Any]], data: Dict[str, Any],
            context: Context) -> Tuple[List[Dict[str, Any]], List[str]]:
    """One row per inventoried API, and the drift problems."""
    problems: List[str] = []
    areas = {area["id"] for area in data["areas"]}
    entries: Dict[str, Dict[str, Any]] = {}
    for entry in data.get("entries", []):
        if entry["python"] in entries:
            problems.append(f"{entry['python']}: listed twice in entries")
        entries[entry["python"]] = entry
    rules = data.get("rules", [])
    rule_hits = [0] * len(rules)
    names = {api["python"] for api in inventory}

    for python in sorted(set(entries) - names):
        problems.append(f"{python}: an entry names an API the pinned inventory does not have")

    rows: List[Dict[str, Any]] = []
    for api in inventory:
        python = api["python"]
        merged: Dict[str, Any] = {}
        classified = False
        for index, rule in enumerate(rules):
            if rule_matches(rule, python):
                rule_hits[index] += 1
                merged.update({key: value for key, value in rule.items() if key not in ("match", "$comment")})
                classified = classified or "out_of_scope" in rule or "missing" in rule
        entry = entries.get(python)
        if entry is not None:
            classified = True
            if "out_of_scope" not in entry:
                merged.pop("out_of_scope", None)
            if any(key in entry for key in ("commands", "api", "oracles")):
                merged.pop("missing", None)
            merged.update({key: value for key, value in entry.items() if key not in ("python", "$comment")})
        if not classified:
            problems.append(f"{python}: classified nowhere (add an entry or a rule to {DATA_FILE.name})")

        area = merged.get("area") or default_area(api, data.get("namespace_areas", {}))
        if area not in areas:
            problems.append(f"{python}: no area (or unknown area '{area}')")
        commands = list(merged.get("commands", []))
        explicit_api = list(merged.get("api", []))
        joined = [cls for cls in context.class_python.get(python, []) if cls not in explicit_api]
        library = explicit_api + joined
        oracles = list(merged.get("oracles", []))
        reason = merged.get("out_of_scope")

        for command in commands:
            problem = check_command(command, context)
            if problem:
                problems.append(f"{python}: {problem}")
        for name in explicit_api:
            problem = check_api(name, context)
            if problem:
                problems.append(f"{python}: {problem}")
        valid_oracles: List[str] = []
        for oracle in oracles:
            problem = check_oracle(oracle, python, commands, context)
            if problem:
                problems.append(f"{python}: {problem}")
            else:
                valid_oracles.append(oracle)

        if reason:
            status = OUT_OF_SCOPE
            if commands or library or oracles:
                problems.append(f"{python}: out of scope, but MNE-CPP maps it to "
                                + ", ".join(commands + library + oracles))
        elif not (commands or library):
            status = MISSING
            if oracles:
                problems.append(f"{python}: oracles without a command or library API")
        elif valid_oracles and not merged.get("differences"):
            status = PARITY
        else:
            status = PARTIAL

        claimed = context.registry_status.get(python)
        if claimed in ("implemented", "partial") and status == MISSING:
            problems.append(f"{python}: doc/api_registry.json calls it {claimed}, the matrix missing")

        rows.append(OrderedDict([
            ("python", python),
            ("package", api["package"]),
            ("kind", api["kind"]),
            ("area", area),
            ("status", status),
            ("commands", commands),
            ("api", library),
            ("oracles", [oracle_detail(oracle, context) for oracle in valid_oracles]),
            ("differences", merged.get("differences", "")),
            ("note", merged.get("note", "") or merged.get("missing", "")),
            ("view", merged.get("view", "")),
            ("reason", reason or ""),
            ("deprecated", bool(api.get("deprecated"))),
        ]))

    for index, rule in enumerate(rules):
        if rule_hits[index] == 0:
            problems.append(f"rule {', '.join(_patterns(rule))}: matches no API of the inventory")
    return rows, problems


def oracle_detail(oracle: str, context: Context) -> Dict[str, Any]:
    if oracle.startswith("scenario:"):
        scenario = context.scenarios[oracle.split(":", 1)[1]]
        return {"oracle": oracle, "generators": [], "fixtures": [scenario["file"]]}
    fixtures = context.fixtures.get(oracle, {})
    return {"oracle": oracle, "generators": list(fixtures.get("generators", [])),
            "fixtures": sorted(fixtures.get("fixtures", {}))}


# ---------------------------------------------------------------------------
# Summary and ratchet.
# ---------------------------------------------------------------------------
def share(counts: Dict[str, int]) -> float:
    in_scope = counts[PARITY] + counts[PARTIAL] + counts[MISSING]
    return round(100.0 * counts[PARITY] / in_scope, 1) if in_scope else 0.0


def summarise(rows: List[Dict[str, Any]], areas: List[Dict[str, Any]]) -> Dict[str, Any]:
    by_status = {status: 0 for status in STATUSES}
    by_area: "OrderedDict[str, Dict[str, Any]]" = OrderedDict(
        (area["id"], {status: 0 for status in STATUSES}) for area in areas)
    by_package: Dict[str, Dict[str, int]] = {}
    for row in rows:
        by_status[row["status"]] += 1
        if row["area"] in by_area:
            by_area[row["area"]][row["status"]] += 1
        package = by_package.setdefault(row["package"], {status: 0 for status in STATUSES})
        package[row["status"]] += 1
    for counts in list(by_area.values()) + list(by_package.values()):
        counts["total"] = sum(counts[status] for status in STATUSES)
        counts["in_scope"] = counts["total"] - counts[OUT_OF_SCOPE]
        counts["parity_share"] = share(counts)
    return OrderedDict([
        ("total", len(rows)),
        ("by_status", by_status),
        ("in_scope", len(rows) - by_status[OUT_OF_SCOPE]),
        ("parity_share", share(by_status)),
        ("by_area", by_area),
        ("by_package", dict(sorted(by_package.items()))),
    ])


def check_ratchet(summary: Dict[str, Any], policy: Dict[str, Any]) -> List[str]:
    """The share at parity may not fall below a floor, and a floor must follow the share when it rises."""
    problems: List[str] = []
    slack = float(policy.get("slack_points", 1.0))

    def one(label: str, measured: float, floor: Optional[float]) -> None:
        if floor is None:
            problems.append(f"{label}: no floor in {POLICY_FILE.name} (measured {measured} %)")
        elif measured < floor:
            problems.append(f"{label}: {measured} % at parity, below the floor of {floor} %")
        elif measured - floor > slack:
            problems.append(f"{label}: {measured} % at parity, more than {slack} points above the floor of "
                            f"{floor} %; raise the floor in {POLICY_FILE.name} to {measured}")

    one("overall", summary["parity_share"], policy.get("parity_share_floor"))
    floors = policy.get("area_floors", {})
    for area, counts in summary["by_area"].items():
        if counts["in_scope"]:
            one(f"area {area}", counts["parity_share"], floors.get(area))
    for area in sorted(set(floors) - {a for a, c in summary["by_area"].items() if c["in_scope"]}):
        problems.append(f"area {area}: a floor in {POLICY_FILE.name} for an area without in-scope APIs")
    return problems


def largest_gaps(summary: Dict[str, Any], areas: List[Dict[str, Any]], limit: int = 8) -> List[Tuple[str, int, int]]:
    labels = {area["id"]: area["label"] for area in areas}
    gaps = [(labels[a], c[MISSING], c[PARTIAL]) for a, c in summary["by_area"].items() if c[MISSING] or c[PARTIAL]]
    return sorted(gaps, key=lambda gap: (-gap[1], -gap[2], gap[0]))[:limit]


# ---------------------------------------------------------------------------
# Rendering.
# ---------------------------------------------------------------------------
def build_report(rows: List[Dict[str, Any]], summary: Dict[str, Any], data: Dict[str, Any]) -> Dict[str, Any]:
    order = {area["id"]: index for index, area in enumerate(data["areas"])}
    ordered = sorted(rows, key=lambda r: (order.get(r["area"], 999), STATUSES.index(r["status"]), r["python"]))
    return OrderedDict([
        ("schema", "mne-cpp.parity-matrix/1"),
        ("generated_by", "scripts/parity/parity_matrix.py"),
        ("packages", data["packages"]),
        ("sources", ["doc/parity/mne_python_parity.json", "doc/parity/mne_python_inventory.json",
                     "doc/parity/command_registries.json", "doc/api_registry.json", "scripts/parity/fixtures.json"]),
        ("areas", data["areas"]),
        ("summary", summary),
        ("apis", ordered),
    ])


def _cell(text: str, mdx: bool) -> str:
    text = text.replace("|", "\\|").replace("\n", " ")
    if mdx:
        text = text.replace("{", "\\{").replace("}", "\\}").replace("<", "&lt;").replace(">", "&gt;")
    return text


def _code(items: Iterable[str]) -> str:
    return ", ".join(f"`{item}`" for item in items)


def _mapping(row: Dict[str, Any], mdx: bool) -> str:
    parts = []
    if row["commands"]:
        parts.append(_code(row["commands"]))
    if row["api"]:
        parts.append(_code(row["api"]))
    if row["view"]:
        parts.append(_cell("view: " + row["view"], mdx))
    return "; ".join(parts) or "—"


def _remark(row: Dict[str, Any], mdx: bool) -> str:
    texts = []
    if row["differences"]:
        texts.append("differs: " + row["differences"])
    if row["note"]:
        texts.append(row["note"])
    if row["deprecated"]:
        texts.append("deprecated in MNE-Python")
    return _cell("; ".join(texts), mdx)


def render_tables(report: Dict[str, Any], mdx: bool) -> List[str]:
    summary = report["summary"]
    bs = summary["by_status"]
    lines = [
        f"- Reference: MNE-Python **{report['packages']['mne']}**, mne-bids **{report['packages']['mne-bids']}**, "
        f"mne-connectivity **{report['packages']['mne-connectivity']}**.",
        f"- APIs: **{summary['total']}**; at parity **{bs[PARITY]}**, partial **{bs[PARTIAL]}**, missing "
        f"**{bs[MISSING]}**, out of scope **{bs[OUT_OF_SCOPE]}**.",
        f"- Machine-rendered share at parity: **{summary['parity_share']} %** of {summary['in_scope']} in-scope "
        "APIs (out of scope excluded).",
        "",
        "## By area",
        "",
        "| Area | Workspace section | Parity | Partial | Missing | Out of scope | Total | Share at parity |",
        "|---|---|---:|---:|---:|---:|---:|---:|",
    ]
    for area in report["areas"]:
        c = summary["by_area"][area["id"]]
        share_text = f"{c['parity_share']} %" if c["in_scope"] else "—"
        lines.append(f"| {area['label']} | {area.get('section', '')} | {c[PARITY]} | {c[PARTIAL]} | {c[MISSING]} | "
                     f"{c[OUT_OF_SCOPE]} | {c['total']} | {share_text} |")
    lines += ["", "| Package | Parity | Partial | Missing | Out of scope | Total | Share at parity |",
              "|---|---:|---:|---:|---:|---:|---:|"]
    for package, c in summary["by_package"].items():
        lines.append(f"| {package} | {c[PARITY]} | {c[PARTIAL]} | {c[MISSING]} | {c[OUT_OF_SCOPE]} | {c['total']} | "
                     f"{c['parity_share']} % |")
    lines += ["", "## Largest gaps", "", "| Area | Missing | Partial |", "|---|---:|---:|"]
    lines += [f"| {label} | {missing} | {partial} |" for label, missing, partial in
              largest_gaps(summary, report["areas"])]
    for area in report["areas"]:
        rows = [r for r in report["apis"] if r["area"] == area["id"]]
        if not rows:
            continue
        c = summary["by_area"][area["id"]]
        lines += ["", f"## {area['label']}", ""]
        if area.get("description"):
            lines += [_cell(area["description"], mdx), ""]
        lines.append(f"{c[PARITY]} at parity, {c[PARTIAL]} partial, {c[MISSING]} missing, "
                     f"{c[OUT_OF_SCOPE]} out of scope.")
        in_scope = [r for r in rows if r["status"] != OUT_OF_SCOPE]
        if in_scope:
            lines += ["", "| MNE-Python | Status | MNE-CPP | Oracle | Remarks |", "|---|---|---|---|---|"]
            for row in in_scope:
                oracle = _code(o["oracle"] for o in row["oracles"]) or "—"
                lines.append(f"| `{row['python']}` | {row['status']} | {_mapping(row, mdx)} | {oracle} | "
                             f"{_remark(row, mdx)} |")
        out = [r for r in rows if r["status"] == OUT_OF_SCOPE]
        if out:
            by_reason: "OrderedDict[str, List[str]]" = OrderedDict()
            for row in out:
                by_reason.setdefault(row["reason"], []).append(row["python"])
            lines += ["", "Out of scope:", ""]
            for reason, pythons in by_reason.items():
                lines.append(f"- {_cell(reason, mdx)}: {_code(pythons)}")
    return lines


def render_markdown(report: Dict[str, Any]) -> str:
    lines = [
        "# MNE-CPP parity matrix (machine-rendered)",
        "",
        "> **Do not hand-edit.** Rendered by `scripts/parity/parity_matrix.py` from `doc/parity/mne_python_parity.json`"
        " (judgement), `doc/parity/mne_python_inventory.json` (pinned MNE-Python API), the command registries, "
        "`doc/api_registry.json` and the oracle tests. T24.1, D58.",
        "",
    ]
    return "\n".join(lines + render_tables(report, mdx=False)) + "\n"


def render_page(report: Dict[str, Any]) -> str:
    lines = [
        "---",
        "id: parity-matrix",
        'title: "MNE-Python Parity Matrix"',
        "sidebar_label: Parity Matrix",
        "---",
        "",
        "{/* Generated by scripts/parity/parity_matrix.py from doc/parity/*.json. Do not edit. */}",
        "",
        "# MNE-Python parity matrix",
        "",
        "Every public class, function and core-class method of MNE-Python (and of mne-bids and mne-connectivity) with "
        "the MNE-CPP command and library API that do the same and the oracle test that compares the two, or the "
        "reason it is out of scope (T24.1, decision D58). An API is *at parity* when MNE-CPP has a command or library "
        "API for it and an oracle test compares it with MNE-Python; *partial* when there is no oracle yet or the "
        "differences are documented; *missing* when MNE-CPP has neither.",
        "",
        "The judgement is data: "
        f"[`doc/parity/mne_python_parity.json`]({REPO_URL}doc/parity/mne_python_parity.json) "
        f"(schema [`mne_python_parity.schema.json`]({REPO_URL}doc/parity/mne_python_parity.schema.json)). "
        "The Quality job fails when an API of the pinned MNE-Python is classified nowhere, when a mapping names a "
        "command, class or test that does not exist, and when the share at parity falls below its ratchet "
        f"([`parity_matrix_policy.json`]({REPO_URL}scripts/quality/parity_matrix_policy.json)). "
        "The machine-readable matrix is "
        f"[`parity-matrix.json`]({REPO_URL}doc/release/{OUT_DIR.name}/parity-matrix.json).",
        "",
        "To change a verdict, edit the data and run `python3 scripts/parity/parity_matrix.py`; when a change raises "
        "the share at parity, raise the floors of the policy to the new values. After new or renamed commands, "
        "refresh the command snapshot with `python3 scripts/parity/parity_matrix.py --update-commands --registry "
        "<application>=<file of application --registry-json>`; after a move of the reference packages, regenerate "
        "the inventory with `scripts/parity/parity_inventory.py` in the reference environment.",
        "",
        "## Summary",
        "",
    ]
    return "\n".join(lines + render_tables(report, mdx=True)) + "\n"


# ---------------------------------------------------------------------------
# Command registries.
# ---------------------------------------------------------------------------
def read_registries(specs: List[str]) -> Dict[str, Dict[str, str]]:
    """``<application>=<file>`` exports of ``--registry-json`` -> {application: {id: label}}."""
    out: Dict[str, Dict[str, str]] = {}
    for spec in specs:
        app, sep, path = spec.partition("=")
        if not sep:
            raise SystemExit(f"--registry {spec}: write <application>=<registry.json>")
        data = json.loads(Path(path).read_text(encoding="utf-8"))
        out[app] = {command["id"]: command.get("label", "") for command in data["commands"]}
    return out


def commands_snapshot(registries: Dict[str, Dict[str, str]]) -> str:
    snapshot = OrderedDict([
        ("$comment", "Command ids of the applications, exported with <application> --registry-json. Written by "
                     "scripts/parity/parity_matrix.py --update-commands; the workflow-scenarios job checks the "
                     "commands the parity matrix names against the live registries."),
        ("schema", COMMANDS_SCHEMA),
        ("applications", OrderedDict((app, OrderedDict(sorted(registries[app].items())))
                                     for app in sorted(registries))),
    ])
    return json.dumps(snapshot, indent=1, ensure_ascii=False) + "\n"


def mapped_commands(data: Dict[str, Any]) -> Set[str]:
    named = set()
    for item in data.get("entries", []) + data.get("rules", []):
        named.update(item.get("commands", []))
    return named


def check_live_commands(data: Dict[str, Any], live: Dict[str, Dict[str, str]],
                        snapshot: Dict[str, Set[str]]) -> Tuple[List[str], List[str]]:
    """Mapped commands that the live registries do not have (errors), and snapshot drift (notes)."""
    errors: List[str] = []
    notes: List[str] = []
    for command in sorted(mapped_commands(data)):
        app, _, ident = command.partition(":")
        if app in live and ident not in live[app]:
            errors.append(f"the parity matrix maps to {command}, which {app} --registry-json does not list")
    for app in sorted(live):
        gone = sorted(snapshot.get(app, set()) - set(live[app]))
        new = sorted(set(live[app]) - snapshot.get(app, set()))
        if gone or new:
            notes.append(f"{app}: {len(new)} new and {len(gone)} removed command(s) since {COMMANDS_FILE.name}; "
                         "refresh it with --update-commands")
    return errors, notes


# ---------------------------------------------------------------------------
# Main.
# ---------------------------------------------------------------------------
def load_json(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8"))


def validate_schema(data: Dict[str, Any]) -> List[str]:
    try:
        import jsonschema  # noqa: PLC0415 (optional: the Quality job installs it)
    except ImportError:
        return []
    validator = jsonschema.Draft202012Validator(load_json(SCHEMA_FILE))
    return [f"{DATA_FILE.name}: {'/'.join(str(p) for p in error.absolute_path) or '<root>'}: {error.message}"
            for error in sorted(validator.iter_errors(data), key=lambda e: list(e.absolute_path))]


def live_inventory_drift(packages: Dict[str, str], committed: List[Dict[str, Any]]) -> List[str]:
    """Compare the committed MNE-Python inventory with the installed pinned mne, if there is one."""
    try:
        import mne  # noqa: PLC0415
    except ImportError:
        return []
    if mne.__version__.split(".")[:2] != packages["mne"].split(".")[:2]:
        return []
    import parity_inventory  # noqa: PLC0415

    live = {api["python"]: api for api in parity_inventory.mne_inventory(mne)}
    mine = {api["python"]: api for api in committed if api["package"] == "mne"}
    problems = [f"{p}: MNE-Python {mne.__version__} exports it, {INVENTORY_FILE.name} does not"
                for p in sorted(set(live) - set(mine))]
    problems += [f"{p}: in {INVENTORY_FILE.name}, but MNE-Python {mne.__version__} does not export it"
                 for p in sorted(set(mine) - set(live))]
    problems += [f"{p}: {INVENTORY_FILE.name} differs from MNE-Python {mne.__version__}"
                 for p in sorted(set(live) & set(mine)) if live[p] != mine[p]]
    return problems


def generate(context: Optional[Context] = None) -> Tuple[Dict[str, Any], List[str], Dict[str, Any]]:
    data = load_json(DATA_FILE)
    inventory = load_json(INVENTORY_FILE)
    problems = validate_schema(data)
    if inventory["packages"] != data["packages"]:
        problems.append(f"{INVENTORY_FILE.name} was made for {inventory['packages']}, the matrix pins "
                        f"{data['packages']}; rerun scripts/parity/parity_inventory.py")
    rows, drift = resolve(inventory["apis"], data, context or context_from_repo())
    summary = summarise(rows, data["areas"])
    return build_report(rows, summary, data), problems + drift, data


def _dump(report: Dict[str, Any]) -> str:
    return json.dumps(report, indent=1, ensure_ascii=False) + "\n"


def _print_problems(title: str, problems: List[str]) -> None:
    if problems:
        sys.stderr.write(f"\n{title} ({len(problems)}):\n  - " + "\n  - ".join(problems) + "\n")


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--check", action="store_true", help="fail on drift, stale outputs or a broken ratchet")
    parser.add_argument("--registry", action="append", default=[], metavar="APP=FILE",
                        help="a command registry exported with <application> --registry-json")
    parser.add_argument("--update-commands", action="store_true",
                        help=f"write {COMMANDS_FILE.name} from the --registry exports")
    parser.add_argument("--check-commands", action="store_true",
                        help="fail if a command the matrix names is not in the --registry exports")
    args = parser.parse_args(argv)

    if args.update_commands or args.check_commands:
        live = read_registries(args.registry)
        if args.update_commands:
            COMMANDS_FILE.write_text(commands_snapshot(live), encoding="utf-8")
            print(f"Wrote {COMMANDS_FILE.relative_to(REPO_ROOT)} ({', '.join(sorted(live))})")
            return 0
        errors, notes = check_live_commands(load_json(DATA_FILE), live, load_commands())
        for note in notes:
            print(f"note: {note}")
        _print_problems("Commands of the parity matrix missing from the applications", errors)
        return 1 if errors else 0

    report, problems, data = generate()
    outputs = {OUT_JSON: _dump(report), OUT_MD: render_markdown(report), PAGE: render_page(report)}
    ratchet = check_ratchet(report["summary"], load_json(POLICY_FILE)) if POLICY_FILE.is_file() else \
        [f"{POLICY_FILE.name} does not exist"]
    summary = report["summary"]
    bs = summary["by_status"]
    headline = (f"{summary['total']} APIs: {bs[PARITY]} parity, {bs[PARTIAL]} partial, {bs[MISSING]} missing, "
                f"{bs[OUT_OF_SCOPE]} out of scope; {summary['parity_share']} % of {summary['in_scope']} at parity")

    if args.check:
        problems += live_inventory_drift(data["packages"], load_json(INVENTORY_FILE)["apis"])
        stale = [str(path.relative_to(REPO_ROOT)) for path, text in outputs.items()
                 if not path.is_file() or path.read_text(encoding="utf-8") != text]
        _print_problems("Parity matrix drift", problems)
        _print_problems("Parity ratchet", ratchet)
        _print_problems("Stale outputs (rerun python3 scripts/parity/parity_matrix.py)", stale)
        if problems or ratchet or stale:
            return 1
        print(f"Parity matrix is current; {headline}.")
        return 0

    for path, text in outputs.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    print(f"Wrote {', '.join(str(p.relative_to(REPO_ROOT)) for p in outputs)}")
    print(f"  {headline}")
    _print_problems("Parity matrix drift", problems)
    _print_problems("Parity ratchet", ratchet)
    return 1 if problems else 0


if __name__ == "__main__":
    raise SystemExit(main())
