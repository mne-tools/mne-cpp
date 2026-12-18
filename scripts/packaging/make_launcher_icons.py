#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
"""Render the icons of MNE-CPP's applications and components, and of MNE Launcher ("MNE-CPP" in its window).

One generator for every icon, so they cannot drift apart. The applications (MNE Scan, MNE Analyze, MNE Browse, MNE
Anonymize, MNE Digitize, MNE Inspect) and the components of the launcher's catalog (the command-line tools, the C++
SDK, the sample data, the AI models, the Python environment and the runtime) share one family: a white square with a
frame of the icon's colour at its edge, two letters of that colour in Source Sans 3 (``resources/fonts``, the font
mne_viz bundles) with the same cap height, left edge and baseline, and the icon's own artwork in the lower part -
the waves of Scan, Analyze, Browse and the libraries, the pixel squares of Anonymize, the dots of Digitize, the lines
of Inspect, a ribbon for each component. The artwork lies in ``resources/design/icons/<id>.png`` (1024 x 1024, RGBA):
the applications' and the runtime's were taken from their 2.x icons (the drawing below the letters, white made
transparent, the frame left out), the components' are rendered here (``--artwork``). From them it writes every size
an application uses - ``<prefix>_<n>x<n>.png`` from 16 to 1024, the ``.ico``, the macOS ``.iconset`` and ``.icns``
(scripts/packaging/make_macos_app_icon.py), the logos of ``resources/<app>/images`` and the website's
``doc/website/static/img/icon_*_256x256.png`` - and the components' ``resources/components/images``. ``--check``
renders them again and compares them with the committed files (scripts/quality/tests/test_make_launcher_icons.py).

macOS 26 and later draw an application's icon themselves from its Icon Composer document ``<app>.icon`` (beside the
``.icns``, compiled into the bundle by cmake/MneApplication.cmake): the family's white field, full bleed for the
system's mask, without a frame of our own (the system draws the shape and its edge), and flat - no specular highlight
or translucency on any layer; only the letters (and MNE Launcher's brain) cast the system's soft shadow
(LETTER_SHADOW), which it draws below glass layers only, so they are glass without the highlight. In front of the white, in the application's colour
(darkened until it reaches 3:1 on white: MNE Browse's green, MNE Inspect's yellow), the letters at the same cap height,
left edge and baseline (layer ``letters.png``) and the artwork (``artwork.png``: the coverage of the file of
``resources/design/icons`` as one colour, so no shade or dark fringe of the 2.x drawing shows when the system fills
it, its faint strokes strengthened a little so the waves and lines do not vanish at 32 px and below). Both layers
are white with only their alpha varying; their fill gives the colour: in the dark appearance the application's colour
(lightened until it reaches 4.5:1) on a dark background, in the tinted and clear ones white, which the system tints.
MNE Launcher's document has the brain (``MNE-CPP_Brain.svg``) on white, flat as well, with the same soft shadow.

MNE Launcher carries the MNE-CPP logo (D63): the low-poly brain of ``resources/design/logos/MNE-CPP_Logo.svg``
without the wordmark and without the crosses beside it. This script extracts the brain into
``resources/design/logos/MNE-CPP_Brain.svg`` and renders, with ``rsvg-convert`` for exact colours:

* ``icon_mne_launcher_<n>x<n>.png`` and ``icon_mne_launcher.ico``: the brain on a white square (the frame reads RGB
  PNGs only, and the window draws it as a rounded square like the other applications' icons), and the website's
  ``icon_mne_launcher_256x256.png``,
* ``mne_launcher.iconset`` and ``mne_launcher.icns``: the macOS icon, the brain on the white rounded body
  (scripts/packaging/make_macos_app_icon.py), and ``mne_launcher.icon``, that of macOS 26 and later,
* ``icon_mne_launcher_menubar_mask_44x44.png``: the coverage of the monochrome menu-bar icon of macOS (a template
  image: the outline of the brain with the facets where the logo breaks up), grey = alpha, black is drawn,
* ``icon_mne_launcher_tray_64x64.png`` with ``icon_mne_launcher_tray_mask_64x64.png``: the brain in its colours for
  the tray of Windows and Linux, the colour and its coverage.

The components' hues follow the catalog's order (tools, SDK, sample data, AI models, Python): each takes the former hue
of the entry above it, so the command-line tools take the orange MNE Launcher had; the runtime keeps the brown "Li" of
the libraries. ``--contact-sheet`` writes every application and component icon side by side at 64 and 128 px, as the
catalog draws them.

Usage:
    python3 scripts/packaging/make_launcher_icons.py [--artwork] [--contact-sheet sheet.png]
    python3 scripts/packaging/make_launcher_icons.py --check

Needs Pillow; rsvg-convert for the launcher's icons and --artwork; macOS iconutil for the .icns.
"""

from __future__ import annotations

import argparse
import math
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont, ImageOps

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_macos_app_icon  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
LOGO = REPO_ROOT / "resources" / "design" / "logos" / "MNE-CPP_Logo.svg"
BRAIN = REPO_ROOT / "resources" / "design" / "logos" / "MNE-CPP_Brain.svg"
APP_ICONS = REPO_ROOT / "src" / "apps" / "mne_launcher" / "app" / "resources" / "images" / "appIcons"
COMPONENT_ICONS = REPO_ROOT / "resources" / "components" / "images"
FONT = REPO_ROOT / "resources" / "fonts" / "SourceSans3-Regular.ttf"
APP_SIZES = [16, 32, 48, 64, 96, 128, 256, 1024]
CANVAS = 1024

ARTWORK = REPO_ROOT / "resources" / "design" / "icons"
WEBSITE = REPO_ROOT / "doc" / "website" / "static" / "img"
FRAME = 16  # the frame at the edge of the 1024 icon
LIGHT_CONTRAST = 3.0  # of the letters and artwork on the white background of the macOS icon (large text, WCAG 2)
ARTWORK_GAMMA = 0.6  # the artwork's coverage in the macOS icon is raised to this power: faint strokes become stronger
ARTWORK_SPREAD = 3  # and widened by a maximum filter of this size (pixels of the 1024 canvas)
ARTWORK_FLOOR = 16  # coverage below this (6 %) is left out first: stray pixels of the 2.x artwork the gamma would show
DARK_CONTRAST = 4.5  # of the letters and artwork on the dark background of the dark appearance
LETTER_SHADOW = 0.35  # the opacity of the system's soft shadow below the letters and MNE Launcher's brain
BRAIN_SCALE = 2.2  # the brain of MNE Launcher's macOS icon: 2.2 x 328 points, 70 % of the 1024 canvas
CAP_HEIGHT = 330  # the letters' cap height
LETTERS_LEFT = 116  # the left edge of the first letter's ink
BASELINE = 462  # the letters' baseline
ICO_SIZES = [(16, 16), (32, 32), (48, 48), (64, 64), (96, 96), (128, 128), (256, 256)]

# The components in the catalog's order with their letters, the colour of frame and letters (text-safe on white)
# and of the waves; each takes the hue the entry above it had: tools the launcher's orange, the SDK the tools'
# slate, the sample data the SDK's blue, the models the data's green, Python the models' violet (made deeper than
# MNE Anonymize's, which shares the hue)
COMPONENTS = {
    "tools": ("Tl", (196, 78, 10), (232, 100, 26), (0.18, 0.55, 0.30, 0.82)),
    "sdk": ("Sd", (70, 86, 108), (120, 136, 160), (0.30, 0.20, 0.70, 0.62)),
    "sample-data": ("Da", (44, 52, 150), (92, 108, 214), (0.12, 0.40, 0.66, 0.90)),
    "models": ("Ml", (46, 122, 22), (92, 168, 48), (0.40, 0.75, 0.15, 0.55)),
    "python-env": ("Py", (128, 30, 136), (184, 84, 190), (0.25, 0.48, 0.85, 0.35)),
}


class LetterIcon:
    """An icon of the family: its letters and colour, and where its sizes go."""

    def __init__(self, ident: str, letters: str, colour: tuple[int, int, int], folder: str = "", prefix: str = "", iconset: str = "",
                 extra: tuple[tuple[str, int], ...] = ()):
        self.ident = ident
        self.letters = letters
        self.colour = colour
        self.folder = REPO_ROOT / folder if folder else None
        self.prefix = prefix
        self.iconset = iconset
        self.extra = [(REPO_ROOT / path, size) for path, size in extra]

    def outputs(self) -> list[tuple[Path, int]]:
        """The PNG files and their sizes."""
        files = list(self.extra)
        if self.folder is not None:
            files += [(self.folder / f"{self.prefix}_{size}x{size}.png", size) for size in APP_SIZES]
        return files


# Every icon of the family, the applications first, in the order of the contact sheet
ICONS = [
    LetterIcon("mne_scan", "Sc", (31, 101, 176), "src/apps/mne_scan/app/resources/images/appIcons", "icon_mne_scan", "mne_scan",
               (("resources/mne_scan/images/mne_scan_logo_128.png", 128), ("doc/website/static/img/icon_mne_scan_256x256.png", 256))),
    LetterIcon("mne_analyze", "An", (224, 53, 111), "src/apps/mne_analyze/app/resources/images/appIcons", "icon_mne-analyze", "mne_analyze",
               (("doc/website/static/img/icon_mne-analyze_256x256.png", 256),)),
    LetterIcon("mne_browse", "Br", (91, 186, 71), "src/apps/mne_browse/Resources/Images/ApplicationIcons", "icon_browse", "mne_browse",
               (("doc/website/static/img/icon_mne-browse_256x256.png", 256),)),
    LetterIcon("mne_anonymize", "Az", (94, 53, 177), "src/apps/mne_anonymize/app/resources/images/appIcons", "icon_mne_anonymize", "mne_anonymize",
               (("resources/mne_anonymize/images/mne_anonymize_logo_128.png", 128), ("doc/website/static/img/icon_mne_anonymize_256x256.png", 256))),
    LetterIcon("mne_digitize", "Dg", (0, 122, 116), "src/apps/mne_digitize/app/resources/images/appIcons", "icon_mne_digitize", "mne_digitize",
               (("resources/mne_digitize/images/mne_digitize_logo_128.png", 128), ("doc/website/static/img/icon_mne_digitize_256x256.png", 256))),
    LetterIcon("mne_inspect", "In", (219, 170, 0), "src/apps/mne_inspect/resources/images/appIcons", "icon_mne_inspect", "mne_inspect",
               (("doc/website/static/img/icon_mne_inspect_256x256.png", 256),)),
] + [
    LetterIcon(cid, letters, colour, extra=((f"resources/components/images/icon_{cid}_128x128.png", 128), (f"resources/components/images/icon_{cid}_256x256.png", 256)))
    for cid, (letters, colour, _wave, _shape) in COMPONENTS.items()
] + [
    LetterIcon("runtime", "Li", (93, 53, 42), extra=(("resources/components/images/icon_runtime_128x128.png", 128), ("resources/components/images/icon_runtime_256x256.png", 256),
                                                     ("doc/website/static/img/icon_mne-lib_256x256.png", 256))),
]


def brain_elements(svg: str) -> list[str]:
    """The polygons and paths of the brain: the shapes before the first group (the wordmark and the crosses)."""
    start = svg.index("<polygon")
    end = svg.index("<g>", start)
    return re.findall(r"<(?:polygon|path)\b[^>]*/>", svg[start:end], re.S)


def brain_svg(elements: list[str], fill: str | None = None, stroke: tuple[str, float] | None = None, margin: float = 6.0) -> str:
    """A square SVG of the brain, optionally in one colour and with a stroke that closes the gaps between facets."""
    # The brain spans x 12.5 to 340.3 and y 0 to 270.8 in the logo's coordinates
    left, top, right, bottom = 12.462 - margin, 0.0 - margin, 340.251 + margin, 270.775 + margin
    side = max(right - left, bottom - top)
    x0 = left - (side - (right - left)) / 2.0
    y0 = top - (side - (bottom - top)) / 2.0
    shapes = []
    for element in elements:
        element = re.sub(r"\s+", " ", element)
        if fill is not None:
            element = re.sub(r'fill="[^"]+"', f'fill="{fill}"', element)
        if stroke is not None:
            element = element.replace("/>", f' stroke="{stroke[0]}" stroke-width="{stroke[1]}" stroke-linejoin="round"/>')
        shapes.append(element)
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{x0:.3f} {y0:.3f} {side:.3f} {side:.3f}" '
            f'width="{side:.3f}" height="{side:.3f}">\n' + "\n".join(shapes) + "\n</svg>\n")


def render(svg: str, size: int, work: Path, name: str) -> Image.Image:
    """Renders an SVG with rsvg-convert, size x size."""
    source = work / f"{name}.svg"
    target = work / f"{name}.png"
    source.write_text(svg, encoding="utf-8")
    subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size), str(source), "-o", str(target)], check=True)
    return Image.open(target).convert("RGBA")


def on_white(image: Image.Image) -> Image.Image:
    """The image on a white square, opaque."""
    white = Image.new("RGBA", image.size, (255, 255, 255, 255))
    white.alpha_composite(image)
    return white


def menubar_mask(elements: list[str], work: Path, side: int = 44) -> Image.Image:
    """The coverage of the menu-bar icon: the outline of the brain and the facets where the logo breaks up."""
    big = 704
    closed = ImageOps.expand(render(brain_svg(elements, "#000", ("#000", 16.0)), big, work, "closed").split()[3], border=40, fill=0)
    # The silhouette without holes: what the outside does not reach
    solid = closed.point(lambda v: 255 if v >= 128 else 0)
    ImageDraw.floodfill(solid, (0, 0), 128)
    solid = ImageChops.lighter(closed, solid.point(lambda v: 0 if v == 128 else 255).filter(ImageFilter.MinFilter(3)))
    inner = solid.filter(ImageFilter.MinFilter(53))
    ring = ImageChops.subtract(solid, inner)
    facets = ImageOps.expand(render(brain_svg(elements, "#000", ("#000", 2.0)), big, work, "facets").split()[3], border=40, fill=0)
    gaps = ImageChops.subtract(inner, facets).filter(ImageFilter.MaxFilter(9))
    mask = ImageChops.lighter(ring, ImageChops.multiply(gaps, inner))
    return mask.crop((40, 40, 40 + big, 40 + big)).resize((side, side), Image.LANCZOS)


def ribbon_svg(colour: tuple[int, int, int], shape: tuple[float, float, float, float], size: int = CANVAS) -> str:
    """The ribbon of waves of the application icons: thin curves between two waves, fading towards the back."""
    a, b, c, d = shape

    def wave(x: float, phase: float) -> float:
        u = x / size
        bumps = (0.55 * math.exp(-((u - a) / 0.09) ** 2) - 0.45 * math.exp(-((u - b) / 0.08) ** 2) + 0.6 * math.exp(-((u - c) / 0.07) ** 2)
                 + 0.25 * math.sin(2.0 * math.pi * (u * 1.6 + d + phase)))
        return size * (0.80 - 0.11 * bumps)

    lines = []
    count = 64
    for k in range(count + 1):
        t = k / count
        points = []
        for i in range(0, 129):
            x = size * i / 128.0
            y = (1.0 - t) * (wave(x, 0.22) - 0.07 * size * math.sin(math.pi * (0.2 + 0.8 * x / size))) + t * wave(x, 0.0)
            points.append(f"{x:.1f},{y:.1f}")
        opacity = 0.12 + 0.88 * t ** 2
        width = 3.0 if k < count else 9.0
        lines.append(f'<polyline fill="none" stroke="rgb{colour}" stroke-opacity="{opacity:.3f}" stroke-width="{width}" '
                     f'stroke-linejoin="round" points="{" ".join(points)}"/>')
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}">\n' + "\n".join(lines) + "\n</svg>\n"


def letter_font() -> tuple[ImageFont.FreeTypeFont, int]:
    """Source Sans 3 at the size whose cap height is CAP_HEIGHT, and that size."""
    probe = ImageFont.truetype(str(FONT), 1000)
    _, top, _, bottom = probe.getbbox("H", anchor="ls")
    size = round(CAP_HEIGHT * 1000 / (bottom - top))
    return ImageFont.truetype(str(FONT), size), size


def ink_left(font: ImageFont.FreeTypeFont, letter: str) -> int:
    """How far right of its origin the ink of @p letter begins (its left side bearing; getbbox() reports the origin)."""
    probe = Image.new("L", (2 * CANVAS, CANVAS), 0)
    ImageDraw.Draw(probe).text((CANVAS // 2, CANVAS // 2), letter, font=font, fill=255, anchor="ls")
    return probe.getbbox()[0] - CANVAS // 2


def draw_letters(image: Image.Image, icon: LetterIcon, fill: int | tuple[int, ...] | None = None) -> None:
    """Draws the icon's letters at the common cap height, left edge and baseline, in its colour or in @p fill."""
    font, _ = letter_font()
    ImageDraw.Draw(image).text((LETTERS_LEFT - ink_left(font, icon.letters[0]), BASELINE), icon.letters, font=font,
                               fill=icon.colour + (255,) if fill is None else fill, anchor="ls")


def letter_icon(icon: LetterIcon, artwork: Image.Image) -> Image.Image:
    """An icon of the family at 1024: white, the artwork, the letters on the common baseline and left edge, the frame."""
    image = Image.new("RGBA", (CANVAS, CANVAS), (255, 255, 255, 255))
    image.alpha_composite(artwork.convert("RGBA"))
    draw_letters(image, icon)
    ImageDraw.Draw(image).rectangle((0, 0, CANVAS - 1, CANVAS - 1), outline=icon.colour + (255,), width=FRAME)
    return image.convert("RGB")


def light_colour(icon: LetterIcon) -> tuple[int, int, int]:
    """The letters and artwork of the icon's macOS document: its colour, darkened until it reaches LIGHT_CONTRAST on
    white."""
    return make_macos_app_icon.with_contrast(icon.colour, make_macos_app_icon.WHITE, LIGHT_CONTRAST, make_macos_app_icon.BLACK)


def dark_colour(icon: LetterIcon) -> tuple[int, int, int]:
    """The letters and artwork of the dark appearance: the icon's colour, lightened until it reaches DARK_CONTRAST."""
    return make_macos_app_icon.with_contrast(icon.colour, make_macos_app_icon.DARK_PLATE, DARK_CONTRAST, make_macos_app_icon.WHITE)


def white_layer(coverage: Image.Image) -> Image.Image:
    """A layer of the macOS document: white everywhere, @p coverage its alpha. The system fills the layer with the
    colour of the appearance; one colour under every alpha leaves no dark fringe where it blends or tints."""
    layer = Image.new("RGBA", coverage.size, make_macos_app_icon.WHITE + (0,))
    layer.putalpha(coverage)
    return layer


def letters_coverage(icon: LetterIcon) -> Image.Image:
    """The coverage of the icon's letters, 0 to 255."""
    coverage = Image.new("L", (CANVAS, CANVAS), 0)
    draw_letters(coverage, icon, 255)
    return coverage


def artwork_coverage(icon: LetterIcon) -> Image.Image:
    """The coverage of the icon's artwork as one colour, 0 to 255: per pixel the alpha at which the icon's colour over
    white matches the artwork over white best (least squares over R, G and B), clamped to 0..1.

    The artwork of the 2.x icons has shades of the colour and dark anti-aliased pixels under a low alpha (its white was
    made transparent); recoloured as they are they show as grey fringes. As coverage of one colour the drawing looks
    the same on white, and any colour can fill it."""
    with Image.open(ARTWORK / f"{icon.ident}.png") as artwork:
        on_white = Image.new("RGBA", artwork.size, make_macos_app_icon.WHITE + (255,))
        on_white.alpha_composite(artwork.convert("RGBA"))
    ink = ImageChops.invert(on_white.convert("RGB"))
    weights = [255 - value for value in icon.colour]
    norm = sum(weight * weight for weight in weights)
    coverage = Image.new("L", ink.size, 0)
    for band, weight in zip(ink.split(), weights):
        if weight:
            coverage = ImageChops.add(coverage, band.point(lambda v, w=weight: round(v * w * 255 / norm)))
    return coverage


def strengthened(coverage: Image.Image) -> Image.Image:
    """@p coverage with its faint strokes stronger (ARTWORK_GAMMA) and a little wider (ARTWORK_SPREAD), shapes kept:
    the macOS icon is drawn down to 16 px, where the 2.x artwork's thin, faint waves and lines would vanish. Coverage
    below ARTWORK_FLOOR is dropped first, so stray pixels of the 2.x artwork do not become visible."""
    floored = coverage.point(lambda v: v if v >= ARTWORK_FLOOR else 0)
    return floored.filter(ImageFilter.MaxFilter(ARTWORK_SPREAD)).point(lambda v: round(255 * (v / 255) ** ARTWORK_GAMMA))


def letter_document(icon: LetterIcon) -> tuple[dict, dict[str, Image.Image | bytes]]:
    """The Icon Composer document of an application of the family and its layers: the letters in front of the artwork."""
    colours = (light_colour(icon), dark_colour(icon))
    document = make_macos_app_icon.icon_document({"solid": make_macos_app_icon.srgb(make_macos_app_icon.WHITE)},
                                                 [make_macos_app_icon.layer_group("letters", "letters.png", colours, shadow=LETTER_SHADOW),
                                                  make_macos_app_icon.layer_group("artwork", "artwork.png", colours)])
    return document, {"letters.png": white_layer(letters_coverage(icon)), "artwork.png": white_layer(strengthened(artwork_coverage(icon)))}


def launcher_document() -> tuple[dict, dict[str, Image.Image | bytes]]:
    """The Icon Composer document of MNE Launcher: the brain in its colours on white."""
    document = make_macos_app_icon.icon_document({"solid": make_macos_app_icon.srgb(make_macos_app_icon.WHITE)},
                                                 [make_macos_app_icon.layer_group("brain", "brain.svg", scale=BRAIN_SCALE, shadow=LETTER_SHADOW)])
    return document, {"brain.svg": BRAIN.read_bytes()}


def component_artwork(wave: tuple[int, int, int], shape: tuple[float, float, float, float], work: Path, name: str) -> Image.Image:
    """The ribbon of a component, inside the frame, transparent around it."""
    ribbon = render(ribbon_svg(wave, shape), CANVAS, work, f"ribbon-{name}")
    inside = Image.new("L", (CANVAS, CANVAS), 0)
    ImageDraw.Draw(inside).rectangle((FRAME, FRAME, CANVAS - 1 - FRAME, CANVAS - 1 - FRAME), fill=255)
    ribbon.putalpha(ImageChops.multiply(ribbon.split()[3], inside))
    return ribbon


def family() -> dict[str, tuple[LetterIcon, Image.Image]]:
    """Every icon of the family at 1024, from the artwork in resources/design/icons."""
    rendered = {}
    for icon in ICONS:
        with Image.open(ARTWORK / f"{icon.ident}.png") as artwork:
            rendered[icon.ident] = (icon, letter_icon(icon, artwork))
    return rendered


def sized(image: Image.Image, size: int) -> Image.Image:
    return image if image.size == (size, size) else image.resize((size, size), Image.LANCZOS)


def icon_at(icon: LetterIcon, image: Image.Image, size: int) -> Image.Image:
    """The icon at @p size; small sizes keep a frame of at least one whole pixel, which resampling would wash out."""
    scaled = sized(image, size).copy()
    if size * FRAME < CANVAS * 2:
        ImageDraw.Draw(scaled).rectangle((0, 0, size - 1, size - 1), outline=icon.colour, width=1)
    return scaled


def write_family(rendered: dict[str, tuple[LetterIcon, Image.Image]]) -> None:
    """Writes every size of every icon, the .ico and the macOS icon of the applications."""
    for icon, image in rendered.values():
        for path, size in icon.outputs():
            path.parent.mkdir(parents=True, exist_ok=True)
            icon_at(icon, image, size).save(path)
        if icon.folder is not None:
            image.save(icon.folder / f"{icon.prefix}.ico", sizes=ICO_SIZES, append_images=[icon_at(icon, image, side) for side, _ in ICO_SIZES])
            make_macos_app_icon.write_icon(make_macos_app_icon.rounded_icon(image), icon.folder, icon.iconset)
            make_macos_app_icon.write_icon_document(icon.folder, icon.iconset, *letter_document(icon))


def differs(expected: Image.Image, path: Path, mode: str = "RGB") -> str:
    """Why the file at @p path is not @p expected (small differences of the font rasteriser are allowed); empty if it is.

    @p mode is what is compared: "RGB", or "RGBA" for a layer with transparency."""
    if not path.is_file():
        return "missing"
    with Image.open(path) as opened:
        actual = opened.convert(mode)
    if actual.size != expected.size:
        return f"{actual.size[0]} x {actual.size[1]} instead of {expected.size[0]} x {expected.size[1]}"
    difference = ImageChops.difference(actual, expected.convert(mode))
    if mode == "RGBA":
        difference = ImageChops.lighter(difference.convert("RGB"), Image.merge("RGB", [difference.split()[3]] * 3))
    difference = difference.convert("L")
    histogram = difference.histogram()
    # Another FreeType draws the edges of the letters a little differently: those few pixels may differ
    large = sum(histogram[48:])
    if large > max(4, expected.size[0] * expected.size[1] // 200):
        return f"{large} pixels differ"
    return ""


def document_differs(folder: Path, document: dict, assets: dict[str, Image.Image | bytes]) -> list[str]:
    """Why the Icon Composer document @p folder is not @p document with @p assets; empty if it is."""
    problems = []
    name = folder.relative_to(REPO_ROOT) if folder.is_relative_to(REPO_ROOT) else folder
    json_file = folder / "icon.json"
    if not json_file.is_file():
        return [f"{name}: missing"]
    if json_file.read_text(encoding="utf-8") != make_macos_app_icon.icon_json(document):
        problems.append(f"{name}/icon.json: differs")
    present = {path.name for path in (folder / "Assets").glob("*")}
    for file in sorted(present - set(assets)):
        problems.append(f"{name}/Assets/{file}: not a layer of the icon")
    for file, content in assets.items():
        path = folder / "Assets" / file
        if isinstance(content, bytes):
            why = "missing" if not path.is_file() else ("differs" if path.read_bytes() != content else "")
        else:
            why = differs(content, path, "RGBA")
        if why:
            problems.append(f"{name}/Assets/{file}: {why}")
    return problems


def check_family(rendered: dict[str, tuple[LetterIcon, Image.Image]]) -> list[str]:
    """The files of the family, and MNE Launcher's macOS document, that do not match what this generator renders."""
    problems = document_differs(APP_ICONS / "mne_launcher.icon", *launcher_document())
    for icon, image in rendered.values():
        files = icon.outputs()
        if icon.folder is not None:
            rounded = make_macos_app_icon.rounded_icon(image)
            for size in make_macos_app_icon.SIZES:
                files_rounded = [(icon.folder / f"{icon.iconset}.iconset" / f"icon_{size}x{size}.png", size),
                                 (icon.folder / f"{icon.iconset}.iconset" / f"icon_{size}x{size}@2x.png", 2 * size)]
                for path, side in files_rounded:
                    if why := differs(sized(rounded, side), path):
                        problems.append(f"{path.relative_to(REPO_ROOT)}: {why}")
            ico = icon.folder / f"{icon.prefix}.ico"
            sizes: list[tuple[int, int]] = []
            if ico.is_file():
                with Image.open(ico) as opened:
                    sizes = sorted(opened.info.get("sizes", []))
            if sizes != ICO_SIZES:
                problems.append(f"{ico.relative_to(REPO_ROOT)}: not the sizes {ICO_SIZES}")
            problems += document_differs(icon.folder / f"{icon.iconset}.icon", *letter_document(icon))
        for path, size in files:
            if why := differs(icon_at(icon, image, size), path):
                problems.append(f"{path.relative_to(REPO_ROOT)}: {why}")
    return problems


def catalog_rendering(icon: Image.Image, side: int) -> Image.Image:
    """An icon as the catalog draws it: the drawing inside the frame on a rounded square, the frame along its outline."""
    square = icon.convert("RGBA")
    inset, thickness, colour = make_macos_app_icon.frame_of(square)
    big = side * 4
    radius = 0.225 * big
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, big - 1, big - 1), radius=radius, fill=255)
    out = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    if thickness > 0:
        border = max(4, round(thickness / square.size[0] * big))
        inner = square.crop((inset, inset, square.size[0] - inset, square.size[1] - inset)).resize((big - 2 * border, big - 2 * border), Image.LANCZOS)
        out.paste(Image.new("RGBA", (big, big), colour + (255,)), (0, 0))
        inner_mask = Image.new("L", (big - 2 * border, big - 2 * border), 0)
        ImageDraw.Draw(inner_mask).rounded_rectangle((0, 0, big - 2 * border - 1, big - 2 * border - 1), radius=radius - border, fill=255)
        out.paste(inner, (border, border), inner_mask)
    else:
        out.paste(square.resize((big, big), Image.LANCZOS), (0, 0))
    out.putalpha(ImageChops.multiply(out.split()[3], mask))
    return out.resize((side, side), Image.LANCZOS)


def contact_sheet(icons: list[tuple[str, Image.Image]], path: Path) -> None:
    """Every icon at 64 and 128 px on the catalog's light and dark surfaces, with its name."""
    font = ImageFont.truetype(str(FONT), 15)
    cell = 150
    width = cell * len(icons) + 20
    sheet = Image.new("RGBA", (width, 2 * (64 + 128 + 60) + 20), (255, 255, 255, 255))
    for band, surface in enumerate(((255, 255, 255), (28, 30, 36))):
        top = 10 + band * (64 + 128 + 60)
        ImageDraw.Draw(sheet).rectangle((0, top - 10, width, top + 64 + 128 + 50), fill=surface + (255,))
        for i, (name, icon) in enumerate(icons):
            x = 10 + i * cell
            sheet.alpha_composite(catalog_rendering(icon, 128), (x + 11, top))
            sheet.alpha_composite(catalog_rendering(icon, 64), (x + 43, top + 138))
            ImageDraw.Draw(sheet).text((x + 75, top + 214), name, font=font, anchor="mt", fill=(120, 120, 120, 255))
    sheet.save(path)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--contact-sheet", type=Path, help="also write every application and component icon side by side")
    parser.add_argument("--artwork", action="store_true", help="render the components' ribbons into resources/design/icons first")
    parser.add_argument("--check", action="store_true", help="only compare the committed icons of the family with what this renders")
    args = parser.parse_args()
    if args.check:
        problems = check_family(family())
        for problem in problems:
            print(f"make_launcher_icons: {problem}", file=sys.stderr)
        if problems:
            print("make_launcher_icons: run scripts/packaging/make_launcher_icons.py and commit the icons", file=sys.stderr)
            return 1
        print(f"make_launcher_icons: the {len(ICONS)} icons of the family and the macOS documents are current")
        return 0
    if shutil.which("rsvg-convert") is None:
        print("make_launcher_icons: rsvg-convert is needed (librsvg)", file=sys.stderr)
        return 1
    elements = brain_elements(LOGO.read_text(encoding="utf-8"))
    BRAIN.write_text(brain_svg(elements, margin=0.0), encoding="utf-8")
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        # The application: the brain on white, at every size; the macOS icon; the menu bar and the tray
        brain = render(brain_svg(elements, margin=40.0), CANVAS, work, "brain")
        square = on_white(brain)
        for size in APP_SIZES:
            square.resize((size, size), Image.LANCZOS).convert("RGB").save(APP_ICONS / f"icon_mne_launcher_{size}x{size}.png")
        square.resize((256, 256), Image.LANCZOS).convert("RGB").save(WEBSITE / "icon_mne_launcher_256x256.png")
        square.save(APP_ICONS / "icon_mne_launcher.ico", sizes=[(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
        make_macos_app_icon.write_icon(make_macos_app_icon.plated_icon(render(brain_svg(elements, margin=10.0), CANVAS, work, "mark"), 0.86), APP_ICONS,
                                       "mne_launcher")
        make_macos_app_icon.write_icon_document(APP_ICONS, "mne_launcher", *launcher_document())
        mask = menubar_mask(elements, work)
        Image.merge("RGB", (mask, mask, mask)).save(APP_ICONS / "icon_mne_launcher_menubar_mask_44x44.png")
        tray = render(brain_svg(elements, margin=4.0), 64, work, "tray")
        on_white(tray).convert("RGB").save(APP_ICONS / "icon_mne_launcher_tray_64x64.png")
        alpha = tray.split()[3]
        Image.merge("RGB", (alpha, alpha, alpha)).save(APP_ICONS / "icon_mne_launcher_tray_mask_64x64.png")

        # The family: the components' ribbons, then every icon from its artwork
        if args.artwork:
            for cid, (_letters, _colour, wave, shape) in COMPONENTS.items():
                component_artwork(wave, shape, work, cid).save(ARTWORK / f"{cid}.png")
    rendered = family()
    write_family(rendered)
    if args.contact_sheet:
        contact_sheet([(ident, image) for ident, (_icon, image) in rendered.items()], args.contact_sheet)
    print(f"Rendered the icons of MNE Launcher into {APP_ICONS} and the {len(ICONS)} icons of the family")
    return 0


if __name__ == "__main__":
    sys.exit(main())
