#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the MNE Analyze preprocessing scenario (src/tests/workflows/mne-analyze/preprocess-raw).

preprocess_workflow_oracle.json holds what MNE-Python computes from sample_audvis_trunc_raw.fif of mne-cpp-test-data
(the sample recording cut and decimated as in MNE-Python's testing data) with the parameters the scenario gives MNE
Analyze, each step from the file itself:

recording
    samples, first sample and sampling rate of the file.
filter
    mne.filter.create_filter(None, sfreq, 1, 40) (FIR, firwin, Hamming window, zero phase, MNE's automatic lengths):
    its taps.
resample
    raw.resample(100): samples, first sample and sampling rate.
maxwell
    mne.preprocessing.find_bad_channels_maxwell with the MGH calibration and cross-talk files of the sample data,
    after raw.info["bads"] = [] as MNE-Python's tutorial "Signal-space separation (SSS) and Maxwell filtering" does:
    the noisy and flat channels; mne.bem.fit_sphere_to_headshape(info, units="m"): the origin of the expansion in mm.
ecg, eog
    mne.preprocessing.compute_proj_ecg and compute_proj_eog with n_grad=1, n_mag=1, n_eeg=0: the number of events
    and the descriptions of the projectors they compute.
interpolate
    raw.interpolate_bads(reset_bads=True) of the EEG channels: the bad EEG channels it interpolates, and the bad MEG
    channels, which MNE Analyze leaves to Maxwell filtering.
ica
    mne.preprocessing.ICA(n_components=20, method="infomax", random_state=97) fitted on raw.copy().filter(1, None),
    ica.find_bads_eog(raw) and ica.find_bads_ecg(raw, method="correlation", threshold="auto"): the components found
    and the iterations of the fit.

Run from this directory with the pinned reference environment and the test data in resources/data:
python make_preprocess_workflow_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
DATA = HERE.parents[3] / "resources" / "data"
RAW = DATA / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif"
SSS = DATA / "MNE-sample-data" / "SSS"


def number(value) -> float:
    """@return @p value to 12 significant digits, more than the scenario compares."""
    return float(f"{value:.12g}")


def main() -> int:
    require_reference()
    if not RAW.exists() or not (SSS / "sss_cal_mgh.dat").exists():
        print(f"{RAW} or the SSS files of the MNE sample data are not there", file=sys.stderr)
        return 1
    mne.set_log_level("WARNING")
    raw = mne.io.read_raw_fif(RAW, preload=True)
    sfreq = raw.info["sfreq"]
    oracle = {"mne_version": mne.__version__, "raw": "mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif",
              "recording": {"samples": int(raw.n_times), "first_sample": int(raw.first_samp), "sfreq": number(sfreq)}}

    kernel = mne.filter.create_filter(None, sfreq, 1.0, 40.0, fir_design="firwin", fir_window="hamming", phase="zero")
    oracle["filter"] = {"taps": len(kernel)}

    resampled = raw.copy().resample(100.0)
    oracle["resample"] = {"samples": int(resampled.n_times), "first_sample": int(resampled.first_samp), "sfreq": number(resampled.info["sfreq"])}

    found = raw.copy()
    found.info["bads"] = []
    noisy, flat = mne.preprocessing.find_bad_channels_maxwell(found, calibration=SSS / "sss_cal_mgh.dat", cross_talk=SSS / "ct_sparse_mgh.fif")
    _, origin, _ = mne.bem.fit_sphere_to_headshape(raw.info, units="m")
    oracle["maxwell"] = {"noisy": list(noisy), "flat": list(flat), "origin_mm": [number(v) for v in np.asarray(origin) * 1000.0]}

    for kind, compute in (("ecg", mne.preprocessing.compute_proj_ecg), ("eog", mne.preprocessing.compute_proj_eog)):
        projs, events = compute(raw.copy(), n_grad=1, n_mag=1, n_eeg=0)
        computed = [p["desc"] for p in projs if p["desc"].startswith(kind.upper())]
        oracle[kind] = {"events": int(len(events)), "projectors": computed}

    types = dict(zip(raw.ch_names, raw.get_channel_types()))
    interpolated = raw.copy().pick("eeg", exclude=[]).interpolate_bads(reset_bads=True)
    oracle["interpolate"] = {"interpolated": [name for name in raw.info["bads"] if types[name] == "eeg" and name not in interpolated.info["bads"]],
                             "bads": [name for name in raw.info["bads"] if types[name] != "eeg"]}

    ica = mne.preprocessing.ICA(n_components=20, method="infomax", random_state=97, max_iter="auto")
    ica.fit(raw.copy().filter(l_freq=1.0, h_freq=None))
    eog, _ = ica.find_bads_eog(raw)
    ecg, _ = ica.find_bads_ecg(raw, method="correlation", threshold="auto")
    oracle["ica"] = {"eog": [int(i) for i in eog], "ecg": [int(i) for i in ecg], "n_iter": int(ica.n_iter_), "n_components": int(ica.n_components_)}

    (HERE / "preprocess_workflow_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
    print(f"wrote {HERE / 'preprocess_workflow_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
