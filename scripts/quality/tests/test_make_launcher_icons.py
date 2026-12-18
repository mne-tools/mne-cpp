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

from PIL import Image, ImageChops, ImageFilter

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
        self.assertEqual([icon.letters for icon in icons.ICONS], ["Sc", "An", "Br", "Az", "Dg", "In", "Tl", "Sd", "Da", "Ml", "Py", "Li"])

    def test_the_committed_icons_are_what_the_generator_renders(self):
        rendered = icons.family()
        self.assertEqual(icons.check_family(rendered), [])
        # Every icon has an artwork and every size it is used in
        for icon, _image in rendered.values():
            self.assertTrue((icons.ARTWORK / f"{icon.ident}.png").is_file(), icon.ident)
            self.assertTrue(icon.outputs(), icon.ident)
        scan = rendered["mne_scan"][0]
        self.assertIn((icons.REPO_ROOT / "doc/website/static/img/icon_mne_scan_256x256.png", 256), scan.outputs())
        # A changed file is found: another size, other pixels, none
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "icon.png"
            image = rendered["mne_scan"][1]
            self.assertEqual(icons.differs(image, path), "missing")
            image.resize((64, 64)).save(path)
            self.assertIn("instead of", icons.differs(image, path))
            Image.new("RGB", image.size, (0, 0, 0)).save(path)
            self.assertIn("pixels differ", icons.differs(image, path))

    def test_the_letters_share_size_left_edge_and_baseline(self):
        font, size = icons.letter_font()
        self.assertGreater(size, 400)
        for icon, image in icons.family().values():
            mask = Image.new("L", image.size, 0)
            pixels = image.load()
            target = icon.colour
            # The ink of the letters: the icon's colour above the artwork, inside the frame
            for y in range(icons.FRAME + 4, icons.BASELINE + 4):
                for x in range(icons.FRAME + 4, 700, 2):
                    if sum(abs(a - b) for a, b in zip(pixels[x, y], target)) < 60:
                        mask.putpixel((x, y), 255)
            left, _, _, bottom = mask.getbbox()
            self.assertLessEqual(abs(left - icons.LETTERS_LEFT), 2, icon.ident)
            # The baseline, or the descender of g, y and the overshoot of round letters below it
            self.assertLessEqual(abs(bottom - icons.BASELINE), 8, icon.ident)
        self.assertLess(icons.ink_left(font, "A"), icons.ink_left(font, "B"))

    def test_the_macos_documents_are_full_bleed_and_readable(self):
        macos = icons.make_macos_app_icon
        applications = [icon for icon in icons.ICONS if icon.folder is not None]
        self.assertEqual([icon.iconset for icon in applications],
                         ["mne_scan", "mne_analyze", "mne_browse", "mne_anonymize", "mne_digitize", "mne_inspect"])
        for icon in applications:
            document, assets = icons.letter_document(icon)
            # Beside the .icns the bundle takes as the icon of macOS 14 and 15
            self.assertTrue((icon.folder / f"{icon.iconset}.icns").is_file(), icon.ident)
            self.assertTrue((icon.folder / f"{icon.iconset}.icon" / "icon.json").is_file(), icon.ident)
            self.assertEqual([group["layers"][0]["image-name"] for group in document["groups"]], ["letters.png", "artwork.png"])
            # Flat: no specular highlight or translucency on any layer; only the letters cast the system's soft shadow,
            # which it draws below glass layers only
            letters_group, artwork_group = document["groups"]
            self.assertEqual((letters_group["layers"][0]["glass"], letters_group["shadow"]), (True, {"kind": "neutral", "opacity": icons.LETTER_SHADOW}))
            self.assertEqual((artwork_group["layers"][0]["glass"], artwork_group["shadow"]["kind"]), (False, "none"))
            for group in document["groups"]:
                self.assertEqual((group["specular"], group["translucency"]["enabled"]), (False, False), icon.ident)
            # Letters and artwork in the application's colour on white, readable; in the dark appearance the colour on
            # the dark plate; in the tinted and clear ones white, which the system tints
            fills = document["groups"][0]["layers"][0]["fill-specializations"]
            self.assertEqual(fills, [{"value": {"solid": macos.srgb(icons.light_colour(icon))}},
                                     {"appearance": "dark", "value": {"solid": macos.srgb(icons.dark_colour(icon))}},
                                     {"appearance": "tinted", "value": {"solid": macos.srgb(macos.WHITE)}}])
            self.assertEqual(document["groups"][1]["layers"][0]["fill-specializations"], fills)
            self.assertGreaterEqual(macos.contrast(icons.light_colour(icon), macos.WHITE), icons.LIGHT_CONTRAST, icon.ident)
            self.assertGreaterEqual(macos.contrast(icons.dark_colour(icon), macos.DARK_PLATE), icons.DARK_CONTRAST, icon.ident)
            self.assertEqual(document["fill-specializations"][0]["value"], {"solid": macos.srgb(macos.WHITE)})
            # No frame and no plate of our own: the letters' layer is transparent at the edges and around the letters
            letters = assets["letters.png"]
            self.assertEqual(letters.size, (icons.CANVAS, icons.CANVAS))
            for point in [(4, 512), (512, 4), (1019, 512), (512, 1019), (900, 900)]:
                self.assertEqual(letters.getpixel(point)[3], 0, (icon.ident, point))
            left, top, _, bottom = letters.getchannel("A").getbbox()
            self.assertLessEqual(abs(left - icons.LETTERS_LEFT), 2, icon.ident)
            self.assertLessEqual(abs(top - (icons.BASELINE - icons.CAP_HEIGHT)), 12, icon.ident)
            self.assertLessEqual(abs(bottom - icons.BASELINE), 120, icon.ident)
            # One colour under every alpha, so the system's fill leaves no dark or grey fringe in any appearance
            for name in ("letters.png", "artwork.png"):
                red, green, blue, alpha = assets[name].split()
                self.assertEqual([band.getextrema() for band in (red, green, blue)], [(255, 255)] * 3, (icon.ident, name))
                self.assertGreater(alpha.getextrema()[1], 200, (icon.ident, name))
            # The artwork as coverage of the icon's colour looks on white as the drawing of resources/design/icons
            coverage = icons.artwork_coverage(icon)
            with Image.open(icons.ARTWORK / f"{icon.ident}.png") as original:
                drawn = Image.new("RGBA", original.size, (255, 255, 255, 255))
                drawn.alpha_composite(original.convert("RGBA"))
            again = Image.new("RGBA", drawn.size, (255, 255, 255, 255))
            again.alpha_composite(Image.merge("RGBA", (*Image.new("RGB", drawn.size, icon.colour).split(), coverage)))
            difference = ImageChops.difference(drawn.convert("RGB"), again.convert("RGB")).convert("L").histogram()
            self.assertLess(sum(difference[64:]), drawn.size[0] * drawn.size[1] // 100, icon.ident)
            # The macOS layer strengthens it, keeping its shapes: nowhere fainter, at most a pixel wider, and stray
            # pixels below the floor gone
            layer = assets["artwork.png"].getchannel("A")
            self.assertEqual(ImageChops.subtract(coverage.point(lambda v: v if v >= icons.ARTWORK_FLOOR else 0), layer).getextrema()[1], 0, icon.ident)
            self.assertGreater(sum(layer.histogram()[1:]), sum(coverage.point(lambda v: v if v >= icons.ARTWORK_FLOOR else 0).histogram()[1:]), icon.ident)
            wider = coverage.point(lambda v: 255 if v >= icons.ARTWORK_FLOOR else 0).filter(ImageFilter.MaxFilter(icons.ARTWORK_SPREAD))
            self.assertEqual(ImageChops.subtract(layer.point(lambda v: 255 if v else 0), wider).getextrema()[1], 0, icon.ident)
        document, assets = icons.launcher_document()
        self.assertEqual(document["fill-specializations"][0]["value"], {"solid": macos.srgb(macos.WHITE)})
        self.assertEqual(document["groups"][0]["position"]["scale"], icons.BRAIN_SCALE)
        self.assertEqual(document["groups"][0]["shadow"], {"kind": "neutral", "opacity": icons.LETTER_SHADOW})
        self.assertEqual(assets["brain.svg"], icons.BRAIN.read_bytes())
        # A changed document is found: its icon.json, a layer, a layer too many
        with tempfile.TemporaryDirectory() as folder:
            scan = icons.ICONS[0]
            written = macos.write_icon_document(Path(folder), "mne_scan", *icons.letter_document(scan))
            self.assertEqual(icons.document_differs(written, *icons.letter_document(scan)), [])
            (written / "icon.json").write_text("{}\n", encoding="utf-8")
            Image.new("RGBA", (icons.CANVAS, icons.CANVAS), (255, 255, 255, 255)).save(written / "Assets" / "letters.png")
            (written / "Assets" / "frame.png").write_bytes(b"")
            problems = " ".join(icons.document_differs(written, *icons.letter_document(scan)))
            self.assertIn("icon.json: differs", problems)
            self.assertIn("letters.png", problems)
            self.assertIn("frame.png: not a layer", problems)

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
            artwork = icons.component_artwork((232, 100, 26), (0.2, 0.5, 0.3, 0.8), work, "tools")
            self.assertEqual(artwork.getpixel((4, 900))[3], 0)
            icon = icons.letter_icon(icons.ICONS[6], artwork)
            self.assertEqual(icon.size, (1024, 1024))
            self.assertEqual(icon.getpixel((4, 512)), (196, 78, 10))
            self.assertEqual(icon.getpixel((60, 512)), (255, 255, 255))
            sheet = work / "sheet.png"
            icons.contact_sheet([("tools", icon)], sheet)
            self.assertTrue(sheet.is_file())


if __name__ == "__main__":
    unittest.main()
