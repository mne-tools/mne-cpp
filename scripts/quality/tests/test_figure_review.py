# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/doxy2mdx/figure_review.py.
"""Tests for the before/after review of the gallery figures (T19.7)."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("figure_review", REPO_ROOT / "scripts/doxy2mdx/figure_review.py")
review = importlib.util.module_from_spec(SPEC)
# Dataclasses look their module up
sys.modules[SPEC.name] = review
SPEC.loader.exec_module(review)

GREY = bytes([128, 128, 128])


def image(width: int, height: int, changes: dict[tuple[int, int], bytes] | None = None):
    """A grey RGB image with some pixels set."""
    pixels = bytearray(GREY * (width * height))
    for (x, y), colour in (changes or {}).items():
        pixels[(y * width + x) * 3:(y * width + x) * 3 + 3] = colour
    return review.Rgb(width, height, bytes(pixels))


def write_rgba(path: Path, width: int, height: int, rgba: bytes) -> None:
    stride = width * 4
    raw = b"".join(b"\x00" + rgba[y * stride:(y + 1) * stride] for y in range(height))

    def chunk(kind: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


class FigureReviewTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.before = self.root / "before"
        self.after = self.root / "after"
        self.out = self.root / "review"

    def tearDown(self):
        self.tmp.cleanup()

    def figure(self, side: Path, name: str, img) -> None:
        review.write_png(side / name, img)

    def compare(self, **kwargs):
        with contextlib.redirect_stdout(io.StringIO()):
            return review.compare(self.before, self.after, self.out, **kwargs)

    def test_identical_figures_need_no_review(self):
        for side in (self.before, self.after):
            self.figure(side, "ex_a/01_a.png", image(20, 10))
        result = self.compare()
        self.assertFalse(result.needs_review)
        self.assertEqual(result.unchanged, 1)
        self.assertFalse(json.loads((self.out / "review.json").read_text())["needs_review"])

    def test_differences_within_the_level_are_not_changes(self):
        self.figure(self.before, "ex_a/01_a.png", image(20, 10))
        self.figure(self.after, "ex_a/01_a.png", image(20, 10, {(x, 0): bytes([128 + 16, 128, 128]) for x in range(20)}))
        result = self.compare(level=16, share=0.0)
        self.assertFalse(result.needs_review)
        self.assertEqual(result.unchanged, 1)

    def test_share_of_changed_pixels_decides_a_change(self):
        """One changed pixel of 1000 x 100 is exactly the default share and passes; two are a change."""
        self.figure(self.before, "ex_a/01_a.png", image(1000, 100))
        self.figure(self.after, "ex_a/01_a.png", image(1000, 100, {(5, 5): bytes([255, 0, 0])}))
        self.assertFalse(self.compare().needs_review)
        self.figure(self.after, "ex_a/01_a.png", image(1000, 100, {(5, 5): bytes([255, 0, 0]), (6, 5): bytes([0, 0, 255])}))
        result = self.compare()
        self.assertEqual([f.status for f in result.figures], ["changed"])
        self.assertAlmostEqual(result.figures[0].share, 2 / 100000)

    def test_side_by_side_shows_before_after_and_the_changed_pixels_in_red(self):
        before = image(20, 10)
        after = image(20, 10, {(3, 4): bytes([0, 0, 0])})
        self.figure(self.before, "ex_a/01_a.png", before)
        self.figure(self.after, "ex_a/01_a.png", after)
        result = self.compare(share=0.0)
        panel = review.read_rgb(self.out / result.figures[0].image)
        self.assertEqual((panel.width, panel.height), (3 * 20 + 2 * review.GAP, 10))

        def pixel(x, y):
            return panel.pixels[(y * panel.width + x) * 3:(y * panel.width + x) * 3 + 3]

        self.assertEqual(pixel(3, 4), GREY)
        self.assertEqual(pixel(20 + review.GAP + 3, 4), bytes([0, 0, 0]))
        difference = 2 * (20 + review.GAP)
        self.assertEqual(pixel(difference + 3, 4), bytes([255, 0, 0]))
        # A single changed pixel is enlarged so that it shows
        self.assertEqual(pixel(difference + 3 + review.MARK_RADIUS, 4), bytes([255, 0, 0]))
        unchanged = pixel(difference + 4 + review.MARK_RADIUS, 4)
        self.assertEqual(unchanged[0], unchanged[1])
        self.assertGreater(unchanged[0], GREY[0])

    def test_new_removed_and_resized_figures(self):
        self.figure(self.before, "ex_a/01_old.png", image(20, 10))
        self.figure(self.after, "ex_b/01_new.png", image(20, 10))
        self.figure(self.before, "ex_a/02_size.png", image(20, 10))
        self.figure(self.after, "ex_a/02_size.png", image(30, 10))
        result = self.compare()
        self.assertEqual({(f.figure, f.status) for f in result.figures},
                         {("ex_a/01_old.png", "removed"), ("ex_b/01_new.png", "new"), ("ex_a/02_size.png", "changed")})
        resized = next(f for f in result.figures if f.status == "changed")
        self.assertEqual((resized.share, resized.before, resized.after), (1.0, [20, 10], [30, 10]))
        for figure in result.figures:
            self.assertTrue((self.out / figure.image).is_file())
        page = (self.out / "index.html").read_text()
        self.assertIn("ex_b/01_new.png", page)
        self.assertIn("Removed figures", page)

    def test_missing_baseline_makes_every_figure_new(self):
        self.figure(self.after, "ex_a/01_a.png", image(20, 10))
        result = self.compare()
        self.assertEqual([f.status for f in result.figures], ["new"])

    def test_transparency_is_composited_over_white(self):
        write_rgba(self.after / "ex_a/01_a.png", 2, 1, bytes([0, 0, 0, 0, 255, 0, 0, 255]))
        self.assertEqual(review.read_rgb(self.after / "ex_a/01_a.png").pixels, bytes([255, 255, 255, 255, 0, 0]))

    def test_placement_records_are_diffed_by_content(self):
        record = {"figure": "01_a.png", "peak": {"label": "superiortemporal-lh", "mri_mm": [-45.4, 4.9, 67.4]}}
        (self.before / "ex_a").mkdir(parents=True)
        (self.after / "ex_a").mkdir(parents=True)
        (self.before / "ex_a/01_a.placement.json").write_text(json.dumps(record))
        (self.after / "ex_a/01_a.placement.json").write_text(json.dumps(record, indent=4))
        self.assertFalse(self.compare().needs_review)
        record["peak"]["label"] = "supramarginal-lh"
        (self.after / "ex_a/01_a.placement.json").write_text(json.dumps(record))
        result = self.compare()
        diff = result.placement["ex_a/01_a.placement.json"]
        self.assertIn('-    "label": "superiortemporal-lh"', diff)
        self.assertIn('+    "label": "supramarginal-lh"', diff)
        self.assertIn("supramarginal-lh", (self.out / "summary.md").read_text())

    def test_pull_request_needs_the_ticked_checklist_when_figures_changed(self):
        self.figure(self.before, "ex_a/01_a.png", image(20, 10))
        self.figure(self.after, "ex_a/01_a.png", image(20, 10, {(1, 1): bytes([255, 0, 0])}))
        body = self.root / "body.md"
        self.compare()
        check = ["check", str(self.out / "review.json"), "--pr-body", str(body)]
        self.assertIn("| `ex_a/01_a.png` | changed |", (self.out / "summary.md").read_text())
        with contextlib.redirect_stdout(io.StringIO()) as output:
            body.write_text("- [ ] I reviewed the changed gallery figures with the figure review checklist.\n")
            self.assertEqual(review.main(check), 1)
            self.assertIn("::error::", output.getvalue())
            body.write_text("Fixes the view.\n\n- [x] I reviewed the changed gallery figures with the figure review checklist.\n")
            self.assertEqual(review.main(check), 0)
        # Unchanged figures need no tick
        self.figure(self.after, "ex_a/01_a.png", image(20, 10))
        self.compare()
        body.write_text("")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(review.main(check), 0)
    def test_the_box_of_the_pull_request_template_is_the_one_checked(self):
        template = (REPO_ROOT / ".github/pull_request_template.md").read_text(encoding="utf-8")
        self.assertIn("- [ ] I reviewed the changed gallery figures", template)
        self.assertFalse(review.checklist_ticked(template))
        self.assertTrue(review.checklist_ticked(template.replace("- [ ] I reviewed the changed gallery figures", "- [x] I reviewed the changed gallery figures")))
        self.assertTrue((REPO_ROOT / review.CHECKLIST).is_file())


class ArtifactTests(unittest.TestCase):
    @staticmethod
    def artifact(identifier, run, branch, created, sha="0" * 40, expired=False, fork=False):
        return {"id": identifier, "expired": expired, "created_at": created,
                "workflow_run": {"id": run, "head_branch": branch, "head_sha": sha, "repository_id": 1, "head_repository_id": 2 if fork else 1}}

    def test_baseline_is_the_newest_good_run_of_the_branch(self):
        artifacts = [self.artifact(1, 10, "staging", "2026-12-01T00:00:00Z"),
                     self.artifact(2, 20, "staging", "2026-12-03T00:00:00Z"),
                     self.artifact(3, 30, "staging", "2026-12-04T00:00:00Z", fork=True),
                     self.artifact(4, 40, "staging", "2026-12-05T00:00:00Z", expired=True),
                     self.artifact(5, 50, "main", "2026-12-06T00:00:00Z"),
                     self.artifact(6, 60, "staging", "2026-12-07T00:00:00Z")]
        jobs = {10: [("CI / Browser & Docs / NativeBuild", "success")],
                20: [("CI / Browser & Docs / NativeBuild", "success"), ("CI / Browser & Docs / Site", "failure")],
                60: [("CI / Browser & Docs / NativeBuild", "failure")]}
        chosen = review.choose_baseline(artifacts, "staging", lambda run: jobs.get(run, []))
        self.assertEqual(chosen["id"], 2)
        self.assertIsNone(review.choose_baseline(artifacts, "feature/x", lambda run: jobs.get(run, [])))

    def test_release_notes_link_the_review_the_release_contains(self):
        artifacts = [self.artifact(7, 70, "staging", "2026-12-08T00:00:00Z", sha="a" * 40),
                     self.artifact(8, 80, "staging", "2026-12-09T00:00:00Z", sha="b" * 40)]
        notes = review.release_notes(artifacts, "mne-tools/mne-cpp", lambda sha: sha == "a" * 40)
        self.assertIn("https://github.com/mne-tools/mne-cpp/actions/runs/70/artifacts/7", notes)
        self.assertIn("figure-review-checklist.md", notes)
        self.assertIn("No figure review", review.release_notes(artifacts, "mne-tools/mne-cpp", lambda sha: False))


if __name__ == "__main__":
    unittest.main()
