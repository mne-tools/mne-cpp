#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracles of test_tool_inverse_estimates (mne_compute_raw_inverse, mne_make_movie,
mne_map_data).

The inverse operator, the inputs and the selected sources are those of
test_tool_inverse_operator/data/make_inverse_oracle.py, which this script imports: the operator mne_inverse_operator
makes from the sample forward solution and noise covariance of mne-cpp-test-data with its default options.

estimates_oracle.json holds
  - mne.minimum_norm.apply_inverse_raw of the selected sources of sample_audvis_crop_raw.fif (MNE with
    pick_ori="normal"; dSPM with nave=4) and apply_inverse of the baseline-corrected (-200..0 ms) set 1 (dSPM), at
    every 25th / 40th time point;
  - the mean over the sources in lh.V1 and in rh.transversetemporal.label of the dSPM estimate of set 1 (mne_make_movie
    --label) and of the normal component of the baseline-corrected one (mne_compute_raw_inverse --labeldir);
  - mne.apply_forward of the MNE estimate with pick_ori="vector" of set 1, with the operator and with an operator made
    from an identity noise covariance (mne_map_data without --inv), for every 5th channel and 30th time point.
sample_audvis_crop_raw.fif (0.5 s of sample_audvis_trunc_raw.fif with an average EEG reference projector and without
the HPI recordings) and rh.transversetemporal.label are inputs of the test.

Run from this directory with the pinned reference environment: python make_estimates_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.minimum_norm import apply_inverse, apply_inverse_raw

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parents[1] / "test_tool_inverse_operator" / "data"))
import make_inverse_oracle as common  # noqa: E402

common.require_reference()

DATA = common.DATA
LAMBDA2 = common.LAMBDA2
evoked, inv, numbers = common.evoked, common.inv, common.numbers


def main():
    common.label_rh.save(HERE / "rh.transversetemporal.label")
    label_rh = mne.read_label(HERE / "rh.transversetemporal.label")
    label_v1 = common.label_v1

    raw = mne.io.read_raw_fif(DATA / "MEG/sample/sample_audvis_trunc_raw.fif", preload=True)
    raw.crop(0.0, 0.5)
    raw.set_eeg_reference(projection=True)
    with raw.info._unlock():
        raw.info["hpi_meas"] = []  # 3 MB of HPI coil recordings the test does not need
    raw.save(HERE / "sample_audvis_crop_raw.fif", overwrite=True)
    raw = mne.io.read_raw_fif(HERE / "sample_audvis_crop_raw.fif", preload=True)
    raw_cols = np.arange(0, len(raw.times), 25)

    evoked_bl = evoked.copy().apply_baseline((-0.2, 0.0))
    stc_bl = apply_inverse(evoked_bl, inv, LAMBDA2, "dSPM")
    stc_bl_normal = apply_inverse(evoked_bl, inv, LAMBDA2, "dSPM", pick_ori="normal")
    cases = {
        "raw_mne_normal": common.stc_case(apply_inverse_raw(raw, inv, LAMBDA2, "MNE", pick_ori="normal"),
                                          cols=raw_cols, first=0),
        "raw_dspm_nave4": common.stc_case(apply_inverse_raw(raw, inv, LAMBDA2, "dSPM", nave=4), cols=raw_cols,
                                          first=0),
        "dspm_baseline_all": common.stc_case(stc_bl, cols=np.arange(0, len(evoked.times), 40), first=0),
    }

    label_means = {
        "times": numbers(evoked.times),
        "dspm_lh_v1": numbers(common.stc_dspm.in_label(label_v1).data.mean(axis=0)),
        "dspm_rh_tt": numbers(common.stc_dspm.in_label(label_rh).data.mean(axis=0)),
        "dspm_normal_bl_lh_v1": numbers(stc_bl_normal.in_label(label_v1).data.mean(axis=0)),
        "dspm_normal_bl_rh_tt": numbers(stc_bl_normal.in_label(label_rh).data.mean(axis=0)),
    }

    # mne_map_data: the MNE estimate (all orientation components) projected through the forward solution
    target = mne.io.read_info(DATA / "MEG/sample/sample_audvis_trunc_raw.fif")
    identity = mne.Covariance(np.eye(len(evoked.ch_names)), evoked.ch_names, [], [], 1)
    inv_identity = mne.minimum_norm.make_inverse_operator(evoked.info, common.fwd, identity, loose=0.2, depth=0.8)
    mapped = {}
    for key, operator in (("inv", inv), ("identity", inv_identity)):
        stc_vec = apply_inverse(evoked, operator, LAMBDA2, "MNE", pick_ori="vector")
        mapped[key] = mne.apply_forward(common.fwd, stc_vec, target)
    map_rows = np.arange(0, len(mapped["inv"].ch_names), 5)
    map_cols = np.arange(0, len(evoked.times), 30)
    map_data = {
        "nchan": len(mapped["inv"].ch_names),
        "channels": [mapped["inv"].ch_names[r] for r in map_rows],
        "cols": [int(c) for c in map_cols],
        "inv": [numbers(mapped["inv"].data[r, map_cols]) for r in map_rows],
        "identity": [numbers(mapped["identity"].data[r, map_cols]) for r in map_rows],
    }

    oracle = {
        "generated_with": f"mne {mne.__version__}, numpy {np.__version__}",
        "snr": common.SNR,
        "nave": int(evoked.nave),
        "nsource_lh": int(common.stc_dspm.vertices[0].size),
        "raw_tmin": float(raw.first_samp / raw.info["sfreq"]),  # MNE-C's time of the first raw sample
        "stc": cases,
        "label_means": label_means,
        "map_data": map_data,
    }
    (HERE / "estimates_oracle.json").write_text(json.dumps(oracle, separators=(",", ":")) + "\n", encoding="utf-8")
    print("wrote", HERE / "estimates_oracle.json")


if __name__ == "__main__":
    main()
