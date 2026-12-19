#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of MNE Analyze's EEG average reference guard (test_analyze_core).

EEG inverse modelling needs the average reference projector: MNE-Python's apply_inverse() refuses evoked responses
with EEG but without it. The evoked responses are the 'Left Auditory' ones of sample_audvis-ave.fif without their
"Average EEG reference" projector (the first three, PCA, projectors kept; the data is that of the file), as
test_analyze_core writes them. This script records:

- the message MNE-Python refuses them with (apply_inverse with sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif);
- the projector evoked.set_eeg_reference(projection=True) adds: description, kind, active, channels and value;
- with it, the dSPM estimate (lambda2 = 1/9, pick_ori None, baseline (None, 0)) of the MEG and EEG inverse operator
  make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8) makes of sample_audvis-meg-eeg-oct-6-fwd.fif and
  sample_audvis-cov.fif: the time and source of the largest value after the stimulus, the automatic colour limits
  and the values of every 100th source at that time.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_eeg_reference_oracle.py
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
MEG = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample"


def number(v):
    return float(f"{float(v):.9g}")


evoked = mne.read_evokeds(MEG / "sample_audvis-ave.fif", condition=0, baseline=(None, 0))
with evoked.info._unlock():
    evoked.info["projs"] = [p for p in evoked.info["projs"] if p["desc"] != "Average EEG reference"]
assert len(evoked.info["projs"]) == 3

shipped = mne.minimum_norm.read_inverse_operator(MEG / "sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif")
try:
    mne.minimum_norm.apply_inverse(evoked, shipped, 1.0 / 9.0, "dSPM")
    refused = ""
except ValueError as error:
    refused = str(error)
assert refused.startswith("EEG average reference (using a projector) is mandatory for modeling")

evoked.set_eeg_reference(projection=True)
proj = evoked.info["projs"][-1]
projector = {"desc": proj["desc"], "kind": int(proj["kind"]), "active": bool(proj["active"]),
             "channels": len(proj["data"]["col_names"]), "value": number(proj["data"]["data"][0, 0]),
             "bads": evoked.info["bads"]}

fwd = mne.read_forward_solution(MEG / "sample_audvis-meg-eeg-oct-6-fwd.fif")
cov = mne.read_cov(MEG / "sample_audvis-cov.fif")
inv = mne.minimum_norm.make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8)
stc = mne.minimum_norm.apply_inverse(evoked, inv, 1.0 / 9.0, "dSPM", pick_ori=None)
first = int(np.searchsorted(stc.times, 0.0))
magnitude = np.abs(stc.data[:, first:])
row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
col += first
nlh = len(stc.vertices[0])
hemi = 0 if row < nlh else 1

oracle = {
    "mne_version": mne.__version__,
    "refused": refused,
    "projector": projector,
    "channels": len(inv["noise_cov"]["names"]),
    "nsource": int(stc.data.shape[0]),
    "peak_sample": int(col),
    "peak_time": number(stc.times[col]),
    "peak": {"hemi": hemi, "vertex": int(stc.vertices[hemi][row - hemi * nlh]), "value": number(stc.data[row, col])},
    "clim": [number(c) for c in np.percentile(np.abs(stc.data), [96, 97.5, 99.95])],
    "values_at_peak": {str(r): number(stc.data[r, col]) for r in range(0, stc.data.shape[0], 100)},
}
(HERE / "eeg_reference_oracle.json").write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
print(json.dumps({k: oracle[k] for k in ("refused", "projector", "channels", "peak_time", "peak", "clim")}, indent=2))
