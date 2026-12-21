#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Check a BIDS session of test_acq_recording_session with mne-bids and the BIDS validator.

Usage: check_session.py spec.json

spec.json names the dataset (root, subject, session, task), the datatype and extension of the EEG file, and the
events as pairs [EEG sample, fNIRS sample]. mne_bids.read_raw_bids must read both modalities without warnings, with
every event in the annotations of both on exactly those samples (the fNIRS one at most one fNIRS sample period after
the EEG one), and the BIDS validator must pass the dataset. Prints OK, or the first mismatch and exits 1; exits 2 when
mne-bids or the validator is missing, so the test can skip.
"""

import json
import shutil
import subprocess
import sys
import warnings
from pathlib import Path

try:
    import h5py  # noqa: F401 - mne.io.read_raw_snirf needs it
    import numpy as np

    import mne
    import mne_bids
except ImportError as exc:  # pragma: no cover - environment dependent
    print(f"SKIP {exc}")
    sys.exit(2)


def fail(message):
    print(f"FAIL {message}")
    sys.exit(1)


def read(spec, datatype, extension):
    path = mne_bids.BIDSPath(root=spec["root"], subject=spec["subject"], session=spec["session"], task=spec["task"],
                             datatype=datatype, suffix=datatype, extension=extension)
    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        raw = mne_bids.read_raw_bids(path, verbose="warning")
    if caught:
        fail(f"read_raw_bids({datatype}) warns: {caught[0].message}")
    return raw


def samples(raw):
    """The stream sample of every annotation (recorded from stream sample 0)."""
    sfreq = raw.info["sfreq"]
    return [int(round((a["onset"] - raw.first_time) * sfreq)) + raw.first_samp for a in raw.annotations]


def main():
    spec = json.loads(Path(sys.argv[1]).read_text())
    mne.set_log_level("ERROR")
    eeg = read(spec, spec["eeg_datatype"], spec["eeg_extension"])
    nirs = read(spec, "nirs", ".snirf")
    if set(nirs.get_channel_types()) != {"hbo", "hbr"}:
        fail(f"fNIRS channel types {nirs.get_channel_types()}")
    for name, raw in (("eeg", eeg), ("nirs", nirs)):
        reference = np.fromfile(Path(sys.argv[1]).with_name(name + ".bin"), dtype=np.float64)
        expected = reference.reshape(raw.n_times, -1).T
        single = name == "eeg" and spec["eeg_extension"] == ".vhdr"
        np.testing.assert_allclose(raw.get_data(), expected, rtol=2**-23 if single else 0, atol=1e-15 if single else 0)
    optodes = np.array(spec["optodes"])
    loc = np.array([ch["loc"] for ch in nirs.info["chs"]])
    np.testing.assert_allclose(loc[:, 3:9], optodes, rtol=0, atol=1e-8)
    np.testing.assert_allclose(loc[:, :3], (optodes[:, :3] + optodes[:, 3:]) / 2, rtol=0, atol=1e-8)
    pairs = spec["events"]
    want_eeg = [p[0] for p in pairs]
    want_nirs = [p[1] for p in pairs]
    if samples(eeg) != want_eeg:
        fail(f"EEG events at {samples(eeg)} != {want_eeg}")
    if samples(nirs) != want_nirs:
        fail(f"fNIRS events at {samples(nirs)} != {want_nirs}")
    lag = np.array(want_nirs) / nirs.info["sfreq"] - np.array(want_eeg) / eeg.info["sfreq"]
    if np.any(lag < -1e-9) or np.any(lag >= 1 / nirs.info["sfreq"]):
        fail(f"fNIRS events {lag} s after the EEG events")
    if list(eeg.annotations.description) != list(nirs.annotations.description):
        fail(f"descriptions {list(eeg.annotations.description)} != {list(nirs.annotations.description)}")
    validator = shutil.which("bids-validator-deno")
    if validator is None:
        print("SKIP bids-validator-deno")
        sys.exit(2)
    run = subprocess.run([validator, "--ignoreNiftiHeaders", spec["root"]], capture_output=True, text=True, check=False)
    if run.returncode != 0:
        fail(f"BIDS validator:\n{run.stdout}\n{run.stderr}")
    print("OK")


if __name__ == "__main__":
    main()
