#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Writes the command reference pages of the applications from their command registries.
"""Write the command reference of an application from its command registry.

Every action of an application is a command of its registry (D49), exported as JSON by ``<app> --registry-json``
(``mne::CommandRegistry::to_json()``, schema ``mne-cpp.command-registry/1``); MNE Scan's acquisition service writes
its registry with ``mne_scan --headless --registry-json <file>``. This script turns the application's own commands
into a manual page ``<app>-commands.mdx``: one section per command group (the first two parts of the id, e.g.
``analyze.coreg``), one row per command with its menu path, kind, effects, parameters and description. The commands
of the frame (``app.*``, ``edit.*``, ``view.*``, ``ui.*``) are documented once, on the application window page, and
are left out.

Usage
-----
    python3 scripts/doc/command_reference.py --bin out/Release/bin            # rewrite the pages
    python3 scripts/doc/command_reference.py --bin out/Release/bin --check    # exit 1 if a page is stale
    python3 scripts/doc/command_reference.py --registry mne_analyze=registry.json --check
    python3 scripts/doc/command_reference.py --registry mne_scan=scan.json --registry mne_browse=browse.json --check

Exit codes
----------
    0   the pages are current (or were written)
    1   a page is stale (``--check``)
    2   a registry cannot be read or an application is unknown
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Any

REPO = Path(__file__).resolve().parents[2]
PAGES = REPO / "doc" / "website" / "docs" / "manual"
FRAME_PREFIXES = ("app.", "edit.", "view.", "ui.")


USED_BY = "the menus, the command palette (`Ctrl+K`) and the panels run them"


@dataclass(frozen=True)
class Application:
    program: str  # the executable
    name: str     # the name in the manual
    prefix: str   # the prefix of the commands of the application as a whole, listed first under "General"
    page: str     # the generated page, below doc/website/docs/manual
    manual: str   # the page of the application
    used_by: str = USED_BY  # who runs the commands in the application itself
    export: tuple[str, ...] = ("--registry-json",)  # the arguments that export the registry; {file} for a file
    note: str = ""  # a paragraph after the introduction

    def export_command(self) -> str:
        """The command line that exports the registry, for the page."""
        return " ".join([self.program, *(a.replace("{file}", "<file>") for a in self.export)])

    def export_text(self) -> str:
        """How the registry is exported, for the page."""
        return f"`{self.export_command()}` " + ("writes" if "{file}" in self.export else "prints") + " them all"


APPLICATIONS = {
    "mne_analyze": Application("mne_analyze", "MNE Analyze", "analyze.", "analyze-commands.mdx", "analyze.mdx",
                               used_by="the menus, the command palette (`Ctrl+K`), the panels and the picks run them"),
    "mne_inspect": Application("mne_inspect", "MNE Inspect", "inspect.", "inspect-commands.mdx", "inspect.mdx",
                               used_by="the menus, the command palette (`Ctrl+K`), the library and the views run them",
                               note="The `analyze.*` commands are those of the views and the File contents tile of MNE "
                                    "Analyze that MNE Inspect shares; it holds only the commands that read or change "
                                    "what is shown ([Read-only](inspect.mdx#read-only))."),
    "mne_browse": Application("mne_browse", "MNE Browse", "browse.", "browse-commands.mdx", "browse-raw.mdx"),
    "mne_anonymize_gui": Application("mne_anonymize_gui", "MNE Anonymize", "anonymize.", "anonymize-commands.mdx",
                                     "anonymize.mdx",
                                     used_by=USED_BY + ", and so does the command-line tool "
                                             "[`mne_anonymize`](tools-anonymize.mdx)"),
    "mne_digitize": Application("mne_digitize", "MNE Digitize", "digitize.", "digitize-commands.mdx", "digitize.mdx",
                                used_by=USED_BY + ", and so does the Digitize step of [MNE Scan](scan.mdx)"),
    "mne_scan": Application("mne_scan", "MNE Scan", "scan.", "scan-commands.mdx", "scan.mdx",
                            used_by="its window runs them on the acquisition service it attaches to "
                                    "(`mne_scan --headless`)",
                            export=("--headless", "--registry-json", "{file}")),
}

KIND_TEXT = {"job": "job", "status": "query", "parameter": "setting", "command": "command", "instant": "command",
             "dialog": "dialog", "interactive": "interactive"}
EFFECT_TEXT = {"write_file": "writes files", "network": "network", "acquire": "acquires", "record": "records",
               "stimulate": "stimulates", "configure": "configures", "consent": "operator only"}


def text(value: str) -> str:
    """Text for a table cell of an MDX page: pipes, braces and tags escaped, on one line."""
    return (value.replace("\n", " ").replace("|", "\\|").replace("{", "\\{").replace("}", "\\}")
            .replace("<", "&lt;"))


def code(value: str) -> str:
    """A code span for a table cell; only pipes need escaping there."""
    return "`" + value.replace("|", "\\|") + "`"


def literal(value: Any) -> str:
    """A default value as JSON, as a client sends it."""
    return json.dumps(value, ensure_ascii=False)


def parameter(name: str, schema: dict[str, Any], required: bool) -> str:
    """One parameter: its name, type, unit, choices and default."""
    kind = schema.get("type", "")
    if isinstance(kind, list):
        kind = " or ".join(kind)
    details = [kind] if kind else []
    if "x-unit" in schema:
        details.append(schema["x-unit"])
    if "enum" in schema:
        details.append("one of " + ", ".join(code(literal(v).strip('"')) for v in schema["enum"]))
    if "default" in schema:
        details.append("default " + code(literal(schema["default"])))
    elif required:
        details.append("required")
    return code(name) + (" (" + ", ".join(details) + ")" if details else "")


def parameters(schema: dict[str, Any]) -> str:
    properties = schema.get("properties", {})
    required = set(schema.get("required", []))
    return "<br/>".join(parameter(name, properties[name], name in required) for name in properties) or "-"


def kind_of(command: dict[str, Any]) -> str:
    words = [KIND_TEXT.get(command.get("kind", ""), command.get("kind", ""))]
    words += [EFFECT_TEXT[e] for e in command.get("effects", []) if e in EFFECT_TEXT]
    return ", ".join(w for w in words if w)


def group_of(command_id: str) -> str:
    """The group of a command: the first two parts of its id (``analyze.coreg.fit_icp`` -> ``analyze.coreg``)."""
    parts = command_id.split(".")
    return ".".join(parts[:2]) if len(parts) > 2 else parts[0]


def render(app: Application, registry: dict[str, Any]) -> str:
    """The page of @p app for its exported @p registry."""
    own = sorted((c for c in registry.get("commands", []) if not c["id"].startswith(FRAME_PREFIXES)),
                 key=lambda c: c["id"])
    # The commands of the application as a whole (two parts, e.g. analyze.status) first, then one group per area
    general = app.prefix.rstrip(".")
    found: dict[str, list[dict[str, Any]]] = {}
    for command in own:
        found.setdefault(group_of(command["id"]), []).append(command)
    # Each area before its parts (analyze before analyze.dipoles) when an application has several (MNE Inspect, MNE Scan)
    groups = {general: found.pop(general, [])}
    groups.update(sorted(found.items(), key=lambda item: (item[0].split(".")[0], item[0].count("."), item[0])))

    lines = [
        "---",
        f"title: {app.name} commands",
        "sidebar_label: Commands",
        "---",
        "",
        "{/* Generated by scripts/doc/command_reference.py from `" + app.export_command()
        + "`; do not edit. CI checks it against the application as built. */}",
        "",
        f"# {app.name} commands",
        "",
        f"Every action of [{app.name}]({app.manual}) is one of these {len(own)} commands of its registry: "
        f"{app.used_by}, and so do scripts and agents through the "
        "control channel and the MCP gateway [`mne_mcp`](tools-mcp.mdx). The commands every application on the frame "
        "shares (`app.*`, `edit.*`, `view.*`, `ui.*`) are on [the application window](app-window.mdx#commands). "
        f"{app.export_text()} with the JSON Schemas of their parameters and results.",
        "",
        ("A *job* runs in the background with progress and can be cancelled (`app.jobs`, `app.job`, `app.cancel`); a "
         "*query* only reports." if any(c.get("kind") == "job" for c in own) else "A *query* only reports.")
        + " Parameters are given by name; the defaults apply where one is left out.",
        "",
    ]
    if app.note:
        lines += [app.note, ""]
    for group, commands in groups.items():
        if not commands:
            continue
        title = "General" if group == general else f"`{group}`"
        lines += [f"## {title}", "", "| Command | Menu | Kind | Parameters | Does |", "|---|---|---|---|---|"]
        for command in commands:
            menu = command.get("menu_path", "")
            lines.append("| " + " | ".join([
                code(command["id"]),
                text(menu.replace("/", " › ")) if menu else "-",
                kind_of(command) or "-",
                parameters(command.get("params", {})),
                text(command.get("description", "")) or "-",
            ]) + " |")
        lines.append("")
    return "\n".join(lines)


def read_registry(source: str, app: Application) -> dict[str, Any]:
    """A registry from a JSON file, or from the program of @p app run with the arguments that export it."""
    path = Path(source)
    if path.suffix == ".json":
        return json.loads(path.read_text(encoding="utf-8"))
    if "{file}" not in app.export:
        out = subprocess.run([str(path), *app.export], capture_output=True, text=True, check=True, timeout=120)
        return json.loads(out.stdout)
    with tempfile.TemporaryDirectory() as scratch:
        exported = Path(scratch) / "registry.json"
        subprocess.run([str(path), *(str(exported) if a == "{file}" else a for a in app.export)], capture_output=True,
                       text=True, check=True, timeout=120)
        return json.loads(exported.read_text(encoding="utf-8"))


def program_path(bin_dir: Path, program: str) -> Path:
    """The executable of @p program in @p bin_dir: plain, a macOS bundle or a Windows .exe."""
    for candidate in (bin_dir / program, bin_dir / f"{program}.app" / "Contents" / "MacOS" / program,
                      bin_dir / f"{program}.exe"):
        if candidate.is_file():
            return candidate
    return bin_dir / program


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--bin", help="directory of the built applications")
    parser.add_argument("--registry", action="append", default=[], metavar="APP=FILE",
                        help="a registry exported with --registry-json, instead of running the application")
    parser.add_argument("--pages", default=str(PAGES), help="directory of the manual pages")
    parser.add_argument("--check", action="store_true", help="exit 1 if a page is stale instead of writing it")
    args = parser.parse_args(argv)

    sources: dict[str, str] = {}
    for item in args.registry:
        app, _, file = item.partition("=")
        sources[app] = file
    if args.bin:
        for app in APPLICATIONS:
            if app not in sources:
                sources[app] = str(program_path(Path(args.bin), app))
    if not sources:
        parser.error("give --bin or --registry")

    stale = 0
    for app, source in sources.items():
        if app not in APPLICATIONS:
            print(f"error: no command reference for '{app}'", file=sys.stderr)
            return 2
        try:
            registry = read_registry(source, APPLICATIONS[app])
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            print(f"error: the registry of {app} cannot be read from {source}: {error}", file=sys.stderr)
            return 2
        page = Path(args.pages) / APPLICATIONS[app].page
        content = render(APPLICATIONS[app], registry)
        current = page.read_text(encoding="utf-8") if page.exists() else ""
        if current == content:
            continue
        if args.check:
            print(f"{page}: stale; run scripts/doc/command_reference.py --bin <bin>", file=sys.stderr)
            stale += 1
        else:
            page.write_text(content, encoding="utf-8", newline="\n")
            print(f"wrote {page}")
    return 1 if stale else 0


if __name__ == "__main__":
    sys.exit(main())
