#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the MNE Browse workflow scenario (src/tests/workflows/mne-browse/raw-to-covariance).

browse_workflow_oracle.json holds what MNE-Python computes from sample_audvis_raw.fif along the steps of the scenario,
one after the other, with the parameters the scenario gives MNE Browse:

recording
    samples, first sample, sampling rate and channels of the file.
events
    mne.find_events(raw, stim_channel="STI 014"): their number, the number of each id and the first five events.
bads
    the bad channels of the file and EEG 001, which the scenario marks bad.
filter
    mne.filter.create_filter(None, sfreq, 1, 40) (FIR, firwin, Hamming window, zero phase, MNE's automatic lengths):
    its taps, transition bandwidths, its gain in dB at the band edges and the least attenuation over the stop band
    (50 Hz to Nyquist, on a grid of 0.01 Hz).
data
    raw.filter(1, 40).apply_proj() (the three projectors of the file) for MEG 0113, MEG 0111 and EEG 021 from 50 s
    (rounded to a sample) for 12 samples, in T/m, T and V.
saved
    the same samples of raw.filter(1, 40) without projection, in single precision: what the filtered raw file the
    scenario writes (projectors stored, not applied) holds.
projectors
    mne.compute_proj_raw(filtered, n_grad=2, n_mag=2, n_eeg=0): their descriptions.
evoked
    mne.Epochs(filtered with the file's and the computed projectors on, events, conditions, tmin=-0.2, tmax=0.5,
    baseline=(None, 0), reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6)) per condition: nave.
covariance_epochs, covariance_raw
    mne.compute_covariance(epochs, tmax=0, method="empirical") and mne.compute_raw_covariance(filtered, tstep=0.2,
    method="empirical"): channels, nfree and the noise level of each channel type, the root of the mean diagonal in
    fT/cm, fT and uV (as browse.covariance.info reports it).

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_browse_workflow_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np
import scipy.signal

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
RAW = HERE.parents[3] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"
CONDITIONS = {"auditory/left": 1, "auditory/right": 2, "visual/left": 3, "visual/right": 4}
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)
MARKED_BAD = "EEG 001"
DATA_CHANNELS = ["MEG 0113", "MEG 0111", "EEG 021"]
DATA_START_S = 50.0
DATA_DURATION_S = 0.02
UNITS = {"grad": 1e-13, "mag": 1e-15, "eeg": 1e-6}


def number(value) -> float:
    """@return @p value to 12 significant digits, more than the scenario compares."""
    return float(f"{value:.12g}")


def covariance(cov, info) -> dict:
    """@return The channels, nfree and noise levels by channel type of a covariance."""
    types = dict(zip(info.ch_names, info.get_channel_types()))
    diagonal = np.diag(cov.data)
    noise = {}
    for kind, unit in UNITS.items():
        picked = [diagonal[i] for i, name in enumerate(cov.ch_names) if types[name] == kind]
        noise[kind] = number(np.sqrt(np.mean(picked)) / unit)
    return {"channels": len(cov.ch_names), "nfree": int(cov["nfree"]), "noise": noise}


def main() -> int:
    require_reference()
    if not RAW.exists():
        print(f"{RAW} is not there", file=sys.stderr)
        return 1
    mne.set_log_level("WARNING")
    raw = mne.io.read_raw_fif(RAW, preload=True)
    sfreq = raw.info["sfreq"]
    oracle = {"mne_version": mne.__version__, "raw": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
              "recording": {"samples": int(raw.n_times), "first_sample": int(raw.first_samp), "sfreq": number(sfreq),
                            "channels": len(raw.ch_names)}}

    events = mne.find_events(raw, stim_channel="STI 014")
    ids, counts = np.unique(events[:, 2], return_counts=True)
    oracle["events"] = {"count": int(len(events)), "by_id": {str(int(k)): int(v) for k, v in zip(ids, counts)},
                        "first": [{"sample": int(row[0]), "id": int(row[2])} for row in events[:5]]}

    raw.info["bads"] = list(raw.info["bads"]) + [MARKED_BAD]
    oracle["bads"] = list(raw.info["bads"])

    kernel = mne.filter.create_filter(None, sfreq, 1.0, 40.0, fir_design="firwin", fir_window="hamming", phase="zero")
    _, gain = scipy.signal.freqz(kernel, worN=[1.0, 40.0], fs=sfreq)
    grid = np.arange(50.0, sfreq / 2.0, 0.01)
    _, stop = scipy.signal.freqz(kernel, worN=grid, fs=sfreq)
    oracle["filter"] = {"taps": len(kernel), "l_trans_bandwidth": 1.0, "h_trans_bandwidth": 10.0,
                        "gain_db": {edge: number(20.0 * np.log10(np.abs(g))) for edge, g in zip(("1", "40"), gain)},
                        "stopband_attenuation_db": number(-20.0 * np.log10(np.max(np.abs(stop))))}

    filtered = raw.copy().filter(1.0, 40.0, fir_design="firwin", fir_window="hamming", phase="zero")
    start = int(round(DATA_START_S * sfreq))
    count = int(round(DATA_DURATION_S * sfreq))
    shown = filtered.copy().apply_proj().get_data(picks=DATA_CHANNELS, start=start, stop=start + count)
    oracle["data"] = {"channels": DATA_CHANNELS, "first_sample": int(raw.first_samp) + start, "values": [[number(v) for v in row] for row in shown]}
    saved = filtered.get_data(picks=DATA_CHANNELS, start=start, stop=start + count).astype(np.float32)
    oracle["saved"] = {"values": [[number(v) for v in row] for row in saved]}

    projs = mne.compute_proj_raw(filtered, n_grad=2, n_mag=2, n_eeg=0)
    oracle["projectors"] = {"count": len(raw.info["projs"]) + len(projs), "computed": [proj["desc"] for proj in projs]}
    filtered.add_proj(projs)

    epochs = mne.Epochs(filtered, events, CONDITIONS, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, proj=True, preload=True)
    oracle["evoked"] = {name: {"nave": int(epochs[name].average().nave), "events": int(np.sum(events[:, 2] == code))}
                        for name, code in CONDITIONS.items()}
    oracle["covariance_epochs"] = covariance(mne.compute_covariance(epochs, tmax=0.0, method="empirical"), filtered.info)
    oracle["covariance_raw"] = covariance(mne.compute_raw_covariance(filtered, tstep=0.2, method="empirical"), filtered.info)

    (HERE / "browse_workflow_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
    print(f"wrote {HERE / 'browse_workflow_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
