#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the colours of a signed source estimate (test_analyze_core).

The estimate is the dSPM of the 'Left Auditory' response with pick_ori="normal", which is signed: sample_audvis-ave.fif
condition 0 with baseline (None, 0), sample_audvis-meg-oct-6-meg-inv.fif, lambda2 = 1 / 3^2. stc.plot() draws it with
colormap="auto", clim="auto" and transparent=True; this script runs MNE-Python's own steps of that
(mne.viz._3d._process_clim, _separate_map and _linearize_map) and records:

- the colour map MNE-Python chose ("mne", because the data has negative values) and the clim it computed (pos_lims,
  the 96th, 97.5th and 99.95th percentile of |stc.data|);
- at the time of the largest |value| after the stimulus, three sources: the strongest negative one (cyan, the auditory
  response is negative on the left superior temporal gyrus), the strongest positive one of the left hemisphere (yellow)
  one of the left hemisphere nearest to -(middle + upper) / 2 (opaque, between blue and cyan) and one between -lower
  and lower (transparent), with their RGBA in MNE-Python's colour table (the ListedColormap of _linearize_map applied
  with the norm -fmax to fmax), each channel 0 to 1. The table has 256 colours, made from the 256 of the "mne" map, so
  a colour between the ends of the map is MNE-Python's within a step or two of its tables.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_signed_colour_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np
from matplotlib.colors import Normalize

import mne
from mne.viz._3d import _linearize_map, _process_clim, _separate_map

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"


def number(v):
    return float(f"{float(v):.9g}")


evoked = mne.read_evokeds(SAMPLE / "MEG/sample/sample_audvis-ave.fif", condition=0, baseline=(None, 0))
inv = mne.minimum_norm.read_inverse_operator(SAMPLE / "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif")
stc = mne.minimum_norm.apply_inverse(evoked, inv, 1.0 / 9.0, "dSPM", pick_ori="normal")

mapdata = _process_clim("auto", "auto", True, stc.data)
# _get_cmap("mne") is mne.viz.utils.mne_analyze_colormap([0, 1, 2]), named "mne_analyze"
colormap_name = "mne" if mapdata["colormap"].name == "mne_analyze" else mapdata["colormap"].name
assert "pos_lims" in mapdata["clim"], "a signed estimate gets two-sided limits"
clim = [number(c) for c in mapdata["clim"]["pos_lims"]]
_separate_map(mapdata)
table, lims = _linearize_map(mapdata)
norm = Normalize(lims[0], lims[2])

first = int(np.searchsorted(stc.times, 0.0))
col = first + int(np.abs(stc.data[:, first:]).max(axis=0).argmax())
nlh = len(stc.vertices[0])
column = stc.data[:, col]
negative = int(column.argmin())
positive = int(column[:nlh].argmax())
ramp = int(np.abs(column[:nlh] + 0.5 * (clim[1] + clim[2])).argmin())
inside = np.flatnonzero(np.abs(column[:nlh]) < 0.5 * clim[0])
quiet = int(inside[np.abs(column[inside]).argmax()])

sources = []
for kind, row in (("negative", negative), ("positive", positive), ("ramp", ramp), ("transparent", quiet)):
    hemi = 0 if row < nlh else 1
    rgba = table(norm(column[row]))
    sources.append({"kind": kind, "row": row, "hemi": hemi, "vertex": int(stc.vertices[hemi][row - hemi * nlh]),
                    "value": number(column[row]), "rgba": [number(c) for c in rgba]})

oracle = {
    "mne_version": mne.__version__,
    "method": "dSPM",
    "pick_ori": "normal",
    "colormap": colormap_name,
    "clim_kind": "pos_lims",
    "clim": clim,
    "sample": col,
    "time": number(stc.times[col]),
    "negative_below_minus_fmid": int((column[:nlh] < -clim[1]).sum()),
    "positive_above_fmid": int((column[:nlh] > clim[1]).sum()),
    "sources": sources,
}
(HERE / "signed_colour_oracle.json").write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
print(json.dumps(oracle, indent=2))
