#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the fixtures and the MNE-Python oracle of the preprocessing tool tests in test_tool_preproc_helpers.

Inputs (synthetic, seeded):
  run1_raw.fif, run2_raw.fif  four EEG channels and STI 014 at 200 Hz, first sample 50, with pulses of the
                              event codes 1 and 2 (twice as many 1s); a response follows every event
  skip_raw.fif                the same channels, written by MNE-Python with a FIFF_DATA_SKIP (BAD_ACQ_SKIP)
  stim16_raw.fif              STI 014 in 16-bit buffers with values above 255 and a range of 2
  stim32_raw.fif              STI101 and STI201 in 32-bit integer buffers with values above 65535
  evoked_nobase-ave.fif       two evoked responses without baseline correction
  meas_add.fif                an isotrak block, a description and an experimenter to add to a measurement info
  derivations.txt             MNE-C channel derivations (repeated, implicit and cancelling weights)
  comp_matrix.txt             an MNE-C ASCII compensation matrix

Oracle (written by MNE-Python 1.11):
  expected_run1-ave.fif       mne.Epochs(run1, find_events, tmin=-0.1, tmax=0.3, baseline=(-0.1, 0)).average()
  expected_grand-ave.fif      mne.combine_evoked of the averages of run1 and run2, weights 'nave'
  expected_run1-cov.fif       mne.compute_covariance(epochs of the codes 1 and 2, keep_sample_mean=False)
  expected_run1-proj.fif      mne.compute_proj_epochs(epochs of the code 1, tmin=-0.1, tmax=0.3, n_eeg=2)
  expected_baseline-ave.fif   evoked_nobase with apply_baseline((-0.05, 0.0))
  preproc_oracle.json         events of mne.find_events, the skip file as MNE-Python reads it, and the
                              derivation and compensation matrices MNE-C builds from the text inputs
"""

import json
import sys
from pathlib import Path

import mne
import numpy as np
from mne._fiff.constants import FIFF
from mne._fiff.write import end_block, start_and_end_file, start_block, write_dig_points, write_string

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("error")

OUT = Path(__file__).parent
SFREQ = 200.0
FIRST_SAMP = 50
CH_NAMES = ["EEG 001", "EEG 002", "EEG 003", "EEG 004", "STI 014"]
CH_TYPES = ["eeg"] * 4 + ["stim"]
TMIN, TMAX, BMIN, BMAX = -0.1, 0.3, -0.1, 0.0


def make_run(seed, n_times, onsets):
    """A run with pulses of the codes 1 (two of three) and 2 at onsets (relative to the first sample)."""
    rng = np.random.default_rng(seed)
    data = np.zeros((len(CH_NAMES), n_times))
    data[:4] = 2e-6 * rng.standard_normal((4, n_times)) + 1e-6 * np.arange(1, 5)[:, None]
    response = np.hanning(10)
    for k, onset in enumerate(onsets):
        code = 2 if k % 3 == 2 else 1
        data[4, onset:onset + 6] = code
        data[:4, onset + 8:onset + 18] += 5e-6 * code * np.array([1.0, -0.5, 0.25, 2.0])[:, None] * response
    info = mne.create_info(CH_NAMES, SFREQ, CH_TYPES)
    return mne.io.RawArray(data, info, first_samp=FIRST_SAMP)


def average(raw, events, code, comment):
    epochs = mne.Epochs(raw, events, {comment: code}, TMIN, TMAX, baseline=(BMIN, BMAX), proj=False, reject=None,
                        flat=None, preload=True, reject_by_annotation=False)
    evoked = epochs.average(picks="all")
    evoked.comment = comment
    return evoked


oracle = {}

# Runs, events, averages, covariance
run1 = make_run(1, 1600, list(range(60, 1500, 90)))
run2 = make_run(2, 1000, list(range(70, 900, 80)))
run1.save(OUT / "run1_raw.fif", overwrite=True)
run2.save(OUT / "run2_raw.fif", overwrite=True)
events1 = mne.find_events(run1, "STI 014", consecutive="increasing")
events2 = mne.find_events(run2, "STI 014", consecutive="increasing")
oracle["run1_events"] = events1.tolist()
oracle["run2_events"] = events2.tolist()
oracle["run1_events_all"] = mne.find_events(run1, "STI 014", output="step", consecutive=True).tolist()

aves1 = [average(run1, events1, 1, "Code 1"), average(run1, events1, 2, "Code 2")]
aves2 = [average(run2, events2, 1, "Code 1"), average(run2, events2, 2, "Code 2")]
mne.write_evokeds(OUT / "expected_run1-ave.fif", aves1, overwrite=True)
grand = [mne.combine_evoked([a, b], weights="nave") for a, b in zip(aves1, aves2)]
for ave, comment in zip(grand, ["Code 1", "Code 2"]):
    ave.comment = comment
mne.write_evokeds(OUT / "expected_grand-ave.fif", grand, overwrite=True)

epochs = mne.Epochs(run1, events1, {"one": 1, "two": 2}, TMIN, TMAX, baseline=(BMIN, BMAX), proj=False,
                    reject=None, flat=None, preload=True, picks="eeg")
cov = mne.compute_covariance(epochs, keep_sample_mean=False, method="empirical")
cov.save(OUT / "expected_run1-cov.fif", overwrite=True)
proj_epochs = mne.Epochs(run1, events1, {"one": 1}, TMIN, TMAX, baseline=None, proj=False, reject=None, flat=None,
                         preload=True)
mne.write_proj(OUT / "expected_run1-proj.fif", mne.compute_proj_epochs(proj_epochs, n_grad=0, n_mag=0, n_eeg=2),
               overwrite=True)

# A skip of 100 samples written by MNE-Python (FIFF_DATA_SKIP)
skip = make_run(3, 600, [100, 400])
skip.set_annotations(mne.Annotations([1.5], [0.5], ["BAD_ACQ_SKIP"]))
skip.save(OUT / "skip_raw.fif", overwrite=True, buffer_size_sec=0.5)
read_skip = mne.io.read_raw_fif(OUT / "skip_raw.fif")
oracle["skip"] = {
    "n_times": int(read_skip.n_times),
    "first_samp": int(read_skip.first_samp),
    "annotations": [[float(a["onset"]), float(a["duration"]), a["description"]] for a in read_skip.annotations],
}
# The same file with its skip turned off as MNE-C does it: the tag becomes FIFF_MNE_DATA_SKIP_NOP
toggled = bytearray((OUT / "skip_raw.fif").read_bytes())
fid, _, directory = mne._fiff.open.fiff_open(OUT / "skip_raw.fif")
fid.close()
for entry in directory:
    if entry.kind == FIFF.FIFF_DATA_SKIP:
        toggled[entry.pos:entry.pos + 4] = int(FIFF.FIFF_MNE_DATA_SKIP_NOP).to_bytes(4, "big")
toggled_path = OUT / "skip_toggled_tmp_raw.fif"
toggled_path.write_bytes(toggled)
read_toggled = mne.io.read_raw_fif(toggled_path)
oracle["skip"]["toggled_n_times"] = int(read_toggled.n_times)
oracle["skip"]["toggled_annotations"] = len(read_toggled.annotations)
oracle["skip"]["n_skips"] = sum(entry.kind == FIFF.FIFF_DATA_SKIP for entry in directory)
del read_toggled
toggled_path.unlink()

# 16-bit STI 014 with a range of 2
info16 = mne.create_info(["EEG 001", "STI 014"], SFREQ, ["eeg", "stim"])
stim16 = np.zeros((2, 200))
stim16[0] = 1e-6 * np.sin(np.arange(200) / 7.0)
stim16[1, 20:30] = 2 * 0x0105  # range 2: stored as 0x0105
stim16[1, 60:70] = 2 * 0x0203
stim16[1, 100:110] = 2 * 7
raw16 = mne.io.RawArray(stim16, info16)
with raw16.info._unlock():
    raw16.info["chs"][1]["range"] = 2.0
raw16.save(OUT / "stim16_raw.fif", overwrite=True, fmt="short")
oracle["stim16_input"] = mne.io.read_raw_fif(OUT / "stim16_raw.fif").get_data(picks="STI 014")[0].tolist()

# 32-bit STI101 and STI201
info32 = mne.create_info(["EEG 001", "STI101", "STI201"], SFREQ, ["eeg", "stim", "stim"])
stim32 = np.zeros((3, 200))
stim32[0] = 1e-6 * np.cos(np.arange(200) / 5.0)
stim32[1, 20:30] = 0x10005
stim32[1, 60:70] = 3
stim32[2, 40:50] = 0x30002
mne.io.RawArray(stim32, info32).save(OUT / "stim32_raw.fif", overwrite=True, fmt="int")
oracle["stim32_input"] = mne.io.read_raw_fif(OUT / "stim32_raw.fif").get_data(picks=["STI101", "STI201"]).tolist()

# Evoked data without baseline correction and its baseline-corrected version
nobase = [average(run1, events1, 1, "Code 1").pick("eeg"), average(run1, events1, 2, "Code 2").pick("eeg")]
for ave in nobase:
    ave.data += 3e-6 * np.arange(1, 5)[:, None]
    ave.baseline = None
mne.write_evokeds(OUT / "evoked_nobase-ave.fif", nobase, overwrite=True)
corrected = [ave.copy().apply_baseline((-0.05, 0.0)) for ave in nobase]
mne.write_evokeds(OUT / "expected_baseline-ave.fif", corrected, overwrite=True)

# Tags to add to a measurement info: an isotrak block, a description and an experimenter
dig = [
    dict(kind=FIFF.FIFFV_POINT_CARDINAL, ident=FIFF.FIFFV_POINT_NASION, r=np.array([0.0, 0.1, 0.0]),
         coord_frame=FIFF.FIFFV_COORD_HEAD),
    dict(kind=FIFF.FIFFV_POINT_EXTRA, ident=1, r=np.array([0.01, 0.02, 0.03]), coord_frame=FIFF.FIFFV_COORD_HEAD),
]
with start_and_end_file(OUT / "meas_add.fif") as fid:
    start_block(fid, FIFF.FIFFB_ISOTRAK)
    write_dig_points(fid, dig, block=False)
    end_block(fid, FIFF.FIFFB_ISOTRAK)
    write_string(fid, FIFF.FIFF_DESCRIPTION, "added by mne_add_to_meas_info")
    write_string(fid, FIFF.FIFF_EXPERIMENTER, "tester")
oracle["meas_add"] = {"description": "added by mne_add_to_meas_info", "experimenter": "tester",
                      "dig": [[int(d["kind"]), int(d["ident"])] + d["r"].tolist() for d in dig]}

# MNE-C derivations: channels in the order of their first use, weights of a repeated channel add up and a
# derivation whose weights cancel is omitted (mne_make_derivations/interpret.c)
(OUT / "derivations.txt").write_text(
    '# Derivations\n'
    '"bipolar 12" = "EEG 001" - "EEG 002"\n'
    '"weighted" = 0.5 * "EEG 003" + 2 * "EEG 001" - 0.25 * "EEG 004" + "EEG 003"\n'
    '"cancelled" = "EEG 002" - "EEG 002"\n'
    '"mean 34" = 0.5 * "EEG 003" + 0.5 * "EEG 004"\n'
)
oracle["derivations"] = {
    "names": ["bipolar 12", "weighted", "mean 34"],
    "channels": ["EEG 001", "EEG 002", "EEG 003", "EEG 004"],
    "data": [[1.0, -1.0, 0.0, 0.0], [2.0, 0.0, 1.5, -0.25], [0.0, 0.0, 0.5, 0.5]],
}

# MNE-C ASCII compensation matrix (mne_create_comp_data/read_ascii_data.c stores the negated values)
(OUT / "comp_matrix.txt").write_text(
    "# 4D compensation weights\n"
    "2 3\n"
    "REF1 REF2 REF3\n"
    "MEG1 0.5 -1.25 2e-3\n"
    "MEG2 -0.125 0.75 1.5\n"
)
oracle["comp_matrix"] = {
    "rows": ["MEG1", "MEG2"],
    "cols": ["REF1", "REF2", "REF3"],
    "data": [[-0.5, 1.25, -2e-3], [0.125, -0.75, -1.5]],
}

(OUT / "preproc_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n")
print(mne.__version__)
