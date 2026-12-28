#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Validate a command registry exported by mne_engine's CommandRegistry::to_json() (T15.1, D40).
"""Validate a command registry exported as JSON by ``mne::CommandRegistry::to_json()``.

The registry is what menus, the command palette, generated panels, the control channel and agents (MCP) are
generated from, so CI checks its export (``ex_engine_live --registry-json <file>``) next to
``validate_api_registry.py``:

1. The root is ``{"schema": "mne-cpp.command-registry/1", "version": <int>, "commands": [...]}``.
2. Every entry has every field of the registry table with the right type; ids are unique, sorted and paths of
   letters, digits and ``_ . : / -``.
3. ``kind``, ``effects``, ``apply``, ``binding`` and ``source`` take their documented values.
4. ``params`` is a JSON Schema of an object, and ``params`` and ``result`` use only the keywords of the subset
   mne_engine generates and validates (command_schema.h).
5. Every example is valid against ``params``, checked by an independent implementation of that subset.
6. Every command of the application (source "application" or none) with parameters has an example: agents learn the
   parameters from it, and the MCP contract (test_mcp_contract) runs every command with its examples. The entries
   generated from devices, operations and pipelines take theirs from what they are generated from.

Usage
-----
    python3 scripts/validate_command_registry.py registry.json

Exit codes
----------
    0   the registry is valid
    1   problems were found (they are listed)
    2   the file cannot be read
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path
from typing import Any, Dict, List

SCHEMA_ID = "mne-cpp.command-registry/1"
KINDS = {"parameter", "command", "status", "instant", "dialog", "interactive", "job"}
EFFECTS = {"observe", "configure", "acquire", "record", "stimulate", "write_file", "network", "consent"}
APPLY = {"immediate", "block_boundary", "restart_required"}
BINDINGS = {"internal", "cli", "script"}
SOURCES = {"", "application", "operation", "device", "pipeline"}
TYPES = {"object", "array", "string", "number", "integer", "boolean", "null"}
KEYWORDS = {
    "type", "properties", "required", "additionalProperties", "items", "prefixItems", "minItems", "maxItems", "enum", "oneOf",
    "minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum", "default", "description", "title", "x-unit", "x-step",
}
FIELDS: Dict[str, type] = {
    "id": str, "label": str, "group": str, "menu_path": str, "default_shortcut": str, "description": str, "kind": str,
    "params": dict, "result": dict, "ui_hints": dict, "when": str, "enabled": bool, "effects": list, "apply": str,
    "examples": list, "version": str, "binding": str, "source": str,
}
_ID_RE = re.compile(r"^[A-Za-z0-9_.:/-]+$")


def _of_type(value: Any, name: str) -> bool:
    if name == "object":
        return isinstance(value, dict)
    if name == "array":
        return isinstance(value, list)
    if name == "string":
        return isinstance(value, str)
    if name == "boolean":
        return isinstance(value, bool)
    if name == "null":
        return value is None
    number = isinstance(value, (int, float)) and not isinstance(value, bool)
    if name == "number":
        return number
    if name == "integer":
        return number and math.isfinite(value) and float(value).is_integer()
    return False


def check_value(value: Any, schema: Dict[str, Any], path: str = "") -> List[str]:
    """Validate ``value`` against ``schema`` (the subset of command_schema.h); return the problems."""
    where = path or "/"
    problems: List[str] = []
    kind = schema.get("type")
    names = [kind] if isinstance(kind, str) else (kind if isinstance(kind, list) else [])
    if names and not any(_of_type(value, name) for name in names):
        return [f"{where}: {value!r} is not of type {kind}"]
    if "oneOf" in schema:
        alternatives = schema["oneOf"]
        if not isinstance(alternatives, list) or not all(isinstance(sub, dict) for sub in alternatives):
            return [f"{where}: expected a list of schemas for oneOf"]
        if sum(not check_value(value, sub, path) for sub in alternatives) != 1:
            problems.append(f"{where}: expected exactly one matching schema in oneOf")
    if "enum" in schema and value not in schema["enum"]:
        problems.append(f"{where}: {value!r} is not one of {schema['enum']}")
    if _of_type(value, "number"):
        if "minimum" in schema and value < schema["minimum"]:
            problems.append(f"{where}: {value} is below the minimum {schema['minimum']}")
        if "maximum" in schema and value > schema["maximum"]:
            problems.append(f"{where}: {value} is above the maximum {schema['maximum']}")
        if "exclusiveMinimum" in schema and value <= schema["exclusiveMinimum"]:
            problems.append(f"{where}: {value} is not above {schema['exclusiveMinimum']}")
        if "exclusiveMaximum" in schema and value >= schema["exclusiveMaximum"]:
            problems.append(f"{where}: {value} is not below {schema['exclusiveMaximum']}")
    if isinstance(value, dict):
        properties = schema.get("properties", {})
        for name in schema.get("required", []):
            if name not in value:
                problems.append(f"{where}: the property '{name}' is required")
        for key, item in value.items():
            if key in properties:
                problems.extend(check_value(item, properties[key], f"{path}/{key}"))
            elif schema.get("additionalProperties") is False:
                problems.append(f"{where}: the property '{key}' is not allowed")
    if isinstance(value, list):
        if "minItems" in schema and len(value) < schema["minItems"]:
            problems.append(f"{where}: {len(value)} items are fewer than {schema['minItems']}")
        if "maxItems" in schema and len(value) > schema["maxItems"]:
            problems.append(f"{where}: {len(value)} items are more than {schema['maxItems']}")
        prefix = schema.get("prefixItems", [])
        for i, item in enumerate(value):
            if i < len(prefix):
                problems.extend(check_value(item, prefix[i], f"{path}/{i}"))
            elif isinstance(schema.get("items"), dict):
                problems.extend(check_value(item, schema["items"], f"{path}/{i}"))
    return problems


def check_schema(schema: Any, path: str) -> List[str]:
    """Check that ``schema`` uses only the keywords and types of the subset; return the problems."""
    if not isinstance(schema, dict):
        return [f"{path}: a schema is an object"]
    problems = [f"{path}: unsupported keyword '{key}'" for key in schema if key not in KEYWORDS]
    kind = schema.get("type")
    names = [kind] if isinstance(kind, str) else (kind if isinstance(kind, list) else ([] if kind is None else [kind]))
    problems.extend(f"{path}: unknown type {name!r}" for name in names if name not in TYPES)
    if "oneOf" in schema:
        alternatives = schema["oneOf"]
        if not isinstance(alternatives, list) or not alternatives:
            problems.append(f"{path}: 'oneOf' must be a nonempty list of schemas")
        else:
            for i, sub in enumerate(alternatives):
                problems.extend(check_schema(sub, f"{path}/oneOf/{i}"))
    for key, sub in schema.get("properties", {}).items():
        problems.extend(check_schema(sub, f"{path}/properties/{key}"))
    if isinstance(schema.get("items"), dict):
        problems.extend(check_schema(schema["items"], f"{path}/items"))
    for i, sub in enumerate(schema.get("prefixItems", [])):
        problems.extend(check_schema(sub, f"{path}/prefixItems/{i}"))
    if "required" in schema and not all(isinstance(name, str) for name in schema["required"]):
        problems.append(f"{path}: 'required' lists property names")
    if "enum" in schema and not isinstance(schema["enum"], list):
        problems.append(f"{path}: 'enum' is a list")
    return problems


def validate(registry: Any) -> List[str]:
    """Return every problem of an exported registry; empty if it is valid."""
    if not isinstance(registry, dict):
        return ["the root is not an object"]
    problems: List[str] = []
    if registry.get("schema") != SCHEMA_ID:
        problems.append(f"schema is {registry.get('schema')!r}, not {SCHEMA_ID!r}")
    if not isinstance(registry.get("version"), int) or registry["version"] < 0:
        problems.append("version is not a non-negative integer")
    commands = registry.get("commands")
    if not isinstance(commands, list):
        return problems + ["commands is not a list"]
    ids: List[str] = []
    for index, command in enumerate(commands):
        if not isinstance(command, dict):
            problems.append(f"commands[{index}] is not an object")
            continue
        name = command.get("id", f"commands[{index}]")
        for field, kind in FIELDS.items():
            if not isinstance(command.get(field), kind):
                problems.append(f"{name}: '{field}' is missing or not a {kind.__name__}")
        if not isinstance(name, str) or not _ID_RE.match(name):
            problems.append(f"{name}: the id is not a path of letters, digits and _ . : / -")
            continue
        ids.append(name)
        if command.get("kind") not in KINDS:
            problems.append(f"{name}: unknown kind {command.get('kind')!r}")
        if command.get("apply") not in APPLY:
            problems.append(f"{name}: unknown apply {command.get('apply')!r}")
        if command.get("binding") not in BINDINGS:
            problems.append(f"{name}: unknown binding {command.get('binding')!r}")
        if command.get("source") not in SOURCES:
            problems.append(f"{name}: unknown source {command.get('source')!r}")
        problems.extend(f"{name}: unknown effect {effect!r}" for effect in command.get("effects", []) if effect not in EFFECTS)
        params = command.get("params")
        if isinstance(params, dict):
            if params.get("type") != "object":
                problems.append(f"{name}: params is not the schema of an object")
            problems.extend(f"{name}: {problem}" for problem in check_schema(params, "params"))
            for i, example in enumerate(command.get("examples", [])):
                problems.extend(f"{name}: example {i}: {problem}" for problem in check_value(example, params))
            if params.get("properties") and not command.get("examples") and command.get("source", "") in ("", "application"):
                problems.append(f"{name}: it has parameters but no example")
        if isinstance(command.get("result"), dict) and command["result"]:
            problems.extend(f"{name}: {problem}" for problem in check_schema(command["result"], "result"))
    duplicates = sorted({entry for entry in ids if ids.count(entry) > 1})
    problems.extend(f"{entry}: the id is used twice" for entry in duplicates)
    if ids != sorted(ids):
        problems.append("the commands are not in ascending order of their ids")
    return problems


def main(argv: List[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("registry", type=Path, help="JSON file written by CommandRegistry::to_json()")
    args = parser.parse_args(argv)
    try:
        registry = json.loads(args.registry.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        print(f"ERROR: cannot read {args.registry}: {error}")
        return 2
    problems = validate(registry)
    for problem in problems:
        print(f"ERROR: {problem}")
    count = len(registry.get("commands", [])) if isinstance(registry, dict) else 0
    if problems:
        print(f"{len(problems)} problem(s) in {count} commands of {args.registry}")
        return 1
    print(f"OK: {count} commands of {args.registry} are valid")
    return 0


if __name__ == "__main__":
    sys.exit(main())
