#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
"""Turn a square application icon into a macOS application icon with rounded corners.

The icons of the MNE-CPP applications are squares with a thin coloured frame ("Sc", "An", "Az", ...). macOS draws
application icons as a rounded square (a superellipse) of 824 x 824 points on a 1024 x 1024 canvas with a soft shadow
(Apple's icon grid since macOS 11); a full square in the Dock looks foreign next to them. This script keeps the
drawing inside the frame (a white margin outside the frame is dropped), scales it into the rounded body, draws the
frame along the rounded outline in the frame's colour, adds the shadow and writes the following; the square source
stays as it is for Windows and Linux:

* ``<name>.iconset/`` - every size iconutil wants (``icon_512x512@2x.png`` is the 1024 x 1024 icon),
* ``<name>.icns`` - with ``iconutil`` where it exists (macOS).

Since macOS 26 the system draws application icons itself - shape, edge highlight, shadow and the dark, tinted and
clear appearances - from an Icon Composer document (``<name>.icon``) that ``actool`` compiles into the bundle's
``Assets.car`` (``CFBundleIconName``); it shows an ``.icns`` shrunk on a grey plate. ``write_icon_document()`` writes
such a document: ``icon.json`` (the background fill and the groups of layers, each with its appearance
specializations) and the layers' images in ``Assets/``. The .icns stays the icon of macOS 14 and 15
(``CFBundleIconFile``); cmake/MneApplication.cmake compiles the document where Xcode's actool exists.

Usage:
    python3 scripts/packaging/make_macos_app_icon.py <square.png> <out-dir> <name>
"""

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

CANVAS = 1024
BODY = 824  # Apple's icon grid: the body of an application icon on its 1024 canvas
EXPONENT = 5.0  # superellipse |x|^n + |y|^n = 1, close to Apple's continuous corners
SUPERSAMPLE = 4
SIZES = [16, 32, 128, 256, 512]


def superellipse_mask(size: int, exponent: float = EXPONENT) -> Image.Image:
    """An antialiased superellipse filling a size x size square."""
    big = size * SUPERSAMPLE
    mask = Image.new("L", (big, big), 0)
    pixels = mask.load()
    half = big / 2.0
    for y in range(big):
        v = abs((y + 0.5 - half) / half) ** exponent
        if v >= 1.0:
            continue
        # x extent of the row: |x| = (1 - |y|^n)^(1/n)
        extent = (1.0 - v) ** (1.0 / exponent) * half
        x0 = int(round(half - extent))
        x1 = int(round(half + extent))
        for x in range(max(x0, 0), min(x1, big)):
            pixels[x, y] = 255
    return mask.resize((size, size), Image.LANCZOS)


def frame_of(icon: Image.Image) -> tuple[int, int, tuple[int, int, int]]:
    """Inset, width and colour of the icon's coloured frame, measured on the middle row from the left edge.

    Some icons have a white or transparent margin outside the frame; the inset is where the drawing inside the frame
    begins (margin plus frame), the width that of the frame alone. An icon without a frame gives (0, 0, white).
    """
    rgba = icon.convert("RGBA")
    width, height = rgba.size

    def blank(x: int) -> bool:
        r, g, b, a = rgba.getpixel((x, height // 2))
        return a < 128 or min(r, g, b) > 200

    x = 0
    while x < width // 4 and blank(x):
        x += 1
    if x >= width // 4:
        return 0, 0, (255, 255, 255)
    colour = rgba.getpixel((x, height // 2))[:3]
    start = x
    while x < width // 4 and not blank(x):
        x += 1
    if x >= width // 4:  # no white inside: the edge is drawing, not a frame
        return 0, 0, (255, 255, 255)
    return x, x - start, colour


def rounded_icon(square: Image.Image) -> Image.Image:
    square = square.convert("RGBA")
    if square.size[0] != square.size[1]:
        raise ValueError(f"the icon is not square: {square.size}")
    inset, thickness, colour = frame_of(square)
    scale = square.size[0] / CANVAS
    # The drawing inside the frame, scaled into the body inside a frame of the same relative width
    inner = square.crop((inset, inset, square.size[0] - inset, square.size[1] - inset))
    border = max(1, round(thickness / scale * BODY / CANVAS))
    content = BODY - 2 * border
    body = Image.new("RGBA", (BODY, BODY), (255, 255, 255, 255))
    body.paste(inner.resize((content, content), Image.LANCZOS), (border, border))
    # The frame along the rounded outline: the body's mask minus the mask shrunk by the border
    outer = superellipse_mask(BODY)
    shrunk = Image.new("L", (BODY, BODY), 0)
    shrunk.paste(superellipse_mask(BODY - 2 * border), (border, border))
    ring = ImageChops.subtract(outer, shrunk)
    if thickness > 0:
        body.paste(Image.new("RGBA", (BODY, BODY), colour + (255,)), (0, 0), ring)
    body.putalpha(outer)
    return on_canvas(body, outer)


def plated_icon(mark: Image.Image, fill: float = 0.78) -> Image.Image:
    """A mark without a frame (a logo) centred on a white rounded body with the shadow, @p fill of the body wide."""
    body = Image.new("RGBA", (BODY, BODY), (255, 255, 255, 255))
    side = round(BODY * fill)
    body.alpha_composite(mark.convert("RGBA").resize((side, side), Image.LANCZOS), ((BODY - side) // 2, (BODY - side) // 2))
    outer = superellipse_mask(BODY)
    body.putalpha(outer)
    return on_canvas(body, outer)


def on_canvas(body: Image.Image, outer: Image.Image) -> Image.Image:
    """The rounded body on the 1024 canvas with a soft shadow below it, as the icons of macOS have."""
    canvas = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    offset = (CANVAS - BODY) // 2
    shadow = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    shadow_mask = Image.new("L", (CANVAS, CANVAS), 0)
    shadow_mask.paste(outer.point(lambda a: int(a * 0.30)), (offset, offset + 10))
    shadow.putalpha(shadow_mask.filter(ImageFilter.GaussianBlur(12)))
    canvas = Image.alpha_composite(canvas, shadow)
    canvas.alpha_composite(body, (offset, offset))
    return canvas


def write(square_path: Path, out_dir: Path, name: str) -> None:
    write_icon(rounded_icon(Image.open(square_path)), out_dir, name)


def write_icon(icon: Image.Image, out_dir: Path, name: str) -> None:
    """Writes <name>.iconset with every size of the 1024 icon and <name>.icns where iconutil exists."""
    out_dir.mkdir(parents=True, exist_ok=True)
    iconset = out_dir / f"{name}.iconset"
    if iconset.exists():
        shutil.rmtree(iconset)
    iconset.mkdir()
    for size in SIZES:
        icon.resize((size, size), Image.LANCZOS).save(iconset / f"icon_{size}x{size}.png")
        icon.resize((2 * size, 2 * size), Image.LANCZOS).save(iconset / f"icon_{size}x{size}@2x.png")
    if shutil.which("iconutil"):
        subprocess.run(["iconutil", "-c", "icns", str(iconset), "-o", str(out_dir / f"{name}.icns")], check=True)
    else:
        print("iconutil not found (macOS only): the .icns was not written", file=sys.stderr)


WHITE = (255, 255, 255)
BLACK = (0, 0, 0)
DARK_PLATE = (30, 30, 32)  # the background of the dark appearance, as the system's own dark icons


def srgb(colour: tuple[int, int, int]) -> str:
    """A colour of icon.json, e.g. ``srgb:1.00000,1.00000,1.00000,1.00000``."""
    return "srgb:" + ",".join(f"{value / 255:.5f}" for value in colour) + ",1.00000"


def luminance(colour: tuple[int, int, int]) -> float:
    """The relative luminance of an sRGB colour (WCAG 2)."""
    def linear(value: int) -> float:
        v = value / 255
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4

    r, g, b = (linear(value) for value in colour)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def contrast(first: tuple[int, int, int], second: tuple[int, int, int]) -> float:
    """The contrast ratio of two colours (WCAG 2), 1 to 21."""
    lighter, darker = sorted((luminance(first), luminance(second)), reverse=True)
    return (lighter + 0.05) / (darker + 0.05)


def with_contrast(colour: tuple[int, int, int], against: tuple[int, int, int], ratio: float, towards: tuple[int, int, int]) -> tuple[int, int, int]:
    """@p colour mixed towards @p towards in steps of 1 % until its contrast against @p against reaches @p ratio."""
    for step in range(101):
        mixed = tuple(round(c + (t - c) * step / 100) for c, t in zip(colour, towards))
        if contrast(mixed, against) >= ratio:
            return mixed
    return towards


def layer_group(name: str, image: str, colours: tuple[tuple[int, int, int], tuple[int, int, int]] | None = None, scale: float | None = None,
                shadow: float = 0.0) -> dict:
    """A group of icon.json with one layer, the image @p image of Assets/, drawn flat: no specular highlight, opaque,
    and no glass and no shadow unless @p shadow gives the opacity of the system's soft neutral shadow below it. The
    system draws that shadow only below a glass layer; without the specular highlight and translucency the glass
    leaves the layer's colour as it is (each set explicitly, so a newer Icon Composer default cannot turn them on; the
    system still draws the edge of the tile). With @p colours the layer is filled with the first colour in the light appearance,
    the second in the dark one and white in the tinted and clear ones, which the system tints by brightness; its
    alpha is kept. Without, it keeps its own colours. @p scale scales it about the centre."""
    layer: dict = {"glass": shadow > 0, "image-name": image, "name": name}
    if colours is not None:
        layer["fill-specializations"] = [{"value": {"solid": srgb(colours[0])}}, {"appearance": "dark", "value": {"solid": srgb(colours[1])}},
                                         {"appearance": "tinted", "value": {"solid": srgb(WHITE)}}]
    group: dict = {"layers": [layer], "shadow": {"kind": "neutral", "opacity": shadow} if shadow > 0 else {"kind": "none", "opacity": 0.5},
                   "specular": False, "translucency": {"enabled": False, "value": 0.5}}
    if scale is not None:
        group["position"] = {"scale": scale, "translation-in-points": [0, 0]}
    return group


def icon_document(background: dict, groups: list[dict]) -> dict:
    """The icon.json of a macOS icon: @p background (e.g. ``{"solid": srgb(WHITE)}``) behind @p groups, the frontmost
    first; the dark appearance on DARK_PLATE (the tinted and clear appearances take the system's background)."""
    return {
        "fill-specializations": [{"value": background}, {"appearance": "dark", "value": {"solid": srgb(DARK_PLATE)}}],
        "groups": groups,
        "supported-platforms": {"squares": ["macOS"]},
    }


def icon_json(document: dict) -> str:
    """icon.json as Icon Composer writes it: keys sorted, two spaces, ``" : "``."""
    return json.dumps(document, indent=2, sort_keys=True, separators=(",", " : ")) + "\n"


def write_icon_document(out_dir: Path, name: str, document: dict, assets: dict[str, Image.Image | bytes]) -> Path:
    """Writes the Icon Composer document <name>.icon: icon.json and the layers' images (PNG or the bytes of a file)."""
    folder = out_dir / f"{name}.icon"
    if folder.exists():
        shutil.rmtree(folder)
    (folder / "Assets").mkdir(parents=True)
    (folder / "icon.json").write_text(icon_json(document), encoding="utf-8")
    for file, content in assets.items():
        if isinstance(content, bytes):
            (folder / "Assets" / file).write_bytes(content)
        else:
            content.save(folder / "Assets" / file)
    return folder


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("square", type=Path, help="the square icon, ideally 1024 x 1024")
    parser.add_argument("out_dir", type=Path, help="where to write the icon, the iconset and the .icns")
    parser.add_argument("name", help="base name, e.g. mne_scan")
    args = parser.parse_args()
    write(args.square, args.out_dir, args.name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
