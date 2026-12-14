#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.preprocessing.GradientRemover and remove_fmri_gradient_artifact.

The recording is synthetic, as in MNE-Python's tutorial "Removing the fMRI gradient artifact", but in closed form so
that test_dsp_gradient_remover builds the same samples: 4 EEG channels at 250 Hz, 20 TRs of nominally 250 samples
from sample 10 whose onsets jitter by 0 or +1 sample (k % 4 -> 0, +1, +1, 0; spacings of 249 to 251 samples), and 300 samples after the last TR.
Channel c holds

    eeg(c, i) = 20e-6 * sin(2 pi 10.3 i / 250 + c) + 8e-6 * sin(2 pi 3.7 i / 250 + 0.5 c) + 1e-8 * c * i
    artifact(c, s) = (2e-3 + 4e-4 c) * ((2 s / 249 - 1) * 0.6 + 0.4 * sin(2 pi 31 s / 250 + c) * cos(2 pi 7 s / 250))

with s the sample since the onset of the TR that holds sample i (no artifact before the first TR or after the last
one's 250 samples).

gradient_oracle.json holds, per case (window, tolerance, the onsets), the TR spacing, every 10th sample (10 significant digits) of the
corrected data of each channel and of the templates of TRs 0, 5 and 19 and the detrended epoch of TR 5; and for remove_fmri_gradient_artifact on a
RawArray of the four EEG channels (EEG 2 bad) and a stimulus channel, every 10th sample (10 significant digits) of every channel.

Run from this directory with the pinned reference environment: python make_gradient_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.preprocessing import GradientRemover, remove_fmri_gradient_artifact

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SFREQ = 250.0
N_TRS = 20
SPACING = 250
FIRST = 10
N_CH = 4
JITTER = [0, 1, 1, 0]
N_TIMES = FIRST + N_TRS * SPACING + 300
STEP = 10


def onsets(jitter):
    return np.array([FIRST + SPACING * k + (JITTER[k % 4] if jitter else 0) for k in range(N_TRS)])


def recording(tr_onsets):
    i = np.arange(N_TIMES)
    data = np.zeros((N_CH, N_TIMES))
    for c in range(N_CH):
        data[c] = 20e-6 * np.sin(2 * np.pi * 10.3 * i / SFREQ + c) + 8e-6 * np.sin(2 * np.pi * 3.7 * i / SFREQ + 0.5 * c) + 1e-8 * c * i
    s = np.arange(SPACING)
    for k, onset in enumerate(tr_onsets):
        stop = onset + SPACING
        if k + 1 < len(tr_onsets):
            stop = min(stop, tr_onsets[k + 1])
        for c in range(N_CH):
            artifact = (2e-3 + 4e-4 * c) * ((2 * s / (SPACING - 1) - 1) * 0.6 + 0.4 * np.sin(2 * np.pi * 31 * s / SFREQ + c) * np.cos(2 * np.pi * 7 * s / SFREQ))
            data[c, onset:stop] += artifact[: stop - onset]
    return data


def every(matrix):
    return [[float(f"{value:.10g}") for value in row[::STEP]] for row in np.atleast_2d(matrix)]


def main():
    cases = []
    for name, window, tol, jitter in (
        ("window_4_4_jitter", (4, 4), 1, True),
        ("window_6", 6, 0, False),
        ("window_4_0", (4, 0), 0, False),
        ("window_0_2_jitter", (0, 2), 1, True),
    ):
        tr_onsets = onsets(jitter)
        data = recording(tr_onsets)
        remover = GradientRemover(data, tr_onsets, window=window, tr_tol=tol)
        cases.append(
            dict(
                name=name,
                window=list(remover.window),
                tr_tol=tol,
                tr_onsets=tr_onsets.tolist(),
                tr_spacing=remover.tr_spacing,
                corrected=every(remover.correct()),
                templates={str(n): every(remover.get_tr_template(n)) for n in (0, 5, 19)},
                detrended_5=every(remover.get_tr_detrended(5)),
            )
        )

    tr_onsets = onsets(True)
    eeg = recording(tr_onsets)
    stim = np.zeros((1, N_TIMES))
    stim[0, tr_onsets] = 1.0
    info = mne.create_info(["EEG 1", "EEG 2", "EEG 3", "EEG 4", "STI 014"], SFREQ, ["eeg"] * 4 + ["stim"])
    info["bads"] = ["EEG 2"]
    raw = mne.io.RawArray(np.vstack([eeg, stim]), info)
    cleaned = remove_fmri_gradient_artifact(raw, tr_onsets, window=(4, 4), tr_tol=1)
    oracle = dict(
        mne_version=mne.__version__,
        sfreq=SFREQ,
        n_trs=N_TRS,
        spacing=SPACING,
        first=FIRST,
        n_channels=N_CH,
        jitter=JITTER,
        n_times=N_TIMES,
        step=STEP,
        cases=cases,
        raw=dict(ch_names=info["ch_names"], bads=info["bads"], window=[4, 4], tr_tol=1, data=every(cleaned.get_data())),
    )
    with open(HERE / "gradient_oracle.json", "w") as out:
        json.dump(oracle, out)
        out.write("\n")
    print("cases", [c["name"] for c in cases], "spacing", [c["tr_spacing"] for c in cases])


if __name__ == "__main__":
    main()
