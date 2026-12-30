#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the oracle of UniversalBrainPreprocessor: universal_brain.load_processor on the MNE sample data.

ubm_preprocessing_oracle.json holds, for EEG and for MEG of sample_audvis_raw.fif, what the reference Universal Brain
Model processor (facebookresearch/universal-brain, universal_brain.load_processor, NeuralSet extractors eeg_200hz and
meg_200hz) gives, and the stages of its pipeline as NeuralSet runs them with MNE-Python (reproduced here step by step
and checked to give the processor's output bit for bit):

notch, bandpass
    raw.notch_filter(<50 and 60 Hz harmonics>) and raw.filter(0.1, 75) (FIR) of three channels for 80 native samples
    from the start of each window (sample round(start * sfreq) of the recording).
resampled
    raw.resample(200) (FFT) of the same channels, 60 samples from the start of each window, in SI units.
center, scale
    sklearn.preprocessing.RobustScaler of every channel over the whole resampled recording (median, IQR).
x
    the processor's x (windows of 8 s at the starts below, robust-scaled, float32, clipped to +/- 20): the first 100
    samples of the three channels, and of every channel the sum, sum of squares, minimum and maximum of its window.
features
    the processor's channel_positions: EEG (x, y, z) in MNI305 m; MEG position, direction and one-hot type.
subject_mni
    mne.head_to_mni of the channel positions in head coordinates (EEG; MEG through dev_head_t) with the coregistration
    sample_audvis_raw-trans.fif and the subject's talairach.xfm, in m: the subject's own chain, for comparison.

Windows: 0 s, 2 s before the first left tone after 20 s, 2 s before the first right checkerboard after 120 s, and the
last 8 s of the recording.

The reference needs Python >= 3.12, universal-brain 0.1.1 and neuralset 0.5.0, which requires mne >= 1.13; it has the
mne, numpy, scipy and scikit-learn of scripts/parity/reference_lock.json but is an environment of its own
(scripts/ml/ubm_lock.json), so the versions are checked against PINS here. Processors use the locked, hash-checked
config.json files from the Hugging Face Hub, no weights (CC-BY-NC-4.0, D53).
Run from this directory with the MNE sample data in resources/data/MNE-sample-data:

    python3.13 -m venv ~/.mnecpp-agent/ubmenv
    ~/.mnecpp-agent/ubmenv/bin/pip install universal-brain==0.1.1
    ~/.mnecpp-agent/ubmenv/bin/python make_ubm_preprocessing_oracle.py
"""

import argparse
import json
import sys
from importlib import metadata
from pathlib import Path

import numpy as np
from sklearn.preprocessing import RobustScaler

import mne
from universal_brain import load_processor

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[3] / "scripts" / "ml"))

import export_ubm_onnx as export  # noqa: E402

SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
TRANS = SAMPLE / "MEG" / "sample" / "sample_audvis_raw-trans.fif"
OUT = HERE / "ubm_preprocessing_oracle.json"

PINS = {
    "universal-brain": "0.1.1",
    "neuralset": "0.5.0",
    "mne": "1.13",
    "numpy": "2.5",
    "scipy": "1.18",
    "scikit-learn": "1.10",
    "torch": "2.15",
}
DEVICES = {
    "eeg": {"picks": ["eeg"], "stage_channels": ["EEG 001", "EEG 025", "EEG 053"]},
    "meg": {"picks": ["mag", "grad"], "stage_channels": ["MEG 0113", "MEG 1331", "MEG 2443"]},
}
WINDOW = 8.0
SFREQ = 200.0
NATIVE_EXCERPT = 80
RESAMPLED_EXCERPT = 60
X_EXCERPT = 100


def check_versions() -> dict[str, str]:
    """Exit unless the installed versions match PINS (as many components as given); return them."""
    versions = {}
    for package, wanted in PINS.items():
        have = metadata.version(package)
        if have.split(".")[: len(wanted.split("."))] != wanted.split("."):
            raise SystemExit(f"{package} {have}, the oracle is pinned to {wanted}")
        versions[package] = have
    return versions


def number(value, digits: int = 12) -> float:
    """@return @p value to @p digits significant digits (9 keep a float32 exact)."""
    return float(f"{value:.{digits}g}")


def matrix(values, digits: int = 12) -> list:
    return [[number(v, digits) for v in row] for row in np.atleast_2d(values)]


def stages(device: str, notch: list[float]) -> dict:
    """NeuralSet's MneRaw._preprocess_raw step by step on a fresh raw (no projection, bad channels kept)."""
    raw = mne.io.read_raw_fif(RAW, allow_maxshield=True, verbose=False)
    raw.pick(DEVICES[device]["picks"], verbose=False)
    raw.load_data(verbose=False)
    out = {"ch_names": raw.ch_names}
    raw.notch_filter(notch, picks="all", phase="zero", filter_length="auto", verbose=False)
    out["notch"] = raw.get_data()
    raw.filter(0.1, 75.0, picks="all", skip_by_annotation=("edge", "bad_acq_skip"), verbose=False)
    out["bandpass"] = raw.get_data()
    raw.resample(SFREQ, verbose=False)
    out["resampled"] = raw.get_data()
    scaler = RobustScaler()
    out["scaled"] = scaler.fit_transform(out["resampled"].T).T.astype(np.float32)
    out["center"], out["scale"] = scaler.center_, scaler.scale_
    out["info"] = raw.info
    return out


def window_starts(n_resampled: int) -> list[float]:
    raw = mne.io.read_raw_fif(RAW, verbose=False)
    events = mne.find_events(raw, stim_channel="STI 014", verbose=False)
    onsets = (events[:, 0] - raw.first_samp) / raw.info["sfreq"]
    tone = onsets[(events[:, 2] == 1) & (onsets > 20.0)][0]
    checkerboard = onsets[(events[:, 2] == 4) & (onsets > 120.0)][0]
    return [0.0, float(tone - 2.0), float(checkerboard - 2.0), (n_resampled - WINDOW * SFREQ) / SFREQ]


def head_positions(info: mne.Info, device: str) -> np.ndarray:
    locs = np.array([ch["loc"][:3] for ch in info["chs"]])
    if device == "meg":
        locs = mne.transforms.apply_trans(info["dev_head_t"], locs)
    return locs


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--oracle-out", type=Path, default=OUT, help="Reference JSON; use a scratch path for local validation.")
    args = parser.parse_args()
    versions = check_versions()
    raw = mne.io.read_raw_fif(RAW, verbose=False)
    sfreq, n_times = raw.info["sfreq"], raw.n_times
    nyquist = sfreq / 2
    notch = []
    for line in (50.0, 60.0):  # neuralset MneRaw._notch_filter
        notch += [f for f in np.arange(line, min(nyquist, 301), line).tolist() if f * 1.0025 + 0.5 < nyquist]
    trans = mne.read_trans(Path(mne.__file__).parent / "data" / "fsaverage" / "fsaverage-trans.fif")
    oracle = {
        "generator": "make_ubm_preprocessing_oracle.py",
        "versions": versions,
        "recording": "MNE-sample-data/MEG/sample/sample_audvis_raw.fif",
        "sfreq": sfreq,
        "n_times": n_times,
        "notch_freqs": notch,
        "fsaverage_head_to_mni305": matrix(trans["trans"], 17),
    }
    subjects_dir = SAMPLE / "subjects"
    mri_head_t = mne.read_trans(TRANS)
    processor_configs = [export.release_folder(size) for size in export.SIZES]
    for device in DEVICES:
        processors = [load_processor(folder, device=device) for folder in processor_configs]
        configs = {json.dumps(p.neuro.model_dump(mode="json", exclude={"infra"}), sort_keys=True) for p in processors}
        configs |= {json.dumps(p.positions.model_dump(mode="json", exclude={"infra", "neuro"}), sort_keys=True) for p in processors}
        assert len(configs) == 2, f"{device}: the sizes preprocess differently"
        ref = stages(device, notch)
        n_resampled = ref["resampled"].shape[1]
        starts = window_starts(n_resampled)
        inputs = processors[0](RAW, starts=starts, duration=WINDOW)
        x = inputs["x"].numpy()
        features = inputs["channel_positions"].numpy()[0]
        # the step-by-step reproduction is the processor's output, bit for bit
        for w, start in enumerate(starts):
            first = int(round(start * SFREQ))
            mine = np.clip(ref["scaled"][:, first : first + int(WINDOW * SFREQ)], -20.0, 20.0)
            assert np.array_equal(mine, x[w]), f"{device} window {w}: the reproduction differs"
        names = ref["ch_names"]
        picks = [names.index(name) for name in DEVICES[device]["stage_channels"]]
        windows = []
        for w, start in enumerate(starts):
            native = int(round(start * sfreq))
            resampled = int(round(start * SFREQ))
            xw = x[w].astype(np.float64)
            windows.append(
                {
                    "start": start,
                    "native_first": native,
                    "notch": matrix(ref["notch"][picks, native : native + NATIVE_EXCERPT]),
                    "bandpass": matrix(ref["bandpass"][picks, native : native + NATIVE_EXCERPT]),
                    "resampled": matrix(ref["resampled"][picks, resampled : resampled + RESAMPLED_EXCERPT]),
                    "x": matrix(x[w][picks, :X_EXCERPT], 9),
                    "x_sum": [number(v) for v in xw.sum(axis=1)],
                    "x_sum_squares": [number(v) for v in (xw**2).sum(axis=1)],
                    "x_min": [number(v, 9) for v in x[w].min(axis=1)],
                    "x_max": [number(v, 9) for v in x[w].max(axis=1)],
                }
            )
        mni = mne.head_to_mni(head_positions(ref["info"], device), "sample", mri_head_t, subjects_dir=subjects_dir) / 1000.0
        oracle[device] = {
            "ch_names": names,
            "stage_channels": DEVICES[device]["stage_channels"],
            "n_resampled": n_resampled,
            "x_shape": list(x.shape),
            "center": [number(v) for v in ref["center"]],
            "scale": [number(v) for v in ref["scale"]],
            "features": matrix(features, 9),
            "subject_mni": matrix(mni),
            "windows": windows,
        }
        print(f"{device}: {len(names)} channels, {n_resampled} samples at 200 Hz, windows at {starts}")
    args.oracle_out.write_text(json.dumps(oracle, separators=(",", ":"), default=lambda value: value.item()) + "\n", encoding="utf-8")
    print(f"wrote {args.oracle_out} ({args.oracle_out.stat().st_size / 1024:.0f} KiB)")


if __name__ == "__main__":
    main()
