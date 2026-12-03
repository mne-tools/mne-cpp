#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fixtures for the include lines of the API pages written by scripts/doxy2mdx/doxy2mdx.py (T11.5).
"""An API page shows the access header of its library first, then the specific header."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
_spec = importlib.util.spec_from_file_location("doxy2mdx_t115", _REPO_ROOT / "scripts" / "doxy2mdx" / "doxy2mdx.py")
assert _spec is not None and _spec.loader is not None
doxy2mdx = importlib.util.module_from_spec(_spec)
sys.modules["doxy2mdx_t115"] = doxy2mdx
_spec.loader.exec_module(doxy2mdx)


class TestIncludeLines(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name)
        libs = self.root / "src" / "libs" / "mne"
        self.write(libs / "inv" / "CMakeLists.txt", "project(mne_inv LANGUAGES CXX)\n")
        self.write(libs / "inv" / "inv.h", '#include "inv_global.h"\n#include "minimum_norm/cmne.h"\n')
        self.write(libs / "inv" / "minimum_norm" / "cmne.h", "")
        self.write(libs / "inv" / "detail" / "cmne_impl.h", "")
        self.write(libs / "acq" / "CMakeLists.txt", "project(mne_acq)\n")
        self.write(libs / "acq" / "acq.h", '#include "acq_global.h"\n')
        self.write(libs / "acq" / "fiff" / "CMakeLists.txt", "project(mne_acq_fiff)\n")
        self.write(libs / "acq" / "fiff" / "acq_fiff.h", '#include "fiff_recorder.h"\n')

    @staticmethod
    def write(path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_access_header_first_then_the_specific_header(self) -> None:
        self.assertEqual(["`#include <mne/inv/inv.h>`", "",
                          "Minimal include: `#include <mne/inv/minimum_norm/cmne.h>`"],
                         doxy2mdx.include_lines("inv/minimum_norm/cmne.h", self.root))

    def test_nested_library_uses_its_own_access_header(self) -> None:
        self.assertEqual("`#include <mne/acq/fiff/acq_fiff.h>`",
                         doxy2mdx.include_lines("acq/fiff/fiff_recorder.h", self.root)[0])

    def test_header_the_access_header_leaves_out_shows_only_itself(self) -> None:
        self.assertEqual(["`#include <mne/inv/detail/cmne_impl.h>`"],
                         doxy2mdx.include_lines("inv/detail/cmne_impl.h", self.root))

    def test_access_header_shows_only_itself(self) -> None:
        self.assertEqual(["`#include <mne/inv/inv.h>`"], doxy2mdx.include_lines("inv/inv.h", self.root))

    def test_absolute_location_is_made_relative(self) -> None:
        location = str(self.root / "src" / "libs" / "mne" / "inv" / "minimum_norm" / "cmne.h")
        self.assertEqual("`#include <mne/inv/inv.h>`", doxy2mdx.include_lines(location, self.root)[0])


if __name__ == "__main__":
    unittest.main()
