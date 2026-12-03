#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fixtures for the access-header cost report and its ratchet (T11.3).
"""Fixtures for ``scripts/quality/measure_access_headers.py``.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_SCRIPT_PATH = Path(__file__).resolve().parents[1] / "measure_access_headers.py"
sys.path.insert(0, str(_SCRIPT_PATH.parent))
_spec = importlib.util.spec_from_file_location("measure_access_headers", _SCRIPT_PATH)
assert _spec is not None and _spec.loader is not None
measure = importlib.util.module_from_spec(_spec)
sys.modules["measure_access_headers"] = measure
_spec.loader.exec_module(measure)

import check_headers  # noqa: E402


def _cost(library: str, headers: int, lines: int) -> "measure.Cost":
    return measure.Cost(library, f"mne/{library}/{library}.h", headers, lines, lines * 50, 1.0)


class TestCompileArguments(unittest.TestCase):
    def test_input_output_and_precompiled_header_are_removed(self) -> None:
        arguments = ["/usr/bin/c++", "-DX=1", "-I/repo/src/libs", "-O3", "-Winvalid-pch", "-Xclang", "-include-pch",
                     "-Xclang", "/b/cmake_pch.hxx.pch", "-Xclang", "-include", "-Xclang", "/b/cmake_pch.hxx",
                     "-MD", "-MT", "a.o", "-MF", "a.o.d", "-o", "a.o", "-c", "/repo/src/libs/mne/core/a.cpp"]
        self.assertEqual(["/usr/bin/c++", "-DX=1", "-I/repo/src/libs", "-O3"],
                         measure.strip_compile_arguments(arguments))

    def test_gcc_precompiled_header_include_is_removed(self) -> None:
        arguments = ["g++", "-std=gnu++23", "-include", "/b/CMakeFiles/x.dir/cmake_pch.hxx", "-c", "a.cpp"]
        self.assertEqual(["g++", "-std=gnu++23"], measure.strip_compile_arguments(arguments))


class TestLineCount(unittest.TestCase):
    def test_lines_are_attributed_to_the_file_of_the_last_marker(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = Path(tmp) / "src" / "libs" / "mne"
            (libs / "core").mkdir(parents=True)
            raw = libs / "core" / "raw.h"
            raw.write_text("", encoding="utf-8")
            text = "\n".join([
                '# 1 "<stdin>"',
                '# 1 "/usr/include/vector" 1 3',
                "namespace std {", "", "}",
                f'# 1 "{libs}/core/../core/raw.h" 1',
                "class Raw {", "};",
                '# 2 "<stdin>" 2',
                "int x;",
            ])
            self.assertEqual((1, 2, 5), measure.count_lines(text, libs))


class TestCeilings(unittest.TestCase):
    def test_ceiling_has_headroom_and_is_round(self) -> None:
        self.assertEqual(4, measure.ceiling_of(3))
        self.assertEqual(19, measure.ceiling_of(17))
        self.assertEqual(1900, measure.ceiling_of(1641))
        self.assertGreaterEqual(measure.ceiling_of(1641), 1641 * 1.1)

    def test_above_the_ceiling_fails(self) -> None:
        policy = {"ceilings": {"mne_core": {"mne_headers": 30, "mne_lines": 1600}}}
        self.assertEqual([], measure.check_ceilings([_cost("mne_core", 30, 1600)], policy))
        failures = measure.check_ceilings([_cost("mne_core", 31, 1700)], policy)
        self.assertEqual(["mne_core: mne_headers 31 above the ceiling 30",
                          "mne_core: mne_lines 1700 above the ceiling 1600"], failures)

    def test_library_without_a_ceiling_fails(self) -> None:
        self.assertIn("mne_new: no ceiling", measure.check_ceilings([_cost("mne_new", 1, 1)], {"ceilings": {}})[0])

    def test_ceiling_of_an_unmeasured_library_fails_only_for_a_complete_run(self) -> None:
        policy = {"ceilings": {"mne_gone": {"mne_headers": 1, "mne_lines": 1}}}
        self.assertEqual(1, len(measure.check_ceilings([], policy)))
        self.assertEqual([], measure.check_ceilings([], policy, complete=False))


class TestShippedPolicy(unittest.TestCase):
    def test_every_library_with_an_access_header_has_a_ceiling(self) -> None:
        policy = json.loads(measure.POLICY_FILE.read_text(encoding="utf-8"))
        ceilings = {k for k in policy["ceilings"] if not k.startswith("$")}
        libraries_dir = measure.REPO_ROOT / check_headers.LIBRARIES_SUBDIR
        with_access = {lib.name for directory, lib in check_headers.discover_libraries(libraries_dir).items()
                       if (libraries_dir / directory / lib.access_header).is_file()}
        self.assertEqual(with_access, ceilings)


if __name__ == "__main__":
    unittest.main()
