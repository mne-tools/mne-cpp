#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for the TODO and commented-out code ratchet.
"""Tests for ``scripts/quality/check_dead_code.py`` (v3.0.0 T12.1)."""

from __future__ import annotations

import importlib.util
import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "check_dead_code.py"
_spec = importlib.util.spec_from_file_location("check_dead_code", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
dead = importlib.util.module_from_spec(_spec)
sys.modules["check_dead_code"] = dead
_spec.loader.exec_module(dead)

_CLEAN = """//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     a.cpp
 * @brief    Fixture; the header says nothing like if (x) { y; }.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "a.h"

/**
 * Reads a file.
 *
 * @code
 *     FiffRawData raw(file);
 *     if (raw.isEmpty()) {
 *         return;
 *     }
 * @endcode
 */
int read()
{
    //! [read_usage]
    int x = 1; // trailing comment that ends in a statement;
    //! [read_usage]
    /// @code
    /// x = 2;
    /// @endcode
    // A plain sentence of prose.
    const char* s = "// not a comment; {";
    const char* r = R"(/* nor this; */)";
    return x;
}
"""


class DeadCodeTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        self.write("src/libs/mne/fiff/a.cpp", _CLEAN)
        self.write("src/tools/info/mne_x/main.cpp", "// TODO: parse options\nint main() { return 0; }\n")
        self.write("src/3rdparty/eigen/x.h", "// TODO never counted\n// foo();\n")
        self.policy = self.root / "policy.json"
        self.write_policy({"src/libs/mne/fiff": {"markers": 0, "code_lines": 0, "code_blocks": 0},
                           "src/tools": {"markers": 1, "code_lines": 0, "code_blocks": 0}})

    def write(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def write_policy(self, ceilings: dict) -> None:
        policy = {"scan_root": "src", "split_areas": ["src/libs/mne"], "skip_dirs": {"3rdparty": "x"},
                  "skip_files": {"^(?:ui|moc|qrc)_": "x"}, "ceilings": {"$comment": "x", **ceilings}}
        self.policy.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")

    def run_checker(self, *args: str) -> tuple[int, str]:
        out = io.StringIO()
        with redirect_stdout(out):
            code = dead.main(["--root", str(self.root), "--policy", str(self.policy), *args])
        return code, out.getvalue()

    def measured(self) -> dict:
        return dead.counts(dead.scan(self.root, json.loads(self.policy.read_text(encoding="utf-8"))))


class TestCeilings(DeadCodeTestCase):
    def test_clean_tree_passes(self) -> None:
        code, text = self.run_checker("--ceilings")
        self.assertEqual(0, code, text)
        self.assertEqual({"markers": 0, "code_lines": 0, "code_blocks": 0}, self.measured()["src/libs/mne/fiff"])

    def test_new_todo_in_a_library_fails(self) -> None:
        """AC-T12.1-1: a TODO added to a library fails."""
        self.write("src/libs/mne/fiff/b.h", "#pragma once\n// ToDo: check the calibration\n")
        code, text = self.run_checker("--ceilings")
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/fiff: markers 1 > ceiling 0", text)

    def test_commented_out_statement_in_a_library_fails(self) -> None:
        """AC-T12.1-1: a commented-out statement added to a library fails."""
        self.write("src/libs/mne/fiff/b.cpp", "void f()\n{\n    //    raw.close();\n}\n")
        code, text = self.run_checker("--ceilings")
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/fiff: code_lines 1 > ceiling 0", text)
        self.assertIn("src/libs/mne/fiff: code_blocks 1 > ceiling 0", text)

    def test_new_library_starts_at_zero(self) -> None:
        self.write("src/libs/mne/newlib/a.cpp", "/* if (x) {\n   y();\n} */\n")
        code, text = self.run_checker("--ceilings")
        self.assertEqual(1, code)
        self.assertIn("src/libs/mne/newlib: code_lines 3 > ceiling 0 (no ceiling", text)

    def test_a_fall_passes_with_a_hint(self) -> None:
        self.write("src/tools/info/mne_x/main.cpp", "int main() { return 0; }\n")
        code, text = self.run_checker("--ceilings")
        self.assertEqual(0, code)
        self.assertIn("src/tools: markers fell to 0 (ceiling 1); lower it with --update", text)

    def test_third_party_is_never_read(self) -> None:
        files = dead.source_files(self.root, json.loads(self.policy.read_text(encoding="utf-8")))
        self.assertFalse([f for f in files if "3rdparty" in f])

    def test_generated_files_are_skipped(self) -> None:
        self.write("src/libs/mne/fiff/ui_form.h", "// TODO generated\n")
        self.write("src/libs/mne/fiff/fiff_autogen/moc.cpp", "// TODO generated\n")
        self.assertEqual(0, self.run_checker("--ceilings")[0])


class TestUpdate(DeadCodeTestCase):
    def test_update_lowers_and_never_raises(self) -> None:
        self.write_policy({"src/libs/mne/fiff": {"markers": 5, "code_lines": 0, "code_blocks": 0},
                           "src/tools": {"markers": 0, "code_lines": 9, "code_blocks": 9}})
        self.write("src/libs/mne/fiff/b.cpp", "// x = 1;\n// y = 2;\n\n// z = 3;\n")
        self.assertEqual(0, self.run_checker("--update")[0])
        ceilings = json.loads(self.policy.read_text(encoding="utf-8"))["ceilings"]
        self.assertEqual({"$comment": "x",
                          "src/libs/mne/fiff": {"markers": 0, "code_lines": 0, "code_blocks": 0},
                          "src/tools": {"markers": 0, "code_lines": 0, "code_blocks": 0}}, ceilings)
        self.assertEqual(1, self.run_checker("--ceilings")[0])

    def test_update_does_not_add_areas(self) -> None:
        self.write("src/examples/ex_a/main.cpp", "// TODO\n")
        self.run_checker("--update")
        self.assertNotIn("src/examples", json.loads(self.policy.read_text(encoding="utf-8"))["ceilings"])


class TestHeuristic(unittest.TestCase):
    def findings(self, text: str) -> tuple[list[int], list[int], int]:
        result = dead.scan_text(text)
        return result.markers, result.code_lines, result.code_blocks

    def test_doxygen_code_blocks_and_snippet_markers_do_not_count(self) -> None:
        self.assertEqual(([], [], 0), self.findings(_CLEAN))

    def test_doxygen_line_comment_code_section_does_not_count(self) -> None:
        text = "// Usage:\n// @code\n// raw.read();\n// if (ok) {\n// @endcode\n"
        self.assertEqual(([], [], 0), self.findings(text))

    def test_banners_and_prose_do_not_count(self) -> None:
        text = ("//=========\n//*********\n// ---------\n// if the file exists, it is read\n"
                "// for each channel the mean is removed\n")
        self.assertEqual(([], [], 0), self.findings(text))

    def test_contiguous_lines_form_one_block(self) -> None:
        text = ("//    if (x) {\n//        y();\n//    }\nint a;\n/*\n    z = 1;\n*/\n"
                "    // else {\n")
        self.assertEqual(([], [1, 2, 3, 6, 8], 3), self.findings(text))

    def test_markers_in_any_comment_count_once_per_line(self) -> None:
        text = "/** FIXME: a */\nint x; // HACK around a bug, TODO remove\nconst char* s = \"TODO\";\n"
        self.assertEqual(([1, 2], [], 0), self.findings(text)[:3])

    def test_marker_needs_a_whole_word(self) -> None:
        self.assertEqual(([], [], 0), self.findings("// TODOS and hacked and fixmes\n"))


class TestCommittedPolicy(unittest.TestCase):
    def test_repository_meets_its_ceilings(self) -> None:
        policy = dead.load_policy(dead.POLICY_FILE)
        failures, _ = dead.check_ceilings(dead.counts(dead.scan(dead.REPO_ROOT, policy)), policy)
        self.assertEqual([], failures)


if __name__ == "__main__":
    unittest.main()
