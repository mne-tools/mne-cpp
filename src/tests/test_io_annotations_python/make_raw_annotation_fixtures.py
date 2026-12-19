#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the raw files with annotations of test_io_annotations_python with MNE-Python, and what it reads from them.

dated_raw.fif and undated_raw.fif are 10 s of three channels at 250 Hz from first_samp 1234, with and without a
measurement date, and annotations (one of two channels, one clipped at the end of the data), saved with raw.save.
expected_raw.json holds, for each file, the annotations mne.io.read_raw_fif reads (onsets in seconds from the first
sample) and those of the same file saved by raw.save(tmin=2.0, tmax=6.0) and read again.
"""

import datetime as dt
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

mne.set_log_level("ERROR")
out = Path(__file__).parent / "data"
SFREQ = 250.0
FIRST_SAMP = 1234


def placed(raw):
    a = raw.annotations
    return dict(onset=[float(x) for x in a.onset - raw.first_time], duration=[float(x) for x in a.duration],
                description=[str(x) for x in a.description], ch_names=[list(c) for c in a.ch_names])


expected = dict(sfreq=SFREQ, first_samp=FIRST_SAMP, files={})
rng = np.random.default_rng(7)
for name, meas_date in (("dated_raw.fif", dt.datetime(2002, 12, 3, 19, 1, 10, 720100, tzinfo=dt.timezone.utc)), ("undated_raw.fif", None)):
    info = mne.create_info(["EEG 001", "EEG 002", "STI 014"], SFREQ, ["eeg", "eeg", "stim"])
    raw = mne.io.RawArray(rng.standard_normal((3, 2500)) * 1e-5, info, first_samp=FIRST_SAMP)
    raw.set_meas_date(meas_date)
    raw.set_annotations(mne.Annotations([1.0, 3.123456789, 9.5], [0.5, 0.0, 2.0], ["BAD_blink", "stim", "end"], orig_time=None,
                                        ch_names=[[], ["EEG 002"], []]))
    raw.save(out / name, overwrite=True, fmt="single")
    read = mne.io.read_raw_fif(out / name)
    with tempfile.TemporaryDirectory() as tmp:
        cropped_file = Path(tmp) / "cropped_raw.fif"
        read.save(cropped_file, tmin=2.0, tmax=6.0, fmt="single")
        cropped = mne.io.read_raw_fif(cropped_file)
        entry = dict(read=placed(read), cropped=placed(cropped), cropped_first_samp=int(cropped.first_samp), cropped_n_times=int(cropped.n_times))
    expected["files"][name] = entry
(out / "expected_raw.json").write_text(json.dumps(expected, indent=1) + "\n")
print(json.dumps(expected["files"]["dated_raw.fif"]["cropped"]))
