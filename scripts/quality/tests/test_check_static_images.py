# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/quality/check_static_images.py, the gate against unreferenced images of the website.
"""Tests for the gate against images under doc/website/static that nothing references."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("check_static_images", REPO_ROOT / "scripts/quality/check_static_images.py")
gate = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gate)

STATIC = "doc/website/static/img/"


class UnreferencedTest(unittest.TestCase):
    """Which committed images count as referenced."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name: str, content: str | bytes) -> str:
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(content, bytes):
            path.write_bytes(content)
        else:
            path.write_text(content, encoding="utf-8")
        return name

    def test_references_by_name(self):
        files = [
            self.write(STATIC + "used.png", b"\x89PNG\0"),
            self.write(STATIC + "logos/by_script.svg", "<svg/>"),
            self.write(STATIC + "embedded.png", b"\x89PNG\0"),
            self.write(STATIC + "orphan.jpg", b"\xff\xd8\0"),
            self.write(STATIC + "logo.svg", "<svg/>"),
            self.write(STATIC + "only_in_changelog.png", b"\x89PNG\0"),
            self.write(STATIC + "only_in_a_picture.png", b"\x89PNG\0"),
            self.write("doc/website/docs/page.mdx", "![a](/img/used.png)\n"),
            self.write("scripts/deploy/stage.py", 'ICONS = {"a": "by_script.svg", "b": "mne_logo.svg"}\n'),
            self.write("doc/website/static/docs/page/index.html", '<img src="../../img/embedded.png">'),
            self.write("CHANGELOG.md", "only_in_changelog.png\n"),
            self.write("doc/dev-notes/notes.md", "orphan.jpg\n"),
            self.write("doc/website/static/img/picture.png", b"\x89PNG\0only_in_a_picture.png"),
        ]
        missing = gate.unreferenced_images(self.root, files)
        self.assertEqual(missing, [STATIC + "orphan.jpg", STATIC + "logo.svg", STATIC + "only_in_changelog.png",
                                   STATIC + "only_in_a_picture.png", STATIC + "picture.png"])

    def test_main_on_a_repository(self):
        subprocess.run(["git", "init", "-q", str(self.root)], check=True)
        self.write(STATIC + "used.png", b"\x89PNG\0")
        self.write("README.md", "used.png\n")
        subprocess.run(["git", "-C", str(self.root), "add", "."], check=True)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(gate.main(["--root", str(self.root)]), 0)
        self.write(STATIC + "new.png", b"\x89PNG\0")
        subprocess.run(["git", "-C", str(self.root), "add", "."], check=True)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(gate.main(["--root", str(self.root)]), 1)
        self.assertIn(STATIC + "new.png", err.getvalue())
        self.assertNotIn("used.png", err.getvalue())

    def test_not_a_repository(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(gate.main(["--root", str(self.root / "missing")]), 2)
        self.assertIn("cannot list", err.getvalue())


if __name__ == "__main__":
    unittest.main()
