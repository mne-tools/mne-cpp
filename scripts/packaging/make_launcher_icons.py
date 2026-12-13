#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
"""Render the icons of MNE Launcher ("MNE-CPP" in its window) and of the components of its catalog.

MNE Launcher carries the MNE-CPP logo (D63): the low-poly brain of ``resources/design/logos/MNE-CPP_Logo.svg``
without the wordmark and without the crosses beside it. This script extracts the brain into
``resources/design/logos/MNE-CPP_Brain.svg`` and renders, with ``rsvg-convert`` for exact colours:

* ``icon_mne_launcher_<n>x<n>.png`` and ``icon_mne_launcher.ico``: the brain on a white square (the frame reads RGB
  PNGs only, and the window draws it as a rounded square like the other applications' icons),
* ``mne_launcher.iconset`` and ``mne_launcher.icns``: the macOS icon, the brain on the white rounded body
  (scripts/packaging/make_macos_app_icon.py),
* ``icon_mne_launcher_menubar_mask_44x44.png``: the coverage of the monochrome menu-bar icon of macOS (a template
  image: the outline of the brain with the facets where the logo breaks up), grey = alpha, black is drawn,
* ``icon_mne_launcher_tray_64x64.png`` with ``icon_mne_launcher_tray_mask_64x64.png``: the brain in its colours for
  the tray of Windows and Linux, the colour and its coverage.

The components without a program of their own get icons in the style of the applications' icons (a white square,
a frame and two letters of a colour, a ribbon of waves) in ``resources/components/images``. Their hues follow the
catalog's order (tools, SDK, sample data, AI models, Python): each takes the former hue of the entry above it, so the
command-line tools take the orange MNE Launcher had; the runtime keeps the brown "Li" library icon of the website.
``--contact-sheet`` writes every application and component icon side by side at 64 and 128 px, as the catalog draws
them.

Usage:
    python3 scripts/packaging/make_launcher_icons.py [--contact-sheet sheet.png]

Needs rsvg-convert, Pillow and, for the .icns, macOS iconutil.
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
LIBRARY_ICON = REPO_ROOT / "doc" / "website" / "static" / "img" / "icon_mne-lib_256x256.png"
FONT = REPO_ROOT / "resources" / "fonts" / "SourceSans3-Regular.ttf"
APP_SIZES = [16, 32, 48, 64, 96, 128, 256, 1024]
CANVAS = 1024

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

# The applications' square icons, for the contact sheet
APPLICATIONS = {
    "mne_scan": "src/apps/mne_scan/app/resources/images/appIcons/icon_mne_scan_128x128.png",
    "mne_analyze": "src/apps/mne_analyze/app/resources/images/appIcons/icon_mne-analyze_128x128.png",
    "mne_browse": "src/apps/mne_browse/Resources/Images/ApplicationIcons/icon_browse_128x128.png",
    "mne_anonymize": "src/apps/mne_anonymize/app/resources/images/appIcons/icon_mne_anonymize_128x128.png",
    "mne_digitize": "src/apps/mne_digitize/app/resources/images/appIcons/icon_mne_digitize_128x128.png",
    "mne_inspect": "src/apps/mne_inspect/resources/images/appIcons/icon_mne_inspect_128x128.png",
}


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


def component_icon(letters: str, colour: tuple[int, int, int], wave: tuple[int, int, int], shape: tuple[float, float, float, float],
                   work: Path) -> Image.Image:
    """A component's icon at 1024: white, a frame and two letters of the colour, a ribbon of waves."""
    icon = Image.new("RGBA", (CANVAS, CANVAS), (255, 255, 255, 255))
    icon.alpha_composite(render(ribbon_svg(wave, shape), CANVAS, work, f"ribbon-{letters}"))
    draw = ImageDraw.Draw(icon)
    font = ImageFont.truetype(str(FONT), 470)
    # The letters' cap height starts at 11.5 % from the top and left, as in the applications' icons
    left, top, _, _ = draw.textbbox((0, 0), letters[0], font=font)
    draw.text((118 - left, 118 - top), letters, font=font, fill=colour + (255,))
    frame = 16
    for i in range(frame):
        draw.rectangle((i, i, CANVAS - 1 - i, CANVAS - 1 - i), outline=colour + (255,))
    return icon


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
    args = parser.parse_args()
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
        square.save(APP_ICONS / "icon_mne_launcher.ico", sizes=[(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
        make_macos_app_icon.write_icon(make_macos_app_icon.plated_icon(render(brain_svg(elements, margin=10.0), CANVAS, work, "mark"), 0.86), APP_ICONS,
                                       "mne_launcher")
        mask = menubar_mask(elements, work)
        Image.merge("RGB", (mask, mask, mask)).save(APP_ICONS / "icon_mne_launcher_menubar_mask_44x44.png")
        tray = render(brain_svg(elements, margin=4.0), 64, work, "tray")
        on_white(tray).convert("RGB").save(APP_ICONS / "icon_mne_launcher_tray_64x64.png")
        alpha = tray.split()[3]
        Image.merge("RGB", (alpha, alpha, alpha)).save(APP_ICONS / "icon_mne_launcher_tray_mask_64x64.png")

        # The components
        COMPONENT_ICONS.mkdir(parents=True, exist_ok=True)
        components: list[tuple[str, Image.Image]] = []
        for cid, (letters, colour, wave, shape) in COMPONENTS.items():
            icon = component_icon(letters, colour, wave, shape, work)
            for size in (128, 256):
                icon.resize((size, size), Image.LANCZOS).convert("RGB").save(COMPONENT_ICONS / f"icon_{cid}_{size}x{size}.png")
            components.append((cid, icon))
        library = Image.open(LIBRARY_ICON).convert("RGB")
        library.save(COMPONENT_ICONS / "icon_runtime_256x256.png")
        library.resize((128, 128), Image.LANCZOS).save(COMPONENT_ICONS / "icon_runtime_128x128.png")
        components.append(("runtime", library.convert("RGBA")))

        if args.contact_sheet:
            icons = [(name, Image.open(REPO_ROOT / path).convert("RGBA")) for name, path in APPLICATIONS.items()]
            contact_sheet(icons + components, args.contact_sheet)
    print(f"Rendered the icons of MNE Launcher into {APP_ICONS} and of the components into {COMPONENT_ICONS}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
