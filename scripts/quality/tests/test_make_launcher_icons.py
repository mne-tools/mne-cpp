# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
"""Tests of scripts/packaging/make_launcher_icons.py: the brain of the logo, the components' icons, their family."""

import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "packaging"))
import make_launcher_icons as icons  # noqa: E402


class MakeLauncherIconsTests(unittest.TestCase):
    def test_the_brain_is_the_logo_without_wordmark_and_crosses(self):
        elements = icons.brain_elements(icons.LOGO.read_text(encoding="utf-8"))
        self.assertEqual(len(elements), 74)
        # Neither the wordmark (from x = 201) nor the crosses (from x = 304, y < 160 on the right) are in it: every
        # corner of the polygons lies in the brain's box
        for element in elements:
            if element.startswith("<polygon"):
                numbers = [float(v) for v in re.split(r"[ ,]+", re.search(r'points="([^"]+)"', element).group(1).strip())]
                self.assertLessEqual(max(numbers[0::2]), 340.3)
                self.assertLessEqual(max(numbers[1::2]), 270.8)
        svg = icons.brain_svg(elements, fill="#000", stroke=("#000", 2.0))
        x0, y0, width, height = (float(v) for v in re.search(r'viewBox="([^"]+)"', svg).group(1).split())
        self.assertEqual(width, height)
        self.assertEqual(set(re.findall(r'fill="([^"]+)"', svg)), {"#000"})
        self.assertIn('stroke-width="2.0"', svg)
        # The committed brain is the same extraction
        self.assertEqual(icons.BRAIN.read_text(encoding="utf-8"), icons.brain_svg(elements, margin=0.0))

    def test_the_components_take_the_hue_of_the_entry_above(self):
        self.assertEqual(list(icons.COMPONENTS), ["tools", "sdk", "sample-data", "models", "python-env"])
        letters = [entry[0] for entry in icons.COMPONENTS.values()]
        self.assertEqual(letters, ["Tl", "Sd", "Da", "Ml", "Py"])
        # The tools take MNE Launcher's former orange, the SDK the tools' former slate
        self.assertEqual(icons.COMPONENTS["tools"][1], (196, 78, 10))
        self.assertEqual(icons.COMPONENTS["sdk"][1], (70, 86, 108))
        for cid in icons.COMPONENTS:
            for size in (128, 256):
                path = icons.COMPONENT_ICONS / f"icon_{cid}_{size}x{size}.png"
                self.assertEqual(Image.open(path).size, (size, size), path)
        self.assertEqual(Image.open(icons.COMPONENT_ICONS / "icon_runtime_256x256.png").size, (256, 256))

    def test_icons_are_drawn_as_rounded_squares_with_their_frame(self):
        icon = Image.open(icons.COMPONENT_ICONS / "icon_tools_256x256.png").convert("RGBA")
        drawn = icons.catalog_rendering(icon, 64)
        self.assertEqual(drawn.size, (64, 64))
        self.assertEqual(drawn.getpixel((0, 0))[3], 0)
        self.assertEqual(drawn.getpixel((32, 32))[3], 255)
        # The frame along the rounded corner keeps the icon's colour
        r, g, b, a = drawn.getpixel((4, 4))
        self.assertGreater(a, 100)
        self.assertGreater(r, b + 40)
        # An icon without a frame (the window's brain on white) is only rounded
        brain = Image.open(icons.APP_ICONS / "icon_mne_launcher_256x256.png").convert("RGBA")
        self.assertEqual(icons.catalog_rendering(brain, 64).getpixel((32, 0))[:3], (255, 255, 255))

    @unittest.skipIf(shutil.which("rsvg-convert") is None, "rsvg-convert is needed")
    def test_renders_the_menu_bar_image_and_a_component(self):
        elements = icons.brain_elements(icons.LOGO.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as folder:
            work = Path(folder)
            mask = icons.menubar_mask(elements, work)
            self.assertEqual(mask.size, (44, 44))
            covered = sum(1 for v in mask.getdata() if v > 128)
            self.assertTrue(150 < covered < 44 * 44 // 2, covered)
            icon = icons.component_icon("Tl", (196, 78, 10), (232, 100, 26), (0.2, 0.5, 0.3, 0.8), work)
            self.assertEqual(icon.size, (1024, 1024))
            self.assertEqual(icon.getpixel((4, 512))[:3], (196, 78, 10))
            self.assertEqual(icon.getpixel((60, 512))[:3], (255, 255, 255))
            sheet = work / "sheet.png"
            icons.contact_sheet([("tools", icon)], sheet)
            self.assertTrue(sheet.is_file())


if __name__ == "__main__":
    unittest.main()
