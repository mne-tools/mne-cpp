#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of MNE Scan's replay of the sample recording (test_scan_replay, the workflow scenario
mne-scan/replay-average-source).

MNE Scan replays sample_audvis_raw.fif through its file replay device into the setup scan_sample_inverse.mna: SSP
projections, averages per stimulus and dSPM of the left auditory averages with the MEG inverse operator of the sample
data. MNE-Python computes the same from the same file:

- evoked: mne.Epochs(raw, mne.find_events(raw, "STI 014"), 1, -0.2, 0.5, baseline=(None, 0),
  reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6), proj=True).average() over the whole recording, with its number
  of epochs and per channel type (grad, mag, eeg) the peak of evoked.get_peak(ch_type, mode="abs",
  return_amplitude=True): channel, time, sample and signed value;
- inverse: mne.minimum_norm.read_inverse_operator(sample_audvis-meg-oct-6-meg-inv.fif), the sample's MEG operator,
  and mne.minimum_norm.make_inverse_operator(evoked.info, sample_audvis-meg-oct-6-fwd.fif, sample_audvis-cov.fif,
  loose=0.2, depth=0.8), the operator MNE Scan builds from the same forward solution and covariance; both applied
  with mne.minimum_norm.apply_inverse(evoked, inv, 1/9, "dSPM") (pick_ori=None);
- peak: of each estimate the largest |value| over sources and times: sample (column of the epoch), time, hemisphere,
  vertex, aparc label of the sample subject, value and position in MRI surface RAS in mm (the source space of the
  forward solution); and the largest source at the time MNE Scan publishes (time_point 0.1016 s after the tone, as
  stc.times counts it from the epoch's tmin), with the time course of that source over the epoch and the largest
  |value| over the sources at every time.

- eeg: the same averages with the EEG average reference projector added first (raw.set_eeg_reference(projection=True),
  which MNE Scan's noise_reduction_stream eeg_reference adds), their EEG channels localized with dSPM by
  make_inverse_operator(evoked.info, sample_audvis-meg-eeg-oct-6-fwd.fif, sample_audvis-cov.fif, loose=0.2, depth=0.8):
  the peak and the values at the same time. Without the projector MNE-Python's apply_inverse() refuses the EEG.

- volume: the averages localized in the volume source space of sample_audvis-meg-vol-7-fwd.fif with free orientations
  (make_inverse_operator(evoked.info, fwd, cov, loose=1, depth=0.8); MNE-Python refuses loose 0.2 for a volume): the
  largest source at the same time, its grid vertex and position in MRI coordinates, the values of every 50th source.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_replay_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.io.constants import FIFF
from mne.label import _read_annot
from mne.minimum_norm import apply_inverse, make_inverse_operator, read_inverse_operator

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
SUBJECTS = SAMPLE / "subjects"
MEG_DIR = SAMPLE / "MEG" / "sample"
LAMBDA2 = 1.0 / 9.0
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)
TIME_POINT = 0.1016  # of the setup's source_estimate_stream, after the tone


def number(v, digits=9):
    return float(f"{float(v):.{digits}g}")


def numbers(a, digits=9):
    return [number(v, digits) for v in np.ravel(a)]


def aparc_names(subject):
    out = []
    for hemi in ("lh", "rh"):
        annot, ctab, names = _read_annot(SUBJECTS / f"{subject}/label/{hemi}.aparc.annot")
        ids = {int(ctab[i, 4]): names[i].decode() for i in range(len(names))}
        out.append([ids.get(int(a), "unknown") for a in annot])
    return out


labels = aparc_names("sample")


def evoked_oracle(evoked):
    peaks = {}
    for ch_type in ("grad", "mag", "eeg"):
        channel, latency, amplitude = evoked.get_peak(ch_type=ch_type, mode="abs", return_amplitude=True)
        sample = int(np.argmin(np.abs(evoked.times - latency)))
        # The definition MNE Scan follows: the largest |value| of the good channels of the type, first in channel order
        picks = mne.pick_types(evoked.info, meg=ch_type if ch_type != "eeg" else False, eeg=ch_type == "eeg", exclude="bads")
        data = evoked.data[picks]
        row, col = np.unravel_index(int(np.abs(data).argmax()), data.shape)
        assert evoked.ch_names[picks[row]] == channel and col == sample and data[row, col] == amplitude, ch_type
        peaks[ch_type] = {"channel": channel, "time": number(latency), "sample": sample, "value": number(amplitude)}
    return {
        "comment": evoked.comment,
        "nave": int(evoked.nave),
        "tmin": number(evoked.times[0]),
        "tmax": number(evoked.times[-1]),
        "samples": int(len(evoked.times)),
        "peaks": peaks,
    }


def placement(stc, inv, row, col):
    nlh = len(stc.vertices[0])
    hemi = 0 if row < nlh else 1
    vertex = int(stc.vertices[hemi][row - (0 if hemi == 0 else nlh)])
    src = inv["src"][hemi]
    head_to_mri = mne.transforms.invert_transform(inv["mri_head_t"]) if int(src["coord_frame"]) == FIFF.FIFFV_COORD_HEAD else None
    rr = src["rr"][vertex]
    position = (mne.transforms.apply_trans(head_to_mri, rr) if head_to_mri is not None else rr) * 1000.0
    return {
        "source": int(row),
        "hemisphere": "lh" if hemi == 0 else "rh",
        "vertex": vertex,
        "label": f"{labels[hemi][vertex]}-{'lh' if hemi == 0 else 'rh'}",
        "value": number(stc.data[row, col]),
        "position_mm": numbers(position),
    }


def estimate_oracle(stc, inv, column):
    magnitude = np.abs(stc.data)
    row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
    at_column = int(magnitude[:, column].argmax())
    return {
        "nsource": int(stc.data.shape[0]),
        "peak_sample": int(col),
        "peak_time": number(stc.times[col]),
        "peak": placement(stc, inv, row, col),
        "column": column,
        "column_time": number(stc.times[column]),
        "at_column": placement(stc, inv, at_column, column),
        "values_at_column": numbers(stc.data[::100, column]),
        "tmin": number(stc.tmin),
        "course_at_column": numbers(stc.data[at_column]),
        "largest": numbers(magnitude.max(axis=0)),
    }


raw = mne.io.read_raw_fif(MEG_DIR / "sample_audvis_raw.fif")
events = mne.find_events(raw, stim_channel="STI 014")
epochs = mne.Epochs(raw, events, 1, -0.2, 0.5, baseline=(None, 0), reject=REJECT, proj=True, preload=True)
evoked = epochs.average()
column = int(np.argmin(np.abs(evoked.times - TIME_POINT)))

inv_file = read_inverse_operator(MEG_DIR / "sample_audvis-meg-oct-6-meg-inv.fif")
fwd = mne.read_forward_solution(MEG_DIR / "sample_audvis-meg-oct-6-fwd.fif")
cov = mne.read_cov(MEG_DIR / "sample_audvis-cov.fif")
inv_made = make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8)
stc_file = apply_inverse(evoked, inv_file, LAMBDA2, "dSPM")
stc_made = apply_inverse(evoked, inv_made, LAMBDA2, "dSPM")

# EEG: refused without the average reference projector, localized with it
raw_eeg = mne.io.read_raw_fif(MEG_DIR / "sample_audvis_raw.fif")
fwd_meeg = mne.read_forward_solution(MEG_DIR / "sample_audvis-meg-eeg-oct-6-fwd.fif")
plain = mne.Epochs(raw_eeg, events, 1, -0.2, 0.5, baseline=(None, 0), reject=REJECT, proj=True).average().pick("eeg")
try:
    apply_inverse(plain, make_inverse_operator(plain.info, fwd_meeg, cov, loose=0.2, depth=0.8), LAMBDA2, "dSPM")
    raise AssertionError("MNE-Python localizes EEG without the average reference")
except ValueError as error:
    refusal = str(error)
raw_eeg.set_eeg_reference(projection=True)
evoked_eeg = mne.Epochs(raw_eeg, events, 1, -0.2, 0.5, baseline=(None, 0), reject=REJECT, proj=True).average()
assert evoked_eeg.nave == evoked.nave
evoked_eeg.pick("eeg")
inv_eeg = make_inverse_operator(evoked_eeg.info, fwd_meeg, cov, loose=0.2, depth=0.8)
stc_eeg = apply_inverse(evoked_eeg, inv_eeg, LAMBDA2, "dSPM")

# Volume: free orientations only
fwd_vol = mne.read_forward_solution(MEG_DIR / "sample_audvis-meg-vol-7-fwd.fif")
try:
    make_inverse_operator(evoked.info, fwd_vol, cov, loose=0.2, depth=0.8)
    raise AssertionError("MNE-Python makes a volume operator with loose 0.2")
except ValueError as error:
    volume_refusal = str(error)
inv_vol = make_inverse_operator(evoked.info, fwd_vol, cov, loose=1.0, depth=0.8)
stc_vol = apply_inverse(evoked, inv_vol, LAMBDA2, "dSPM")
vol_source = int(np.abs(stc_vol.data[:, column]).argmax())
vol_vertex = int(stc_vol.vertices[0][vol_source])
head_to_mri = mne.transforms.invert_transform(inv_vol["mri_head_t"])
vol_rr = inv_vol["src"][0]["rr"][vol_vertex]
vol_position = (mne.transforms.apply_trans(head_to_mri, vol_rr) if int(inv_vol["src"][0]["coord_frame"]) == FIFF.FIFFV_COORD_HEAD else vol_rr) * 1000.0

oracle = {
    "mne_version": mne.__version__,
    "sfreq": number(raw.info["sfreq"]),
    "events": int((events[:, 2] == 1).sum()),
    "evoked": evoked_oracle(evoked),
    "dspm": {
        "inverse_file": estimate_oracle(stc_file, inv_file, column),
        "inverse_made": estimate_oracle(stc_made, inv_made, column),
        "largest_relative_difference": number(np.abs(stc_made.data - stc_file.data).max() / np.abs(stc_file.data).max()),
    },
    "eeg": {
        "refusal": refusal,
        "dspm": estimate_oracle(stc_eeg, inv_eeg, column),
    },
    "volume": {
        "refusal": volume_refusal,
        "nsource": int(stc_vol.data.shape[0]),
        "column_time": number(stc_vol.times[column]),
        "source": vol_source,
        "vertex": vol_vertex,
        "value": number(stc_vol.data[vol_source, column]),
        "position_mm": numbers(vol_position),
        "values_at_column": numbers(stc_vol.data[::50, column]),
    },
}
(HERE / "replay_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
print(json.dumps({key: oracle[key] for key in ("events", "evoked")}, indent=1))
print(json.dumps(oracle["dspm"]["inverse_file"]["peak"]), oracle["dspm"]["largest_relative_difference"])
print("volume:", volume_refusal, json.dumps({k: oracle["volume"][k] for k in ("source", "vertex", "value", "position_mm")}))
print("EEG:", refusal, json.dumps(oracle["eeg"]["dspm"]["peak"]), json.dumps(oracle["eeg"]["dspm"]["at_column"]))
