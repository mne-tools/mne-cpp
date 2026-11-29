# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for the example template in resources/wizards/mnecpp/example (T8.6).
"""The example template yields an example with a figure and a gallery text (G11, T8.6)."""

from __future__ import annotations

import importlib.util
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
TEMPLATE = REPO_ROOT / "resources/wizards/mnecpp/example"
PLACEHOLDER = re.compile(r"%\{(\w+)\}")
# Variables Qt Creator defines itself
BUILT_IN = {"ProjectName", "ProjectDirectory"}

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import audit_example_figures as audit  # noqa: E402

SPEC = importlib.util.spec_from_file_location("generate_examples", REPO_ROOT / "scripts/doxy2mdx/generate_examples.py")
gen = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gen)


def _wizard() -> dict:
    return json.loads((TEMPLATE / "wizard.json").read_text(encoding="utf-8"))


def _values(name: str) -> dict[str, str]:
    """A value for every variable the wizard defines."""
    wizard = _wizard()
    values = {"ProjectName": name, "ProjectDirectory": f"src/examples/{name}", "author": "Jane Doe",
              "eMail": "jane.doe@example.org", "Since": "3.1.0", "Month": "December", "Year": "2026",
              "exDescription": "Compute the global field power of a raw recording"}
    fields = {field["name"] for page in wizard["pages"] if page["typeId"] == "Fields" for field in page["data"]}
    assert fields <= set(values), fields - set(values)
    # Options refer to fields and to earlier or later options
    options = {option["key"]: option["value"] for option in wizard["options"]}
    while options:
        ready = {k: v for k, v in options.items() if set(PLACEHOLDER.findall(v)) <= set(values)}
        assert ready, f"options that do not resolve: {sorted(options)}"
        for key, value in ready.items():
            values[key] = PLACEHOLDER.sub(lambda m: values[m.group(1)], value)
            del options[key]
    return values


def _instantiate(root: Path, name: str) -> Path:
    """Write the template files the wizard generates to root/src/examples/<name>, placeholders replaced."""
    values = _values(name)
    folder = root / audit.EXAMPLES / name
    folder.mkdir(parents=True)
    for generated in _wizard()["generators"][0]["data"]:
        text = (TEMPLATE / generated["source"]).read_text(encoding="utf-8")
        target = PLACEHOLDER.sub(lambda m: values[m.group(1)], generated["target"])
        (folder / Path(target).name).write_text(PLACEHOLDER.sub(lambda m: values[m.group(1)], text), encoding="utf-8")
    return folder


class ExampleTemplateTest(unittest.TestCase):
    def test_cmake_project_without_qmake(self) -> None:
        self.assertEqual(sorted(p.name for p in TEMPLATE.iterdir()), ["CMakeLists.txt", "main.cpp", "wizard.json"])
        generated = {Path(g["source"]).name for g in _wizard()["generators"][0]["data"]}
        self.assertEqual(generated, {"CMakeLists.txt", "main.cpp"})
        self.assertNotIn("qmake", (TEMPLATE / "wizard.json").read_text(encoding="utf-8").lower())

    def test_every_placeholder_is_defined_and_replaced(self) -> None:
        values = _values("ex_template")
        for source in ("CMakeLists.txt", "main.cpp"):
            used = set(PLACEHOLDER.findall((TEMPLATE / source).read_text(encoding="utf-8")))
            self.assertTrue(used, source)
            self.assertLessEqual(used - BUILT_IN, set(values) - BUILT_IN, source)
        with tempfile.TemporaryDirectory() as tmp:
            folder = _instantiate(Path(tmp), "ex_template")
            self.assertEqual(sorted(p.name for p in folder.iterdir()), ["CMakeLists.txt", "main.cpp"])
            for path in folder.iterdir():
                self.assertNotIn("%{", path.read_text(encoding="utf-8"), path.name)
            self.assertIn("project(ex_template ", (folder / "CMakeLists.txt").read_text(encoding="utf-8"))

    def test_instantiated_example_writes_a_figure_and_has_a_gallery_text(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            folder = _instantiate(root, "ex_template")
            self.assertEqual(audit.examples(root), ["ex_template"])
            self.assertTrue(audit.writes_figure("ex_template", root))
            self.assertEqual(audit.build_report(root)["without_figure"], [])
            brief, description = gen._header_text((folder / "main.cpp").read_text(encoding="utf-8"))
            self.assertEqual(brief, "Compute the global field power of a raw recording.")
            self.assertIn("MNE_CPP_FIGURE_DIR", description)
            libraries, page_brief, _ = gen.example_info(folder)
            self.assertEqual(page_brief, "Compute the global field power of a raw recording")
            self.assertIn("viz", libraries)


if __name__ == "__main__":
    unittest.main()
