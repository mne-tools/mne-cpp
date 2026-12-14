#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.Epochs.selection, drop_log and reset_index.

The epochs are those of the left-ear tones (event 1) of the MNE sample data:

    raw = mne.io.read_raw_fif("sample_audvis_raw.fif")
    events = mne.read_events("sample_audvis_raw-eve.fif") with a tone 0.1 s after the start and one 0.3 s before
                                                                 the end of the recording
    epochs = mne.Epochs(raw, events, event_id=1, tmin=-0.2, tmax=0.5, baseline=None, proj=False, preload=True,
                        reject=dict(eeg=150e-6, eog=250e-6, grad=4000e-13, mag=4e-12))

The reject limits are given in alphabetical order, the order in which MNE-CPP checks the channel types, so that the
channels of a drop reason are in the same order. drop_log_oracle.json holds the events, the selection and the drop log
(per event: empty, IGNORED for another event id, NO_DATA or TOO_SHORT for the tones at the ends, or the channels over their limit),
and both after epochs.reset_index().

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_drop_log_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample"
REJECT = dict(eeg=150e-6, eog=250e-6, grad=4000e-13, mag=4e-12)


def main():
    raw = mne.io.read_raw_fif(SAMPLE / "sample_audvis_raw.fif")
    events = mne.read_events(SAMPLE / "sample_audvis_raw-eve.fif")
    early = int(raw.first_samp + round(0.1 * raw.info["sfreq"]))
    late = int(raw.last_samp - round(0.3 * raw.info["sfreq"]))
    events = np.vstack([[early, 0, 1], events, [late, 0, 1]])
    epochs = mne.Epochs(raw, events, event_id=1, tmin=-0.2, tmax=0.5, baseline=None, proj=False, preload=True, reject=REJECT)
    selection = epochs.selection.tolist()
    drop_log = [list(entry) for entry in epochs.drop_log]
    epochs.reset_index()
    oracle = dict(
        mne_version=mne.__version__,
        tmin=-0.2,
        tmax=0.5,
        event_id=1,
        reject=REJECT,
        events=events.tolist(),
        n_epochs=len(epochs),
        selection=selection,
        drop_log=drop_log,
        reset_selection=epochs.selection.tolist(),
        reset_drop_log=[list(entry) for entry in epochs.drop_log],
    )
    with open(HERE / "drop_log_oracle.json", "w") as out:
        json.dump(oracle, out)
        out.write("\n")
    reasons = {}
    for entry in drop_log:
        for reason in entry:
            reasons[reason] = reasons.get(reason, 0) + 1
    print(len(epochs), "epochs of", len(events), "events; reasons", reasons)


if __name__ == "__main__":
    main()
