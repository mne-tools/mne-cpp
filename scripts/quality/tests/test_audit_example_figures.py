# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for scripts/quality/audit_example_figures.py.
"""Tests for the ratchet of the examples without a figure (G11, T8.1)."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import audit_example_figures as audit  # noqa: E402


def _example(root: Path, name: str, body: str) -> None:
    folder = root / audit.EXAMPLES / name
    folder.mkdir(parents=True)
    (folder / "CMakeLists.txt").write_text("add_executable(x main.cpp)\n")
    (folder / "main.cpp").write_text(body)


class AuditExampleFiguresTest(unittest.TestCase):
    def test_ratchet(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            _example(root, "ex_qt", 'FigureWriter::save(widget_picture, "a", "A");\n')
            _example(root, "ex_viz", 'mne::viz::FigureWriter::save (image, "b", "B");\n')
            _example(root, "ex_std", 'gallery::PNGFigureWriter::save(canvas, "c", "C");\n')
            _example(root, "ex_none", "// FigureWriter::save(x) in a comment does not count\nint main() {}\n")
            report = audit.build_report(root)
            self.assertEqual((report["examples"], report["without_figure"]), (4, ["ex_none"]))
            self.assertEqual(audit.problems(report, {"without_figure": ["ex_none"]}, root), [])
            # A new example without a figure fails
            _example(root, "ex_new", "int main() {}\n")
            found = audit.problems(audit.build_report(root), {"without_figure": ["ex_none"]}, root)
            self.assertEqual(len(found), 1)
            self.assertTrue(found[0].startswith("ex_new: writes no figure"))
            # A listed example that writes a figure now has to leave the list; unknown names fail
            found = audit.problems(audit.build_report(root), {"without_figure": ["ex_new", "ex_none", "ex_qt", "ex_gone"]}, root)
            self.assertEqual(sorted(p.split(":")[0] for p in found), ["ex_gone", "ex_qt"])

    def test_committed_policy_matches_the_tree(self) -> None:
        self.assertEqual(audit.problems(audit.build_report(), audit.load_policy()), [])


if __name__ == "__main__":
    unittest.main()
