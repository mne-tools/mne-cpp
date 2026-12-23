#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     July, 2026
#
#
# @brief    Generate and police the library dependency graph.
"""Audit the dependency architecture of ``src/libs/mne``.

Layering is the kind of property that is obvious while it holds and expensive
once it does not.  A single edge from a low-level library back up into a
high-level one turns an ordered stack into a knot, and it is almost never added
deliberately: it arrives as a convenient include in a hurry and is noticed years
later when someone tries to reuse a component on its own.

This tool reads the dependency graph out of the CMake files, checks it against a
declared layering, and fails on anything that breaks it:

* a library that no layer claims, or that two layers claim,
* an edge into the same or a higher layer,
* a cycle,
* an explicitly forbidden edge,
* a third-party dependency nobody signed off on,
* against the 3.0 layout (``layout_3_0``, T13.1): a library that maps to no 3.0
  library, a merge that adds a dependency other than the foundation ones it
  lists (``base``, ``math``, ``network``, ``python``), or an edge that, in 3.0
  names, does not point to a lower level.

Escape hatches exist, because architecture rules that cannot be bent get
deleted instead.  An exception must name an owner, a rationale, and an expiry
date, and it is deleted automatically once the edge it excuses is gone.

The graph is derived by reading CMake as text rather than by configuring a build,
so the audit runs on a bare checkout with no Qt, no Eigen, and no compiler.  The
variable expansion below is only as clever as it needs to be for the files in
this repository: ``set()`` and ``list(APPEND)`` are honoured, conditionals are
ignored, and every branch's value is treated as reachable.  For a dependency
audit that is the conservative direction, because it over-reports edges rather
than missing them.

Usage
-----
    # human-readable layer report
    python3 scripts/quality/audit_dependencies.py

    # fail the build on any violation (this is what CI runs)
    python3 scripts/quality/audit_dependencies.py --check

    # the graph itself, for diffing or for the quality dashboard
    python3 scripts/quality/audit_dependencies.py --format json
    python3 scripts/quality/audit_dependencies.py --format dot | dot -Tsvg -o deps.svg

Exit codes
----------
    0   no violations (or ``--check`` not requested)
    1   at least one violation
    2   the tree or the policy file could not be read
"""

from __future__ import annotations

import argparse
import datetime as _datetime
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Iterable

REPO_ROOT = Path(__file__).resolve().parents[2]
LIBRARIES_DIR = REPO_ROOT / "src" / "libs" / "mne"
POLICY_FILE = Path(__file__).resolve().parent / "dependency_policy.json"

INTERNAL_PREFIX = "mne_"
LINK_KEYWORDS = {"PRIVATE", "PUBLIC", "INTERFACE", "LINK_PRIVATE", "LINK_PUBLIC", "optimized", "debug", "general"}


# --------------------------------------------------------------------------------------------------------
# CMake reading
# --------------------------------------------------------------------------------------------------------

_SET_RE = re.compile(r"\bset\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s+(.*?)\)", re.DOTALL | re.IGNORECASE)
_LIST_APPEND_RE = re.compile(
    r"\blist\s*\(\s*APPEND\s+([A-Za-z_][A-Za-z0-9_]*)\s+(.*?)\)", re.DOTALL | re.IGNORECASE
)
_LINK_RE = re.compile(r"\btarget_link_libraries\s*\(\s*(.*?)\)", re.DOTALL | re.IGNORECASE)
_PROJECT_RE = re.compile(r"^[ \t]*project\s*\(\s*([A-Za-z0-9_.+-]+)", re.MULTILINE | re.IGNORECASE)
_VARIABLE_RE = re.compile(r"\$\{([A-Za-z_][A-Za-z0-9_]*)\}")

_SET_MODIFIERS = {"CACHE", "PARENT_SCOPE", "FORCE", "INTERNAL", "STRING", "BOOL", "PATH", "FILEPATH"}

# Qt targets carry the major version in the name, and the version is itself a
# variable, so ``Qt6::Core`` and ``Qt${QT_VERSION_MAJOR}::Core`` are one
# dependency written two ways. Collapse both to ``Qt::Core`` so the policy can
# name a Qt module once instead of once per spelling.
_QT_TARGET_RE = re.compile(r"^Qt(?:\d+|\$\{[A-Za-z_][A-Za-z0-9_]*\})?::")


def normalise_target(token: str) -> str:
    # A single build-only target is still a dependency, even when absent from SDK exports.
    if match := re.fullmatch(r"\$<BUILD_INTERFACE:([A-Za-z0-9_.:+-]+)>", token):
        token = match.group(1)
    return _QT_TARGET_RE.sub("Qt::", token)


def strip_cmake_comments(text: str) -> str:
    """Remove ``#`` comments while leaving ``#`` inside quoted strings alone."""
    out: list[str] = []
    for line in text.splitlines():
        in_quotes = False
        cut = len(line)
        index = 0
        while index < len(line):
            char = line[index]
            if char == "\\" and in_quotes:
                index += 2
                continue
            if char == '"':
                in_quotes = not in_quotes
            elif char == "#" and not in_quotes:
                cut = index
                break
            index += 1
        out.append(line[:cut])
    return "\n".join(out)


def tokenize(chunk: str) -> list[str]:
    return [token.strip('"') for token in chunk.split() if token.strip('"')]


def collect_variables(text: str) -> dict[str, list[str]]:
    """Union every assignment of every variable in the file.

    Conditionals are not evaluated, so a variable set differently in two
    branches ends up holding both values.  That is intentional: an audit should
    see an edge that exists on any platform.
    """
    variables: dict[str, list[str]] = {}
    for pattern in (_SET_RE, _LIST_APPEND_RE):
        for name, body in pattern.findall(text):
            values = [t for t in tokenize(body) if t not in _SET_MODIFIERS]
            variables.setdefault(name, [])
            for value in values:
                if value not in variables[name]:
                    variables[name].append(value)
    return variables


def expand(
    tokens: Iterable[str],
    variables: dict[str, list[str]],
    prefixes: dict[str, str] | None = None,
    depth: int = 0,
) -> tuple[list[str], set[str]]:
    """Expand ``${VAR}`` references into resolved tokens plus the names that stayed unresolved.

    ``prefixes`` handles the repository's habit of keeping a list of bare Qt
    module names in one variable and prepending the namespace with
    ``list(TRANSFORM)`` at the point of use. Modelling ``TRANSFORM`` properly is
    not worth it; naming the variables whose contents are Qt modules is.
    """
    prefixes = prefixes or {}
    resolved: list[str] = []
    unresolved: set[str] = set()

    for token in tokens:
        match = _VARIABLE_RE.fullmatch(token)
        if match is None:
            # ``Qt${QT_VERSION_MAJOR}::ZlibPrivate`` is a variable reference only
            # in the version, which does not change which dependency it names.
            candidate = normalise_target(token)
            if "${" in candidate:
                unresolved.update(_VARIABLE_RE.findall(candidate))
            else:
                resolved.append(candidate)
            continue

        name = match.group(1)
        if name not in variables or depth >= 8:
            unresolved.add(name)
            continue

        inner, inner_unresolved = expand(variables[name], variables, prefixes, depth + 1)
        prefix = prefixes.get(name)
        if prefix:
            inner = [value if value.startswith(prefix) else prefix + value for value in inner]
        resolved.extend(inner)
        unresolved.update(inner_unresolved)

    return resolved, unresolved


@dataclass
class Library:
    name: str
    directory: str
    depends_on: list[str]
    external: list[str]
    unresolved: list[str]

    @property
    def cmake_path(self) -> str:
        return f"src/libs/mne/{self.directory}/CMakeLists.txt"


def read_library(directory: Path, prefixes: dict[str, str] | None = None, root: Path | None = None) -> Library | None:
    cmake = directory / "CMakeLists.txt"
    if not cmake.is_file():
        return None

    text = strip_cmake_comments(cmake.read_text(encoding="utf-8"))
    project_match = _PROJECT_RE.search(text)
    if project_match is None:
        return None

    name = project_match.group(1)
    variables = collect_variables(text)
    variables.setdefault("PROJECT_NAME", [name])

    linked: list[str] = []
    for block in _LINK_RE.findall(text):
        tokens = tokenize(block)
        linked.extend(tokens[1:] if tokens else [])

    linked = [t for t in linked if t not in LINK_KEYWORDS]
    resolved, unresolved = expand(linked, variables, prefixes)

    internal: list[str] = []
    external: list[str] = []
    for token in resolved:
        if token == name:
            continue
        if token.startswith(INTERNAL_PREFIX):
            if token not in internal:
                internal.append(token)
            continue
        normalised = normalise_target(token)
        if normalised not in external:
            external.append(normalised)

    return Library(
        name=name,
        directory=directory.relative_to(root).as_posix() if root is not None else directory.name,
        depends_on=sorted(internal),
        external=sorted(external),
        unresolved=sorted(unresolved),
    )


def build_graph(libraries_dir: Path, prefixes: dict[str, str] | None = None) -> dict[str, Library]:
    graph: dict[str, Library] = {}
    # Libraries may nest (acq/fiff is a library inside acq's directory).
    for cmake in sorted(libraries_dir.rglob("CMakeLists.txt")):
        if cmake.parent == libraries_dir:
            continue
        library = read_library(cmake.parent, prefixes, libraries_dir)
        if library is not None:
            graph[library.name] = library
    return graph


# --------------------------------------------------------------------------------------------------------
# Findings
# --------------------------------------------------------------------------------------------------------


@dataclass
class Finding:
    code: str
    severity: str
    location: str
    message: str

    def render(self) -> str:
        return f"{self.severity.upper():7} {self.code}  {self.location}\n         {self.message}"

    def as_dict(self) -> dict[str, str]:
        return {
            "code": self.code,
            "severity": self.severity,
            "location": self.location,
            "message": self.message,
        }


def error(code: str, location: str, message: str) -> Finding:
    return Finding(code, "error", location, message)


def warning(code: str, location: str, message: str) -> Finding:
    return Finding(code, "warning", location, message)


def policy_location() -> str:
    try:
        return POLICY_FILE.resolve().relative_to(REPO_ROOT).as_posix()
    except ValueError:
        return POLICY_FILE.as_posix()


# --------------------------------------------------------------------------------------------------------
# Layer model
# --------------------------------------------------------------------------------------------------------


def layer_index(policy: dict[str, Any]) -> tuple[dict[str, int], list[str], list[Finding]]:
    """Map each library to its layer number, complaining about double or missing assignment."""
    findings: list[Finding] = []
    index: dict[str, int] = {}
    names: list[str] = []

    for position, layer in enumerate(policy.get("layers", [])):
        name = layer.get("name", f"layer{position}")
        names.append(name)
        for library in layer.get("libraries", []):
            if library in index:
                findings.append(
                    error(
                        "DEP003",
                        policy_location(),
                        f"'{library}' is assigned to both '{names[index[library]]}' and '{name}'.",
                    )
                )
                continue
            index[library] = position

    return index, names, findings


def check_layer_assignment(
    graph: dict[str, Library], index: dict[str, int], policy: dict[str, Any]
) -> list[Finding]:
    findings: list[Finding] = []
    for name, library in sorted(graph.items()):
        if name not in index:
            findings.append(
                error(
                    "DEP001",
                    library.cmake_path,
                    f"'{name}' is not assigned to any layer. Place it in the layering before it "
                    "acquires dependencies nobody agreed to.",
                )
            )
    for library in sorted(index):
        if library not in graph:
            findings.append(
                error(
                    "DEP002",
                    policy_location(),
                    f"the layering names '{library}', which is not a library under src/libs/mne.",
                )
            )
    return findings


def find_cycles(graph: dict[str, Library]) -> list[list[str]]:
    """Every elementary cycle we can reach, reported once each."""
    cycles: list[list[str]] = []
    seen: set[tuple[str, ...]] = set()
    stack: list[str] = []
    on_stack: set[str] = set()
    visited: set[str] = set()

    def visit(node: str) -> None:
        visited.add(node)
        stack.append(node)
        on_stack.add(node)
        for neighbour in graph[node].depends_on if node in graph else []:
            if neighbour not in graph:
                continue
            if neighbour in on_stack:
                cycle = stack[stack.index(neighbour):] + [neighbour]
                rotation = tuple(cycle[:-1])
                pivot = rotation.index(min(rotation))
                key = rotation[pivot:] + rotation[:pivot]
                if key not in seen:
                    seen.add(key)
                    cycles.append(list(key) + [key[0]])
            elif neighbour not in visited:
                visit(neighbour)
        stack.pop()
        on_stack.discard(node)

    for node in sorted(graph):
        if node not in visited:
            visit(node)

    return cycles


def check_edges(
    graph: dict[str, Library],
    index: dict[str, int],
    layer_names: list[str],
    policy: dict[str, Any],
    exempt: set[tuple[str, str]],
) -> list[Finding]:
    findings: list[Finding] = []

    forbidden = {
        (entry.get("from"), entry.get("to")): entry.get("reason", "")
        for entry in policy.get("forbidden_edges", [])
    }

    for name, library in sorted(graph.items()):
        for dependency in library.depends_on:
            if dependency not in graph:
                findings.append(
                    error(
                        "DEP004",
                        library.cmake_path,
                        f"'{name}' links '{dependency}', which is not a library under src/libs/mne.",
                    )
                )
                continue

            reason = forbidden.get((name, dependency))
            if reason is not None:
                findings.append(
                    error(
                        "DEP012",
                        library.cmake_path,
                        f"'{name}' -> '{dependency}' is explicitly forbidden: {reason}",
                    )
                )

            if (name, dependency) in exempt:
                continue
            if name not in index or dependency not in index:
                continue

            here, there = index[name], index[dependency]
            if there < here:
                continue

            relation = "its own layer" if there == here else "a higher layer"
            findings.append(
                error(
                    "DEP010",
                    library.cmake_path,
                    f"'{name}' ({layer_names[here]}) depends on '{dependency}' "
                    f"({layer_names[there]}), which is in {relation}. Dependencies must point "
                    "strictly downwards.",
                )
            )

    for cycle in find_cycles(graph):
        head = cycle[0]
        findings.append(
            error(
                "DEP011",
                graph[head].cmake_path,
                "dependency cycle: " + " -> ".join(cycle),
            )
        )

    return findings


def check_external(graph: dict[str, Library], policy: dict[str, Any]) -> list[Finding]:
    """A new third-party dependency is an architectural decision, not a detail."""
    findings: list[Finding] = []
    allowed = set(policy.get("allowed_external", []))
    allowed_by_library = policy.get("allowed_external_by_library", {})
    ignored_variables = set(policy.get("ignored_variables", []))

    qt_layers = set(policy.get("qt_layers", []))
    qt_libraries = {lib for layer in policy.get("layers", []) if layer["name"] in qt_layers
                    for lib in layer["libraries"]}

    for name, library in sorted(graph.items()):
        for dependency in library.external:
            if dependency.startswith("Qt::") and name not in qt_libraries:
                findings.append(
                    error(
                        "DEP022",
                        library.cmake_path,
                        f"'{name}' links '{dependency}', but only the layers in 'qt_layers' may use Qt: "
                        "library users must never be forced to use Qt.",
                    )
                )
                continue
            if dependency in allowed or dependency in allowed_by_library.get(name, []):
                continue
            findings.append(
                error(
                    "DEP020",
                    library.cmake_path,
                    f"'{name}' links third-party target '{dependency}', which is not in "
                    "'allowed_external'. Add it to the policy with the rest of the review, or "
                    "drop the dependency.",
                )
            )
        for variable in library.unresolved:
            if variable in ignored_variables:
                continue
            findings.append(
                warning(
                    "DEP021",
                    library.cmake_path,
                    f"'{name}' links through '${{{variable}}}', which this audit cannot resolve, so "
                    "any dependency it carries is invisible here. Record it in "
                    "'ignored_variables' once reviewed.",
                )
            )

    return findings


def check_exceptions(
    graph: dict[str, Library], policy: dict[str, Any], today: _datetime.date
) -> tuple[list[Finding], set[tuple[str, str]]]:
    """An exception is a dated promise, not a permanent grant."""
    findings: list[Finding] = []
    exempt: set[tuple[str, str]] = set()
    location = policy_location()
    required = ("from", "to", "owner", "rationale", "expires")

    entries = policy.get("exceptions", [])
    if not isinstance(entries, list):
        return [error("DEP030", location, "'exceptions' must be a list.")], exempt

    for position, entry in enumerate(entries):
        label = f"exceptions[{position}]"
        if not isinstance(entry, dict):
            findings.append(error("DEP030", location, f"{label} must be an object."))
            continue

        missing = [key for key in required if not entry.get(key)]
        if missing:
            findings.append(
                error(
                    "DEP030",
                    location,
                    f"{label} is missing required field(s): {', '.join(missing)}. Every exception "
                    "needs an owner, a rationale, and an expiry date.",
                )
            )
            continue

        source, target = str(entry["from"]), str(entry["to"])
        label = f"exception '{source}' -> '{target}'"

        if source not in graph:
            findings.append(error("DEP033", location, f"{label} names unknown library '{source}'."))
            continue
        if target not in graph:
            findings.append(error("DEP033", location, f"{label} names unknown library '{target}'."))
            continue

        try:
            expires = _datetime.date.fromisoformat(str(entry["expires"]))
        except ValueError:
            findings.append(
                error("DEP034", location, f"{label} has expiry '{entry['expires']}'; expected YYYY-MM-DD.")
            )
            continue

        if target not in graph[source].depends_on:
            findings.append(
                warning(
                    "DEP032",
                    location,
                    f"{label} is no longer needed; that edge does not exist. Delete the exception.",
                )
            )
            continue

        exempt.add((source, target))

        if expires < today:
            findings.append(
                error(
                    "DEP031",
                    location,
                    f"{label} expired on {expires.isoformat()}. Remove the edge or renegotiate with "
                    f"{entry['owner']}.",
                )
            )
        elif (expires - today).days <= 30:
            findings.append(
                warning(
                    "DEP035",
                    location,
                    f"{label} expires on {expires.isoformat()}, in {(expires - today).days} day(s).",
                )
            )

    return findings, exempt


# --------------------------------------------------------------------------------------------------------
# 3.0 layout (T13.1)
# --------------------------------------------------------------------------------------------------------


def layout_mapping(policy: dict[str, Any]) -> dict[str, str]:
    """2.x library -> the 3.0 library it becomes as a whole (first claim wins)."""
    mapping: dict[str, str] = {}
    for entry in policy.get("layout_3_0", {}).get("libraries", []):
        sources = list(entry.get("from", [])) + [m.get("library") for m in entry.get("merges", [])]
        for source in sources:
            if source:
                mapping.setdefault(source, entry.get("name", ""))
    return mapping


def check_layout(graph: dict[str, Library], policy: dict[str, Any]) -> list[Finding]:
    """The 3.0 layout: every library maps to one 3.0 library, merges add only foundation
    dependencies, and every edge, in 3.0 names, points to a lower level."""
    layout = policy.get("layout_3_0")
    if not layout:
        return []
    location = policy_location()
    findings: list[Finding] = []
    entries = [e for e in layout.get("libraries", []) if isinstance(e, dict)]

    levels: dict[str, int] = {}
    for entry in entries:
        name, level = entry.get("name"), entry.get("level")
        if not name or not isinstance(level, int):
            findings.append(error("DEP047", location, f"3.0 library entry {entry!r} needs a 'name' and an integer 'level'."))
        elif name in levels:
            findings.append(error("DEP047", location, f"3.0 library '{name}' is listed twice."))
        else:
            levels[name] = level

    foundation = set(layout.get("foundation", []))
    for name in sorted(foundation - set(levels)):
        findings.append(error("DEP047", location, f"foundation library '{name}' is not a 3.0 library."))

    # (1) every 2.x library maps to exactly one 3.0 library
    claims: dict[str, list[str]] = {}
    for entry in entries:
        sources = list(entry.get("from", [])) + [m.get("library") for m in entry.get("merges", [])]
        for source in sources:
            claims.setdefault(str(source), []).append(str(entry.get("name")))
        for part in entry.get("parts", []):
            if part.get("from") not in graph:
                findings.append(error("DEP042", location, f"3.0 library '{entry.get('name')}' takes a part of "
                                      f"'{part.get('from')}', which is not a library under src/libs/mne."))
    for source, targets in sorted(claims.items()):
        if source not in graph:
            findings.append(error("DEP042", location, f"the 3.0 layout names '{source}', which is not a library "
                                  "under src/libs/mne."))
        if len(targets) > 1:
            findings.append(error("DEP041", location, f"'{source}' maps to more than one 3.0 library: "
                                  f"{', '.join(targets)}."))
    for name, library in sorted(graph.items()):
        if name not in claims:
            findings.append(error("DEP040", library.cmake_path, f"'{name}' does not map to a library of the 3.0 "
                                  "layout. Add it to 'layout_3_0' ('from' or 'merges')."))

    mapping = layout_mapping(policy)

    def mapped(dependencies: list[str], own: str) -> set[str]:
        return {mapping[d] for d in dependencies if d in mapping and mapping[d] != own}

    # (2) a merge adds only the foundation dependencies it is allowed
    for entry in entries:
        target = str(entry.get("name"))
        primary = (entry.get("from") or [None])[0]
        if primary in graph:
            existing = mapped(graph[primary].depends_on, target)
        else:
            existing = set(entry.get("dependencies", []))
        for name in sorted(set(entry.get("dependencies", [])) - set(levels)):
            findings.append(error("DEP047", location, f"'{target}' declares dependency '{name}', which is not a "
                                  "3.0 library."))

        if len(entry.get("from", [])) > 1:
            findings.append(error("DEP047", location, f"'{target}' continues more than one 2.x library; list the "
                                  "others under 'merges' with their allowed dependencies."))
        sources = [(str(m.get("library")), m) for m in entry.get("merges", [])]
        for source, merge in sources:
            label = f"merge of '{source}' into '{target}'"
            allowed = set(merge.get("allowed", []))
            for name in sorted(allowed - foundation):
                findings.append(error("DEP044", location, f"{label} allows '{name}', which is not a foundation "
                                      f"library ({', '.join(sorted(foundation))}); a merge may drag nothing else in."))
            dropped: dict[str, str] = {}
            for drop in merge.get("drops", []):
                if not drop.get("library") or not drop.get("reason"):
                    findings.append(error("DEP047", location, f"{label}: every drop needs a 'library' and a 'reason'."))
                    continue
                dropped[str(drop["library"])] = str(drop["reason"])
            if source not in graph:
                continue
            for name in sorted(dropped):
                if name not in graph[source].depends_on:
                    findings.append(warning("DEP046", location, f"{label} drops '{name}', which '{source}' no "
                                            "longer links. Delete the drop."))
            for dependency in graph[source].depends_on:
                three = mapping.get(dependency)
                if three is None or three == target or three in existing or dependency in dropped:
                    continue
                if three in allowed and three in foundation:
                    continue
                kind = "the foundation" if three in foundation else "outside the foundation"
                findings.append(error("DEP043", graph[source].cmake_path, f"{label} adds '{three}' (via "
                                      f"'{dependency}', {kind}), which '{target}' does not have and the merge does "
                                      "not allow. A merge may add only the foundation dependencies it lists."))

    # (3) dependencies point to lower levels of the 3.0 layout
    exceptions: dict[tuple[str, str], dict[str, Any]] = {}
    for entry in layout.get("level_exceptions", []):
        key = (str(entry.get("from")), str(entry.get("to")))
        if not entry.get("reason") or key[0] not in levels or key[1] not in levels:
            findings.append(error("DEP047", location, f"level exception {entry!r} needs 3.0 libraries 'from' and "
                                  "'to' and a 'reason'."))
            continue
        exceptions[key] = entry
    seen: set[tuple[str, str]] = set()
    for name, library in sorted(graph.items()):
        here = mapping.get(name)
        if here not in levels:
            continue
        for dependency in library.depends_on:
            there = mapping.get(dependency)
            if there not in levels or there == here:
                continue
            if levels[there] < levels[here]:
                continue
            seen.add((here, there))
            if (here, there) in exceptions:
                continue
            relation = "its own level" if levels[there] == levels[here] else "a higher level"
            findings.append(error("DEP045", library.cmake_path, f"'{name}' -> '{dependency}' becomes '{here}' "
                                  f"(level {levels[here]}) -> '{there}' (level {levels[there]}), which is in "
                                  f"{relation} of the 3.0 layout."))
    for key in sorted(set(exceptions) - seen):
        findings.append(warning("DEP046", location, f"level exception '{key[0]}' -> '{key[1]}' is no longer "
                                "needed. Delete it."))
    return findings


def render_layout(graph: dict[str, Library], policy: dict[str, Any]) -> str:
    layout = policy.get("layout_3_0", {})
    entries = sorted(layout.get("libraries", []), key=lambda e: (e.get("level", 0), e.get("name", "")))
    lines = [f"3.0 layout ({len(entries)} libraries)", ""]
    for entry in entries:
        sources = list(entry.get("from", [])) + [m.get("library", "") for m in entry.get("merges", [])]
        parts = [p.get("from", "") for p in entry.get("parts", [])]
        text = ", ".join(sources) if sources else "new"
        if parts:
            text += "; parts of " + ", ".join(parts)
        lines.append(f"  {entry.get('level', '?'):>2}  {entry.get('name', ''):13} <- {text}")
    return "\n".join(lines)


# --------------------------------------------------------------------------------------------------------
# Reporting
# --------------------------------------------------------------------------------------------------------


def graph_as_dict(graph: dict[str, Library], index: dict[str, int], layer_names: list[str]) -> dict[str, Any]:
    return {
        "layers": layer_names,
        "libraries": {
            name: {
                "directory": library.directory,
                "layer": layer_names[index[name]] if name in index else None,
                "depends_on": library.depends_on,
                "external": library.external,
                "unresolved_variables": library.unresolved,
            }
            for name, library in sorted(graph.items())
        },
    }


def render_dot(graph: dict[str, Library], index: dict[str, int], layer_names: list[str]) -> str:
    lines = ["digraph mne_cpp_libraries {", '  rankdir=BT;', '  node [shape=box, fontname="sans"];']
    for position, layer in enumerate(layer_names):
        members = sorted(name for name in graph if index.get(name) == position)
        if not members:
            continue
        lines.append(f"  subgraph cluster_{position} {{")
        lines.append(f'    label="{layer}";')
        for member in members:
            lines.append(f'    "{member}";')
        lines.append("  }")
    for name, library in sorted(graph.items()):
        for dependency in library.depends_on:
            lines.append(f'  "{name}" -> "{dependency}";')
    lines.append("}")
    return "\n".join(lines)


def render_text(graph: dict[str, Library], index: dict[str, int], layer_names: list[str]) -> str:
    lines = ["Library dependency architecture", ""]
    for position, layer in enumerate(layer_names):
        members = sorted(name for name in graph if index.get(name) == position)
        lines.append(f"  {position}. {layer}")
        for member in members:
            deps = graph[member].depends_on
            suffix = f"  <- {', '.join(deps)}" if deps else ""
            lines.append(f"       {member}{suffix}")
        lines.append("")
    unassigned = sorted(name for name in graph if name not in index)
    if unassigned:
        lines.append("  unassigned: " + ", ".join(unassigned))
        lines.append("")
    edges = sum(len(library.depends_on) for library in graph.values())
    lines.append(f"  {len(graph)} libraries, {edges} internal edges")
    return "\n".join(lines)


# --------------------------------------------------------------------------------------------------------
# Entry point
# --------------------------------------------------------------------------------------------------------


def load_policy(path: Path) -> dict[str, Any]:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        print(f"error: policy file not found: {path}", file=sys.stderr)
        raise SystemExit(2)
    except json.JSONDecodeError as exc:
        print(f"error: policy file is not valid JSON: {path}: {exc}", file=sys.stderr)
        raise SystemExit(2)


def run(args: argparse.Namespace) -> int:
    libraries_dir = Path(args.libraries).resolve()
    if not libraries_dir.is_dir():
        print(f"error: no such directory: {libraries_dir}", file=sys.stderr)
        return 2

    policy = load_policy(Path(args.policy).resolve())
    graph = build_graph(libraries_dir, policy.get("variable_prefixes", {}))

    index, layer_names, findings = layer_index(policy)
    findings += check_layer_assignment(graph, index, policy)

    exception_findings, exempt = check_exceptions(graph, policy, _datetime.date.today())
    findings += exception_findings
    findings += check_edges(graph, index, layer_names, policy, exempt)
    findings += check_external(graph, policy)
    findings += check_layout(graph, policy)

    errors = [f for f in findings if f.severity == "error"]

    if args.format == "json":
        payload = graph_as_dict(graph, index, layer_names)
        payload["findings"] = [f.as_dict() for f in findings]
        payload["layout_3_0"] = {name: mapping for name, mapping in sorted(layout_mapping(policy).items())}
        print(json.dumps(payload, indent=2, sort_keys=True))
        return 1 if (errors and args.check) else 0

    if args.format == "dot":
        print(render_dot(graph, index, layer_names))
        return 1 if (errors and args.check) else 0

    print(render_text(graph, index, layer_names))
    print()
    if policy.get("layout_3_0"):
        print(render_layout(graph, policy))
        print()

    if findings:
        for finding in sorted(findings, key=lambda f: (f.severity != "error", f.code, f.location)):
            print(finding.render())
            print()
        warnings = len(findings) - len(errors)
        print(f"{len(errors)} violation(s), {warnings} warning(s)")
    else:
        print("OK: the graph matches the declared architecture.")

    return 1 if (errors and args.check) else 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Audit the MNE-CPP library dependency architecture.")
    parser.add_argument("--libraries", default=str(LIBRARIES_DIR), help="path to src/libs/mne")
    parser.add_argument("--policy", default=str(POLICY_FILE), help="path to the architecture policy")
    parser.add_argument(
        "--format", choices=("text", "json", "dot"), default="text", help="output format (default: %(default)s)"
    )
    parser.add_argument(
        "--check", action="store_true", help="exit non-zero when the graph violates the policy"
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    return run(build_parser().parse_args(argv))


if __name__ == "__main__":
    raise SystemExit(main())
