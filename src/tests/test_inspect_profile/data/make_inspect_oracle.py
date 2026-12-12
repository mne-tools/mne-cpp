#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of MNE Inspect's quick view of the sample dSPM (mne-inspect/quick-view scenario).

MNE Inspect opens sample_audvis-meg-lh.stc of the MNE sample data (with -rh.stc beside it, the dSPM of the 'Left
Auditory' response from 0 to 240 ms) on the subject sample it finds beside the file. inspect_oracle.json holds what
MNE-Python reads of it: the number of sources and samples, and the largest value after the stimulus (time, hemisphere,
vertex, aparc label of the subject sample, value) with the position of that vertex on the white matter surface in MRI
surface RAS in mm.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_inspect_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"


def number(v):
    return float(f"{float(v):.9g}")


stc = mne.read_source_estimate(SAMPLE / "MEG/sample/sample_audvis-meg")
after = np.flatnonzero(stc.times > 0.0)
row, col = np.unravel_index(np.argmax(np.abs(stc.data[:, after])), (stc.data.shape[0], after.size))
col = after[col]
nlh = len(stc.vertices[0])
hemi = 0 if row < nlh else 1
vertex = int(stc.vertices[hemi][row - (0 if hemi == 0 else nlh)])
names = {}
for label in mne.read_labels_from_annot("sample", "aparc", hemi="lh" if hemi == 0 else "rh", subjects_dir=SAMPLE / "subjects"):
    for v in label.vertices:
        names[int(v)] = label.name.rsplit("-", 1)[0]
rr, _ = mne.read_surface(SAMPLE / f"subjects/sample/surf/{'lh' if hemi == 0 else 'rh'}.white")

oracle = {
    "mne_version": mne.__version__,
    "estimate": {"sources": int(stc.data.shape[0]), "samples": int(stc.data.shape[1]), "tmin": number(stc.tmin), "tstep": number(stc.tstep)},
    "peak": {"time": number(stc.times[col]), "sample": int(col), "hemisphere": "lh" if hemi == 0 else "rh", "vertex": vertex,
             "label": names.get(vertex, "unknown"), "value": number(stc.data[row, col]),
             "position_mm": [number(p) for p in rr[vertex]]},
}
(HERE / "inspect_oracle.json").write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
print(json.dumps(oracle["peak"]))
