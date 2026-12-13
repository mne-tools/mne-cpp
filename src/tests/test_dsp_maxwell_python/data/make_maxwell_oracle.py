#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of Maxwell filtering on the MNE sample data (test_dsp_maxwell_python).

The pipeline is the one of the MNE-Python tutorial "Signal-space separation (SSS) and Maxwell filtering":
sample_audvis_raw.fif cropped to the first 60 s, the fine calibration SSS/sss_cal_mgh.dat and the cross-talk matrix
SSS/ct_sparse_mgh.fif of the sample data. maxwell_oracle.json holds

sphere
    mne.bem.fit_sphere_to_headshape(raw.info): radius, origin in head and device coordinates (m);
basis, basis_calibrated
    mne.preprocessing.compute_maxwell_basis(raw.info) without and with the fine calibration: reg_moments, n_use_in,
    the norm of every column of S and of every row of pS, and the rows of S of BASIS_CHANNELS;
fine_calibration
    mne.preprocessing.read_fine_calibration(sss_cal_mgh.dat): channels, locations and imbalance terms; the file
    write_fine_calibration writes of it is sss_cal_written.dat next to this script;
bads, bads_plain
    find_bad_channels_maxwell(raw, cross_talk, calibration, return_scores=True) after raw.info["bads"] = [] (the
    tutorial), and without cross-talk and calibration: noisy and flat channels, the noisy and flat scores of every
    MEG channel and 5 s chunk, the chunk times;
sss, sss_plain, tsss
    maxwell_filter(raw, cross_talk, calibration) with the bad channels found, maxwell_filter(raw) and
    maxwell_filter(raw, cross_talk, calibration, st_duration=10, st_correlation=0.9) (at the default 0.98 no
    component of the sample data intersects; at 0.9 one does in four of the eleven windows): of every MEG channel the sum and the sum of squares,
    every STRIDE-th sample of TRACE_CHANNELS, and the bad channels and projectors left in the info.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_maxwell_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.preprocessing import (
    compute_maxwell_basis,
    find_bad_channels_maxwell,
    maxwell_filter,
    read_fine_calibration,
    write_fine_calibration,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
FINE_CAL = SAMPLE / "SSS" / "sss_cal_mgh.dat"
CROSS_TALK = SAMPLE / "SSS" / "ct_sparse_mgh.fif"
OUT = HERE / "maxwell_oracle.json"
WRITTEN = HERE / "sss_cal_written.dat"
STRIDE = 300
TRACE_CHANNELS = ["MEG 0111", "MEG 0113", "MEG 1332", "MEG 2443"]
BASIS_CHANNELS = ["MEG 0111", "MEG 0113", "MEG 2443"]


def num(value) -> float:
    return float(f"{float(value):.13g}")


def values(vector) -> list:
    return [num(v) for v in np.ravel(vector)]


def rows(matrix) -> list:
    return [[None if np.isnan(v) else num(v) for v in row] for row in np.atleast_2d(matrix)]


def basis(info, calibration=None) -> dict:
    S, pS, reg_moments, n_use_in = compute_maxwell_basis(info, calibration=calibration)
    meg = mne.pick_types(info, meg=True, exclude=[])
    names = [info["ch_names"][k] for k in meg]
    return {
        "reg_moments": [int(m) for m in reg_moments],
        "n_use_in": int(n_use_in),
        "s_column_norms": values(np.linalg.norm(S, axis=0)),
        "ps_row_norms": values(np.linalg.norm(pS, axis=1)),
        "s_rows": {name: values(S[names.index(name)]) for name in BASIS_CHANNELS},
    }


def bads(raw, **kwargs) -> dict:
    noisy, flat, scores = find_bad_channels_maxwell(raw.copy(), return_scores=True, **kwargs)
    return {
        "noisy": noisy,
        "flat": flat,
        "ch_names": list(scores["ch_names"]),
        "bins": rows(scores["bins"]),
        "scores_noisy": rows(scores["scores_noisy"]),
        "scores_flat": rows(scores["scores_flat"]),
    }


def filtered(raw_sss) -> dict:
    picks = mne.pick_types(raw_sss.info, meg=True, exclude=[])
    data = raw_sss.get_data(picks)
    names = [raw_sss.ch_names[k] for k in picks]
    return {
        "sum": values(data.sum(axis=1)),
        "sum_squares": values((data ** 2).sum(axis=1)),
        "traces": {name: values(data[names.index(name), ::STRIDE]) for name in TRACE_CHANNELS},
        "bads": raw_sss.info["bads"],
        "projs": [p["desc"] for p in raw_sss.info["projs"]],
    }


def main() -> None:
    raw = mne.io.read_raw_fif(RAW, verbose="error")
    raw.crop(tmax=60).load_data()
    radius, origin_head, origin_device = mne.bem.fit_sphere_to_headshape(raw.info, units="m", verbose="error")
    cal = read_fine_calibration(FINE_CAL)
    write_fine_calibration(WRITTEN, cal)

    oracle = {
        "mne": mne.__version__,
        "raw": {"first_samp": int(raw.first_samp), "n_times": int(raw.n_times), "bads": raw.info["bads"]},
        "stride": STRIDE,
        "sphere": {"radius": num(radius), "origin_head": values(origin_head), "origin_device": values(origin_device)},
        "basis": basis(raw.info),
        "basis_calibrated": basis(raw.info, FINE_CAL),
        "fine_calibration": {"ch_names": cal["ch_names"], "locs": rows(cal["locs"]),
                             "imb_cals": [values(v) for v in cal["imb_cals"]]},
    }
    raw.info["bads"] = []
    oracle["bads"] = bads(raw, cross_talk=CROSS_TALK, calibration=FINE_CAL)
    oracle["bads_plain"] = bads(raw)
    raw.info["bads"] = oracle["bads"]["noisy"] + oracle["bads"]["flat"]
    oracle["sss"] = filtered(maxwell_filter(raw, cross_talk=CROSS_TALK, calibration=FINE_CAL, verbose="error"))
    oracle["sss_plain"] = filtered(maxwell_filter(raw, verbose="error"))
    oracle["tsss"] = filtered(maxwell_filter(raw, cross_talk=CROSS_TALK, calibration=FINE_CAL, st_duration=10,
                                             st_correlation=0.9, verbose="error"))
    oracle["sss_bads"] = raw.info["bads"]
    OUT.write_text(json.dumps(oracle, separators=(",", ":")) + "\n")
    print("noisy", oracle["bads"]["noisy"], "flat", oracle["bads"]["flat"], "plain noisy", oracle["bads_plain"]["noisy"],
          "plain flat", oracle["bads_plain"]["flat"], "n_use_in", oracle["basis"]["n_use_in"],
          oracle["basis_calibrated"]["n_use_in"])
    print(f"wrote {OUT.name}: {OUT.stat().st_size} bytes")


if __name__ == "__main__":
    main()
