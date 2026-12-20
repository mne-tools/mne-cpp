#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the MNE Browse workflow scenario src/tests/workflows/mne-browse/annotate-and-reference.

browse_annotations_oracle.json holds what MNE-Python computes from sample_audvis_raw.fif (no filter, the three
projectors of the file on) along the steps of the scenario:

recording, events
    samples, first sample, sampling rate and channels; mne.find_events(raw, stim_channel="STI 014"): their number and
    the id of the first event.
added
    the absolute sample of an event added at 12.5 s from the first sample: raw.first_samp + raw.time_as_index(12.5).
jump
    the first event of id 1 after the middle (45 s) of the window from 40 to 50 s: its sample and time.
selection
    mne.read_vectorview_selection("Left-temporal", info=raw.info): its MEG channels, and with the trigger STI 014,
    which the selection file of mne_browse_raw (MNE-C) that MNE Browse reads shows with every group.
evoked
    raw.set_annotations(BAD_movement at 20 s for 2 s, BAD_noise at 40 s for 10 s, from the first sample), then
    mne.Epochs(raw, events, conditions, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=dict(grad=4000e-13,
    mag=4e-12, eog=150e-6), reject_by_annotation=True) per condition: events, nave and the epochs dropped by each
    annotation.
covariance_raw
    mne.compute_raw_covariance(raw, tstep=0.2, reject_by_annotation=True, method="empirical"): channels, nfree and
    the noise level of each channel type, the root of the mean diagonal in fT/cm, fT and uV.
referenced
    raw.set_eeg_reference(projection=True) (one projector over the good EEG channels), then raw.apply_proj() with
    the four projectors: EEG 021, EEG 001 and MEG 0113 from 50 s (rounded to a sample) for 12 samples, in V and T/m.
ecg_projectors
    mne.read_proj(sample_audvis_ecg-proj.fif): their descriptions.
bads
    the bad channels of the file, and with EEG 001 marked bad as well.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_browse_annotations_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample"
RAW = SAMPLE / "sample_audvis_raw.fif"
ECG_PROJ = SAMPLE / "sample_audvis_ecg-proj.fif"
CONDITIONS = {"auditory/left": 1, "auditory/right": 2, "visual/left": 3, "visual/right": 4}
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)
ANNOTATIONS = [("BAD_movement", 20.0, 2.0), ("BAD_noise", 40.0, 10.0)]
ADDED_S = 12.5
JUMP_AFTER_S = 45.0
DATA_CHANNELS = ["EEG 021", "EEG 001", "MEG 0113"]
DATA_START_S = 50.0
DATA_DURATION_S = 0.02
UNITS = {"grad": 1e-13, "mag": 1e-15, "eeg": 1e-6}


def number(value) -> float:
    """@return @p value to 12 significant digits, more than the scenario compares."""
    return float(f"{value:.12g}")


def main() -> int:
    require_reference()
    for path in (RAW, ECG_PROJ):
        if not path.exists():
            print(f"{path} is not there", file=sys.stderr)
            return 1
    mne.set_log_level("WARNING")
    raw = mne.io.read_raw_fif(RAW, preload=True)
    sfreq = raw.info["sfreq"]
    first = raw.first_samp
    oracle = {"mne_version": mne.__version__, "raw": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
              "recording": {"samples": int(raw.n_times), "first_sample": int(first), "sfreq": number(sfreq), "channels": len(raw.ch_names)}}

    events = mne.find_events(raw, stim_channel="STI 014")
    oracle["events"] = {"count": int(len(events)), "first_id": int(events[0, 2])}
    oracle["added"] = {"sample": int(first + raw.time_as_index(ADDED_S, use_rounding=True)[0])}
    times = (events[:, 0] - first) / sfreq
    after = np.flatnonzero((events[:, 2] == 1) & (times > JUMP_AFTER_S))[0]
    oracle["jump"] = {"sample": int(events[after, 0]), "time": number(times[after])}
    left = mne.read_vectorview_selection("Left-temporal", info=raw.info)
    oracle["selection"] = {"left_temporal_meg": len(left), "left_temporal_shown": len(left + ["STI 014"])}

    # Onsets from the first sample, as MNE Browse takes them, placed against the measurement date
    raw.set_annotations(mne.Annotations([first / sfreq + onset for _, onset, _ in ANNOTATIONS], [duration for _, _, duration in ANNOTATIONS],
                                        [description for description, _, _ in ANNOTATIONS], orig_time=raw.info["meas_date"]))
    epochs = mne.Epochs(raw, events, CONDITIONS, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, reject_by_annotation=True, proj=True, preload=True)
    oracle["evoked"] = {}
    for name, code in CONDITIONS.items():
        logs = [log for log, event in zip(epochs.drop_log, events[:, 2]) if event == code]
        oracle["evoked"][name] = {"events": len(logs), "nave": int(epochs[name].average().nave),
                                  "dropped": {description: sum(description in log for log in logs) for description, _, _ in ANNOTATIONS}}

    cov = mne.compute_raw_covariance(raw, tstep=0.2, reject_by_annotation=True, method="empirical")
    types = dict(zip(raw.ch_names, raw.get_channel_types()))
    diagonal = np.diag(cov.data)
    oracle["covariance_raw"] = {"channels": len(cov.ch_names), "nfree": int(cov["nfree"]),
                                "noise": {kind: number(np.sqrt(np.mean([diagonal[i] for i, channel in enumerate(cov.ch_names) if types[channel] == kind])) / unit)
                                          for kind, unit in UNITS.items()}}

    referenced = raw.copy().set_eeg_reference(projection=True)
    start = int(round(DATA_START_S * sfreq))
    count = int(round(DATA_DURATION_S * sfreq))
    shown = referenced.apply_proj().get_data(picks=DATA_CHANNELS, start=start, stop=start + count)
    oracle["referenced"] = {"channels": DATA_CHANNELS, "first_sample": int(first) + start, "projectors": len(referenced.info["projs"]),
                            "values": [[number(v) for v in row] for row in shown]}

    oracle["ecg_projectors"] = [proj["desc"] for proj in mne.read_proj(ECG_PROJ)]
    oracle["bads"] = {"file": list(raw.info["bads"]), "marked": list(raw.info["bads"]) + ["EEG 001"]}

    (HERE / "browse_annotations_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
    print(f"wrote {HERE / 'browse_annotations_oracle.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
