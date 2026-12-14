#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of reconstruct_proj of mne.Evoked, mne.Epochs and mne.io.Raw.

The data are those of the MNE sample data in mne-cpp-test-data, read without applying their SSP projectors (three PCA
projectors of the magnetometers' empty-room noise and the average EEG reference):

    evoked = mne.read_evokeds("sample_audvis-ave.fif", "Left Auditory", baseline=(None, 0), proj=False)
    raw = mne.io.read_raw_fif("sample_audvis_trunc_raw.fif").crop(2, 4).load_data()
    epochs = mne.Epochs(raw of 0 to 10 s, the left-ear tones of STI 014, tmin=-0.1, tmax=0.3, baseline=None, proj=False)

and reconstruct_proj is called as:

    evoked_all        evoked.reconstruct_proj()                                  all projectors, accurate, origin auto
    evoked_pca1       evoked.reconstruct_proj(projs=[the first PCA projector])   the EEG is left alone (nothing of it projected)
    evoked_eeg_fast   evoked.reconstruct_proj(projs=[the EEG reference], mode="fast", origin=(0, 0, 0.04))
    evoked_forward    evoked.reconstruct_proj(forward=fwd)                       fwd: Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif
                                                                                 with the channels renamed as in the sample data
                                                                                 and its gain matrix in float64; the rank
                                                                                 estimated from the field covariance
    evoked_forward_info   evoked.reconstruct_proj(forward=fwd, rank="info")
    evoked_forward_given  evoked.reconstruct_proj(forward=fwd, rank=dict(meg=60), projs=[the three PCA projectors]),
                          what rank=dict(meg=60, eeg=20) means (see the MNE-Python errors below)

Two errors of MNE-Python 1.13.2 are corrected, and how far its own results lie from the oracle is recorded
(mne_python_deviation): with a forward solution it forms the field covariance in float32, and a rank dict adds the
ranks of channel types that are not reconstructed.
    raw_all           raw.reconstruct_proj(), computed through mne.EvokedArray(raw.get_data(), raw.info) because
                      Raw.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError (it writes to self.data, which
                      Raw does not have)
    epochs_all        epochs.reconstruct_proj(), computed per epoch through mne.EvokedArray(epoch, epochs.info)
                      because Epochs.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError as well

reconstruct_proj_oracle.json holds per case the channels and, for every channel, the values at 6 samples and
the root mean square over all samples, before and after; and the origin MNE-Python fits to the head shape.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/mne-cpp-test-data: python make_reconstruct_proj_oracle.py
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
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample"
FORWARD = Path(__file__).resolve().parents[4] / "resources" / "data" / "mne-cpp-test-data" / "Result" / "ref-sample_audvis-meg-eeg-oct-6-fwd.fif"


def rounded(values):
    return np.vectorize(lambda x: float(f"{x:.12g}"))(values).tolist()


def summary(data, columns):
    if data.ndim == 2:
        data = data[np.newaxis]
    return dict(samples=[rounded(d[:, columns]) for d in data], rms=[rounded(np.sqrt((d**2).mean(axis=1))) for d in data])


def main():
    cases = {}
    evoked = mne.read_evokeds(SAMPLE / "sample_audvis-ave.fif", "Left Auditory", baseline=(None, 0), proj=False)
    columns = [0, 100, 200, 260, 300, 420]
    for name, kwargs in (
        ("evoked_all", {}),
        ("evoked_pca1", dict(projs=[evoked.info["projs"][0]])),
        ("evoked_eeg_fast", dict(projs=[evoked.info["projs"][3]], mode="fast", origin=(0.0, 0.0, 0.04))),
    ):
        inst = evoked.copy()
        before = summary(inst.data, columns)
        inst.reconstruct_proj(**kwargs)
        cases[name] = dict(
            kind="evoked",
            projs=[p["desc"] for p in kwargs.get("projs", [])],
            mode=kwargs.get("mode", "accurate"),
            origin=list(kwargs.get("origin", [])),
            columns=columns,
            before=before,
            after=summary(inst.data, columns),
            active=[p["active"] for p in inst.info["projs"]],
        )

    # The reference forward solution of MNE-CPP names the channels without the space of the sample data ("MEG0113")
    forward = mne.read_forward_solution(FORWARD)
    spaced = {name: name[:3] + " " + name[3:] for name in forward["sol"]["row_names"]}
    forward["sol"]["row_names"] = [spaced[name] for name in forward["sol"]["row_names"]]
    with forward["info"]._unlock():
        mne.rename_channels(forward["info"], spaced)
    # MNE-Python 1.13.2 forms the field covariance L Lᵀ of the gain matrix as read, in float32: its relative error of
    # about 1e-5 is amplified by the inversion through hundreds of singular values (condition about 1e9) into an error
    # of the order of the data. The oracle is computed from the gain matrix in float64; mne_python_float32_deviation
    # is how far MNE-Python's own result lies from it (relative to the largest value of the MEG channels).
    forward64 = forward.copy()
    forward64["sol"]["data"] = forward["sol"]["data"].astype(np.float64)
    meg = mne.pick_types(evoked.info, meg=True)
    for name, kwargs, buggy in (
        ("evoked_forward", dict(rank=None), dict(forward=forward)),
        ("evoked_forward_info", dict(rank="info"), dict(forward=forward, rank="info")),
        # rank=dict(meg=60, eeg=20): MNE-Python 1.13.2 adds the ranks of all types of the dict, also of those it does
        # not reconstruct, and inverts the MEG field covariance through 80 singular values; the oracle is
        # rank=dict(meg=60), the rank of the only type reconstructed (the PCA projectors do not touch the EEG)
        ("evoked_forward_given", dict(rank=dict(meg=60), projs=evoked.info["projs"][:3]), dict(forward=forward64, rank=dict(meg=60, eeg=20), projs=evoked.info["projs"][:3])),
    ):
        inst = evoked.copy()
        before = summary(inst.data, columns)
        inst.reconstruct_proj(forward=forward64, **kwargs)
        as_is = evoked.copy().reconstruct_proj(**buggy)
        rank = kwargs.get("rank")
        cases[name] = dict(
            kind="evoked",
            projs=[p["desc"] for p in kwargs.get("projs", [])],
            mode="accurate",
            origin=[],
            forward=True,
            rank=dict(meg=60, eeg=20) if isinstance(rank, dict) else (rank if rank is not None else "estimated"),
            columns=columns,
            before=before,
            after=summary(inst.data, columns),
            active=[p["active"] for p in inst.info["projs"]],
            mne_python_deviation=float(np.abs(as_is.data[meg] - inst.data[meg]).max() / np.abs(inst.data[meg]).max()),
        )

    raw = mne.io.read_raw_fif(SAMPLE / "sample_audvis_trunc_raw.fif")
    short = raw.copy().crop(2, 4).load_data()
    columns = [0, 100, 250, 400, 500, 600]
    before = summary(short.get_data(), columns)
    # mne.io.Raw.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError ('Raw' object has no attribute 'data'):
    # it writes to self.data, which only Evoked and Epochs have, after it has applied the projectors. The same
    # computation on the same data and info runs through an EvokedArray.
    try:
        short.copy().reconstruct_proj()
        raw_fails = False
    except AttributeError:
        raw_fails = True
    as_evoked = mne.EvokedArray(short.get_data(), short.info)
    as_evoked.reconstruct_proj()
    cases["raw_all"] = dict(kind="raw", projs=[], mode="accurate", origin=[], first_samp=int(short.first_samp), n_times=int(short.n_times), columns=columns,
                            before=before, after=summary(as_evoked.data, columns), active=[p["active"] for p in as_evoked.info["projs"]],
                            mne_python_raw_raises=raw_fails)

    window = raw.copy().crop(0, 10).load_data()
    events = mne.find_events(window, "STI 014")
    epochs = mne.Epochs(window, events, event_id=1, tmin=-0.1, tmax=0.3, baseline=None, proj=False, preload=True)
    columns = [0, 15, 30, 45, 60, 120]
    before = summary(epochs.get_data(), columns)
    # Epochs.reconstruct_proj of MNE-Python 1.13.2 raises AttributeError as Raw's does; every epoch through an
    # EvokedArray of the info of the epochs
    try:
        epochs.copy().reconstruct_proj()
        epochs_fails = False
    except AttributeError:
        epochs_fails = True
    after = []
    for epoch in epochs.get_data():
        as_evoked = mne.EvokedArray(epoch, epochs.info)
        as_evoked.reconstruct_proj()
        after.append(as_evoked.data)
    cases["epochs_all"] = dict(kind="epochs", projs=[], mode="accurate", origin=[], events=epochs.events.tolist(), columns=columns,
                               before=before, after=summary(np.array(after), columns), active=[p["active"] for p in as_evoked.info["projs"]],
                               mne_python_epochs_raises=epochs_fails)

    origin = mne.bem.fit_sphere_to_headshape(evoked.info, units="m")[1]
    oracle = dict(mne_version=mne.__version__, ch_names=evoked.ch_names, bads=evoked.info["bads"], origin_auto=origin.tolist(), cases=cases)
    with open(HERE / "reconstruct_proj_oracle.json", "w") as out:
        json.dump(oracle, out)
        out.write("\n")
    for name, case in cases.items():
        b = np.array(case["before"]["rms"][0])
        a = np.array(case["after"]["rms"][0])
        print(name, case.get("events", [[0]])[:1], "rms ratio median", float(np.median(a / np.where(b > 0, b, 1))))


if __name__ == "__main__":
    main()
