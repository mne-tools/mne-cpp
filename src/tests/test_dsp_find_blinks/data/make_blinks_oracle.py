#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.preprocessing.eyetracking.find_blinks.

The recording is the EyeLink test file of the MNE testing data (eyetrack/test_eyelink.asc, 500 Hz, both eyes), as
mne.io.read_raw_eyelink reads it; its two pupil channels from 13 to 36 s are written to eyelink_pupil_raw.fif (MNE-CPP
has no EyeLink reader), with the measurement date, so that the onsets of MNE-Python include first_time.

blinks_oracle.json holds, per case (chs_src, dropout_value, description, chs_dest), the annotations find_blinks returns
on that file (onset with first_time, onset from the first sample, duration, description, channels), and the blinks
the EyeLink tracker itself marked (its BAD_blink annotations): every blink found in the dropouts starts where the
tracker marked one.

EyeLink stores a dropout as 0. read_raw_eyelink needs pandas: run from this directory with the pinned reference
environment, pandas on the path (it is not part of the pinned environment) and the MNE testing data in ~/mne_data:
PYTHONPATH=<pandas> python make_blinks_oracle.py
"""

import json
import sys
from pathlib import Path

import mne
from mne.preprocessing.eyetracking import find_blinks

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
ASC = Path(mne.datasets.testing.data_path(download=False)) / "eyetrack" / "test_eyelink.asc"
TMIN, TMAX = 13.0, 36.0


def annotations(found, raw):
    return [
        dict(
            onset=float(onset),
            onset_from_first_sample=float(onset - raw.first_time),
            duration=float(duration),
            description=str(description),
            ch_names=list(ch_names),
        )
        for onset, duration, description, ch_names in zip(found.onset, found.duration, found.description, found.ch_names)
    ]


def main():
    raw = mne.io.read_raw_eyelink(ASC)
    tracker = raw.annotations[raw.annotations.description == "BAD_blink"]
    raw.pick(["pupil_left", "pupil_right"]).crop(TMIN, TMAX).load_data()
    raw.set_annotations(None)
    fname = HERE / "eyelink_pupil_raw.fif"
    raw.save(fname, overwrite=True, fmt="single")
    raw = mne.io.read_raw_fif(fname, preload=True)

    cases = []
    for name, kwargs in (
        ("pupils", dict(dropout_value=0)),
        ("left_to_all", dict(chs_src=["pupil_left"], dropout_value=0, chs_dest="all")),
        ("right_to_left", dict(chs_src=["pupil_right"], dropout_value=0, description="blink", chs_dest=["pupil_left"])),
        ("nan", dict()),
    ):
        found = find_blinks(raw, **kwargs)
        cases.append(
            dict(
                name=name,
                chs_src=kwargs.get("chs_src", []),
                dropout_value=kwargs.get("dropout_value"),
                description=kwargs.get("description", "BAD_blink"),
                chs_dest=kwargs.get("chs_dest"),
                annotations=annotations(found, raw),
            )
        )
    in_window = [(float(o), float(d)) for o, d in zip(tracker.onset, tracker.duration) if TMIN <= o <= TMAX]
    oracle = dict(
        mne_version=mne.__version__,
        file="eyelink_pupil_raw.fif",
        source="MNE-testing-data/eyetrack/test_eyelink.asc",
        first_samp=int(raw.first_samp),
        first_time=float(raw.first_time),
        sfreq=float(raw.info["sfreq"]),
        n_times=int(raw.n_times),
        channel_types=raw.get_channel_types(),
        tracker_blinks=[dict(onset=o, onset_from_first_sample=o - float(raw.first_time), duration=d) for o, d in in_window],
        cases=cases,
    )
    with open(HERE / "blinks_oracle.json", "w") as out:
        json.dump(oracle, out, indent=1)
        out.write("\n")
    print({case["name"]: len(case["annotations"]) for case in cases}, "tracker blinks", len(in_window))


if __name__ == "__main__":
    main()
