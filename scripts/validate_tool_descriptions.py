#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Run every command-line tool with --describe-json and validate its description (T15.1, D50).
"""Run every command-line tool of a build with ``--describe-json`` and validate what it prints.

Every tool describes itself (``CommandLineParser::describe_json()``), so the MCP gateway ``mne_mcp`` can offer it to
agents with a typed input schema, and with annotations derived from its effects. This script checks each description:

1. The tool exits 0 and prints one JSON object ``{"schema": "mne-cpp.tool-description/1", "name": <the executable>,
   "version", "description", "effects", "effects_declared", "writes_files", "json_result", "progress",
   "input_schema", "options", "arguments"}`` (and ``"result_schema"`` with ``--json``).
2. ``effects`` are effect names of the command registry; a tool that only reads declares ``["observe"]``.
3. ``input_schema`` is a JSON Schema 2020-12 object schema: ``additionalProperties`` false, ``required`` names its
   properties, and every property says how it is spelled (``x-option``) or where it stands (``x-positional``), has
   a JSON type, a default of that type, and a path role (``x-path``) of ``input``, ``output`` or ``unknown``.
4. With the ``jsonschema`` package installed, ``input_schema`` and ``result_schema`` pass the 2020-12 meta-schema.

The tools are those of ``mne_mcp.json`` in the folder (the manifest the build writes next to ``mne_mcp``), else every
``mne_*`` executable in it.

Usage
-----
    python3 scripts/validate_tool_descriptions.py out/Release/bin [--version 3.0.0] [--list-json]

Exit codes
----------
    0   every description is valid
    1   problems were found (they are listed)
    2   the folder holds no tools
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional

SCHEMA_ID = "mne-cpp.tool-description/1"
JSON_SCHEMA_2020 = "https://json-schema.org/draft/2020-12/schema"
EFFECTS = {"observe", "configure", "acquire", "record", "stimulate", "write_file", "network", "consent"}
TYPES = {"object", "array", "string", "number", "integer", "boolean", "null"}
PATH_ROLES = {"input", "output", "unknown"}
FIELDS: Dict[str, type] = {
    "schema": str, "name": str, "version": str, "description": str, "effects": list, "effects_declared": bool,
    "writes_files": bool, "json_result": bool, "progress": bool, "input_schema": dict, "options": list, "arguments": list,
}
TIMEOUT_S = 60


def tool_files(folder: Path) -> List[Path]:
    """The tools of a folder: those of its mne_mcp.json, else every mne_* executable."""
    suffix = ".exe" if os.name == "nt" else ""
    manifest = folder / "mne_mcp.json"
    if manifest.is_file():
        names = json.loads(manifest.read_text(encoding="utf-8")).get("tools", [])
        return [folder / f"{name}{suffix}" for name in names if (folder / f"{name}{suffix}").is_file()]
    found = []
    for path in sorted(folder.iterdir()):
        if path.name.startswith("mne_") and path.is_file() and os.access(path, os.X_OK) and path.name != f"mne_mcp{suffix}":
            found.append(path)
    return found


def matches_type(value: Any, json_type: Any) -> bool:
    """Whether a default value has the JSON type of its schema."""
    types = json_type if isinstance(json_type, list) else [json_type]
    for kind in types:
        if kind == "string" and isinstance(value, str):
            return True
        if kind == "boolean" and isinstance(value, bool):
            return True
        if kind == "integer" and isinstance(value, int) and not isinstance(value, bool):
            return True
        if kind == "number" and isinstance(value, (int, float)) and not isinstance(value, bool):
            return True
        if kind == "array" and isinstance(value, list):
            return True
        if kind == "object" and isinstance(value, dict):
            return True
    return False


def check_property(name: str, schema: Any, problems: List[str]) -> None:
    """Checks one property of an input schema."""
    where = f"input_schema.properties.{name}"
    if not isinstance(schema, dict):
        problems.append(f"{where}: not an object")
        return
    json_type = schema.get("type")
    if json_type not in TYPES:
        problems.append(f"{where}: type {json_type!r} is no JSON type")
        return
    option = schema.get("x-option")
    positional = schema.get("x-positional")
    if option is None and positional is None:
        problems.append(f"{where}: neither x-option nor x-positional")
    if option is not None and (not isinstance(option, str) or not option.startswith("-")):
        problems.append(f"{where}: x-option {option!r} is no option")
    if positional is not None and (not isinstance(positional, int) or positional < 0):
        problems.append(f"{where}: x-positional {positional!r} is no position")
    if json_type == "boolean" and option is None:
        problems.append(f"{where}: a flag needs x-option")
    if "x-path" in schema and schema["x-path"] not in PATH_ROLES:
        problems.append(f"{where}: x-path {schema['x-path']!r} is not one of {sorted(PATH_ROLES)}")
    item = schema.get("items", schema) if json_type == "array" else schema
    if "default" in schema and not matches_type(schema["default"], json_type):
        problems.append(f"{where}: default {schema['default']!r} is not of type {json_type}")
    if "enum" in item and (not isinstance(item["enum"], list) or not item["enum"]):
        problems.append(f"{where}: enum is no list of values")
    for bound in ("minimum", "maximum"):
        if bound in item and not isinstance(item[bound], (int, float)):
            problems.append(f"{where}: {bound} is no number")


def check_description(description: Any, executable: str, version: Optional[str], meta: Any) -> List[str]:
    """The problems of one description."""
    problems: List[str] = []
    if not isinstance(description, dict):
        return ["the description is no JSON object"]
    for field, kind in FIELDS.items():
        if not isinstance(description.get(field), kind):
            problems.append(f"{field}: missing or not a {kind.__name__}")
    if problems:
        return problems
    if description["schema"] != SCHEMA_ID:
        problems.append(f"schema is {description['schema']!r}, not {SCHEMA_ID!r}")
    if description["name"] != executable:
        problems.append(f"name is {description['name']!r}, not {executable!r}")
    if version and description["version"] != version:
        problems.append(f"version is {description['version']!r}, not {version!r}")
    if not description["description"].strip():
        problems.append("description is empty")
    effects = description["effects"]
    if not effects or any(effect not in EFFECTS for effect in effects):
        problems.append(f"effects {effects!r} are not effect names of the registry")
    if "write_file" in effects and not description["writes_files"]:
        problems.append("effects name write_file, writes_files is false")
    schema = description["input_schema"]
    if schema.get("$schema") != JSON_SCHEMA_2020:
        problems.append(f"input_schema.$schema is not {JSON_SCHEMA_2020}")
    if schema.get("type") != "object" or not isinstance(schema.get("properties"), dict):
        problems.append("input_schema is no object schema")
        return problems
    if schema.get("additionalProperties") is not False:
        problems.append("input_schema.additionalProperties is not false")
    properties = schema["properties"]
    for name in schema.get("required", []):
        if name not in properties:
            problems.append(f"input_schema.required names {name!r}, which is no property")
    for name, property_schema in properties.items():
        check_property(name, property_schema, problems)
    positions = sorted(p["x-positional"] for p in properties.values() if isinstance(p, dict) and isinstance(p.get("x-positional"), int))
    if positions != list(range(len(positions))):
        problems.append(f"input_schema: positions {positions} are not 0, 1, ...")
    if description["json_result"] != isinstance(description.get("result_schema"), dict):
        problems.append("result_schema must be there exactly when json_result is true")
    if meta is not None:
        for key in ("input_schema", "result_schema"):
            if isinstance(description.get(key), dict):
                try:
                    meta.check_schema(description[key])
                except Exception as error:  # jsonschema.exceptions.SchemaError
                    problems.append(f"{key} fails the JSON Schema 2020-12 meta-schema: {getattr(error, 'message', error)}")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path, help="Folder of the tools, e.g. out/Release/bin.")
    parser.add_argument("--version", help="The version every tool must report.")
    parser.add_argument("--list-json", action="store_true", help="List the tools that write a --json result.")
    args = parser.parse_args()

    tools = tool_files(args.folder) if args.folder.is_dir() else []
    if not tools:
        print(f"error: {args.folder} holds no command-line tools", file=sys.stderr)
        return 2
    try:
        from jsonschema import Draft202012Validator as meta  # type: ignore[import-not-found]
    except ImportError:
        meta = None
        print("note: the jsonschema package is not installed; the meta-schema check is skipped", file=sys.stderr)

    failures: Dict[str, List[str]] = {}
    structured: List[str] = []
    for path in tools:
        executable = path.stem if os.name == "nt" else path.name
        try:
            run = subprocess.run([str(path), "--describe-json"], capture_output=True, text=True, timeout=TIMEOUT_S, check=False)
        except subprocess.TimeoutExpired:
            failures[executable] = [f"--describe-json did not finish within {TIMEOUT_S} s"]
            continue
        if run.returncode != 0:
            failures[executable] = [f"--describe-json exited with {run.returncode}: {run.stderr.strip()[:300]}"]
            continue
        try:
            description = json.loads(run.stdout)
        except json.JSONDecodeError as error:
            failures[executable] = [f"--describe-json printed no JSON: {error}"]
            continue
        problems = check_description(description, executable, args.version, meta)
        if problems:
            failures[executable] = problems
        elif description.get("json_result"):
            structured.append(executable)

    for executable, problems in sorted(failures.items()):
        print(f"{executable}:")
        for problem in problems:
            print(f"  {problem}")
    valid = len(tools) - len(failures)
    print(f"{valid} of {len(tools)} tools describe themselves validly; {len(structured)} write a --json result")
    if args.list_json:
        for executable in sorted(structured):
            print(f"  --json: {executable}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
