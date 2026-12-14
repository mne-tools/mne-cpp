#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of ICA on the MNE sample data (test_dsp_ica_python).

The pipeline is the one of the MNE-Python tutorial "Repairing artifacts with ICA": sample_audvis_raw.fif cropped to
the first 60 s and picked to the magnetometers, EEG, stimulus and EOG channels, a copy high-pass filtered at 1 Hz
(raw.filter(1.0, None), FIR defaults), and

    ica = mne.preprocessing.ICA(n_components=15, max_iter="auto", random_state=97)
    ica.fit(filt_raw)

ica_oracle.json holds, for method "fastica" (FastICA of scikit-learn) and for "infomax" (MNE-Python's infomax, also
with fit_params=dict(extended=True)):

fit
    the channels fitted and ica.get_channel_types(), n_components_, n_iter_, pre_whitener_, pca_mean_, pca_explained_variance_, the first
    n_components_ rows of pca_components_, unmixing_matrix_ and mixing_matrix_ (after ICA.fit sorted the
    components by explained variance);
explained_variance
    ica.get_explained_variance_ratio(filt_raw) and, per channel type, of component 0 alone;
sources
    ica.get_sources(raw) every STRIDE-th sample;
eog, ecg_correlation, ecg_ctps
    ica.find_bads_eog(raw), ica.find_bads_ecg(raw, method="correlation", threshold="auto") and
    ica.find_bads_ecg(raw) (method "ctps"): the indices and scores, the ctps threshold it reports; ica.labels_;
eog_largest, ecg_largest
    of the first EOG and ECG component the five channels of the largest absolute weight of ica.get_components()
    per channel type (where the component lands);
score_sources
    ica.score_sources(raw, target="EOG 061") without filtering;
apply
    ica.apply(raw.copy(), exclude=<EOG and ECG components>): every channel's sum and sum of squares and every
    STRIDE-th sample of four channels;
ecg_events, eog_events
    mne.preprocessing.ica_find_ecg_events(raw, <ECG source>) and ica_find_eog_events(raw, <EOG source>).

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_ica_oracle.py
"""

import json
import re
import sys
from pathlib import Path

import numpy as np

import mne
from mne.preprocessing import ICA, ica_find_ecg_events, ica_find_eog_events

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
OUT = HERE / "ica_oracle.json"
STRIDE = 300
TRACE_CHANNELS = ["MEG 0111", "MEG 1411", "EEG 001", "EEG 031"]


def num(value) -> float:
    return float(f"{float(value):.13g}")


def rows(matrix: np.ndarray) -> list:
    return [[num(v) for v in row] for row in np.atleast_2d(matrix)]


def values(vector) -> list:
    return [num(v) for v in np.ravel(vector)]


def largest(ica: ICA, component: int) -> dict:
    """The five channels of the largest absolute weight of a component, per channel type."""
    weights = ica.get_components()[:, component]
    out = {}
    for kind in ("mag", "eeg"):
        picks = mne.pick_types(ica.info, meg="mag" if kind == "mag" else False, eeg=kind == "eeg")
        order = picks[np.argsort(np.abs(weights[picks]))[::-1][:5]]
        out[kind] = [ica.ch_names[k] for k in order]
    return out


def fit_one(raw: mne.io.Raw, filt_raw: mne.io.Raw, method: str, fit_params: dict | None) -> dict:
    ica = ICA(n_components=15, max_iter="auto", random_state=97, method=method, fit_params=fit_params)
    ica.fit(filt_raw)
    result = {
        "method": method,
        "extended": bool((fit_params or {}).get("extended", False)),
        "fit": {
            "ch_names": ica.ch_names,
            "channel_types": ica.get_channel_types(),
            "n_components": int(ica.n_components_),
            "n_iter": int(ica.n_iter_),
            "n_samples": int(ica.n_samples_),
            "pre_whitener": values(ica.pre_whitener_),
            "pca_mean": values(ica.pca_mean_),
            "pca_explained_variance": values(ica.pca_explained_variance_),
            "pca_components": rows(ica.pca_components_[: ica.n_components_]),
            "unmixing": rows(ica.unmixing_matrix_),
            "mixing": rows(ica.mixing_matrix_),
        },
    }
    ratio = ica.get_explained_variance_ratio(filt_raw)
    first = {kind: ica.get_explained_variance_ratio(filt_raw, components=[0], ch_type=kind)[kind] for kind in ratio}
    result["explained_variance"] = {"all": {k: num(v) for k, v in ratio.items()},
                                    "component_0": {k: num(v) for k, v in first.items()}}
    sources = ica.get_sources(raw).get_data()
    result["sources"] = rows(sources[:, ::STRIDE])

    eog_idx, eog_scores = ica.find_bads_eog(raw)
    ecg_idx, ecg_scores = ica.find_bads_ecg(raw, method="correlation", threshold="auto")
    # The "auto" threshold of ctps is the one find_bads_ecg reports (a fixed 0.3 since MNE-Python 1.13, #14279)
    with mne.utils.catch_logging(verbose=True) as log:
        ctps_idx, ctps_scores = ica.find_bads_ecg(raw, verbose=True)
    ctps_threshold = float(re.search(r"Using threshold: ([0-9.]+) for CTPS", log.getvalue()).group(1))
    result["eog"] = {"indices": [int(i) for i in eog_idx], "scores": values(eog_scores)}
    result["ecg_correlation"] = {"indices": [int(i) for i in ecg_idx], "scores": values(ecg_scores)}
    result["ecg_ctps"] = {"indices": [int(i) for i in ctps_idx], "scores": values(ctps_scores),
                          "threshold": num(ctps_threshold)}
    result["score_sources"] = values(ica.score_sources(raw, target="EOG 061"))
    result["labels"] = {key: [int(i) for i in value] for key, value in ica.labels_.items()}
    if eog_idx:
        result["eog_largest"] = largest(ica, int(eog_idx[0]))
    if ecg_idx:
        result["ecg_largest"] = largest(ica, int(ecg_idx[0]))

    exclude = sorted({int(i) for i in eog_idx} | {int(i) for i in ecg_idx})
    cleaned = ica.apply(raw.copy(), exclude=exclude)
    data = cleaned.get_data()
    result["apply"] = {
        "exclude": exclude,
        "sum": values(data.sum(axis=1)),
        "sum_squares": values((data ** 2).sum(axis=1)),
        "traces": {name: values(data[cleaned.ch_names.index(name), ::STRIDE]) for name in TRACE_CHANNELS},
    }
    if ecg_idx:
        result["ecg_events"] = [int(s) for s in ica_find_ecg_events(raw, sources[ecg_idx[0]])[:, 0]]
    if eog_idx:
        result["eog_events"] = [int(s) for s in ica_find_eog_events(raw, sources[eog_idx[0]])[:, 0]]
    return result


def main() -> None:
    raw = mne.io.read_raw_fif(RAW, verbose="error")
    raw.crop(tmax=60.0).pick(["mag", "eeg", "stim", "eog"]).load_data()
    filt_raw = raw.copy().filter(l_freq=1.0, h_freq=None, verbose="error")
    oracle = {
        "mne": mne.__version__,
        "raw": {"first_samp": int(raw.first_samp), "n_times": int(raw.n_times), "ch_names": raw.ch_names,
                "bads": raw.info["bads"]},
        "stride": STRIDE,
        "trace_channels": TRACE_CHANNELS,
        "fits": [fit_one(raw, filt_raw, "fastica", None),
                 fit_one(raw, filt_raw, "infomax", None),
                 fit_one(raw, filt_raw, "infomax", {"extended": True})],
    }
    OUT.write_text(json.dumps(oracle, separators=(",", ":")) + "\n")
    for fit in oracle["fits"]:
        print(fit["method"], fit["extended"], "n_iter", fit["fit"]["n_iter"], "eog", fit["eog"]["indices"],
              "ecg", fit["ecg_correlation"]["indices"], "ctps", fit["ecg_ctps"]["indices"],
              "eog_largest", fit.get("eog_largest"), "ecg_largest", fit.get("ecg_largest"))
    print(f"wrote {OUT.name}: {OUT.stat().st_size} bytes")


if __name__ == "__main__":
    main()
