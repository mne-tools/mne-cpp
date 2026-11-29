#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the interpolated topomap grids of mne.viz.plot_topomap for test_viz_topomap_python.

The sensors are the BioSemi 64 montage projected as plot_topomap projects them, jittered by 0.5 mm so that no four
sensors lie on a common circle (the Delaunay triangulation is then unique). For every extrapolation ("head",
"local", "box") and interpolation ("cubic", "linear") the grid of _setup_interp (the one plot_topomap draws, at a
lower resolution) is evaluated with border="mean". The median sensor spacing MNE derives from two edges of each
Delaunay triangle, in qhull's vertex order, is stored with each case so the test can use the same extra points.

Run from this directory: python make_topomap_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np
from scipy.spatial import Delaunay

import mne
from mne.viz.topomap import _get_pos_outlines, _setup_interp

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

RES = 24
montage = mne.channels.make_standard_montage("biosemi64")
info = mne.create_info(montage.ch_names, 1000.0, "eeg")
info.set_montage(montage)
pos, outlines = _get_pos_outlines(info, None, np.array([0.0, 0.0, 0.0, 0.095]))
pos = pos + np.random.default_rng(42).normal(scale=0.0005, size=pos.shape)
outlines["mask_pos"] = (outlines["mask_pos"][0], outlines["mask_pos"][1])
radius = 0.095
values = 3.0 * pos[:, 0] / radius + np.sin(5.0 * pos[:, 1] / radius) - 0.5 * (pos[:, 0] * pos[:, 1]) / radius**2

# The spacing as _get_extra_points computes it: two edges of each triangle in qhull's order
tri = Delaunay(pos, incremental=True)
i1, i2, i3 = tri.simplices.T
spacing = float(np.median(np.concatenate([np.linalg.norm(pos[a] - pos[b], axis=1) for a, b in ((i1, i2), (i2, i3))])))


def number(v):
    return None if not np.isfinite(v) else float(f"{v:.12g}")


cases = []
for extrapolate in ("head", "local", "box"):
    for interp in ("cubic", "linear"):
        extent, xi, yi, grid = _setup_interp(pos, RES, interp, extrapolate, outlines, "mean")
        z = grid.set_values(values).set_locations(xi, yi)()
        cases.append({
            "extrapolate": extrapolate,
            "interpolation": interp,
            "spacing": spacing,
            "extra_points": int(grid.n_extra),
            "extent": [float(e) for e in extent],
            "grid": [number(v) for v in z.ravel()],
        })

oracle = {
    "mne": mne.__version__,
    "clip_origin": [0.0, 0.0],
    "clip_radius": float(outlines["clip_radius"][0]),
    "resolution": RES,
    "positions": [[float(x), float(y)] for x, y in pos],
    "values": [float(v) for v in values],
    "cases": cases,
}
Path("topomap_oracle.json").write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
print(f"{len(pos)} sensors, spacing {spacing:.6f}, clip radius {oracle['clip_radius']:.6f}")
for case in cases:
    print(f"{case['extrapolate']:5s} {case['interpolation']:6s} {case['extra_points']} extra points")
