#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the raw-data writers of mne_io (T3.16).

test_io_raw_writer_python writes the recording of raw_writer_fixture.h with every writer of MNE-CPP into this
directory when MNE_CPP_RAW_WRITER_FIXTURE_DIR names it: mnecpp_truth_raw.fif (float64, lossless) and one file per
format and stored type, and an fNIRS recording as mnecpp_nirs_truth_raw.fif and mnecpp.snirf. raw_writer_oracle.json holds what mne.io.read_raw reads from each: channel names, types
and original units, sfreq, first_samp, n_times, meas_date, the annotations (onset, duration, description) and,
per channel, the largest absolute difference of the data from the recording in float64, aligned on the first
sample (formats without first_samp start at their first sample). mnecpp_unfinished.edf is an EDF file cut off before
finish() (-1 data records in its header): "unfinished" holds what MNE-Python reads from it and the warning it gives. "pybv_eeg_sha256" is the SHA-256 of the .eeg file
mne.export.export_raw writes from the float64 recording through pybv (float32 in units of 0.1 uV), which
MNE-CPP's BrainVision writer must write byte for byte.

Run from this directory with the pinned reference environment:

    python make_raw_writer_oracle.py
"""

import hashlib
import json
import shutil
import sys
import warnings
from pathlib import Path

import mne
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
FILES = [
    "mnecpp_raw.fif",
    "mnecpp_float32.vhdr",
    "mnecpp_int16.vhdr",
    "mnecpp.edf",
    "mnecpp.bdf",
    "mnecpp.snirf",
]


def read(path):
    """The raw data as mne.io.read_raw gives them; every warning is an error."""
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        return mne.io.read_raw(path, preload=True, verbose="error")


def describe(raw, truth):
    data = raw.get_data()
    meas = raw.info["meas_date"]
    out = {
        "ch_names": raw.ch_names,
        "ch_types": raw.get_channel_types(),
        "orig_units": [raw._orig_units.get(name) if raw._orig_units else None for name in raw.ch_names],
        "sfreq": raw.info["sfreq"],
        "first_samp": int(raw.first_samp),
        "n_times": int(raw.n_times),
        "meas_date": None if meas is None else [int(meas.timestamp() // 1), meas.microsecond],
        "annotations": [[float(a["onset"]), float(a["duration"]), a["description"]] for a in raw.annotations],
    }
    if truth is not None:
        n = min(data.shape[1], truth.shape[1])
        rows = min(data.shape[0], truth.shape[0])
        out["max_abs_error"] = [float(np.max(np.abs(data[c, :n] - truth[c, :n]))) for c in range(rows)]
    return out


def pybv_eeg_sha256():
    """The SHA-256 of the samples MNE-Python's BrainVision export writes from the recording."""
    raw = read(HERE / "mnecpp_truth_raw.fif")
    raw._orig_format = "single"  # export_raw warns that it converts float64 to float32, which is the point
    folder = HERE / "_export"
    folder.mkdir(exist_ok=True)
    try:
        mne.export.export_raw(folder / "pybv.vhdr", raw, overwrite=True, verbose="error")
        return hashlib.sha256((folder / "pybv.eeg").read_bytes()).hexdigest()
    finally:
        shutil.rmtree(folder)


def main():
    truth = read(HERE / "mnecpp_truth_raw.fif").get_data()
    nirs_truth = read(HERE / "mnecpp_nirs_truth_raw.fif").get_data()
    files = {}
    for name in FILES:
        path = HERE / name
        if path.exists():
            files[name] = describe(read(path), nirs_truth if name.endswith(".snirf") else truth)
    # A recording cut off by a crash: -1 data records in the header, which MNE-Python infers from the file size.
    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        unfinished = mne.io.read_raw(HERE / "mnecpp_unfinished.edf", preload=True, verbose="warning")
    oracle_unfinished = describe(unfinished, truth)
    oracle_unfinished["warning"] = "; ".join(str(w.message) for w in caught)
    oracle = {
        "mne_version": mne.__version__,
        "unfinished": oracle_unfinished,
        "truth": describe(read(HERE / "mnecpp_truth_raw.fif"), None),
        "pybv_eeg_sha256": pybv_eeg_sha256(),
        "files": files,
    }
    (HERE / "raw_writer_oracle.json").write_text(json.dumps(oracle, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
