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

for the methods coh, imcoh, plv, pli, wpli, wpli2_debiased and pli2_unbiased, in mode "multitaper" from 8 to 13 Hz,
"fourier" from 13 to 30 Hz and "cwt_morlet" with the wavelets of 8 to 13 Hz (cwt_freqs, 3 cycles, and for coh also
3 to 5.5 cycles, one per frequency), whose time-resolved connectivity is averaged over the time points. The
connectivity of the band-passed time courses filters the raw data first, as MNE-Python's example "Compute envelope
correlations in source space" (raw.filter(8, 13) before the epochs), then

    envelope_correlation(label_ts, orthogonalize, log, absolute).combine()    # mne-connectivity
    np.mean([np.corrcoef(e) for e in label_ts], axis=0)                       # Pearson, MNE-CPP's COR
    np.mean([peak |scipy.signal.correlate(x - x.mean(), y - y.mean(), "full")| / (|x| |y|)], axis=0)  # MNE-CPP's XCOR

(the last two have no counterpart in mne-connectivity: numpy and scipy are their closed form).
connectivity_epochs_oracle.json holds the epochs kept, the frequencies of each band, a few values of the first epoch's
label time courses and the connectivity of every pair of labels (the lower triangle mne-connectivity fills, row >
column).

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
from mne_connectivity import envelope_correlation, spectral_connectivity_epochs  # noqa: E402
from scipy.signal import correlate  # noqa: E402

if mne_connectivity.__version__ != "0.9.0":
    sys.exit(f"mne-connectivity 0.9.0 is the reference, not {mne_connectivity.__version__}")
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
LABELS = ["superiortemporal-lh", "transversetemporal-lh", "superiortemporal-rh", "transversetemporal-rh", "lateraloccipital-lh"]
METHODS = ["coh", "imcoh", "plv", "pli", "wpli", "wpli2_debiased", "pli2_unbiased"]
BANDS = {"multitaper": (8.0, 13.0), "fourier": (13.0, 30.0), "cwt_morlet": (8.0, 13.0)}
CWT_FREQS = [8.0, 9.0, 10.0, 11.0, 12.0, 13.0]
CWT_N_CYCLES = 3.0
CWT_N_CYCLES_PER_FREQ = [3.0, 3.5, 4.0, 4.5, 5.0, 5.5]
FILTER = (8.0, 13.0)
ENVELOPES = {"pairwise": dict(orthogonalize="pairwise"), "pairwise_log": dict(orthogonalize="pairwise", log=True),
             "pairwise_signed": dict(orthogonalize="pairwise", absolute=False), "none": dict(orthogonalize=False)}


def number(v):
    return float(f"{float(v):.9g}")


raw = mne.io.read_raw_fif(SAMPLE / "MEG/sample/sample_audvis_raw.fif")
events = mne.find_events(raw, stim_channel="STI 014")
inv = mne.minimum_norm.read_inverse_operator(SAMPLE / "MEG/sample/sample_audvis-meg-oct-6-meg-inv.fif")
parcels = {label.name: label for label in mne.read_labels_from_annot("sample", "aparc", subjects_dir=SAMPLE / "subjects")}
labels = [parcels[name] for name in LABELS]


def label_epochs(data):
    """The epochs of the left auditory tones and the label time courses of their dSPM estimates."""
    cut = mne.Epochs(data, events, 1, -0.2, 0.5, picks=("meg", "eog"), baseline=(None, 0),
                     reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6), proj=True, preload=True)
    estimates = mne.minimum_norm.apply_inverse_epochs(cut, inv, 1.0 / 9.0, "dSPM", pick_ori="normal")
    return cut, mne.extract_label_time_course(estimates, labels, inv["src"], mode="mean_flip")


def dropped(cut):
    return int(sum(1 for log in cut.drop_log if log and "IGNORED" not in log))


def pairs(matrix):
    return {f"{a}-{b}": number(matrix[a, b]) for a in range(len(LABELS)) for b in range(a)}


def peak_xcorr(x, y):
    x = x - x.mean()
    y = y - y.mean()
    return np.max(np.abs(correlate(x, y, mode="full"))) / (np.linalg.norm(x) * np.linalg.norm(y))


epochs, label_ts = label_epochs(raw)
sfreq = epochs.info["sfreq"]
n_times = len(epochs.times)

oracle = {
    "mne_version": mne.__version__,
    "mne_connectivity": mne_connectivity.__version__,
    "labels": LABELS,
    "label_mode": "mean_flip",
    "events": [1],
    "epochs": len(epochs),
    "dropped": dropped(epochs),
    "sfreq": number(sfreq),
    "samples": n_times,
    "first_epoch": {LABELS[k]: [number(label_ts[0][k, s]) for s in (0, 120, 180, 240, 420)] for k in range(len(LABELS))},
    "bands": {},
}


def spectral(method, mode, fmin, fmax, n_cycles=CWT_N_CYCLES):
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        con = spectral_connectivity_epochs(label_ts, method=method, mode=mode, sfreq=sfreq, fmin=fmin, fmax=fmax,
                                           faverage=True, cwt_freqs=np.array(CWT_FREQS), cwt_n_cycles=n_cycles,
                                           verbose=False)
    dense = con.get_data(output="dense")
    # cwt_morlet: (labels, labels, bands, times), its connectivity averaged over the time points
    dense = dense[:, :, 0].mean(axis=-1) if mode == "cwt_morlet" else dense[:, :, 0]
    return con, dense


for mode, (fmin, fmax) in BANDS.items():
    entry = {"fmin": fmin, "fmax": fmax, "methods": {}}
    if mode == "cwt_morlet":
        entry["cwt_freqs"] = CWT_FREQS
        entry["cwt_n_cycles"] = CWT_N_CYCLES
    for method in METHODS:
        con, dense = spectral(method, mode, fmin, fmax)
        entry["freqs"] = [number(f) for f in np.ravel(con.attrs["freqs_used"])]
        entry["methods"][method] = pairs(dense)
    if mode == "cwt_morlet":
        entry["times"] = n_times
        entry["coh_per_freq_cycles"] = {"cwt_n_cycles": CWT_N_CYCLES_PER_FREQ,
                                        "pairs": pairs(spectral("coh", mode, fmin, fmax, np.array(CWT_N_CYCLES_PER_FREQ))[1])}
    oracle["bands"][mode] = entry

# The time-course methods of the band-passed data
filtered = raw.copy().load_data().filter(*FILTER)
filtered_epochs, filtered_ts = label_epochs(filtered)
time_entry = {"l_freq": FILTER[0], "h_freq": FILTER[1], "epochs": len(filtered_epochs), "dropped": dropped(filtered_epochs),
              "first_epoch": {LABELS[k]: [number(filtered_ts[0][k, s]) for s in (0, 120, 180, 240, 420)] for k in range(len(LABELS))},
              "envelope_correlation": {}}
for key, options in ENVELOPES.items():
    combined = envelope_correlation(np.array(filtered_ts), verbose=False, **options).combine()
    time_entry["envelope_correlation"][key] = {"options": {k: ("none" if k == "orthogonalize" and v is False else v) for k, v in options.items()},
                                              "pairs": pairs(combined.get_data(output="dense")[:, :, 0])}
time_entry["pearson"] = pairs(np.mean([np.corrcoef(e) for e in filtered_ts], axis=0))
time_entry["xcorr_peak"] = pairs(np.mean([[[peak_xcorr(e[a], e[b]) for b in range(len(LABELS))] for a in range(len(LABELS))]
                                          for e in filtered_ts], axis=0))
oracle["time"] = time_entry

(HERE / "connectivity_epochs_oracle.json").write_text(json.dumps(oracle, indent=2) + "\n", encoding="utf-8")
print(json.dumps({k: oracle[k] for k in ("epochs", "dropped", "sfreq", "samples")}, indent=2))
for mode, entry in oracle["bands"].items():
    print(mode, entry["freqs"])
    for method, values in entry["methods"].items():
        print(" ", method, values)
print(json.dumps(oracle["time"], indent=1))
