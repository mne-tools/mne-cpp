#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.io.Raw.annotations and mne.io.Raw.get_annotation_spans of raw FIFF files.

Four small raw files of two channels (EEG 001 and STI 014, 2 s at the 600.615 Hz of the MNE sample data, beginning at
sample 51026 of a recording of 3 December 2002, so that first_samp is not zero) are saved with annotations: some inside the data, one that starts before it, one that
ends after it, one entirely outside, one for EEG 001 only; with the time origin of the annotations at the measurement
date ("meas_date"), without one ("no_orig_time", which set_annotations counts from the first sample), 2.5 s after the
measurement date ("shifted") and for a recording without measurement date ("anonymous").

spans_oracle.json holds per file the annotations mne.io.read_raw_fif gives (onsets in acquisition time, durations,
descriptions, channels), first_samp, sfreq and get_annotation_spans().

Run from this directory with the pinned reference environment: python make_spans_oracle.py
"""

import json
import sys
from datetime import UTC, datetime, timedelta
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SFREQ = 600.614990234375
FIRST_SAMP = 51026
N_TIMES = 1202
MEAS_DATE = datetime(2002, 12, 3, 19, 1, 10, 720100, tzinfo=UTC)

# Onsets from the first sample of the cut, durations, descriptions, channels
ROWS = [
    (-0.5, 0.75, "BAD_before", ()),
    (0.25, 0.1, "blink", ()),
    (0.6, 0.0, "stimulus/left", ()),
    (1.0, 0.3, "BAD_EEG", ("EEG 001",)),
    (1.8, 0.6, "BAD_after", ()),
    (3.5, 0.2, "outside", ()),
]


def cut():
    info = mne.create_info(["EEG 001", "STI 014"], SFREQ, ["eeg", "stim"])
    times = np.arange(N_TIMES) / SFREQ
    data = np.vstack([20e-6 * np.sin(2 * np.pi * 10 * times), (times > 0.6).astype(float)])
    raw = mne.io.RawArray(data, info, first_samp=FIRST_SAMP)
    raw.set_meas_date(MEAS_DATE)
    return raw


def annotations(raw, origin):
    onsets = [onset + origin for onset, _, _, _ in ROWS]
    return mne.Annotations(onsets, [r[1] for r in ROWS], [r[2] for r in ROWS], ch_names=[list(r[3]) for r in ROWS])


def main():
    files = {}
    for name in ("meas_date", "no_orig_time", "shifted", "anonymous"):
        raw = cut()
        if name == "meas_date":
            annot = annotations(raw, raw.first_time)
            annot._orig_time = raw.info["meas_date"]
        elif name == "no_orig_time":
            annot = annotations(raw, 0.0)
        elif name == "shifted":
            annot = annotations(raw, raw.first_time - 2.5)
            annot._orig_time = raw.info["meas_date"] + timedelta(seconds=2.5)
        else:
            raw.set_meas_date(None)
            mne.io.anonymize_info(raw.info)
            annot = annotations(raw, 0.0)
        raw.set_annotations(annot)
        fname = HERE / f"spans_{name}_raw.fif"
        raw.save(fname, overwrite=True, fmt="single")
        read = mne.io.read_raw_fif(fname)
        tmin, tmax = read.get_annotation_spans()
        files[name] = dict(
            file=fname.name,
            first_samp=int(read.first_samp),
            sfreq=float(read.info["sfreq"]),
            meas_date=None if read.info["meas_date"] is None else read.info["meas_date"].isoformat(),
            annotations=[
                dict(onset=float(o), duration=float(d), description=str(s), ch_names=list(c))
                for o, d, s, c in zip(read.annotations.onset, read.annotations.duration, read.annotations.description, read.annotations.ch_names)
            ],
            spans=dict(tmin=tmin.tolist(), tmax=tmax.tolist()),
        )
    with open(HERE / "spans_oracle.json", "w") as out:
        json.dump(dict(mne_version=mne.__version__, files=files), out, indent=1)
        out.write("\n")
    print({name: len(f["annotations"]) for name, f in files.items()})


if __name__ == "__main__":
    main()
