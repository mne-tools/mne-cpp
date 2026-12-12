#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the colours of the matplotlib colour maps of mne_viz for test_viz_colormap_python.

For each map mne_viz shares with matplotlib and MNE-Python (hot, mne, RdBu_r, coolwarm, viridis, magma, inferno,
plasma, cividis, Reds, Blues, jet, bone, cool and viridis_r) the expected values are generated with matplotlib, as
MNE-Python's figures get them: ``cmap(x, bytes=True)`` of matplotlib's map, and for "mne" of
``mne.viz.utils.mne_analyze_colormap`` with the limits 0.3, 0.9 and 1.0 of mne_viz's field maps. "table" holds the
colours at k / 255, k = 0 ... 255: the 256 colours of matplotlib's table, which mne_viz gives exactly there. "x" and
"rgb" hold matplotlib's colours at 501 evenly spaced values of [0, 1], at every boundary k / 256 of matplotlib's
lookup and a value just below each, and at -0.25 and 1.25 (the colours of the ends; viridis and viridis_r of mne_viz
are transparent there and have no such points): mne_viz interpolates between the two table colours around a value,
and matplotlib's colour is one of them.

The colours depend on matplotlib and MNE-Python alone (no computation of numpy or scipy enters them); the versions are
recorded in the file.

Run from this directory: python3 make_colormap_oracle.py
"""

import json
import sys
from pathlib import Path

import matplotlib
import numpy as np
from matplotlib import colormaps

import mne
from mne.viz.utils import mne_analyze_colormap

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

# The maps of mne_viz checked against matplotlib, by their names (matplotlib's)
MAPS = ["hot", "mne", "RdBu_r", "coolwarm", "viridis", "magma", "inferno", "plasma", "cividis", "Reds", "Blues", "jet",
        "bone", "cool", "viridis_r"]
TRANSPARENT_OUTSIDE = {"viridis", "viridis_r"}


def colormap(name):
    if name == "mne":
        return mne_analyze_colormap((0.3, 0.9, 1.0), format="matplotlib")
    return colormaps[name]


def hex_colors(colors):
    return [f"{r:02X}{g:02X}{b:02X}" for r, g, b, _ in colors]


table_points = np.arange(256) / 255.0
inside = np.concatenate([np.linspace(0.0, 1.0, 501), np.arange(1, 256) / 256.0, np.arange(1, 256) / 256.0 - 1e-9])
points = np.concatenate([inside, [-0.25, 1.25]])
maps = {}
for name in MAPS:
    rgb = hex_colors(colormap(name)(points, bytes=True))
    maps[name] = {
        "table": hex_colors(colormap(name)(table_points, bytes=True)),
        "rgb": [c if 0.0 <= x <= 1.0 or name not in TRANSPARENT_OUTSIDE else "" for x, c in zip(points, rgb)],
    }

oracle = {
    "generator": "make_colormap_oracle.py",
    "matplotlib": matplotlib.__version__,
    "mne": mne.__version__,
    "table_x": [float(x) for x in table_points],
    "x": [float(x) for x in points],
    "maps": maps,
}
out = Path(__file__).resolve().parent / "colormap_oracle.json"
out.write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
print(f"wrote {out.name}: {len(points)} points of {len(maps)} maps")
