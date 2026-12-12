#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the colours of the colour maps of MNE-Python's figures for test_viz_colormap_python.

For each map mne_viz shares with MNE-Python (Hot, MNE, RdBu_r, coolwarm, Viridis, magma, inferno, plasma, cividis,
Reds and Blues) the expected values are generated with matplotlib, as MNE-Python's figures get them:
``cmap(x, bytes=True)`` of matplotlib's map, and for "MNE" of ``mne.viz.utils.mne_analyze_colormap`` with the limits
0.3, 0.9 and 1.0 of mne_viz's field maps. The points are 501 evenly spaced values of [0, 1], every boundary k / 256
of matplotlib's table and a value just below each, and -0.25 and 1.25 (the colours of the ends; mne_viz's Viridis is
transparent there and has no such points).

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

# The name of each map in mne_viz and the matplotlib map it is checked against
MAPS = {
    "Hot": "hot",
    "MNE": "mne",
    "RdBu_r": "RdBu_r",
    "coolwarm": "coolwarm",
    "Viridis": "viridis",
    "magma": "magma",
    "inferno": "inferno",
    "plasma": "plasma",
    "cividis": "cividis",
    "Reds": "Reds",
    "Blues": "Blues",
}


def colormap(name):
    if name == "mne":
        return mne_analyze_colormap((0.3, 0.9, 1.0), format="matplotlib")
    return colormaps[name]


inside = np.concatenate([np.linspace(0.0, 1.0, 501), np.arange(1, 256) / 256.0, np.arange(1, 256) / 256.0 - 1e-9])
points = np.concatenate([inside, [-0.25, 1.25]])
maps = {}
for ours, theirs in MAPS.items():
    colors = colormap(theirs)(points, bytes=True)
    # Viridis of mne_viz is transparent outside [0, 1]: no colour there
    maps[ours] = {
        "matplotlib": theirs,
        "rgb": [f"{r:02X}{g:02X}{b:02X}" if 0.0 <= x <= 1.0 or ours != "Viridis" else "" for x, (r, g, b, _) in zip(points, colors)],
    }

oracle = {
    "generator": "make_colormap_oracle.py",
    "matplotlib": matplotlib.__version__,
    "mne": mne.__version__,
    "x": [float(x) for x in points],
    "maps": maps,
}
out = Path(__file__).resolve().parent / "colormap_oracle.json"
out.write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
print(f"wrote {out.name}: {len(points)} points of {len(maps)} maps")
