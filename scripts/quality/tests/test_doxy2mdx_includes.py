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
from unittest.mock import patch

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


class TestClassIndices(unittest.TestCase):
    def test_sidebar_sorts_display_labels_not_positions_or_paths(self) -> None:
        modules = {"a": {"sidebar_label": "Visualization Library", "sidebar_position": 1},
                   "z": {"sidebar_label": "Acquisition Library", "sidebar_position": 2}}
        entries = [{"module": "a", "name": name, "documented": True, "sidebar_position": i}
                   for i, name in enumerate(("SVGOptions", "Canvas", "SensorStream"))]
        with tempfile.TemporaryDirectory() as tmp, patch.object(doxy2mdx, "_MODULES", modules), \
                patch.object(doxy2mdx, "_REGISTRY", {"classes": entries}):
            root = Path(tmp)
            overviews = root / "doc" / "api_overviews"
            overviews.mkdir(parents=True)
            for key in modules:
                (overviews / f"{key}.mdx").write_text("Overview", encoding="utf-8")
            (root / "a").mkdir()
            for slug in ("svg-options", "canvas", "sensor-stream"):
                (root / "a" / f"{slug}.mdx").touch()
            sidebar = root / "sidebar.ts"
            doxy2mdx.generate_sidebar_fragment(sidebar, root, root)
            text = sidebar.read_text(encoding="utf-8")
            labels = ["api/index", "Acquisition Library", "Visualization Library",
                      "api/a/canvas", "api/a/sensor-stream", "api/a/svg-options"]
            positions = [text.index(label) for label in labels]
            self.assertEqual(positions, sorted(positions))

    def test_indices_follow_public_pages_and_doxygen_refids(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "index.xml").write_text('''<doxygenindex>
                <compound kind="struct" refid="structmne_1_1_child"><name>mne::Child</name></compound>
                <compound kind="class" refid="classmne_1_1_base"><name>mne::Base</name></compound>
            </doxygenindex>''', encoding="utf-8")
            (root / "classmne_1_1_base.xml").write_text('''<doxygen>
                <compounddef id="classmne_1_1_base" kind="class"><compoundname>mne::Base</compoundname>
                <basecompoundref>std::exception</basecompoundref></compounddef></doxygen>''', encoding="utf-8")
            (root / "structmne_1_1_child.xml").write_text('''<doxygen>
                <compounddef id="structmne_1_1_child" kind="struct"><compoundname>mne::Child</compoundname>
                <basecompoundref refid="classmne_1_1_base">mne::Base</basecompoundref>
                <sectiondef kind="public-func">
                  <memberdef kind="function" prot="public"><name>read</name>
                    <briefdescription><para>Like <ref kindref="compound" refid="classmne_1_1_base">mne.Base(x)</ref>.</para></briefdescription>
                  </memberdef>
                  <memberdef kind="function" prot="private"><name>hidden</name></memberdef>
                </sectiondef></compounddef></doxygen>''', encoding="utf-8")
            registry = root / "registry.json"
            registry.write_text('''{"modules":{"core":{"dir_slug":"core"}},"classes":[
                {"name":"Base","module":"core","documented":true},
                {"name":"Child","module":"core","documented":true}]}''', encoding="utf-8")
            with patch.object(doxy2mdx, "generate_class_mdx", return_value=root / "class.mdx"):
                doxy2mdx.main(["--xml-dir", tmp, "--out-dir", tmp, "--registry", str(registry)])
            tree = (root / "hierarchy.mdx").read_text(encoding="utf-8")
            self.assertIn("- [Base](/docs/api/core/base)\n  - [Child](/docs/api/core/child)", tree)
            members = (root / "class-members.mdx").read_text(encoding="utf-8")
            self.assertIn("**read** `[fn]` in [Child](/docs/api/core/child)", members)
            self.assertIn("`mne.Base(x)`", members)
            self.assertNotIn("hidden", members)


if __name__ == "__main__":
    unittest.main()
