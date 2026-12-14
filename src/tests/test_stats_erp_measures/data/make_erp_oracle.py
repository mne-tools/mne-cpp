#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the ERP measures of mne.stats.erp (compute_peak, compute_area,
compute_frac_peak_latency, compute_frac_area_latency).

The evoked response is the left-ear tone of the MNE sample data, as the MNE-Python tutorials read it:

    evoked = mne.read_evokeds("sample_audvis-ave.fif", "Left Auditory", baseline=(None, 0))

erp_oracle.json holds, per case, the arguments (window, picks, mode, average, frac, strict) and the rows of the data
frame MNE-Python returns (channel, latency, amplitude, area, fractional_peak_onset, fractional_peak_offset,
fractional_area_latency; NaN as null). The fractional peak onset of MNE-Python 1.13.2 is the first sample of the window
at or above the fraction of the peak, also when that sample belongs to an earlier deflection than the peak; every
fractional peak case therefore also holds the onset of the deflection of the peak (the first sample of the run at or
above the fraction that holds the peak, searched back from the peak as Luck 2014 defines the measure), computed here
from MNE-Python's own peak and threshold, and the channels where the two differ.

mne.stats.erp returns pandas data frames: run from this directory with the pinned reference environment and pandas on
the path (pandas is not part of the pinned environment) and the MNE sample data in resources/data/MNE-sample-data:
PYTHONPATH=<pandas> python make_erp_oracle.py
"""

import json
import math
import sys
from pathlib import Path

import numpy as np

import mne
from mne.stats.erp import (
    compute_area,
    compute_frac_area_latency,
    compute_frac_peak_latency,
    compute_peak,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
AVE = SAMPLE / "MEG" / "sample" / "sample_audvis-ave.fif"
CONDITION = "Left Auditory"


def number(value):
    value = float(value)
    return None if math.isnan(value) else value


def rows(frame):
    out = []
    for record in frame.to_dict("records"):
        out.append({key: (value if isinstance(value, str) else number(value)) for key, value in record.items()})
    return out


def peak_onset_of_deflection(evoked, start, stop, picks, mode, average, frac):
    """The first sample of the run at or above frac times the peak that holds the peak (closed form)."""
    data = evoked.get_data(picks=picks)
    mask = mne.utils._time_mask(evoked.times, start, stop, evoked.info["sfreq"])
    masked = data[:, mask]
    if average:
        masked = masked.mean(axis=0, keepdims=True)
    transformed = {"abs": np.abs(masked), "neg": -masked, "pos": masked}[mode]
    times = evoked.times[mask]
    onsets = []
    for row in transformed:
        peak = int(np.argmax(row))
        threshold = frac * row[peak]
        onset = peak
        while onset > 0 and row[onset - 1] >= threshold:
            onset -= 1
        onsets.append(float(times[onset]))
    return onsets


def main():
    evoked = mne.read_evokeds(AVE, CONDITION, baseline=(None, 0))
    eeg = [evoked.ch_names[i] for i in mne.pick_types(evoked.info, meg=False, eeg=True, exclude=[])]
    some = ["MEG 1332", "MEG 1333", "MEG 1331", "MEG 0241", "EEG 024", "EEG 001", "EEG 053"]
    cases = []

    def case(kind, start, stop, picks, mode, average, **extra):
        kwargs = dict(start=start, stop=stop, picks=picks, mode=mode, average=average)
        entry = dict(kind=kind, start=start, stop=stop, picks=picks if isinstance(picks, list) else [], mode=mode, average=average)
        if kind == "peak":
            frame = compute_peak(evoked, strict=extra.get("strict", True), **kwargs)
            entry["strict"] = extra.get("strict", True)
        elif kind == "area":
            frame = compute_area(evoked, **kwargs)
        elif kind == "frac_peak":
            frame = compute_frac_peak_latency(evoked, frac=extra["frac"], strict=extra.get("strict", True), **kwargs)
            entry["frac"] = extra["frac"]
            entry["strict"] = extra.get("strict", True)
            onsets = peak_onset_of_deflection(evoked, start, stop, picks, mode, average, extra["frac"])
            entry["onset_of_deflection"] = onsets
            entry["onset_differs"] = [name for name, mne_onset, own in zip(frame["channel"], frame["fractional_peak_onset"], onsets) if mne_onset != own]
        else:
            frame = compute_frac_area_latency(evoked, frac=extra["frac"], **kwargs)
            entry["frac"] = extra["frac"]
        entry["rows"] = rows(frame)
        cases.append(entry)

    # compute_peak: every channel and the three modes in the N100m window, the whole response, the average of four MEG channels
    for mode in ("abs", "neg", "pos"):
        case("peak", 0.05, 0.15, "all", mode, False)
    case("peak", None, None, "all", "abs", False)
    case("peak", 0.08, 0.12, some[:4], "pos", True)
    case("peak", 0.0, 0.3, some, "pos", False, strict=False)
    # compute_area: the four modes on the EEG, every channel over the whole response, the average of four MEG channels
    for mode in ("abs", "neg", "pos", "intg"):
        case("area", 0.0, 0.3, eeg, mode, False)
    case("area", None, None, "all", "abs", False)
    case("area", 0.05, 0.2, some[:4], "intg", True)
    # compute_frac_peak_latency: half and 30 % of the peak; windows that end before the signal falls back
    case("frac_peak", 0.05, 0.2, "all", "abs", False, frac=0.5)
    case("frac_peak", 0.0, 0.3, eeg, "neg", False, frac=0.3)
    case("frac_peak", 0.0, 0.3, some, "pos", True, frac=0.5)
    case("frac_peak", 0.08, 0.1, eeg, "abs", False, frac=0.5)
    # compute_frac_area_latency: half the area in the four modes, a quarter of an average (the EEG is average-referenced, its average is zero)
    for mode in ("abs", "neg", "pos", "intg"):
        case("frac_area", 0.0, 0.3, eeg, mode, False, frac=0.5)
    case("frac_area", 0.0, 0.3, some[:4], "abs", True, frac=0.25)
    case("frac_area", None, None, "all", "abs", False, frac=0.5)

    oracle = dict(
        mne_version=mne.__version__,
        file="MEG/sample/sample_audvis-ave.fif",
        condition=CONDITION,
        baseline=[None, 0],
        n_channels=len(evoked.ch_names),
        cases=cases,
    )
    with open(HERE / "erp_oracle.json", "w") as out:
        json.dump(oracle, out, indent=1)
        out.write("\n")
    differing = sum(len(c.get("onset_differs", [])) for c in cases)
    print(f"{len(cases)} cases; fractional peak onsets of another deflection than the peak: {differing}")


if __name__ == "__main__":
    main()
