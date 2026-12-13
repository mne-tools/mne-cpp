# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/doc/command_reference.py, the command reference pages generated from the registries.
"""Tests for the command reference generator (TASK 16, A7).

The page of an application lists its own commands of the registry grouped by the first two parts of their ids, leaves
out the commands of the frame, escapes what MDX would read as markup, and ``--check`` finds a stale page. Every
application with a page is linked from its manual page and the sidebar, and the Workflow Scenarios job checks it.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("command_reference", REPO_ROOT / "scripts/doc/command_reference.py")
ref = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = ref  # dataclasses resolve annotations through sys.modules
SPEC.loader.exec_module(ref)

APP = ref.APPLICATIONS["mne_analyze"]


def command(cid: str, **fields) -> dict:
    entry = {"id": cid, "label": cid, "menu_path": "", "description": "", "kind": "command", "effects": [],
             "params": {"type": "object", "properties": {}}}
    entry.update(fields)
    return entry


REGISTRY = {
    "schema": "mne-cpp.command-registry/1",
    "version": 1,
    "commands": [
        command("app.save", description="Saves the session."),
        command("ui.tiles.show"),
        command("analyze.status", kind="status", description="The state."),
        command("analyze.coreg.save", menu_path="Alignment/Save the Transform", kind="job",
                effects=["write_file", "configure", "unknown"],
                description="Writes bem/<subject>-trans.fif | {the file}.",
                params={"type": "object", "required": ["file"],
                        "properties": {"file": {"type": "string"},
                                       "distance": {"type": "number", "x-unit": "mm", "default": 5.0},
                                       "method": {"type": "string", "enum": ["dSPM", "a|b"], "default": "dSPM"},
                                       "value": {"type": ["number", "null"]},
                                       "free": {}}}),
        command("analyze.coreg.fit_icp", kind="mystery"),
    ],
}


class RenderTest(unittest.TestCase):
    """The page made from a registry."""

    def setUp(self):
        self.page = ref.render(APP, REGISTRY)

    def test_front_matter_and_count(self):
        self.assertTrue(self.page.startswith("---\ntitle: MNE Analyze commands\nsidebar_label: Commands\n---\n"))
        self.assertIn("these 3 commands", self.page)
        self.assertTrue(self.page.endswith("\n"))

    def test_groups_in_order_without_the_frame(self):
        headings = [line for line in self.page.splitlines() if line.startswith("## ")]
        self.assertEqual(headings, ["## General", "## `analyze.coreg`"])
        self.assertNotIn("`app.save`", self.page)
        self.assertNotIn("`ui.tiles.show`", self.page)

    def test_row_of_a_command(self):
        row = next(line for line in self.page.splitlines() if line.startswith("| `analyze.coreg.save`"))
        cells = [cell.strip() for cell in row.split(" | ")]
        self.assertEqual(cells[1], "Alignment › Save the Transform")
        self.assertEqual(cells[2], "job, writes files, configures")
        self.assertIn("`file` (string, required)", cells[3])
        self.assertIn("`distance` (number, mm, default `5.0`)", cells[3])
        self.assertIn("`method` (string, one of `dSPM`, `a\\|b`, default `\"dSPM\"`)", cells[3])
        self.assertIn("`value` (number or null)", cells[3])
        self.assertIn("<br/>`free`", cells[3])
        self.assertIn("bem/&lt;subject>-trans.fif \\| \\{the file\\}.", row)

    def test_defaults_of_a_bare_command(self):
        row = next(line for line in self.page.splitlines() if line.startswith("| `analyze.coreg.fit_icp`"))
        self.assertEqual(row, "| `analyze.coreg.fit_icp` | - | mystery | - | - |")
        status = next(line for line in self.page.splitlines() if line.startswith("| `analyze.status`"))
        self.assertIn("| query |", status)

    def test_group_of(self):
        self.assertEqual(ref.group_of("analyze.coreg.fit_icp"), "analyze.coreg")
        self.assertEqual(ref.group_of("analyze.status"), "analyze")
        self.assertEqual(ref.group_of("analyze"), "analyze")

    def test_no_general_commands(self):
        registry = {"commands": [c for c in REGISTRY["commands"] if c["id"] != "analyze.status"]}
        self.assertNotIn("## General", ref.render(APP, registry))

    def test_kind_without_words(self):
        self.assertEqual(ref.kind_of({"kind": ""}), "")

    def test_several_areas_of_an_application(self):
        # MNE Inspect shares the analyze.* commands of MNE Analyze's views; each area comes before its parts
        registry = {"commands": [command("inspect.library.open"), command("analyze.view.time"), command("analyze.status"),
                                 command("inspect.handover.analyze"), command("analyze.file.open"), command("view.theme")]}
        page = ref.render(ref.APPLICATIONS["mne_inspect"], registry)
        headings = [line for line in page.splitlines() if line.startswith("## ")]
        self.assertEqual(headings, ["## `analyze`", "## `analyze.file`", "## `analyze.view`", "## `inspect.handover`",
                                    "## `inspect.library`"])
        self.assertIn("these 5 commands", page)
        self.assertIn("\n\nThe `analyze.*` commands are those of the views", page)

    def test_service_registry_written_to_a_file(self):
        # MNE Scan's acquisition service writes its registry to a file; its general commands are scan.*
        registry = {"commands": [command("recording.start"), command("scan.start"), command("device.list", kind="status")]}
        page = ref.render(ref.APPLICATIONS["mne_scan"], registry)
        self.assertIn("{/* Generated by scripts/doc/command_reference.py from `mne_scan --headless --registry-json "
                      "<file>`;", page)
        self.assertIn("`mne_scan --headless --registry-json <file>` writes them all", page)
        self.assertEqual([line for line in page.splitlines() if line.startswith("## ")],
                         ["## General", "## `device`", "## `recording`"])
        # Without jobs, there is nothing to cancel
        self.assertIn("\nA *query* only reports. Parameters", page)
        self.assertNotIn("app.cancel", page)
        self.assertIn("`mne_analyze --registry-json` prints them all", self.page)


class MainTest(unittest.TestCase):
    """Writing and checking pages from registry files and programs."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.registry = self.dir / "registry.json"
        self.registry.write_text(json.dumps(REGISTRY), encoding="utf-8")

    def tearDown(self):
        self.tmp.cleanup()

    def run_main(self, *args: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = ref.main(["--pages", str(self.dir), *args])
        return code, out.getvalue(), err.getvalue()

    def test_write_then_check(self):
        source = f"mne_analyze={self.registry}"
        code, out, _ = self.run_main("--registry", source, "--check")
        self.assertEqual(code, 1)
        self.assertFalse((self.dir / APP.page).exists())
        code, out, _ = self.run_main("--registry", source)
        self.assertEqual(code, 0)
        self.assertIn("wrote", out)
        self.assertEqual((self.dir / APP.page).read_text(encoding="utf-8"), ref.render(APP, REGISTRY))
        self.assertEqual(self.run_main("--registry", source, "--check"), (0, "", ""))
        self.assertEqual(self.run_main("--registry", source)[1], "")

    def test_stale_page(self):
        (self.dir / APP.page).write_text("old\n", encoding="utf-8")
        code, _, err = self.run_main("--registry", f"mne_analyze={self.registry}", "--check")
        self.assertEqual(code, 1)
        self.assertIn("stale", err)

    def test_unknown_application(self):
        code, _, err = self.run_main("--registry", f"mne_nothing={self.registry}")
        self.assertEqual(code, 2)
        self.assertIn("no command reference", err)

    def test_unreadable_registry(self):
        bad = self.dir / "bad.json"
        bad.write_text("{", encoding="utf-8")
        code, _, err = self.run_main("--registry", f"mne_analyze={bad}")
        self.assertEqual(code, 2)
        self.assertIn("cannot be read", err)

    def test_needs_a_source(self):
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as raised:
            ref.main(["--pages", str(self.dir)])
        self.assertEqual(raised.exception.code, 2)

    def test_program_from_bin(self):
        bundle = self.dir / "bin" / "mne_analyze.app" / "Contents" / "MacOS"
        bundle.mkdir(parents=True)
        (bundle / "mne_analyze").write_text("", encoding="utf-8")

        def export(args, **_):
            # mne_scan --headless --registry-json <file> writes the file, the others print the registry
            if args[1:3] == ["--headless", "--registry-json"]:
                Path(args[3]).write_text(json.dumps(REGISTRY), encoding="utf-8")
                return subprocess.CompletedProcess(args, 0, stdout="", stderr="")
            return subprocess.CompletedProcess(args, 0, stdout=json.dumps(REGISTRY), stderr="")

        with mock.patch.object(ref.subprocess, "run", side_effect=export) as run:
            code, _, _ = self.run_main("--bin", str(self.dir / "bin"))
        self.assertEqual(code, 0)
        calls = [call.args[0] for call in run.call_args_list]
        self.assertIn([str(bundle / "mne_analyze"), "--registry-json"], calls)
        scan = next(args for args in calls if args[0] == str(self.dir / "bin" / "mne_scan"))
        self.assertEqual(scan[1:3], ["--headless", "--registry-json"])
        self.assertFalse(Path(scan[3]).exists())  # the scratch file is gone
        for app in ref.APPLICATIONS.values():
            self.assertTrue((self.dir / app.page).exists(), app.page)

    def test_program_path(self):
        bin_dir = self.dir / "bin"
        bin_dir.mkdir()
        self.assertEqual(ref.program_path(bin_dir, "tool"), bin_dir / "tool")
        (bin_dir / "tool.exe").write_text("", encoding="utf-8")
        self.assertEqual(ref.program_path(bin_dir, "tool"), bin_dir / "tool.exe")
        (bin_dir / "tool").write_text("", encoding="utf-8")
        self.assertEqual(ref.program_path(bin_dir, "tool"), bin_dir / "tool")


class ManualTest(unittest.TestCase):
    """The generated pages in the manual: linked, in the sidebar and checked by CI."""

    def test_every_application_is_documented_and_checked(self):
        sidebar = (REPO_ROOT / "doc/website/sidebars.ts").read_text(encoding="utf-8")
        workflow = (REPO_ROOT / ".github/workflows/_reusable-workflow-scenarios.yml").read_text(encoding="utf-8")
        check = workflow[workflow.index("scripts/doc/command_reference.py --check"):]
        check = check[:check.index("\n        #")]
        for program, app in ref.APPLICATIONS.items():
            with self.subTest(program=program):
                self.assertTrue((ref.PAGES / app.page).is_file())
                self.assertIn(f"]({app.page})", (ref.PAGES / app.manual).read_text(encoding="utf-8"))
                self.assertIn(f"'manual/{app.page.removesuffix('.mdx')}'", sidebar)
                self.assertIn(f"--registry {program}=", check)


if __name__ == "__main__":
    unittest.main()
