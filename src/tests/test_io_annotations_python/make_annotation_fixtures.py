#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the annotation files of test_io_annotations_python with MNE-Python and what MNE-Python reads from them.

The recording is that of the MNE sample data (sample_audvis_raw.fif): measurement date 2002-12-03 19:01:10.720100,
first_samp 25800, sfreq 600.614990234375, 166800 samples. Each annotation set is saved with
mne.Annotations.save as -annot.fif, .txt and .csv:

orig
    raw.annotations as MNE-Python keeps them (orig_time = meas_date, onsets from it), with channel names, one
    annotation starting before the first sample (cropped) and one after the last (omitted).
noorig
    annotations without orig_time (onsets from the first sample).
extras
    orig_time and extras of every type pandas tells apart (int, float, bool, str).

expected.json holds, for every file, what mne.read_annotations returns and what raw.set_annotations then keeps (onset
minus first_time, i.e. seconds from the first sample, and the number of omitted annotations).
"""

import datetime as dt
import json
import sys
import warnings
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

mne.set_log_level("ERROR")
out = Path(__file__).parent / "data"
out.mkdir(exist_ok=True)

MEAS_DATE = dt.datetime(2002, 12, 3, 19, 1, 10, 720100, tzinfo=dt.timezone.utc)
FIRST_SAMP = 25800
SFREQ = 600.614990234375
N_TIMES = 166800
CH_NAMES = ["MEG 0113", "MEG 0112", "EEG 001", "STI 014"]

info = mne.create_info(CH_NAMES, SFREQ, ["grad", "grad", "eeg", "stim"])
raw = mne.io.RawArray(np.zeros((len(CH_NAMES), N_TIMES)), info, first_samp=FIRST_SAMP)
raw.set_meas_date(MEAS_DATE)
first_time = raw.first_time

onsets = np.array([-1.0, 10.0, 50.5, 100.123456789, 300.0])
sets = {
    "orig": mne.Annotations(onsets + first_time, [2.0, 2.0, 0.0, 1.0 / 3.0, 1.0], ["BAD_edge", "BAD_test", "eyes closed", "x:y", "after"],
                            orig_time=MEAS_DATE, ch_names=[[], [], ["MEG 0113", "EEG 001"], [], []]),
    "noorig": mne.Annotations([0.25, 10.0, 50.5], [0.5, 2.0, 0.0], ["BAD_start", "BAD_test", "eyes closed"]),
    "extras": mne.Annotations(np.array([1.0, 2.5]) + first_time, [0.5, 0.0], ["stim", "resp"], orig_time=MEAS_DATE,
                              extras=[{"conf": 0.5, "n": 3, "ok": True, "s": "q"}, {"conf": 1.0, "n": 4, "ok": False, "s": "r"}]),
}


def described(annot):
    return dict(orig_time=None if annot.orig_time is None else annot.orig_time.strftime("%Y-%m-%d %H:%M:%S.%f"),
                onset=[float(x) for x in annot.onset], duration=[float(x) for x in annot.duration],
                description=[str(x) for x in annot.description], ch_names=[list(c) for c in annot.ch_names],
                extras=[dict(e) for e in annot.extras])


expected = dict(meas_date=MEAS_DATE.strftime("%Y-%m-%d %H:%M:%S.%f"), first_samp=FIRST_SAMP, sfreq=SFREQ, n_times=N_TIMES, ch_names=CH_NAMES,
                first_time=first_time, files={})
for name, annot in sets.items():
    for suffix in ("-annot.fif", ".txt", ".csv"):
        fname = out / f"{name}{suffix}"
        annot.save(fname, overwrite=True)
        read = mne.read_annotations(fname)
        entry = dict(read=described(read))
        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter("always")
            try:
                placed = raw.copy().set_annotations(read).annotations
            except RuntimeError as error:
                entry["placed_error"] = str(error)
                placed = None
        if placed is not None:
            entry["placed"] = dict(onset=[float(x) for x in placed.onset - first_time], duration=[float(x) for x in placed.duration],
                                   description=[str(x) for x in placed.description], ch_names=[list(c) for c in placed.ch_names])
            entry["omitted"] = len(read) - len(placed)
        expected["files"][fname.name] = entry

(out / "expected.json").write_text(json.dumps(expected, indent=1) + "\n")
print(json.dumps({k: (len(v.get("placed", {}).get("onset", [])), v.get("omitted")) for k, v in expected["files"].items()}))
