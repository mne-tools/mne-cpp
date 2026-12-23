#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Access headers and include style of the libraries and their consumers (T11.1, T11.2, T11.4).
"""Check the access headers and the include style of ``src/libs/mne`` and of its consumers.

Every library is a directory under ``src/libs/mne`` whose ``CMakeLists.txt`` calls
``project()``; nested libraries such as ``acq/fiff`` count separately, and a file belongs
to the deepest library that contains it. The access header of a library is named after
the library without its ``mne_`` prefix: ``<mne/inv/inv.h>`` for ``mne_inv``,
``<mne/acq/fiff/acq_fiff.h>`` for ``mne_acq_fiff``, ``<mne/viz/backends/qt/viz_qt.h>``
for ``mne_viz_qt``. A library's public headers are the headers its
``CMakeLists.txt`` installs (the list that ``install(FILES ...)`` receives, usually
``foreach(_header ${HEADERS})``), read as text like ``audit_dependencies.py`` does.

Rules
-----
``completeness``  The access header ``<mne/<lib>/<lib>.h>`` includes every public header
                  of its library and nothing else of it: no missing public header, no
                  private header (``*_p.h``, ``detail/``, ``backends/``) and no header the
                  library does not install; the access header itself is installed. Enforced for the libraries in the policy's
                  ``enforced`` list, whose access headers are generated: an enforced
                  access header that differs from what ``--fix`` generates is stale and
                  fails too. Libraries outside the list are reported, not enforced; with
                  ``require_every_library`` in the policy, a library outside the list
                  fails.
``access``        No library includes the access header of another library
                  (``#include <mne/io/io.h>`` in ``src/libs/mne/inv`` fails). Headers
                  at the access-header path that are not access headers today (the facade
                  classes ``Fiff``, ``MNE``, ``Fwd``) are listed in ``not_access_headers``.
``style``         Across library boundaries ``#include <mne/<lib>/file.h>``; within a
                  library ``#include "file.h"`` relative to the including file, and
                  ``<mne/<lib>/...>`` only where a quoted include would need ``../``.
``relative``      No relative include (a path with a ``..`` component).
``eigen``         Count each installed library header with a direct Eigen include or qualified
                  name once, ignoring comments. The 3.0 SDK target is zero (D73).
``eigen_impl``    Count non-public source files using Eigen directly outside the math backend.
``interop``       No consumer adapters; the private math bridge is confined to the math implementation.
``consumer``      Examples, tools and applications (the policy's ``consumers.areas``,
                  ``src/examples``, ``src/tools``, ``src/apps``) include one access header
                  per library they use, like ``import mne``: ``#include <mne/core/core.h>``,
                  not ``#include <mne/core/raw.h>``. A specific header the access header
                  covers is a finding; a header it leaves out (private, optional or not
                  installed) is not. A file listed in ``consumers.single_class_exceptions``
                  may keep one specific header per library of
                  ``consumers.single_class_libraries`` (an application file that needs a
                  single ``viz`` class); an exception that no longer applies fails. Tests
                  are not checked: they name the unit they test.
``toolkit``       A toolkit that a backend of ``mne_viz`` wraps is used only through that
                  backend, as Qt is used through the ``viz_qt`` hosts: outside
                  ``src/libs/mne/viz/backends/sdl`` no source under ``src`` includes
                  ``<SDL3/...>`` and no ``CMakeLists.txt`` or ``*.cmake`` calls
                  ``find_package(SDL3)`` or links ``SDL3::SDL3``; applications, examples
                  and SDK consumers link ``mne_viz_sdl`` only. The installed (public) headers
                  of the backend itself include no ``<SDL3/...>`` and name no SDL type or
                  function outside comments (``SDL_...``), so SDL3 stays a private dependency
                  of ``mne_viz_sdl`` (D65). ``TOOLKITS`` lists the
                  exceptions (the backend's white-box test); one whose directory exists but
                  no longer uses the toolkit fails. The other way round, nothing on the SDL
                  side mentions Qt (``TOOLKIT_FREE_ZONES``): the sources of
                  ``src/libs/mne/viz/backends/sdl``, the shader generator and tool builder of
                  ``scripts/viz`` and their CI workflow build and regenerate without Qt (D44).
                  No finding is allowed.

The counts of ``access``, ``style``, ``relative``, ``eigen``, ``eigen_impl`` and ``interop`` may not exceed the
policy's ``ceilings`` (today's values), so they can only fall; the ``consumer`` count per
area may not exceed ``consumers.ceilings``.

Usage
-----
    python3 scripts/quality/check_headers.py                   # check, exit 1 on a violation
    python3 scripts/quality/check_headers.py --verbose         # also list every finding
    python3 scripts/quality/check_headers.py --fix             # regenerate the enforced access headers
    python3 scripts/quality/check_headers.py --json report.json
    python3 scripts/quality/check_headers.py --print-ceilings  # ceilings equal to today's counts

Exit codes
----------
    0   no violation (or ``--fix`` repaired every completeness finding)
    1   at least one violation
"""

from __future__ import annotations

import argparse
import datetime as _datetime
import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from audit_dependencies import collect_variables, expand, strip_cmake_comments  # noqa: E402
from scripts.license_headers.core import current_author  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
POLICY_FILE = Path(__file__).resolve().parent / "header_policy.json"
LIBRARIES_SUBDIR = PurePosixPath("src/libs/mne")
MATH_CONSUMER_AREAS = ("src/apps", "src/examples", "src/tools", "src/tests")
SOURCE_EXTENSIONS = {".h", ".hpp", ".hh", ".inl", ".tpp", ".c", ".cc", ".cpp", ".cxx", ".mm"}
HEADER_EXTENSIONS = {".h", ".hpp", ".hh"}
RATCHETED_RULES = ("access", "style", "relative", "eigen", "eigen_impl", "interop")
CONSUMER_RULE = "consumer"
TOOLKIT_RULE = "toolkit"
SEPARATOR = "//" + "=" * 109

_PROJECT_RE = re.compile(r"^[ \t]*project\s*\(\s*([A-Za-z0-9_.+-]+)", re.MULTILINE | re.IGNORECASE)
_FOREACH_RE = re.compile(
    r"\bforeach\s*\(\s*([A-Za-z_]\w*)\s+([^)]*)\)(.*?)\bendforeach\s*\(\s*\)", re.DOTALL | re.IGNORECASE
)
_INSTALL_FILES_RE = re.compile(r"\binstall\s*\(\s*FILES\s+(.*?)\)", re.DOTALL | re.IGNORECASE)
_INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.MULTILINE)
_GUARD_RE = re.compile(r"^[ \t]*#[ \t]*ifndef[ \t]+(\w+)[ \t]*\n[ \t]*#[ \t]*define[ \t]+\1\b", re.MULTILINE)


@dataclass(frozen=True)
class Toolkit:
    """A toolkit that only its backend library may use: includes and CMake usage outside the backend fail."""

    name: str
    library: str
    backend: str  # repository-relative directory of the backend, posix
    include_prefix: str
    cmake_patterns: tuple[re.Pattern[str], ...]
    exceptions: dict[str, str]  # repository-relative directory -> reason
    name_pattern: re.Pattern[str] | None = None  # a type or function of the toolkit, banned in the public headers


TOOLKITS = (
    Toolkit(
        name="SDL3",
        library="mne_viz_sdl",
        backend="src/libs/mne/viz/backends/sdl",
        include_prefix="SDL3/",
        cmake_patterns=(re.compile(r"\bSDL3::SDL3\b"), re.compile(r"\bfind_package\s*\(\s*SDL3\b", re.IGNORECASE)),
        exceptions={
            "src/tests/test_viz_sdl": "the white-box test of mne_viz_sdl pushes SDL events into SDLHost",
        },
        name_pattern=re.compile(r"\bSDL_\w+"),
    ),
)


@dataclass(frozen=True)
class ToolkitFreeZone:
    """Files that must not mention a toolkit at all, not even in comments: the side of the other backend."""

    name: str
    paths: tuple[str, ...]  # repository-relative files or directories, posix
    pattern: re.Pattern[str]
    reason: str


TOOLKIT_FREE_ZONES = (
    ToolkitFreeZone(
        name="Qt",
        paths=(
            "src/libs/mne/viz/backends/sdl",
            "scripts/viz/generate_sdl_shaders.py",
            "scripts/viz/build_shader_tools.sh",
            "scripts/viz/shader_tools.json",
            ".github/workflows/_reusable-sdl-shaders.yml",
        ),
        # Qt, Qt6, QtGui, QRhi, QWidget, QT_..., qsb, qt_add_shaders, qt::
        pattern=re.compile(r"\bQt\w*|\bQ[A-Z][a-z]\w*|\bQT_\w*|\bqsb\b|\bqt_\w+|\bqt::"),
        reason="the SDL backend, its shader generator and its CI workflow build and regenerate without Qt (D44)",
    ),
)


# --------------------------------------------------------------------------------------------------------
# Libraries and their public headers
# --------------------------------------------------------------------------------------------------------


@dataclass
class Library:
    name: str
    directory: str  # relative to src/libs/mne, posix
    public: list[str] = field(default_factory=list)  # relative to the library directory

    @property
    def include_prefix(self) -> str:
        return f"mne/{self.directory}"

    @property
    def stem(self) -> str:
        """The library name without its ``mne_`` prefix: ``acq_fiff`` for ``mne_acq_fiff``."""
        return self.name[len("mne_"):] if self.name.startswith("mne_") else self.name

    @property
    def access_header(self) -> str:
        return f"{self.stem}.h"


def is_private(relative: str) -> bool:
    """``*_p.h``, ``detail/`` and ``backends/`` are implementation, never API."""
    path = PurePosixPath(relative)
    return path.stem.endswith("_p") or "detail" in path.parts[:-1] or "backends" in path.parts[:-1]


def _strip_source_dir(token: str) -> str:
    for prefix in ("${CMAKE_CURRENT_SOURCE_DIR}/", "${CMAKE_CURRENT_LIST_DIR}/", "${PROJECT_SOURCE_DIR}/"):
        if token.startswith(prefix):
            return token[len(prefix):]
    return token


def installed_headers(text: str) -> list[str]:
    """The header paths a CMakeLists.txt passes to ``install(FILES ...)``, relative to its directory."""
    variables = collect_variables(text)
    headers: list[str] = []

    def add(token: str) -> None:
        token = _strip_source_dir(token)
        if PurePosixPath(token).suffix in HEADER_EXTENSIONS and "${" not in token and token not in headers:
            headers.append(token)

    loop_spans: list[tuple[int, int]] = []
    for match in _FOREACH_RE.finditer(text):
        loop_var, items, body = match.groups()
        install = _INSTALL_FILES_RE.search(body)
        if install is None or f"${{{loop_var}}}" not in install.group(1) or "include" not in install.group(1):
            continue
        loop_spans.append(match.span())
        values, _ = expand([t.strip('"') for t in items.split()], variables)
        for value in values:
            add(value)

    for match in _INSTALL_FILES_RE.finditer(text):
        if any(start <= match.start() < end for start, end in loop_spans):
            continue
        body = match.group(1)
        if "DESTINATION" not in body or not re.search(r"DESTINATION\s+\"?include", body):
            continue
        files = body.split("DESTINATION")[0]
        values, _ = expand([t.strip('"') for t in files.split()], variables)
        for value in values:
            add(value)
    return sorted(headers)


def discover_libraries(libraries_dir: Path) -> dict[str, Library]:
    """Every library under ``libraries_dir``, keyed by its directory relative to it."""
    libraries: dict[str, Library] = {}
    for cmake in sorted(libraries_dir.rglob("CMakeLists.txt")):
        if cmake.parent == libraries_dir:
            continue
        text = strip_cmake_comments(cmake.read_text(encoding="utf-8"))
        match = _PROJECT_RE.search(text)
        if match is None:
            continue
        directory = cmake.parent.relative_to(libraries_dir).as_posix()
        libraries[directory] = Library(match.group(1), directory, installed_headers(text))
    return libraries


def owner_of(relative: str, directories: list[str]) -> str | None:
    """The deepest library directory that contains ``relative`` (both relative to src/libs/mne)."""
    best: str | None = None
    for directory in directories:
        if relative == directory or relative.startswith(directory + "/"):
            if best is None or len(directory) > len(best):
                best = directory
    return best


# --------------------------------------------------------------------------------------------------------
# Findings
# --------------------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Finding:
    rule: str
    library: str
    location: str
    message: str

    def render(self) -> str:
        return f"{self.rule:12} {self.location}: {self.message}"

    def as_dict(self) -> dict[str, str]:
        return {"rule": self.rule, "library": self.library, "location": self.location, "message": self.message}


def _normalise(path: PurePosixPath) -> PurePosixPath | None:
    parts: list[str] = []
    for part in path.parts:
        if part == "..":
            if not parts:
                return None
            parts.pop()
        elif part != ".":
            parts.append(part)
    return PurePosixPath(*parts) if parts else None


def access_headers(libraries: dict[str, Library], libraries_dir: Path, policy: dict[str, Any]) -> dict[str, str]:
    """Path (relative to src/libs/mne) -> library name, for the access headers that exist and are access headers."""
    not_access = {k for k in policy.get("not_access_headers", {}) if not k.startswith("$")}
    result: dict[str, str] = {}
    for directory, library in libraries.items():
        path = f"{directory}/{library.access_header}"
        if library.name in not_access or not (libraries_dir / path).is_file():
            continue
        result[path] = library.name
    return result


def scan_includes(
    repo_root: Path, libraries: dict[str, Library], policy: dict[str, Any]
) -> list[Finding]:
    """Findings of the rules ``access``, ``style`` and ``relative`` over every source file."""
    libraries_dir = repo_root / LIBRARIES_SUBDIR
    directories = sorted(libraries)
    access = access_headers(libraries, libraries_dir, policy)
    findings: list[Finding] = []

    for path in sorted(libraries_dir.rglob("*")):
        if path.suffix not in SOURCE_EXTENSIONS or not path.is_file():
            continue
        relative = path.relative_to(libraries_dir).as_posix()
        own = owner_of(relative, directories)
        if own is None:
            continue
        own_name = libraries[own].name
        location = f"{LIBRARIES_SUBDIR}/{relative}"
        file_dir = PurePosixPath(relative).parent
        text = path.read_text(encoding="utf-8", errors="replace")

        for match in _INCLUDE_RE.finditer(text):
            delimiter, target = match.groups()
            line = text.count("\n", 0, match.start()) + 1
            where = f"{location}:{line}"
            spelled = f"<{target}>" if delimiter == "<" else f'"{target}"'

            if ".." in PurePosixPath(target).parts:
                findings.append(Finding("relative", own_name, where, f"relative include {spelled}"))
                continue

            if delimiter == "<":
                if not target.startswith("mne/"):
                    continue
                resolved = PurePosixPath(target[len("mne/"):]).as_posix()
                quoted_ok = False
                via_root = False
            else:
                candidate = _normalise(file_dir / target)
                if candidate is not None and (libraries_dir / candidate.as_posix()).is_file():
                    resolved = candidate.as_posix()
                    quoted_ok = True
                    via_root = False
                elif target.startswith("mne/") and (libraries_dir / target[len("mne/"):]).is_file():
                    resolved = target[len("mne/"):]
                    quoted_ok = False
                    via_root = True
                else:
                    continue  # generated or third-party header

            target_owner = owner_of(resolved, directories)
            if target_owner is None:
                continue

            if target_owner != own:
                other = libraries[target_owner].name
                if delimiter == '"':
                    findings.append(Finding(
                        "style", own_name, where,
                        f"{spelled} includes {other} across a library boundary; write <mne/{resolved}>"))
                elif resolved in access:
                    findings.append(Finding(
                        "access", own_name, where,
                        f"{spelled} is the access header of {other}; include the headers this file uses"))
                continue

            if via_root:
                findings.append(Finding(
                    "style", own_name, where, f'{spelled} is in the same library; write "<path relative to this file>"'))
            elif delimiter == "<" and not quoted_ok:
                inside = PurePosixPath(resolved)
                if file_dir in inside.parents:
                    short = inside.relative_to(file_dir).as_posix()
                    findings.append(Finding(
                        "style", own_name, where, f'{spelled} is in the same library; write "{short}"'))
    return findings


def _consumer_policy(policy: dict[str, Any]) -> dict[str, Any]:
    consumers = policy.get("consumers", {})
    return {
        "areas": list(consumers.get("areas", [])),
        "ceilings": {k: int(v) for k, v in consumers.get("ceilings", {}).items() if not k.startswith("$")},
        "single_class_libraries": set(consumers.get("single_class_libraries", [])),
        "single_class_exceptions": {
            k: v for k, v in consumers.get("single_class_exceptions", {}).items() if not k.startswith("$")
        },
    }


def scan_consumers(
    repo_root: Path, libraries: dict[str, Library], policy: dict[str, Any]
) -> tuple[list[Finding], list[str]]:
    """Findings of the rule ``consumer`` (library = area) and the problems of its exception list."""
    libraries_dir = repo_root / LIBRARIES_SUBDIR
    directories = sorted(libraries)
    optional = {k: set(v) for k, v in policy.get("optional", {}).items() if not k.startswith("$")}
    rules = _consumer_policy(policy)
    exceptions = rules["single_class_exceptions"]
    findings: list[Finding] = []
    problems: list[str] = []
    used_exceptions: set[str] = set()

    for area in rules["areas"]:
        area_dir = repo_root / area
        if not area_dir.is_dir():
            problems.append(f"consumers: area {area} does not exist")
            continue
        for path in sorted(area_dir.rglob("*")):
            if path.suffix not in SOURCE_EXTENSIONS or not path.is_file():
                continue
            location = path.relative_to(repo_root).as_posix()
            text = path.read_text(encoding="utf-8", errors="replace")
            specific: list[tuple[str, str, str]] = []  # (library, where, include)
            for match in _INCLUDE_RE.finditer(text):
                target = match.group(2)
                if not target.startswith("mne/") or ".." in PurePosixPath(target).parts:
                    continue
                resolved = target[len("mne/"):]
                owner = owner_of(resolved, directories)
                if owner is None:
                    continue
                library = libraries[owner]
                inside = resolved[len(owner) + 1:]
                if (
                    inside == library.access_header
                    or inside not in library.public
                    or is_private(inside)
                    or inside in optional.get(library.name, set())
                ):
                    continue
                line = text.count("\n", 0, match.start()) + 1
                specific.append((library.name, f"{location}:{line}", target))

            allowed: set[int] = set()
            if location in exceptions:
                per_library: dict[str, list[int]] = {}
                for index, (name, _, _) in enumerate(specific):
                    if name in rules["single_class_libraries"]:
                        per_library.setdefault(name, []).append(index)
                for indices in per_library.values():
                    if len(indices) == 1:
                        allowed.add(indices[0])
                if allowed:
                    used_exceptions.add(location)
            for index, (name, where, target) in enumerate(specific):
                if index in allowed:
                    continue
                access = next(f"mne/{d}/{lib.access_header}" for d, lib in libraries.items() if lib.name == name)
                findings.append(Finding(
                    CONSUMER_RULE, area, where,
                    f"<{target}> is covered by the access header of {name}; write <{access}>"))

    for location in sorted(set(exceptions) - used_exceptions):
        problems.append(
            f"consumers: the exception for {location} no longer applies (no single specific header of "
            f"{', '.join(sorted(rules['single_class_libraries'])) or 'a listed library'}); remove it")
    return findings, problems


def check_completeness(
    libraries: dict[str, Library], libraries_dir: Path, policy: dict[str, Any]
) -> tuple[list[Finding], dict[str, dict[str, Any]]]:
    """Completeness findings of every library and a status summary per library."""
    enforced = set(policy.get("enforced", []))
    not_access = {k: v for k, v in policy.get("not_access_headers", {}).items() if not k.startswith("$")}
    optional_all = {k: v for k, v in policy.get("optional", {}).items() if not k.startswith("$")}
    findings: list[Finding] = []
    status: dict[str, dict[str, Any]] = {}

    for directory, library in sorted(libraries.items(), key=lambda item: item[1].name):
        access_rel = library.access_header
        access_path = libraries_dir / directory / access_rel
        location = f"{LIBRARIES_SUBDIR}/{directory}/{access_rel}"
        optional = set(optional_all.get(library.name, {}))
        expected = [h for h in library.public if h != access_rel and not is_private(h) and h not in optional]
        entry: dict[str, Any] = {"enforced": library.name in enforced, "public_headers": len(expected)}
        status[library.name] = entry

        if library.name in not_access:
            entry["state"] = "not an access header"
            entry["reason"] = not_access[library.name]
            continue
        if not access_path.is_file():
            entry["state"] = "absent"
            if library.name in enforced:
                findings.append(Finding("completeness", library.name, location, "access header is missing"))
            continue

        included: list[str] = []
        problems: list[str] = []
        text = access_path.read_text(encoding="utf-8", errors="replace")
        for match in _INCLUDE_RE.finditer(text):
            delimiter, target = match.groups()
            if delimiter == "<":
                prefix = library.include_prefix + "/"
                if not target.startswith(prefix):
                    continue
                relative = target[len(prefix):]
            else:
                normalised = _normalise(PurePosixPath(target))
                if normalised is None:
                    continue
                relative = normalised.as_posix()
            included.append(relative)
            if is_private(relative):
                problems.append(f"includes the private header {relative}")
            elif relative not in library.public:
                problems.append(f"includes {relative}, which {library.name} does not install")

        if access_rel not in library.public:
            problems.append(f"is not installed: add {access_rel} to the headers {library.name} installs")
        missing = [h for h in expected if h not in included]
        problems += [f"misses the public header {h}" for h in missing]
        entry["state"] = "complete" if not problems else "incomplete"
        entry["missing"] = len(missing)
        if not problems and library.name in enforced:
            if text != generate_access_header(library, libraries_dir, policy):
                entry["state"] = "stale"
                problems.append("is stale: it differs from the generated access header (run --fix)")
        if library.name in enforced:
            findings += [Finding("completeness", library.name, location, p) for p in problems]
    return findings, status


# --------------------------------------------------------------------------------------------------------
# Generation
# --------------------------------------------------------------------------------------------------------


def generate_access_header(library: Library, libraries_dir: Path, policy: dict[str, Any]) -> str:
    """The access header of ``library``: its public headers, sorted, grouped by subdirectory."""
    optional = set(policy.get("optional", {}).get(library.name, {}))
    access_rel = library.access_header
    headers = [h for h in library.public if h != access_rel and not is_private(h) and h not in optional]
    path = libraries_dir / library.directory / access_rel
    existing = path.read_text(encoding="utf-8") if path.is_file() else ""

    stem = library.stem
    end = existing.find("*/")
    if existing.startswith(SEPARATOR) and "@file" in existing[: end if end >= 0 else 0]:
        block = existing[: end + 2]
    else:
        today = _datetime.date.today()
        name, email = current_author(path.parent)
        block = "\n".join([
            SEPARATOR,
            "/**",
            " * SPDX-License-Identifier: BSD-3-Clause",
            f" * Copyright (c) {today.year} MNE-CPP Authors",
            " *",
            f" * @file     {access_rel}",
            f" * @author   {name} <{email}>",
            " * @since    3.0.0",
            f" * @date     {today.strftime('%B %Y')}",
            f" * @brief    Access header of {library.name}: includes its complete public API.",
            " */",
        ])
    guard_match = _GUARD_RE.search(existing)
    guard = guard_match.group(1) if guard_match else f"{stem.upper()}_{stem.upper()}_H"

    groups: dict[str, list[str]] = {}
    for header in headers:
        groups.setdefault(PurePosixPath(header).parent.as_posix(), []).append(header)
    ordered = sorted(groups, key=lambda d: (d != ".", d))

    lines = [block, "", f"#ifndef {guard}", f"#define {guard}", "", SEPARATOR, "// INCLUDES", SEPARATOR, ""]
    for position, directory in enumerate(ordered):
        if position:
            lines.append("")
        lines += [f'#include "{h}"' for h in sorted(groups[directory])]
    lines += ["", f"#endif // {guard}", ""]
    return "\n".join(lines)


# --------------------------------------------------------------------------------------------------------
# Ceilings and report
# --------------------------------------------------------------------------------------------------------


def count_by_rule(findings: list[Finding]) -> dict[str, dict[str, int]]:
    counts: dict[str, dict[str, int]] = {rule: {} for rule in RATCHETED_RULES}
    for finding in findings:
        if finding.rule in counts:
            counts[finding.rule][finding.library] = counts[finding.rule].get(finding.library, 0) + 1
    return {rule: dict(sorted(values.items())) for rule, values in counts.items()}


def check_ceilings(counts: dict[str, dict[str, int]], policy: dict[str, Any]) -> tuple[list[str], list[str]]:
    """Failures above a ceiling, and notes where a ceiling can be lowered."""
    ceilings = policy.get("ceilings", {})
    failures: list[str] = []
    notes: list[str] = []
    for rule in RATCHETED_RULES:
        limits = {k: v for k, v in ceilings.get(rule, {}).items() if not k.startswith("$")}
        for library in sorted(set(limits) | set(counts.get(rule, {}))):
            count = counts.get(rule, {}).get(library, 0)
            limit = int(limits.get(library, 0))
            if count > limit:
                failures.append(f"{rule}: {library} has {count}, ceiling {limit}")
            elif count < limit:
                notes.append(f"{rule}: {library} has {count}, ceiling {limit}; lower the ceiling")
    return failures, notes


def check_consumer_ceilings(counts: dict[str, int], policy: dict[str, Any]) -> tuple[list[str], list[str]]:
    """Failures above a consumer ceiling (an area without one has ceiling 0), and ceilings that can fall."""
    rules = _consumer_policy(policy)
    failures: list[str] = []
    notes: list[str] = []
    for area in sorted(set(rules["ceilings"]) | set(counts)):
        count = counts.get(area, 0)
        limit = rules["ceilings"].get(area, 0)
        if area not in rules["areas"]:
            failures.append(f"consumers: ceiling for {area}, which is not an area")
        elif count > limit:
            failures.append(f"{CONSUMER_RULE}: {area} has {count}, ceiling {limit}")
        elif count < limit:
            notes.append(f"{CONSUMER_RULE}: {area} has {count}, ceiling {limit}; lower the ceiling")
    return failures, notes


def _within(location: str, directory: str) -> bool:
    return location == directory or location.startswith(directory.rstrip("/") + "/")


_CPP_COMMENT_RE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.DOTALL)


def strip_cpp_comments(text: str) -> str:
    """``text`` without C++ comments (newlines kept, so line numbers stay); string literals stay."""
    def blank(match: re.Match[str]) -> str:
        token = match.group(0)
        return token if token.startswith('"') else re.sub(r"[^\n]", " ", token)
    return _CPP_COMMENT_RE.sub(blank, text)


def scan_math_boundary(libraries_dir: Path, libraries: dict[str, Library]) -> list[Finding]:
    """D73: count each installed header exposing Eigen once, with no adapter exceptions."""
    findings: list[Finding] = []
    name = re.compile(r"\bEigen\s*::|\b(?:using|namespace)\s+(?:namespace\s+)?Eigen\b")
    for library in libraries.values():
        for header in library.public:
            path = libraries_dir / library.directory / header
            if not path.is_file():
                continue
            code = strip_cpp_comments(path.read_text(encoding="utf-8", errors="replace"))
            location = (LIBRARIES_SUBDIR / library.directory / header).as_posix()
            includes = [m.group(2) for m in _INCLUDE_RE.finditer(code)]
            if (library.name == "mne_math" and "interop" in PurePosixPath(header).parts) or any(
                "interop" in PurePosixPath(target).parts or PurePosixPath(target).name == "eigen_bridge.h"
                for target in includes
            ):
                findings.append(Finding("interop", library.name, location, "keep math SDK headers native and backend-free"))
            if name.search(code) or any("Eigen" in PurePosixPath(target).parts for target in includes):
                findings.append(Finding("eigen", library.name, location, "move Eigen types and includes behind the SDK boundary"))
    return findings


def scan_math_consumers(repo_root: Path, libraries: dict[str, Library]) -> list[Finding]:
    """Keep backend use out of new consumers, independently of the public header budget."""
    findings: list[Finding] = []
    directories = sorted(libraries)
    for area in (LIBRARIES_SUBDIR, *map(PurePosixPath, MATH_CONSUMER_AREAS)):
        base = repo_root / area
        for path in sorted(base.rglob("*")):
            if path.suffix not in SOURCE_EXTENSIONS or not path.is_file():
                continue
            owner = area.as_posix()
            if area == LIBRARIES_SUBDIR:
                relative = path.relative_to(base).as_posix()
                directory = owner_of(relative, directories)
                if directory is None:
                    continue
                library = libraries[directory]
                if relative[len(directory) + 1:] in library.public:
                    continue  # Already covered by scan_math_boundary.
                owner = library.name
            text = path.read_text(encoding="utf-8", errors="replace")
            if not any(token in text for token in ("Eigen", "interop", "eigen_bridge", "eigen_adapters")):
                continue
            code = strip_cpp_comments(text)
            includes = [PurePosixPath(m.group(2)) for m in _INCLUDE_RE.finditer(code)]
            location = path.relative_to(repo_root).as_posix()
            if any("interop" in inc.parts or inc.name == "eigen_adapters.h" or
                   (inc.name == "eigen_bridge.h" and owner != "mne_math") for inc in includes):
                findings.append(Finding("interop", owner, location, "use native views instead of an adapter or private bridge"))
            if owner != "mne_math" and (re.search(r"\bEigen\s*::|\b(?:using|namespace)\s+(?:namespace\s+)?Eigen\b", code)
                                        or any("Eigen" in inc.parts for inc in includes)):
                findings.append(Finding("eigen_impl", owner, location, "migrate the implementation to native math types"))
    return findings


def scan_toolkit_public_headers(repo_root: Path, toolkit: Toolkit) -> list[Finding]:
    """The installed headers of the toolkit's backend that include the toolkit or name one of its types."""
    cmake = repo_root / toolkit.backend / "CMakeLists.txt"
    if not cmake.is_file():
        return []
    findings: list[Finding] = []
    for header in installed_headers(strip_cmake_comments(cmake.read_text(encoding="utf-8"))):
        path = repo_root / toolkit.backend / header
        if not path.is_file():
            continue
        location = path.relative_to(repo_root).as_posix()
        code = strip_cpp_comments(path.read_text(encoding="utf-8", errors="replace"))
        hits = [(code.count("\n", 0, m.start()) + 1, f"includes <{m.group(2)}>")
                for m in _INCLUDE_RE.finditer(code) if m.group(2).startswith(toolkit.include_prefix)]
        if toolkit.name_pattern is not None:
            hits += [(code.count("\n", 0, m.start()) + 1, f"names {m.group(0)}") for m in toolkit.name_pattern.finditer(code)]
        for line, what in sorted(hits):
            findings.append(Finding(
                TOOLKIT_RULE, toolkit.name, f"{location}:{line}",
                f"{what} in a public header of {toolkit.library}; keep {toolkit.name} private to its sources"))
    return findings


def scan_toolkits(repo_root: Path, toolkits: tuple[Toolkit, ...] = TOOLKITS) -> tuple[list[Finding], list[str]]:
    """Findings of the rule ``toolkit`` (library = toolkit) and the problems of its exception lists."""
    findings: list[Finding] = []
    problems: list[str] = []
    source_dir = repo_root / "src"
    if not source_dir.is_dir():
        return findings, problems
    files: list[Path] = []
    for directory, subdirectories, names in os.walk(source_dir):
        # The bundled third-party code (Qt, Eigen, SDL itself) is not walked
        subdirectories[:] = sorted(d for d in subdirectories if not (directory == str(source_dir) and d == "3rdparty"))
        files += [Path(directory) / name for name in names
                  if Path(name).suffix in SOURCE_EXTENSIONS or name == "CMakeLists.txt" or name.endswith(".cmake")]
    files.sort()
    for toolkit in toolkits:
        findings += scan_toolkit_public_headers(repo_root, toolkit)
        used_exceptions: set[str] = set()
        for path in files:
            location = path.relative_to(repo_root).as_posix()
            if _within(location, toolkit.backend):
                continue
            text = path.read_text(encoding="utf-8", errors="replace")
            hits: list[tuple[int, str]] = []
            if path.suffix in SOURCE_EXTENSIONS:
                for match in _INCLUDE_RE.finditer(text):
                    if match.group(2).startswith(toolkit.include_prefix):
                        hits.append((text.count("\n", 0, match.start()) + 1, f"includes <{match.group(2)}>"))
            else:
                code = strip_cmake_comments(text)
                for pattern in toolkit.cmake_patterns:
                    for match in pattern.finditer(code):
                        hits.append((code.count("\n", 0, match.start()) + 1, f"uses {match.group(0)}"))
            if not hits:
                continue
            exception = next((d for d in toolkit.exceptions if _within(location, d)), None)
            if exception is not None:
                used_exceptions.add(exception)
                continue
            for line, what in sorted(hits):
                findings.append(Finding(
                    TOOLKIT_RULE, toolkit.name, f"{location}:{line}",
                    f"{what}; use {toolkit.name} only through {toolkit.library} (its access header and target)"))
        for directory in sorted(toolkit.exceptions):
            if (repo_root / directory).is_dir() and directory not in used_exceptions:
                problems.append(f"toolkit: the {toolkit.name} exception for {directory} no longer applies; remove it")
    return findings, problems


def scan_toolkit_free_zones(repo_root: Path, zones: tuple[ToolkitFreeZone, ...] = TOOLKIT_FREE_ZONES) -> tuple[list[Finding], list[str]]:
    """Findings of the rule ``toolkit`` (library = toolkit) for mentions of a toolkit where it must not appear."""
    findings: list[Finding] = []
    problems: list[str] = []  # none so far; the paths are checked by test_check_headers.py
    for zone in zones:
        for relative in zone.paths:
            root = repo_root / relative
            if not root.exists():
                continue
            files = [root] if root.is_file() else sorted(path for path in root.rglob("*") if path.is_file())
            for path in files:
                location = path.relative_to(repo_root).as_posix()
                text = path.read_text(encoding="utf-8", errors="replace")
                for match in zone.pattern.finditer(text):
                    line = text.count("\n", 0, match.start()) + 1
                    findings.append(Finding(TOOLKIT_RULE, zone.name, f"{location}:{line}",
                                            f"mentions '{match.group(0)}': {zone.reason}"))
    return findings, problems


def build_report(repo_root: Path, policy: dict[str, Any]) -> dict[str, Any]:
    libraries_dir = repo_root / LIBRARIES_SUBDIR
    libraries = discover_libraries(libraries_dir)
    include_findings = scan_includes(repo_root, libraries, policy)
    include_findings += scan_math_boundary(libraries_dir, libraries)
    include_findings += scan_math_consumers(repo_root, libraries)
    completeness, status = check_completeness(libraries, libraries_dir, policy)
    consumer_findings, consumer_problems = scan_consumers(repo_root, libraries, policy)
    toolkit_findings, toolkit_problems = scan_toolkits(repo_root)
    zone_findings, zone_problems = scan_toolkit_free_zones(repo_root)
    toolkit_findings += zone_findings
    toolkit_problems += zone_problems
    counts = count_by_rule(include_findings)
    failures, notes = check_ceilings(counts, policy)
    consumer_counts = {area: 0 for area in _consumer_policy(policy)["areas"]}
    for finding in consumer_findings:
        consumer_counts[finding.library] = consumer_counts.get(finding.library, 0) + 1
    counts[CONSUMER_RULE] = consumer_counts
    consumer_failures, consumer_notes = check_consumer_ceilings(consumer_counts, policy)
    failures += consumer_failures + consumer_problems
    notes += consumer_notes
    counts[TOOLKIT_RULE] = {toolkit.name: 0 for toolkit in TOOLKITS} | {zone.name: 0 for zone in TOOLKIT_FREE_ZONES}
    for finding in toolkit_findings:
        counts[TOOLKIT_RULE][finding.library] = counts[TOOLKIT_RULE].get(finding.library, 0) + 1
    failures += [f"toolkit: {f.location}: {f.message}" for f in toolkit_findings] + toolkit_problems
    failures += [f"completeness: {f.library}: {f.message}" for f in completeness]
    return {
        "libraries": libraries,
        "findings": include_findings + consumer_findings + toolkit_findings + completeness,
        "access_headers": status,
        "counts": counts,
        "failures": failures,
        "notes": notes,
    }


def known_libraries_problems(libraries: dict[str, Library], policy: dict[str, Any]) -> list[str]:
    """Policy entries that name no library."""
    names = {library.name for library in libraries.values()}
    problems: list[str] = []
    mentioned = list(policy.get("enforced", []))
    if policy.get("require_every_library"):
        problems += [f"policy: {name} is not in 'enforced'; every library has a generated access header"
                     for name in sorted(names - set(mentioned))]
    for key in ("not_access_headers", "optional"):
        mentioned += [k for k in policy.get(key, {}) if not k.startswith("$")]
    for rule in RATCHETED_RULES:
        mentioned += [k for k in policy.get("ceilings", {}).get(rule, {}) if not k.startswith("$")
                      and not (rule == "eigen_impl" and k in MATH_CONSUMER_AREAS)]
    for name in sorted(set(mentioned)):
        if name not in names:
            problems.append(f"policy: '{name}' is not a library under {LIBRARIES_SUBDIR}")
    return problems


def render_text(report: dict[str, Any], verbose: bool) -> str:
    lines = ["Access headers"]
    for name, entry in sorted(report["access_headers"].items()):
        mark = "enforced" if entry["enforced"] else "reported"
        detail = entry["state"]
        if entry["state"] == "incomplete":
            detail += f", {entry['missing']} of {entry['public_headers']} public headers missing"
        lines.append(f"  {name:20} {mark:9} {detail}")
    lines.append("")
    lines.append("Include rules (count per library; consumer: per area; toolkit: per toolkit)")
    for rule in (*RATCHETED_RULES, CONSUMER_RULE, TOOLKIT_RULE):
        values = report["counts"].get(rule, {})
        total = sum(values.values())
        listed = ", ".join(f"{k} {v}" for k, v in values.items()) or "none"
        lines.append(f"  {rule:9} {total:5}  {listed}")
    if verbose:
        lines.append("")
        lines += [finding.render() for finding in report["findings"]]
    if report["notes"]:
        lines.append("")
        lines += [f"note: {note}" for note in report["notes"]]
    lines.append("")
    if report["failures"]:
        lines += [f"FAIL {failure}" for failure in report["failures"]]
        lines.append(f"{len(report['failures'])} violation(s)")
    else:
        lines.append("OK: access headers and includes follow the rules.")
    return "\n".join(lines)


def load_policy(path: Path) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check the access headers and include style of the libraries.")
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root (default: this checkout)")
    parser.add_argument("--policy", type=Path, default=POLICY_FILE, help="path to header_policy.json")
    parser.add_argument("--fix", action="store_true", help="regenerate the enforced access headers that fail")
    parser.add_argument("--verbose", action="store_true", help="list every finding")
    parser.add_argument("--json", type=Path, dest="json_path", help="write the report as JSON")
    parser.add_argument("--print-ceilings", action="store_true", help="print ceilings equal to today's counts")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    policy = load_policy(args.policy)
    libraries_dir = root / LIBRARIES_SUBDIR
    report = build_report(root, policy)

    if args.fix:
        to_fix = sorted({f.library for f in report["findings"] if f.rule == "completeness"})
        by_name = {library.name: library for library in report["libraries"].values()}
        for name in to_fix:
            library = by_name[name]
            path = libraries_dir / library.directory / library.access_header
            try:
                header = generate_access_header(library, libraries_dir, policy)
            except ValueError as exc:
                print(f"Cannot generate {path}: {exc}", file=sys.stderr)
                return 1
            path.write_text(header, encoding="utf-8")
            print(f"regenerated {LIBRARIES_SUBDIR}/{library.directory}/{library.access_header}")
        report = build_report(root, policy)

    report["failures"] = known_libraries_problems(report["libraries"], policy) + report["failures"]

    if args.print_ceilings:
        print(json.dumps({rule: report["counts"][rule] for rule in (*RATCHETED_RULES, CONSUMER_RULE)}, indent=2))
        return 0

    if args.json_path:
        payload = {
            "access_headers": report["access_headers"],
            "counts": report["counts"],
            "failures": report["failures"],
            "findings": [f.as_dict() for f in report["findings"]],
        }
        args.json_path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    print(render_text(report, args.verbose))
    return 1 if report["failures"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
