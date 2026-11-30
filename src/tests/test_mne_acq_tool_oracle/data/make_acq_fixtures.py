#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the FIFF sources and their MNE-Python description for test_mne_acq_tool_oracle.

acq_kinds_raw.fif holds one channel of every kind mne_acq view colours (MEG gradiometer and magnetometer, EEG, EOG,
ECG, EMG, stimulus) plus a miscellaneous channel in millivolts (unit V, unit_mul = milli), stored as
double. acq_int_raw.fif holds two channels stored as 32-bit integers. acq_fixtures.json describes both as
MNE-Python reads them back: channel names, MNE channel types, FIFF units and unit multipliers, sampling rate,
number of samples and the events of mne.find_events.

Run from this directory: python make_acq_fixtures.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.io.constants import FIFF

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SFREQ = 250.0
N_TIMES = 500

names = ["MEG 0112", "MEG 0111", "EEG 001", "EOG 061", "ECG 063", "EMG 001", "STI 014", "MISC 001"]
types = ["grad", "mag", "eeg", "eog", "ecg", "emg", "stim", "misc"]
amplitudes = [2e-11, 6e-13, 2e-5, 1e-4, 5e-4, 5e-4, 0.0, 0.5]
t = np.arange(N_TIMES) / SFREQ
data = np.array([a * np.sin(2.0 * np.pi * (3.0 + i) * t) for i, a in enumerate(amplitudes)])
stim = names.index("STI 014")
for onset, code in ((100, 1), (250, 2), (400, 1)):
    data[stim, onset:onset + 5] = code

info = mne.create_info(names, SFREQ, types)
misc = info["chs"][names.index("MISC 001")]
misc["unit"] = FIFF.FIFF_UNIT_V
misc["unit_mul"] = FIFF.FIFF_UNITM_M
raw = mne.io.RawArray(data, info, verbose="error")
kinds = HERE / "acq_kinds_raw.fif"
raw.save(kinds, fmt="double", overwrite=True, verbose="error")

info_int = mne.create_info(["MISC 101", "MISC 102"], 100.0, "misc")
raw_int = mne.io.RawArray(np.array([np.arange(50.0), -np.arange(50.0)]), info_int, verbose="error")
ints = HERE / "acq_int_raw.fif"
raw_int.save(ints, fmt="int", overwrite=True, verbose="error")


def describe(path):
    back = mne.io.read_raw_fif(path, preload=True, verbose="error")
    channels = [{"name": ch["ch_name"], "type": mne.channel_type(back.info, i), "unit": int(ch["unit"]),
                 "unit_mul": int(ch["unit_mul"])} for i, ch in enumerate(back.info["chs"])]
    description = {"sfreq": float(back.info["sfreq"]), "n_times": int(back.n_times), "channels": channels}
    if "stim" in back.get_channel_types():
        events = mne.find_events(back, stim_channel="STI 014", verbose="error")
        description["events"] = [[int(e[0]), int(e[2])] for e in events]
    return description


oracle = {"mne_version": mne.__version__, "kinds": describe(kinds), "int": describe(ints)}
(HERE / "acq_fixtures.json").write_text(json.dumps(oracle, indent=2) + "\n")
print(f"wrote {kinds.name}, {ints.name} and acq_fixtures.json")
