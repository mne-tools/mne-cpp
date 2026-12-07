#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/quality/check_backend_structure.py.
"""Tests for ``scripts/quality/check_backend_structure.py``: a backend of mne_viz is a host, a renderer and host
services; its legacy files may only become fewer.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import contextlib
import copy
import importlib.util
import io
import json
import tempfile
import unittest
from pathlib import Path

_SCRIPT = Path(__file__).resolve().parents[1] / "check_backend_structure.py"
_spec = importlib.util.spec_from_file_location("check_backend_structure", _SCRIPT)
checker = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(checker)

_POLICY = {
    "backends_dir": "src/libs/mne/viz/backends",
    "parts": ["host", "renderer", "services"],
    "backends": {
        "qt": {"files": ["CMakeLists.txt", "viz_qt.h"], "legacy": {"P15": ["kit/panelwidget.cpp", "kit/panelwidget.h"]}},
        "sdl": {"files": ["CMakeLists.txt", "viz_sdl.h"], "legacy": {}},
    },
}


class BackendStructureTest(unittest.TestCase):
    def setUp(self) -> None:
        work = checker.REPO_ROOT / "build"
        work.mkdir(parents=True, exist_ok=True)
        self._dir = tempfile.TemporaryDirectory(dir=work)
        self.root = Path(self._dir.name)
        self.policy = copy.deepcopy(_POLICY)
        for backend in ("qt", "sdl"):
            for name in ("CMakeLists.txt", f"viz_{backend}.h", f"host/{backend}_host.cpp", f"renderer/{backend}_renderer.cpp",
                         f"services/{backend}_services.cpp"):
                self.add(f"{backend}/{name}")
        self.add("qt/kit/panelwidget.cpp")
        self.add("qt/kit/panelwidget.h")

    def tearDown(self) -> None:
        self._dir.cleanup()

    def add(self, relative: str) -> None:
        path = self.root / "src/libs/mne/viz/backends" / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("", encoding="utf-8")

    def remove(self, relative: str) -> None:
        (self.root / "src/libs/mne/viz/backends" / relative).unlink()

    def failures(self) -> list[str]:
        return checker.check(self.root, self.policy)[0]

    def test_parts_top_level_files_and_listed_legacy_pass(self) -> None:
        self.assertEqual([], self.failures())
        counts = checker.check(self.root, self.policy)[1]
        self.assertEqual({"host": 1, "renderer": 1, "services": 1, "legacy": 2}, counts["qt"])

    def test_a_file_outside_the_parts_fails(self) -> None:
        self.add("sdl/sdl_widgets.cpp")
        self.add("qt/kit/newwidget.cpp")
        failures = self.failures()
        self.assertEqual(2, len(failures), failures)
        self.assertIn("src/libs/mne/viz/backends/sdl/sdl_widgets.cpp: not part of the host, the renderer or the services", failures[1])
        self.assertIn("qt/kit/newwidget.cpp", failures[0])

    def test_a_missing_part_fails(self) -> None:
        self.remove("sdl/services/sdl_services.cpp")
        self.assertIn("src/libs/mne/viz/backends/sdl/services/: missing or empty; every backend has a services", self.failures())

    def test_a_retired_legacy_file_must_leave_the_list(self) -> None:
        self.remove("qt/kit/panelwidget.h")
        failures = self.failures()
        self.assertEqual(1, len(failures), failures)
        self.assertIn("qt/kit/panelwidget.h: gone, remove it from the legacy files (P15)", failures[0])
        self.assertEqual(1, checker.update(self.root, self.policy))
        self.assertEqual(["kit/panelwidget.cpp"], self.policy["backends"]["qt"]["legacy"]["P15"])
        self.assertEqual([], self.failures())
        self.remove("qt/kit/panelwidget.cpp")
        checker.update(self.root, self.policy)
        self.assertEqual({}, self.policy["backends"]["qt"]["legacy"])

    def test_an_unlisted_backend_fails(self) -> None:
        self.add("vulkan/host/vk_host.cpp")
        self.assertIn("src/libs/mne/viz/backends/vulkan: a backend the policy does not list; add it with its parts",
                      self.failures())

    def test_main_reports_the_counts(self) -> None:
        policy_file = self.root / "policy.json"
        policy_file.write_text(json.dumps(self.policy), encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = checker.main(["--root", str(self.root), "--policy", str(policy_file)])
        self.assertEqual(0, status, out.getvalue())
        self.assertIn("qt     host 1, renderer 1, services 1, legacy 2", out.getvalue())


class ShippedTreeTest(unittest.TestCase):
    def test_current_tree_passes(self) -> None:
        failures, counts = checker.check(checker.REPO_ROOT, checker.load_policy(checker.POLICY_FILE))
        self.assertEqual([], failures)
        self.assertEqual(0, counts["sdl"]["legacy"])


if __name__ == "__main__":
    unittest.main()
