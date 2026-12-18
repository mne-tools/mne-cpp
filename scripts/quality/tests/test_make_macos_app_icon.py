# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
"""Tests of scripts/packaging/make_macos_app_icon.py: square icons become rounded macOS icons."""

import sys
import tempfile
import unittest
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "packaging"))
import make_macos_app_icon as icon  # noqa: E402


def square_icon(frame: int = 16, colour=(31, 101, 176), margin: int = 0) -> Image.Image:
    """A white 1024 square with a coloured frame (inset by a white margin) and a dark block in its middle."""
    image = Image.new("RGBA", (1024, 1024), (255, 255, 255, 255))
    draw = ImageDraw.Draw(image)
    if frame > 0:
        draw.rectangle((margin, margin, 1023 - margin, 1023 - margin), fill=colour + (255,))
    draw.rectangle((margin + frame, margin + frame, 1023 - margin - frame, 1023 - margin - frame), fill=(255, 255, 255, 255))
    draw.rectangle((462, 462, 561, 561), fill=(0, 0, 0, 255))
    return image


class MakeMacosAppIconTests(unittest.TestCase):
    def test_frame_is_measured(self):
        self.assertEqual(icon.frame_of(square_icon(16)), (16, 16, (31, 101, 176)))
        self.assertEqual(icon.frame_of(square_icon(20, margin=10)), (30, 20, (31, 101, 176)))
        self.assertEqual(icon.frame_of(square_icon(0))[:2], (0, 0))

    def test_corners_are_transparent_and_the_body_is_rounded(self):
        rounded = icon.rounded_icon(square_icon())
        self.assertEqual(rounded.size, (1024, 1024))
        # The corners of the canvas and of the 824 body are outside the superellipse
        for corner in [(0, 0), (1023, 0), (110, 110), (913, 110)]:
            self.assertLess(rounded.getpixel(corner)[3], 40, corner)
        # The middle of each side of the body carries the frame colour, the centre the drawing
        self.assertEqual(rounded.getpixel((512, 103))[:3], (31, 101, 176))
        self.assertEqual(rounded.getpixel((103, 512))[:3], (31, 101, 176))
        self.assertEqual(rounded.getpixel((512, 512)), (0, 0, 0, 255))
        self.assertEqual(rounded.getpixel((300, 512)), (255, 255, 255, 255))

    def test_a_frame_inset_by_a_margin_follows_the_outline(self):
        rounded = icon.rounded_icon(square_icon(20, margin=10))
        self.assertEqual(rounded.getpixel((512, 103))[:3], (31, 101, 176))
        # No second, square frame inside the rounded one
        self.assertEqual(rounded.getpixel((130, 512)), (255, 255, 255, 255))

    def test_writes_every_size_of_the_iconset(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "square.png"
            square_icon().save(source)
            icon.write(source, Path(tmp), "app")
            iconset = Path(tmp) / "app.iconset"
            for size in icon.SIZES:
                self.assertEqual(Image.open(iconset / f"icon_{size}x{size}.png").size, (size, size))
                self.assertEqual(Image.open(iconset / f"icon_{size}x{size}@2x.png").size, (2 * size, 2 * size))

    def test_colours_reach_the_contrast_asked_for(self):
        self.assertAlmostEqual(icon.contrast(icon.WHITE, icon.BLACK), 21.0)
        self.assertAlmostEqual(icon.contrast(icon.WHITE, icon.WHITE), 1.0)
        # A light yellow is darkened until white on it reads, a dark violet lightened until it reads on the dark plate
        darkened = icon.with_contrast((219, 170, 0), icon.WHITE, 3.0, icon.BLACK)
        self.assertGreaterEqual(icon.contrast(darkened, icon.WHITE), 3.0)
        self.assertLess(icon.contrast(icon.with_contrast((219, 170, 0), icon.WHITE, 2.9, icon.BLACK), icon.WHITE), 3.1)
        lightened = icon.with_contrast((94, 53, 177), icon.DARK_PLATE, 4.5, icon.WHITE)
        self.assertGreaterEqual(icon.contrast(lightened, icon.DARK_PLATE), 4.5)
        # A colour that already reads stays as it is
        self.assertEqual(icon.with_contrast((31, 101, 176), icon.WHITE, 3.0, icon.BLACK), (31, 101, 176))

    def test_writes_an_icon_composer_document(self):
        group = icon.layer_group("letters", "letters.png", ((31, 101, 176), (85, 138, 195)))
        self.assertEqual(group["layers"][0]["fill-specializations"][1:],
                         [{"appearance": "dark", "value": {"solid": "srgb:0.33333,0.54118,0.76471,1.00000"}},
                          {"appearance": "tinted", "value": {"solid": "srgb:1.00000,1.00000,1.00000,1.00000"}}])
        self.assertNotIn("position", group)
        # Flat, every effect off explicitly
        self.assertIs(group["layers"][0]["glass"], False)
        self.assertEqual((group["shadow"]["kind"], group["specular"], group["translucency"]["enabled"]), ("none", False, False))
        self.assertNotIn("fill-specializations", icon.layer_group("brain", "brain.svg")["layers"][0])
        # A soft shadow: the system draws it below glass layers only; specular highlight and translucency stay off
        shadowed = icon.layer_group("letters", "letters.png", shadow=0.35)
        self.assertEqual((shadowed["layers"][0]["glass"], shadowed["shadow"], shadowed["specular"], shadowed["translucency"]["enabled"]),
                         (True, {"kind": "neutral", "opacity": 0.35}, False, False))
        self.assertEqual(icon.layer_group("brain", "brain.svg", scale=2.0)["position"]["scale"], 2.0)
        document = icon.icon_document({"solid": icon.srgb(icon.WHITE)}, [group])
        self.assertEqual(document["supported-platforms"], {"squares": ["macOS"]})
        self.assertEqual(document["fill-specializations"][1]["appearance"], "dark")
        text = icon.icon_json(document)
        # As Icon Composer writes it: sorted keys and " : "
        self.assertTrue(text.startswith('{\n  "fill-specializations" : ['), text[:40])
        with tempfile.TemporaryDirectory() as tmp:
            folder = icon.write_icon_document(Path(tmp), "app", document, {"letters.png": Image.new("RGBA", (8, 8)), "brain.svg": b"<svg/>"})
            self.assertEqual(folder.name, "app.icon")
            self.assertEqual((folder / "icon.json").read_text(encoding="utf-8"), text)
            self.assertEqual(sorted(path.name for path in (folder / "Assets").iterdir()), ["brain.svg", "letters.png"])
            # Written again, a layer no longer in it is gone
            icon.write_icon_document(Path(tmp), "app", document, {"brain.svg": b"<svg/>"})
            self.assertEqual([path.name for path in (folder / "Assets").iterdir()], ["brain.svg"])

    def test_refuses_a_non_square_icon(self):
        with self.assertRaises(ValueError):
            icon.rounded_icon(Image.new("RGBA", (100, 80)))


if __name__ == "__main__":
    unittest.main()
