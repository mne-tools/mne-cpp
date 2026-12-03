#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Report the library classes that no tool, application or example reaches (D31, T13.10).
"""Classes of the libraries that no tool, application or example reaches (D31, T13.10).

Every class is used by a tool, an application or an example, or by library code that is (D31). Code that nothing
reaches is deleted if it has no value of its own, otherwise made reachable. This report finds it.

Roots are the sources under ``src/tools``, ``src/apps`` (with the MNE Scan plugins and the other application
plugins) and ``src/examples``. Tests are not roots: a class only a test uses is not reached.

Include graphs are too coarse (umbrella headers include everything), so reachability is name-based and computed
to a fixed point over the namespace-scope declarations of ``src/libs`` (see ``cpp_declarations.py``):

* every identifier of a reached file or declaration (comments and string literals stripped) reaches the
  declarations with that name: a class reaches its definition in its header; a function, variable or alias reaches
  its declarations and definitions. Names with internal linkage (anonymous namespace, ``static`` or a class defined
  in a ``.cpp``) are only reached from their own file;
* an out-of-line member definition (``Foo::bar`` in any library source) is reached when its class is reached and
  its name is used by reached code; constructors, destructors, operators, ``virtual``/``override`` members, Qt
  slots and ``Q_INVOKABLE`` members are reached with their class. A class body naming its own members does not
  count as a use. The member functions of reached classes that nothing calls are reported for information;
* a reached declaration reaches its file: the file's unnamed declarations (``using namespace``, unnamed enums,
  preprocessor directives) and, for a class, the sources next to its header with the same stem;
* registration is explicit (T13.7): a backend is reached through its ``register_<name>()`` function, which a
  program calls. A library may not register itself when it is loaded, because a static link drops object files
  nothing references: a namespace-scope object in a library ``.cpp`` whose type (defined in that file) or
  initialiser registers with a registry (a library class whose name ends in one of ``registry_suffixes``, or a
  function named ``register...``), and ``Q_COREAPP_STARTUP_FUNCTION``, are violations of ``--check``.

The reachable set is an over-approximation (two declarations with the same name are one), so an unreached class
is unreached for certain, up to code that names a class only in a string.

The ratchet in ``scripts/quality/reachability_policy.json`` lists today's unreached classes with a reason;
``--check`` fails on an unreached class that is not listed, on a stale entry (the class is reached now or gone) and
on a library that registers itself when it is loaded.
``--update`` drops stale entries and never adds one.

Usage
-----
    python3 scripts/quality/audit_reachability.py                  # summary per library
    python3 scripts/quality/audit_reachability.py --markdown       # Markdown report
    python3 scripts/quality/audit_reachability.py --json           # JSON report
    python3 scripts/quality/audit_reachability.py --check          # CI: enforce the ratchet
    python3 scripts/quality/audit_reachability.py --update         # drop stale entries

Exit codes
----------
    0   report printed, ratchet met or updated
    1   an unreached class is not listed, a listed entry is stale, or a library registers itself when loaded
    2   unreadable policy
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import defaultdict, deque
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpp_declarations as decls  # noqa: E402

REPO_ROOT = decls.REPO_ROOT
POLICY_FILE = Path(__file__).resolve().parent / "reachability_policy.json"
DEFAULT_ROOTS = ("src/tools", "src/apps", "src/examples")
DEFAULT_TESTS = "src/tests"
ROOT_SUFFIXES = decls.SOURCE_SUFFIXES + (".ui",)
IMPLEMENTATION_SUFFIXES = (".cpp", ".cc", ".cxx", ".c", ".inl", ".mm")


@dataclass
class Unit:
    """One namespace-scope declaration with the identifiers it uses."""

    chunk: decls.Chunk
    identifiers: set[str]


@dataclass
class FileInfo:
    """The declarations of one library source."""

    path: Path
    units: list[Unit] = field(default_factory=list)
    unnamed: list[Unit] = field(default_factory=list)
    preprocessor: set[str] = field(default_factory=set)
    identifiers: set[str] = field(default_factory=set)


@dataclass
class Model:
    """The library declarations, indexed by name."""

    files: dict[Path, FileInfo]
    global_units: dict[str, list[Unit]]
    local_units: dict[tuple[Path, str], list[Unit]]
    self_registrations: list[tuple[Path, int, str, str]]
    classes: list[decls.ClassDecl]
    member_units: dict[tuple[str, str], list[Unit]] = field(default_factory=dict)
    members_of: dict[str, set[str]] = field(default_factory=dict)
    always_members: dict[str, set[str]] = field(default_factory=dict)

    def units_of(self, name: str) -> list[Unit]:
        """Every unit that belongs to ``name``: its declarations and, for a class, all its member definitions."""
        units = list(self.global_units.get(name, []))
        for member in sorted(self.members_of.get(name, ())):
            units.extend(self.member_units.get((name, member), []))
        return units


def identifiers(tokens: list[decls.Token]) -> set[str]:
    return {t.text for t in tokens if t.kind == "id"}


def _namespace_names(token_lists: list[list[decls.Token]]) -> set[str]:
    names: set[str] = set()
    for tokens in token_lists:
        for i, token in enumerate(tokens):
            if token.text != "namespace":
                continue
            j = i + 1
            while j < len(tokens) and (tokens[j].kind == "id" or tokens[j].text == "::"):
                if tokens[j].kind == "id":
                    names.add(tokens[j].text)
                j += 1
    return names


def _is_local(chunk: decls.Chunk, implementation: bool) -> bool:
    """Internal linkage: anonymous namespace, ``static`` at namespace scope, or a class defined in a ``.cpp``."""
    if "" in chunk.namespaces:
        return True
    if not implementation or chunk.kind == "member":
        return False
    if chunk.kind in ("class", "specialisation"):
        return True
    return bool(chunk.tokens) and chunk.tokens[0].text == "static"


SPECIAL_MARKERS = {"virtual", "override", "final", "Q_INVOKABLE", "Q_SLOT", "Q_SCRIPTABLE"}
ACCESS = {"public", "protected", "private", "signals", "Q_SIGNALS"}


def special_members(body: list[decls.Token]) -> set[str]:
    """Members a class body declares virtual, override, Q_INVOKABLE or as a Qt slot.

    They are called by a framework or through a base class, so they are reached with their class.
    """
    found: set[str] = set()
    start = next((i for i, t in enumerate(body) if t.text == "{"), None)
    if start is None:
        return found
    in_slots = False
    declaration: list[decls.Token] = []
    i = start + 1
    n = len(body)

    def finish() -> None:
        if not declaration:
            return
        texts = [t.text for t in declaration]
        if in_slots or SPECIAL_MARKERS & set(texts):
            paren = next((k for k, t in enumerate(texts) if t == "(" and (k == 0 or texts[k - 1] != "operator")), None)
            if paren is not None and paren > 0:
                name = "operator" if "operator" in texts[:paren] else texts[paren - 1]
                found.add(name)
        declaration.clear()

    while i < n:
        text = body[i].text
        if text == "}":
            break
        if text in ("slots", "Q_SLOTS") and i + 1 < n and body[i + 1].text == ":":
            declaration.clear()
            in_slots = True
            i += 2
            continue
        if text in ACCESS and i + 1 < n and body[i + 1].text == ":":
            declaration.clear()
            in_slots = False
            i += 2
            continue
        if text in ("(", "[", "{"):
            end = decls.balanced(body, i)
            declaration.extend(body[i:end] if text != "{" else body[i:i + 1])
            i = end
            if text == "{":
                finish()
            continue
        declaration.append(body[i])
        i += 1
        if text == ";":
            finish()
    return found


def build_model(libs_dir: Path, root: Path, registry_suffixes: tuple[str, ...] = ("Registry",)) -> Model:
    """Parse every library source once."""
    paths = decls.iter_sources(libs_dir)
    lexed = {path: decls.lex(decls.read_text(path)) for path in paths}
    namespace_names = _namespace_names([tokens for tokens, _ in lexed.values()])
    files: dict[Path, FileInfo] = {}
    global_units: dict[str, list[Unit]] = defaultdict(list)
    local_units: dict[tuple[Path, str], list[Unit]] = defaultdict(list)
    member_units: dict[tuple[str, str], list[Unit]] = defaultdict(list)
    members_of: dict[str, set[str]] = defaultdict(set)
    always: dict[str, set[str]] = defaultdict(set)
    classes: list[decls.ClassDecl] = []
    for path, (tokens, pp_tokens) in lexed.items():
        chunks, _ = decls.parse_chunks(path, tokens, namespace_names)
        info = FileInfo(path, preprocessor=identifiers(pp_tokens), identifiers=identifiers(tokens))
        implementation = path.suffix in IMPLEMENTATION_SUFFIXES
        for chunk in chunks:
            unit = Unit(chunk, identifiers(chunk.tokens))
            if chunk.key is None:
                info.unnamed.append(unit)
                continue
            info.units.append(unit)
            member = chunk.member
            if member is not None:
                member_units[(chunk.key, member)].append(unit)
                members_of[chunk.key].add(member)
                if member == "operator" or member in chunk.chain[:-1]:
                    always[chunk.key].add(member)
            elif _is_local(chunk, implementation):
                local_units[(path, chunk.key)].append(unit)
            else:
                global_units[chunk.key].append(unit)
            if chunk.kind == "class":
                always[chunk.key] |= special_members(chunk.tokens)
        files[path] = info
        if path.suffix in decls.HEADER_SUFFIXES:
            classes.extend(decls.classes_in_chunks(chunks, decls.relative(path, root), decls.library_of(path, libs_dir)))

    # A class body names every member it declares; that is not a use. A member name counts as used in the body only
    # when it occurs there more often than the class has out-of-line definitions of it (an inline body calls it,
    # Q_PROPERTY names it, a default argument uses it).
    local_by_name: dict[str, list[Unit]] = defaultdict(list)
    for (_, key), units in local_units.items():
        local_by_name[key].extend(units)
    for (owner, member), defined in member_units.items():
        for unit in global_units.get(owner, []) + local_by_name.get(owner, []):
            if unit.chunk.kind != "class" or member not in unit.identifiers:
                continue
            occurrences = sum(1 for t in unit.chunk.tokens if t.text == member)
            if occurrences <= len(defined):
                unit.identifiers.discard(member)

    class_names = {c.name for c in classes}
    self_registrations = find_self_registrations(files, lexed, class_names, registry_suffixes)
    return Model(files, dict(global_units), dict(local_units), self_registrations, classes, dict(member_units),
                 dict(members_of), dict(always))


def _registers(names: set[str], registries: set[str]) -> str | None:
    """The registry or registration function among ``names``, if any."""
    for name in sorted(names):
        if name in registries or name.startswith(("register", "Register")):
            return name
    return None


def find_self_registrations(files: dict[Path, FileInfo], lexed: dict[Path, tuple[list[decls.Token], list[decls.Token]]],
                            class_names: set[str], registry_suffixes: tuple[str, ...]
                            ) -> list[tuple[Path, int, str, str]]:
    """Library code that registers itself when the library is loaded: (file, line, object, what it registers with).

    A namespace-scope object of a type defined in the same implementation file whose body registers (the
    ``Registrar`` idiom), an object whose initialiser registers (``const bool registered = [] { ... }();``) and
    ``Q_COREAPP_STARTUP_FUNCTION``.
    """
    registries = {name for name in class_names if name.endswith(tuple(registry_suffixes))}
    found: list[tuple[Path, int, str, str]] = []
    for path, info in sorted(files.items()):
        if path.suffix not in IMPLEMENTATION_SUFFIXES:
            continue
        local_types = {u.chunk.key: u.identifiers - {u.chunk.key} for u in info.units if u.chunk.kind == "class"}
        for unit in info.units:
            if unit.chunk.kind != "variable":
                continue
            target = _registers(unit.identifiers - {unit.chunk.key}, registries)
            for type_name in sorted(identifiers(unit.chunk.header_tokens) & local_types.keys()):
                target = target or _registers(local_types[type_name], registries)
            if target:
                found.append((path, unit.chunk.start_line, unit.chunk.key or "-", target))
        for token in lexed[path][0]:
            if token.kind == "id" and token.text == "Q_COREAPP_STARTUP_FUNCTION":
                found.append((path, token.line, token.text, "QCoreApplication"))
    return found


def root_files(root: Path, roots: tuple[str, ...]) -> list[Path]:
    found: list[Path] = []
    for directory in roots:
        found.extend(decls.iter_sources(root / directory, ROOT_SUFFIXES))
    return found


def root_identifiers(path: Path) -> set[str]:
    text = decls.read_text(path)
    if path.suffix == ".ui":
        return set(decls.IDENTIFIER.findall(text))
    tokens, pp_tokens = decls.lex(text)
    return identifiers(tokens) | identifiers(pp_tokens)


def _describe(unit: Unit) -> str:
    chunk = unit.chunk
    return f"{chunk.path.name}:{chunk.start_line} ({chunk.kind} {chunk.key or '-'})"


Provenance = tuple[str, "str | None"]


def reach(model: Model, root_names: dict[str, str]
          ) -> tuple[dict[str, Provenance], set[Path], set[int], dict[str, Provenance]]:
    """Fixed point: the reached names, files, units (by ``id``) and names with internal linkage.

    Each reached name maps to where it was first reached from: a description and the name of the declaration that
    uses it (None for a root or an unnamed declaration).
    """
    reached_names: dict[str, Provenance] = {}
    local_names: dict[str, Provenance] = {}
    reached_files: set[Path] = set()
    reached_units: set[int] = set()
    queue: deque[tuple[str, Path | None, Provenance]] = deque((name, None, (where, None))
                                                              for name, where in root_names.items())
    siblings: dict[tuple[Path, str], list[Path]] = defaultdict(list)
    for path in model.files:
        if path.suffix in IMPLEMENTATION_SUFFIXES:
            siblings[(path.parent, path.stem)].append(path)

    def reach_unit(unit: Unit) -> None:
        if id(unit) in reached_units:
            return
        reached_units.add(id(unit))
        path = unit.chunk.path
        where = (_describe(unit), unit.chunk.key)
        queue.extend((name, path, where) for name in unit.identifiers)
        reach_file(path)

    def reach_file(path: Path) -> None:
        if path in reached_files or path not in model.files:
            return
        reached_files.add(path)
        info = model.files[path]
        queue.extend((name, path, (f"{path.name} (preprocessor)", None)) for name in info.preprocessor)
        for unit in info.unnamed:
            reach_unit(unit)

    pending: dict[str, list[str]] = defaultdict(list)
    seen: set[str] = set()

    def reach_member(owner: str, member: str) -> None:
        for unit in model.member_units.get((owner, member), []):
            reach_unit(unit)

    while queue:
        name, origin, where = queue.popleft()
        if origin is not None:
            for unit in model.local_units.get((origin, name), []):
                local_names.setdefault(name, where)
                reach_unit(unit)
        if name in seen:
            continue
        seen.add(name)
        for owner in pending.pop(name, []):
            reach_member(owner, name)
        units = model.global_units.get(name, [])
        members = model.members_of.get(name, set())
        if not units and not members:
            continue
        reached_names[name] = where
        for unit in units:
            reach_unit(unit)
            if unit.chunk.kind == "class" and unit.chunk.path.suffix in decls.HEADER_SUFFIXES:
                for sibling in siblings.get((unit.chunk.path.parent, unit.chunk.path.stem), []):
                    reach_file(sibling)
        for member in sorted(members):
            if member in seen or member in model.always_members.get(name, ()):
                reach_member(name, member)
            else:
                pending[member].append(name)
    return reached_names, reached_files, reached_units, local_names


def code_lines(units: list[Unit]) -> tuple[int, list[str]]:
    lines: set[tuple[Path, int]] = set()
    for unit in units:
        lines.update((unit.chunk.path, token.line) for token in unit.chunk.tokens)
    return len(lines), sorted({path for path, _ in lines})


def test_users(root: Path, tests_dir: str) -> dict[str, set[str]]:
    """Identifiers per test directory under ``src/tests``."""
    users: dict[str, set[str]] = defaultdict(set)
    base = root / tests_dir
    for path in decls.iter_sources(base, ROOT_SUFFIXES):
        name = path.relative_to(base).parts[0]
        users[name] |= root_identifiers(path)
    return users


def build_report(root: Path = REPO_ROOT, roots: tuple[str, ...] = DEFAULT_ROOTS, tests_dir: str = DEFAULT_TESTS,
                 registry_suffixes: tuple[str, ...] = ("Registry",)) -> dict[str, Any]:
    """The reachability report."""
    libs_dir = root / "src" / "libs"
    model = build_model(libs_dir, root, registry_suffixes)
    roots_found = root_files(root, roots)
    names: dict[str, str] = {}
    for path in roots_found:
        where = decls.relative(path, root)
        for name in root_identifiers(path):
            names.setdefault(name, where)
    reached_names, reached_files, reached_units, local_names = reach(model, names)
    tests = test_users(root, tests_dir)
    unreached_members: dict[str, list[str]] = defaultdict(list)
    for (owner, member), units in sorted(model.member_units.items()):
        if owner in reached_names and any(id(unit) not in reached_units for unit in units):
            unreached_members[owner].append(member)

    unreached = []
    seen: set[str] = set()
    for cls in sorted(model.classes, key=lambda c: (c.library, c.header, c.line)):
        if cls.name in reached_names or cls.name in seen:
            continue
        seen.add(cls.name)
        loc, files = code_lines(model.units_of(cls.name))
        unreached.append({
            "name": cls.name,
            "library": cls.library,
            "header": cls.header,
            "line": cls.line,
            "kind": cls.kind,
            "loc": loc,
            "files": [decls.relative(path, root) for path in files],
            "tests": sorted(test for test, used in tests.items() if cls.name in used),
        })
    libraries: dict[str, dict[str, int]] = defaultdict(
        lambda: {"classes": 0, "unreached": 0, "unreached_loc": 0, "unreached_members": 0})
    library_of_class = {}
    for cls in model.classes:
        libraries[cls.library]["classes"] += 1
        library_of_class.setdefault(cls.name, cls.library)
    for owner, members in unreached_members.items():
        if owner in library_of_class:
            libraries[library_of_class[owner]]["unreached_members"] += len(members)
    for entry in unreached:
        libraries[entry["library"]]["unreached"] += 1
        libraries[entry["library"]]["unreached_loc"] += entry["loc"]
    return {
        "roots": list(roots),
        "root_files": len(roots_found),
        "library_files": len(model.files),
        "reached_library_files": len(reached_files),
        "classes": len(model.classes),
        "reached_classes": len(model.classes) - len(unreached),
        "libraries": {name: libraries[name] for name in sorted(libraries)},
        "unreached": unreached,
        "reached_from": {name: reached_names[name][0]
                         for name in sorted({c.name for c in model.classes} & set(reached_names))},
        "unreached_members": unreached_members,
        "self_registrations": [{"file": decls.relative(path, root), "line": line, "name": name, "registers": target}
                               for path, line, name, target in model.self_registrations],
        "_provenance": {**local_names, **reached_names},
    }


def why(provenance: dict[str, Provenance], name: str) -> list[str]:
    """The chain of declarations through which ``name`` is reached, ending at a root."""
    chain: list[str] = []
    seen: set[str] = set()
    current: str | None = name
    while current is not None and current not in seen and current in provenance:
        seen.add(current)
        where, parent = provenance[current]
        chain.append(f"{current} <- {where}")
        current = parent
    return chain


# ----------------------------------------------------------------------------------------------------------------
# Ratchet
# ----------------------------------------------------------------------------------------------------------------


def load_policy(path: Path = POLICY_FILE) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def problems(report: dict[str, Any], policy: dict[str, Any]) -> tuple[list[str], list[dict[str, Any]]]:
    """(violations, stale entries)."""
    listed: dict[str, dict[str, Any]] = {}
    violations: list[str] = []
    for entry in policy.get("unreached", []):
        name = entry.get("name")
        if not name or not str(entry.get("reason", "")).strip():
            violations.append(f"policy entry {entry!r} needs a 'name' and a 'reason'")
            continue
        listed[name] = entry
    unreached = {e["name"]: e for e in report["unreached"]}
    for name, entry in unreached.items():
        if name not in listed:
            violations.append(f"{entry['header']}: {name} ({entry['loc']} lines) is reached from no tool, application "
                              "or example; delete it if it has no value of its own, otherwise make it reachable "
                              "(D31)")
    stale = [entry for name, entry in listed.items() if name not in unreached]
    for entry in stale:
        violations.append(f"{entry.get('header', '?')}: {entry['name']} is listed in reachability_policy.json but is "
                          "reached now or gone; delete the entry (or run --update)")
    for found in report.get("self_registrations", []):
        violations.append(f"{found['file']}:{found['line']}: {found['name']} registers with {found['registers']} when "
                          "the library is loaded, which a static link drops; offer a register_<name>() function that "
                          "programs call instead (T13.7)")
    return violations, stale


# ----------------------------------------------------------------------------------------------------------------
# Output
# ----------------------------------------------------------------------------------------------------------------


def render_text(report: dict[str, Any]) -> str:
    lines = [f"{report['reached_classes']} of {report['classes']} library classes reached from "
             f"{report['root_files']} sources under {', '.join(report['roots'])}."]
    by_library: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for entry in report["unreached"]:
        by_library[entry["library"]].append(entry)
    for library, stats in report["libraries"].items():
        if not stats["unreached"]:
            continue
        lines.append(f"{library}: {stats['unreached']} of {stats['classes']} unreached, {stats['unreached_loc']} lines")
        for entry in by_library[library]:
            tests = f"  tests: {', '.join(entry['tests'])}" if entry["tests"] else ""
            lines.append(f"    {entry['name']:<36} {entry['loc']:>5}  {entry['header']}{tests}")
    return "\n".join(lines)


def render_markdown(report: dict[str, Any]) -> str:
    total_loc = sum(e["loc"] for e in report["unreached"])
    out = [
        "# Classes no tool, application or example reaches",
        "",
        f"{report['reached_classes']} of {report['classes']} library classes are reached from the "
        f"{report['root_files']} sources under {', '.join('`' + r + '`' for r in report['roots'])}; "
        f"{len(report['unreached'])} are not ({total_loc} lines). Generated by `scripts/quality/audit_reachability.py`.",
        "",
        "Unreached members are member functions of reached classes that nothing reached calls (for information; "
        "not part of the ratchet).",
        "",
        "| Library | Classes | Unreached | Lines | Unreached members |",
        "|---|---:|---:|---:|---:|",
    ]
    for library, stats in report["libraries"].items():
        out.append(f"| `{library}` | {stats['classes']} | {stats['unreached']} | {stats['unreached_loc']} | "
                   f"{stats['unreached_members']} |")
    by_library: dict[str, list[dict[str, Any]]] = defaultdict(list)
    for entry in report["unreached"]:
        by_library[entry["library"]].append(entry)
    for library in sorted(by_library):
        out += ["", f"## `{library}`", "", "| Class | Header | Lines | Tests |", "|---|---|---:|---|"]
        for entry in by_library[library]:
            tests = ", ".join(entry["tests"]) or "-"
            out.append(f"| `{entry['name']}` | `{entry['header']}` | {entry['loc']} | {tests} |")
    return "\n".join(out) + "\n"


def run(args: argparse.Namespace) -> int:
    try:
        policy = load_policy(args.policy)
    except (OSError, ValueError) as exc:
        print(f"unreadable policy {args.policy}: {exc}")
        return 2
    roots = tuple(policy.get("roots", DEFAULT_ROOTS))
    suffixes = tuple(policy.get("registry_suffixes", ["Registry"]))
    report = build_report(args.root, roots, DEFAULT_TESTS, suffixes)
    provenance = report.pop("_provenance")

    if args.why:
        chain = why(provenance, args.why)
        print("\n".join(chain) if chain else f"{args.why} is not reached from any tool, application or example")
        return 0
    if args.json:
        print(json.dumps(report, indent=2))
    elif args.markdown:
        print(render_markdown(report), end="")
    elif not (args.check or args.update):
        print(render_text(report))

    if args.update:
        _, stale = problems(report, policy)
        if stale:
            names = {e["name"] for e in stale}
            policy["unreached"] = [e for e in policy.get("unreached", []) if e.get("name") not in names]
            args.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
        print(f"dropped {len(stale)} stale entr(y/ies) from {args.policy.name}")
    if args.check:
        violations, _ = problems(report, policy)
        for violation in violations:
            print(f"  {violation}")
        if violations:
            print(f"FAIL: {len(violations)} reachability violation(s) (D31, T13.10).")
            return 1
        print(f"PASS: {report['reached_classes']} of {report['classes']} classes reached; "
              f"{len(report['unreached'])} listed unreached class(es) left (T13.10).")
    return 0


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", type=Path, default=REPO_ROOT, help="repository root")
    ap.add_argument("--policy", type=Path, default=POLICY_FILE, help="reachability_policy.json")
    output = ap.add_mutually_exclusive_group()
    output.add_argument("--json", action="store_true", help="print the report as JSON")
    output.add_argument("--markdown", action="store_true", help="print the report as Markdown")
    ap.add_argument("--check", action="store_true", help="fail on an unlisted unreached class or a stale entry")
    ap.add_argument("--update", action="store_true", help="drop stale entries from the policy")
    ap.add_argument("--why", metavar="NAME", help="print the chain through which NAME is reached")
    return ap


def main(argv: list[str] | None = None) -> int:
    return run(build_parser().parse_args(argv))


if __name__ == "__main__":
    sys.exit(main())
