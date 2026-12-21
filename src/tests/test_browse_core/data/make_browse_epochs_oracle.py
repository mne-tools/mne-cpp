#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of MNE Browse's epochs on the MNE sample data (test_browse_core).

browse_epochs_oracle.json holds what mne.Epochs does with the parameters MNE Browse is given in the tests:

standard
    mne.Epochs(raw, events, {name: id}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=dict(grad=4000e-13,
    mag=4e-12, eog=150e-6)) of the four conditions: the events, nave and the drop log of every dropped epoch (its event
    sample and the channels beyond a limit, as epochs.drop_log).
limits
    The same with reject=dict(grad=4000e-13, mag=4e-12, eeg=100e-6, eog=150e-6) and flat=dict(eog=30e-6) for
    auditory/left: nave and the drop log, rejected and flat channels together.
edges
    Events of id 9 at 30 samples after the first sample, at the first auditory/left event and 30 samples before the last
    sample: mne.Epochs drops the first ("NO_DATA") and the last ("TOO_SHORT"), and averages the one between (nave 1);
    without it mne.Epochs.average() refuses the empty epochs.
combined
    epochs["auditory"] of the standard epochs (auditory/left and auditory/right together) averaged: nave and every
    sample of three channels.
baselines
    For each epoch window and baseline, whether mne.Epochs takes it or the ValueError it raises (baseline outside the
    epoch, start after end, a single sample of (None, 0) at tmin 0), and whether a baseline without a sample gives NaN.
evoked_info
    The recorded band (info["highpass"], info["lowpass"]) and the baseline of epochs.average() that mne.read_evokeds
    reads back from mne.write_evokeds.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_browse_epochs_oracle.py
"""

import json
import sys
import tempfile
import warnings
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
RAW = HERE.parents[3] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"
CONDITIONS = {"auditory/left": 1, "auditory/right": 2, "visual/left": 3, "visual/right": 4}
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)
CHANNELS = ["MEG 1332", "MEG 0111", "EEG 021"]
BASELINES = [(-0.2, 0.5, None, 0.0), (-0.2, 0.5, -1.0, 0.0), (-0.2, 0.5, 0.1, 0.6), (-0.2, 0.5, 0.2, 0.1), (0.0, 0.5, None, 0.0),
             (-0.2, 0.5, -0.201, 0.0), (-0.2, 0.5, -0.2017, 0.0), (-0.2, 0.5, 0.0001, 0.0012), (-0.2, 0.5, 0.05, None)]


def number(value) -> float:
    """@return @p value to 12 significant digits, more than the tests compare."""
    return float(f"{value:.12g}")


def drop_log(epochs, events) -> list:
    """@return [sample, [reasons]] of each dropped epoch of the selected events, as epochs.drop_log."""
    return [[int(events[i, 0]), list(log)] for i, log in enumerate(epochs.drop_log) if log and log != ("IGNORED",)]


def main() -> int:
    require_reference()
    if not RAW.exists():
        print(f"{RAW} is not there", file=sys.stderr)
        return 1
    mne.set_log_level("WARNING")
    raw = mne.io.read_raw_fif(RAW, preload=True)
    events = mne.find_events(raw, stim_channel="STI 014")
    oracle = {"mne_version": mne.__version__, "raw": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif", "channels": CHANNELS}

    epochs = mne.Epochs(raw, events, CONDITIONS, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True)
    oracle["standard"] = {}
    for name, id in CONDITIONS.items():
        one = mne.Epochs(raw, events, {name: id}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True)
        oracle["standard"][name] = {"events": int((events[:, 2] == id).sum()), "nave": len(one), "drop_log": drop_log(one, events)}

    limits = mne.Epochs(raw, events, {"auditory/left": 1}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=dict(grad=4000e-13, mag=4e-12, eeg=100e-6, eog=150e-6),
                        flat=dict(eog=30e-6), preload=True)
    oracle["limits"] = {"reject": {"grad": 4000.0, "mag": 4000.0, "eeg": 100.0, "eog": 150.0}, "flat": {"eog": 30.0}, "nave": len(limits),
                        "drop_log": drop_log(limits, events)}

    edge = np.array([[raw.first_samp + 30, 0, 9], [int(events[events[:, 2] == 1][0, 0]), 0, 9], [raw.last_samp - 30, 0, 9]])
    edges = mne.Epochs(raw, edge, {"edge": 9}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True)
    oracle["edges"] = {"events": edge.tolist(), "nave": len(edges), "drop_log": drop_log(edges, edge)}

    auditory = epochs["auditory"].average()
    oracle["combined"] = {"name": "auditory", "ids": [1, 2], "nave": int(auditory.nave), "data": [[number(v) for v in row] for row in auditory.get_data(picks=CHANNELS)]}

    oracle["baselines"] = []
    for tmin, tmax, bmin, bmax in BASELINES:
        case = {"tmin": tmin, "tmax": tmax, "baseline": [bmin, bmax]}
        try:
            with warnings.catch_warnings():
                warnings.simplefilter("ignore", RuntimeWarning)
                taken = mne.Epochs(raw, events, {"auditory/left": 1}, tmin=tmin, tmax=tmax, baseline=(bmin, bmax), reject=REJECT, preload=True)
                case["accepted"] = True
                case["nan"] = bool(np.isnan(taken.average().data).any())
        except ValueError as error:
            case["accepted"] = False
            case["error"] = str(error)
        oracle["baselines"].append(case)

    with tempfile.TemporaryDirectory() as folder:
        file = Path(folder) / "oracle-ave.fif"
        mne.write_evokeds(file, [epochs[name].average() for name in CONDITIONS], overwrite=True)
        read = mne.read_evokeds(file, verbose=False)
    oracle["evoked_info"] = [{"comment": evoked.comment, "nave": int(evoked.nave), "highpass": number(evoked.info["highpass"]), "lowpass": number(evoked.info["lowpass"]),
                              "baseline": [number(v) for v in evoked.baseline]} for evoked in read]

    (HERE / "browse_epochs_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
    print(f"wrote {HERE / 'browse_epochs_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
