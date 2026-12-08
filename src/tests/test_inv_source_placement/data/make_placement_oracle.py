#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of test_inv_source_placement: where the dSPM estimate of the auditory response peaks.

The inputs are the sample files of mne-cpp-test-data: sample_audvis-ave.fif (set 1, "Left Auditory", baseline -200 to
0 ms as mne.read_evokeds(baseline=(None, 0))), sample_audvis-cov.fif, Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif
(its channels renamed to the names of the evoked file, which MNE-CPP matches ignoring spaces) and the aparc
parcellation of subjects/sample/label. The estimate is made as the clustered-inverse examples make it: the noise
covariance regularised with mne.cov.regularize(mag=0.05, grad=0.05, eeg=0.1, proj=True), loose = 0.2, depth = 0.8,
dSPM with lambda2 = 1 (SNR 1).

placement_oracle.json holds
  - the time of the largest |dSPM| after the stimulus, its source (hemisphere, vertex, aparc label, position in mm),
    and per hemisphere the largest source at that time;
  - the values at that time of the 50 largest sources and of every 50th source;
  - the labels adjacent to each label on the white surface (sharing an edge), for the clustered estimate, whose
    largest cluster may lie in a label next to the one of the largest source.

Run from this directory with the pinned reference environment: python make_placement_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.label import _read_annot

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
DATA = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data"
LAMBDA2 = 1.0


def number(v):
    return float(f"{float(v):.9g}")


evoked = mne.read_evokeds(DATA / "MEG/sample/sample_audvis-ave.fif", condition=0, baseline=(None, 0))
names = {n.replace(" ", ""): n for n in evoked.ch_names}
fwd = mne.read_forward_solution(DATA / "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif")
mne.rename_channels(fwd["info"], {n: names[n] for n in fwd["info"]["ch_names"]})
fwd["sol"]["row_names"] = [names[n] for n in fwd["sol"]["row_names"]]
cov = mne.read_cov(DATA / "MEG/sample/sample_audvis-cov.fif")
cov = mne.cov.regularize(cov, evoked.info, mag=0.05, grad=0.05, eeg=0.1, proj=True)
inv = mne.minimum_norm.make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8)
stc = mne.minimum_norm.apply_inverse(evoked, inv, LAMBDA2, "dSPM")

# The aparc label of every vertex and the labels adjacent on the white surface
annots = []
adjacency = {}
for h, hemi in enumerate(("lh", "rh")):
    annot, ctab, label_names = _read_annot(DATA / f"subjects/sample/label/{hemi}.aparc.annot")
    ids = {int(ctab[i, 4]): label_names[i].decode() for i in range(len(label_names))}
    per_vertex = [ids.get(int(a), "unknown") for a in annot]
    annots.append(per_vertex)
    tris = inv["src"][h]["tris"]  # the triangulation of the white surface
    for a, b in ((0, 1), (1, 2), (2, 0)):
        for la, lb in zip(np.asarray(per_vertex, dtype=object)[tris[:, a]], np.asarray(per_vertex, dtype=object)[tris[:, b]]):
            if la != lb:
                adjacency.setdefault(f"{hemi}.{la}", set()).add(lb)
                adjacency.setdefault(f"{hemi}.{lb}", set()).add(la)

vertno = [s["vertno"] for s in inv["src"]]
rows = [(h, int(v)) for h, verts in enumerate(vertno) for v in verts]
first = int(np.searchsorted(stc.times, 0.0))
magnitude = np.abs(stc.data[:, first:])
row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
col += first


def source(r):
    h, v = rows[r]
    return {"hemi": h, "vertex": v, "label": annots[h][v], "position_mm": [number(1000.0 * x) for x in inv["src"][h]["rr"][v]],
            "value": number(stc.data[r, col])}


hemispheres = []
for h in range(2):
    sel = [r for r in range(len(rows)) if rows[r][0] == h]
    hemispheres.append(source(sel[int(np.argmax(np.abs(stc.data[sel, col])))]))
largest = np.argsort(np.abs(stc.data[:, col]))[::-1][:50]
picked = np.unique(np.concatenate([largest, np.arange(0, len(rows), 50)]))

oracle = {
    "nsource": len(rows),
    "lambda2": LAMBDA2,
    "peak_time": number(stc.times[col]),
    "peak_sample": int(col),
    "peak": source(int(row)),
    "hemisphere_peaks": hemispheres,
    "sources": [{"hemi": rows[r][0], "vertex": rows[r][1], "value": number(stc.data[r, col])} for r in picked],
    "adjacent_labels": {k: sorted(v) for k, v in sorted(adjacency.items())},
}
(HERE / "placement_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
print(f"peak {oracle['peak']} at {oracle['peak_time']:.4f} s; hemispheres {hemispheres}")
