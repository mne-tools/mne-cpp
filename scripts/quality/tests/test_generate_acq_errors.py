# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Tests for scripts/doxy2mdx/generate_acq_errors.py and the test coverage of the StreamError catalogue.
"""Tests for the acquisition error page generator and the StreamError catalogue (T2.6, G12).

The generated page ``doc/website/docs/manual/acq-errors.mdx`` must carry one heading per
catalogue entry whose id is the entry's documentation anchor, ``--check`` must detect a
page that no longer matches ``src/libs/mne/acq/stream_error.cpp``, and every error code that
the public API can return must be asserted by at least one acquisition test.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import re
import sys
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("generate_acq_errors",
                                              REPO_ROOT / "scripts/doxy2mdx/generate_acq_errors.py")
gen = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = gen  # dataclasses resolve annotations through sys.modules
SPEC.loader.exec_module(gen)

HEADER_TEXT = (REPO_ROOT / gen.HEADER).read_text(encoding="utf-8")
SOURCE_TEXT = (REPO_ROOT / gen.SOURCE).read_text(encoding="utf-8")

# Codes no public call returns, with the reason; every other catalogue code needs a test assertion.
UNTESTABLE = {
    "None": "success, not an error",
    "DeviceStopped": "only a backend's pending command after stop(); AcquisitionDevice::stop() waits for the command",
}
ASSERTION = re.compile(r"\b(?:QVERIFY2?|QCOMPARE|QTRY_VERIFY2?|QTRY_COMPARE)\s*\(")


def _anchors_in_source() -> list[tuple[str, str]]:
    """(code, anchor) of every catalogue line, read with a plain regex, independent of the generator's parser."""
    return re.findall(r"\{C::(\w+),[^{}]*?\"(acq-errors#[a-z0-9-]+)\"\}", SOURCE_TEXT, re.S)


def _assertions(text: str) -> list[str]:
    """Return the argument text of every Qt test assertion in *text* (balanced parentheses)."""
    out: list[str] = []
    for match in ASSERTION.finditer(text):
        depth, i = 1, match.end()
        while i < len(text) and depth:
            depth += {"(": 1, ")": -1}.get(text[i], 0)
            i += 1
        out.append(text[match.end():i - 1])
    return out


def _check(page: str) -> tuple[int, str]:
    """Run ``main(["--check"])`` with the generator returning *page*; return the exit code and stderr."""
    err = io.StringIO()
    with mock.patch.object(gen, "generate", lambda repo_root=gen.REPO_ROOT: page), \
            contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
        code = gen.main(["--check"])
    return code, err.getvalue()


class TestGenerateAcqErrors(unittest.TestCase):
    """The page lists every catalogue code under its anchor and follows the C++ table."""

    def setUp(self) -> None:
        self.entries = gen.parse_catalogue(SOURCE_TEXT, HEADER_TEXT)
        self.page = (REPO_ROOT / gen.PAGE).read_text(encoding="utf-8")

    def test_every_code_of_the_table_has_its_heading(self) -> None:
        anchors = _anchors_in_source()
        self.assertEqual(len(anchors), len(self.entries))
        self.assertEqual({name for name, _ in anchors}, set(gen.parse_enum(HEADER_TEXT)))
        for name, anchor in anchors:
            page, _, anchor_id = anchor.partition("#")
            self.assertEqual(page, gen.PAGE.stem, name)
            headings = re.findall(rf"^### {name} \{{#{re.escape(anchor_id)}\}}$", self.page, re.M)
            self.assertEqual(len(headings), 1, f"{name}: no heading with id {anchor_id}")
            self.assertIn(f"`StreamErrorCode::{name}`", self.page)

    def test_messages_and_fixes_are_on_the_page(self) -> None:
        for e in self.entries:
            if e.value == 0:
                continue
            self.assertIn(f"**Message:** {e.message}", self.page, e.name)
            self.assertIn(f"**Fix:** {e.fix}", self.page, e.name)

    def test_committed_page_is_current(self) -> None:
        self.assertEqual(_check(gen.generate())[0], 0)

    def test_check_detects_drift(self) -> None:
        changed = SOURCE_TEXT.replace('"No data or space became available within the timeout"',
                                      '"Nothing arrived within the timeout"')
        self.assertNotEqual(changed, SOURCE_TEXT)
        code, err = _check(gen.render(gen.parse_catalogue(changed, HEADER_TEXT)))
        self.assertEqual(code, 1)
        self.assertIn("stale", err)

    def test_adjacent_literals_are_joined(self) -> None:
        split = SOURCE_TEXT.replace('"The device URI is malformed"', '"The device URI " "is malformed"')
        self.assertEqual(gen.parse_catalogue(split, HEADER_TEXT), self.entries)

    def test_malformed_catalogues_are_rejected(self) -> None:
        cases = {
            "another page": SOURCE_TEXT.replace('"acq-errors#late"', '"tools-acq#late"'),
            "duplicate anchor": SOURCE_TEXT.replace('"acq-errors#late"', '"acq-errors#timeout"'),
            "missing entry": re.sub(r"\{C::Late,.*?\"acq-errors#late\"\},", "", SOURCE_TEXT, flags=re.S),
            "unknown code": SOURCE_TEXT.replace("{C::Late, \"Late\"", "{C::Later, \"Later\""),
        }
        for label, text in cases.items():
            self.assertNotEqual(text, SOURCE_TEXT, label)
            with self.subTest(label), self.assertRaises(gen.CatalogueError):
                gen.parse_catalogue(text, HEADER_TEXT)


class TestCatalogueCodesAreTested(unittest.TestCase):
    """Every code the public acquisition API can return is asserted by an acquisition test (G12)."""

    def test_every_code_is_asserted(self) -> None:
        asserted: set[str] = set()
        tests = sorted((REPO_ROOT / "src/tests").glob("test_acq_*/*.cpp"))
        tests += sorted((REPO_ROOT / "src/tests").glob("test_mne_acq*/*.cpp"))
        self.assertTrue(tests)
        for path in tests:
            for arguments in _assertions(path.read_text(encoding="utf-8")):
                asserted.update(re.findall(r"StreamErrorCode::(\w+)", arguments))
        codes = {e.name for e in gen.parse_catalogue(SOURCE_TEXT, HEADER_TEXT)}
        self.assertEqual(sorted(codes - set(UNTESTABLE) - asserted), [],
                         "catalogue codes without a test assertion")
        self.assertEqual(sorted(set(UNTESTABLE) - codes), [], "UNTESTABLE names a code that does not exist")
        self.assertEqual(sorted((set(UNTESTABLE) - {"None"}) & asserted), [],
                         "a code listed as untestable is asserted; remove it from UNTESTABLE")


if __name__ == "__main__":
    unittest.main()
