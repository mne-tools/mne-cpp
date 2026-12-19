#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python and mne-connectivity oracle of MNE Analyze's connectivity of label time courses (test_analyze_core).

Spectral connectivity needs single trials: as MNE-Python's example "Compute coherence in source space using a MNE
inverse solution" (mne_connectivity), the epochs of the left auditory tones of the sample data are cut, the dSPM
estimate of each is computed and reduced to the time courses of five aparc labels, and mne-connectivity 0.9.0 computes
their connectivity over the epochs:

    epochs = mne.Epochs(raw, events, 1, -0.2, 0.5, picks=("meg", "eog"), baseline=(None, 0),
                        reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6), proj=True, preload=True)
    stcs = apply_inverse_epochs(epochs, inv, 1 / 9, "dSPM", pick_ori="normal")   # sample_audvis-meg-oct-6-meg-inv.fif
    label_ts = mne.extract_label_time_course(stcs, labels, inv["src"], mode="mean_flip")
    spectral_connectivity_epochs(label_ts, method, mode, sfreq, fmin, fmax, faverage=True)

for the methods coh, imcoh, plv, pli, wpli, wpli2_debiased and pli2_unbiased, in mode "multitaper" from 8 to 13 Hz and
"fourier" from 13 to 30 Hz. connectivity_epochs_oracle.json holds the epochs kept, the frequencies of each band, a
few values of the first epoch's label time courses and the connectivity of every pair of labels (the lower triangle
mne-connectivity fills, row > column).

Run from this directory with the pinned reference environment, mne-connectivity 0.9.0 (the version
doc/parity/mne_python_parity.json pins; e.g. ``pip install --no-deps --target <dir> mne-connectivity==0.9.0 xarray``
and that directory on PYTHONPATH) and the MNE sample data in resources/data/MNE-sample-data:
python make_connectivity_epochs_oracle.py
"""

import json
import sys
import warnings
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
import mne_connectivity  # noqa: E402
from mne_connectivity import spectral_connectivity_epochs  # noqa: E402

if mne_connectivity.__version__ != "0.9.0":
    sys.exit(f"mne-connectivity 0.9.0 is the reference, not {mne_connectivity.__version__}")
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
LABELS = ["superiortemporal-lh", "transversetemporal-lh", "superiortemporal-rh", "transversetemporal-rh", "lateraloccipital-lh"]
METHODS = ["coh", "imcoh", "plv", "pli", "wpli", "wpli2_debiased", "pli2_unbiased"]
BANDS = {"multitaper": (8.0, 13.0), "fourier": (13.0, 30.0)}


def number(v):
    return float(f"{float(v):.9g}")


raw = mne.io.read_raw_fif(SAMPLE / "MEG/sample/sample_audvis_raw.fif")
events = mne.find_events(raw, stim_channel="STI 014")
inv = mne.minimum_norm.read_inverse_operator(SAMPLE / "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif")
epochs = mne.Epochs(raw, events, 1, -0.2, 0.5, picks=("meg", "eog"), baseline=(None, 0),
                    reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6), proj=True, preload=True)
stcs = mne.minimum_norm.apply_inverse_epochs(epochs, inv, 1.0 / 9.0, "dSPM", pick_ori="normal")
parcels = {label.name: label for label in mne.read_labels_from_annot("sample", "aparc", subjects_dir=SAMPLE / "subjects")}
labels = [parcels[name] for name in LABELS]
label_ts = mne.extract_label_time_course(stcs, labels, inv["src"], mode="mean_flip")
sfreq = epochs.info["sfreq"]
n_times = len(epochs.times)

oracle = {
    "mne_version": mne.__version__,
    "mne_connectivity": mne_connectivity.__version__,
    "labels": LABELS,
    "label_mode": "mean_flip",
    "events": [1],
    "epochs": len(epochs),
    "dropped": int(sum(1 for log in epochs.drop_log if log and "IGNORED" not in log)),
    "sfreq": number(sfreq),
    "samples": n_times,
    "first_epoch": {LABELS[k]: [number(label_ts[0][k, s]) for s in (0, 120, 180, 240, 420)] for k in range(len(LABELS))},
    "bands": {},
}
for mode, (fmin, fmax) in BANDS.items():
    entry = {"fmin": fmin, "fmax": fmax, "methods": {}}
    for method in METHODS:
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")
            con = spectral_connectivity_epochs(label_ts, method=method, mode=mode, sfreq=sfreq, fmin=fmin, fmax=fmax,
                                               faverage=True, verbose=False)
        dense = con.get_data(output="dense")[:, :, 0]
        entry["freqs"] = [number(f) for f in np.ravel(con.attrs["freqs_used"])]
        entry["methods"][method] = {f"{a}-{b}": number(dense[a, b]) for a in range(len(LABELS)) for b in range(a)}
    oracle["bands"][mode] = entry

(HERE / "connectivity_epochs_oracle.json").write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
print(json.dumps({k: oracle[k] for k in ("epochs", "dropped", "sfreq", "samples")}, indent=2))
for mode, entry in oracle["bands"].items():
    print(mode, entry["freqs"])
    for method, pairs in entry["methods"].items():
        print(" ", method, pairs)
