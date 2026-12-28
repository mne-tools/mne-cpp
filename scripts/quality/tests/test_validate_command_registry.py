#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Fixtures for scripts/validate_command_registry.py.
"""Fixtures for ``scripts/validate_command_registry.py``."""

from __future__ import annotations

import copy
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
_spec = importlib.util.spec_from_file_location("validate_command_registry", _REPO_ROOT / "scripts" / "validate_command_registry.py")
assert _spec is not None and _spec.loader is not None
validator = importlib.util.module_from_spec(_spec)
sys.modules["validate_command_registry"] = validator
_spec.loader.exec_module(validator)

ENTRY = {
    "id": "pipeline/filter/h_freq", "label": "Low-pass cut-off", "group": "Filter", "menu_path": "", "default_shortcut": "",
    "description": "Upper cut-off.", "kind": "parameter",
    "params": {"type": "object", "additionalProperties": False,
               "properties": {"value": {"type": "number", "minimum": 0, "x-unit": "Hz"},
                              "at": {"type": ["string", "integer"], "minimum": 0, "default": "now"}}},
    "result": {"type": "object", "properties": {"value": {"type": "number"}}, "required": ["value"]},
    "ui_hints": {"widget": "slider"}, "when": "", "enabled": True, "effects": ["configure"], "apply": "block_boundary",
    "examples": [{"value": 40.0}, {}], "version": "1", "binding": "internal", "source": "pipeline", "invocable": True,
}
GOOD = {"schema": "mne-cpp.command-registry/1", "version": 3, "commands": [ENTRY]}


class ValidateCommandRegistryTestCase(unittest.TestCase):
    def registry(self) -> dict:
        return copy.deepcopy(GOOD)

    def test_valid_registry(self) -> None:
        self.assertEqual(validator.validate(self.registry()), [])

    def test_root(self) -> None:
        registry = self.registry()
        registry["schema"] = "other/2"
        registry["version"] = -1
        self.assertEqual(len(validator.validate(registry)), 2)
        self.assertEqual(validator.validate([]), ["the root is not an object"])

    def test_fields_and_values(self) -> None:
        registry = self.registry()
        entry = registry["commands"][0]
        del entry["menu_path"]
        entry["kind"] = "macro"
        entry["effects"] = ["observe", "teleport"]
        entry["apply"] = "later"
        entry["binding"] = "rpc"
        entry["source"] = "elsewhere"
        problems = validator.validate(registry)
        self.assertEqual(len(problems), 6, problems)

    def test_ids(self) -> None:
        registry = self.registry()
        second = copy.deepcopy(ENTRY)
        registry["commands"].append(second)
        self.assertIn("pipeline/filter/h_freq: the id is used twice", validator.validate(registry))
        second["id"] = "a/first"
        self.assertIn("the commands are not in ascending order of their ids", validator.validate(registry))
        second["id"] = "bad id"
        self.assertTrue(any("not a path" in problem for problem in validator.validate(registry)))

    def test_schemas(self) -> None:
        registry = self.registry()
        entry = registry["commands"][0]
        entry["params"]["properties"]["value"]["pattern"] = "^a"
        entry["result"]["properties"]["value"]["type"] = "float"
        problems = validator.validate(registry)
        self.assertTrue(any("unsupported keyword 'pattern'" in problem for problem in problems), problems)
        self.assertTrue(any("unknown type 'float'" in problem for problem in problems), problems)
        entry = self.registry()["commands"][0]
        entry["params"] = {"type": "array"}
        self.assertTrue(any("not the schema of an object" in p for p in validator.validate({**GOOD, "commands": [entry]})))

    def test_exclusive_result_shapes(self) -> None:
        schema = {"type": "object", "oneOf": [{"required": ["windows"]}, {"required": ["query", "matches"]}]}
        self.assertEqual(validator.check_schema(schema, "result"), [])
        for result in ({"windows": []}, {"query": {}, "matches": []}):
            self.assertEqual(validator.check_value(result, schema), [])
        for result in ({}, {"query": {}}, {"windows": [], "query": {}, "matches": []}):
            self.assertTrue(validator.check_value(result, schema))
        for bad in ([], {}, [None], [{"unrecognized": True}]):
            self.assertTrue(validator.check_schema({"oneOf": bad}, "result"))
        self.assertTrue(validator.check_value(1, {"oneOf": [{"type": "integer"}, {"type": "number"}]}))

    def test_examples(self) -> None:
        registry = self.registry()
        registry["commands"][0]["examples"] = [{"value": -1}, {"value": "x"}, {"other": 1}, {"at": 3.5}]
        problems = validator.validate(registry)
        self.assertEqual(len(problems), 4, problems)

    def test_commands_with_parameters_have_examples(self) -> None:
        registry = self.registry()
        entry = registry["commands"][0]
        entry["examples"] = []
        # A pipeline's entry takes its examples from the pipeline; one of the application needs its own
        self.assertEqual(validator.validate(registry), [])
        entry["source"] = "application"
        self.assertEqual(validator.validate(registry), ["pipeline/filter/h_freq: it has parameters but no example"])
        entry["params"]["properties"] = {}
        self.assertEqual(validator.validate(registry), [])

    def test_value_subset(self) -> None:
        schema = {"type": "object", "required": ["pair"], "properties": {
            "pair": {"type": "array", "prefixItems": [{"type": "boolean"}, {"type": "string", "enum": ["a"]}], "minItems": 2, "maxItems": 2},
            "list": {"type": "array", "items": {"type": "integer", "maximum": 3}}}}
        self.assertEqual(validator.check_value({"pair": [True, "a"], "list": [1, 2.0]}, schema), [])
        self.assertEqual(len(validator.check_value({"pair": [1, "b", 3], "list": [4, 1.5]}, schema)), 5)
        self.assertEqual(validator.check_value({}, schema), ["/: the property 'pair' is required"])
        self.assertEqual(validator.check_value(True, {"type": "number"}), ["/: True is not of type number"])
        bounded = {"type": "number", "exclusiveMinimum": 0, "exclusiveMaximum": 1}
        self.assertEqual(validator.check_value(0.5, bounded), [])
        self.assertEqual(validator.check_value(0, bounded), ["/: 0 is not above 0"])
        self.assertEqual(validator.check_value(1, bounded), ["/: 1 is not below 1"])

    def test_main(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            good = Path(directory) / "good.json"
            good.write_text(json.dumps(GOOD), encoding="utf-8")
            self.assertEqual(validator.main([str(good)]), 0)
            bad = Path(directory) / "bad.json"
            bad.write_text(json.dumps({"schema": "x"}), encoding="utf-8")
            self.assertEqual(validator.main([str(bad)]), 1)
            self.assertEqual(validator.main([str(Path(directory) / "missing.json")]), 2)


if __name__ == "__main__":
    unittest.main()
