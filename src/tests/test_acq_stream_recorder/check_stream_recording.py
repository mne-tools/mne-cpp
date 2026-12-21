#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Check a recording of test_acq_stream_recorder with MNE-Python (and mne-bids, the BIDS validator, pyxdf).

Usage: check_stream_recording.py spec.json

spec.json names the recorded file, a little-endian float64 file with the physical values the stream carried
(samples x channels, SI units) and what the reader must report: channel names, sfreq, meas_date, the annotations
as MNE-Python reads them, and per channel the largest error the format's resolution allows. Every warning of
mne.io.read_raw is an error. Prints OK, or the first mismatch and exits 1. Exits 2 when a needed package is
missing, so the test can skip.
"""

import json
import shutil
import subprocess
import sys
import warnings
from pathlib import Path

try:
    import numpy as np

    import mne
except ImportError as exc:  # pragma: no cover - environment dependent
    print(f"SKIP {exc}")
    sys.exit(2)


def fail(message):
    print(f"FAIL {message}")
    sys.exit(1)


def check_data(data, spec):
    n = spec["n_times"]
    expected = np.fromfile(spec["expected"], dtype="<f8").reshape(n, -1).T
    if data.shape != expected.shape:
        fail(f"data shape {data.shape} != {expected.shape}")
    error = np.max(np.abs(data - expected), axis=1)
    for c, (got, allowed) in enumerate(zip(error, spec["tolerance"])):
        if not got <= allowed:
            s = int(np.argmax(np.abs(data[c] - expected[c])))
            fail(f"channel {c}: error {got!r} above {allowed!r} (sample {s}: {data[c, s]!r} != {expected[c, s]!r})")


def check_annotations(annotations, want, sfreq):
    if len(annotations) != len(want):
        fail(f"{len(annotations)} annotations != {len(want)}: {[a['description'] for a in annotations]}")
    for got, (onset, duration, description) in zip(annotations, want):
        if got["description"] != description:
            fail(f"annotation {got['description']!r} != {description!r}")
        tolerance = 1e-6 + 2 * np.finfo(np.float32).eps * (onset + duration)
        if abs(got["onset"] - onset) > tolerance:
            fail(f"onset {got['onset']!r} != {onset!r}")
        if abs(got["duration"] - duration) > tolerance:
            fail(f"duration {got['duration']!r} != {duration!r}")


def check_mne(spec):
    warnings.simplefilter("error")
    raw = mne.io.read_raw(spec["file"], preload=True, verbose="error")
    if raw.ch_names != spec["ch_names"]:
        fail(f"ch_names {raw.ch_names} != {spec['ch_names']}")
    if abs(raw.info["sfreq"] - spec["sfreq"]) > 1e-9 * spec["sfreq"]:
        fail(f"sfreq {raw.info['sfreq']} != {spec['sfreq']}")
    if "ch_types" in spec and raw.get_channel_types() != spec["ch_types"]:
        fail(f"ch_types {raw.get_channel_types()} != {spec['ch_types']}")
    check_data(raw.get_data(), spec)
    meas = raw.info["meas_date"]
    stamp = [int(meas.timestamp() // 1), meas.microsecond]
    if not 0 <= (spec["meas_date"][0] - stamp[0]) * 1000000 + spec["meas_date"][1] - stamp[1] <= spec.get("meas_date_tolerance_us", 0):
        fail(f"meas_date {stamp} != {spec['meas_date']}")
    check_annotations(raw.annotations, spec["annotations"], raw.info["sfreq"])
    return raw


def check_bids(spec, raw):
    bids = spec["bids"]
    try:
        import mne_bids
    except ImportError as exc:  # pragma: no cover - environment dependent
        print(f"SKIP {exc}")
        sys.exit(2)
    path = mne_bids.BIDSPath(
        root=bids["root"],
        subject=bids["subject"],
        session=bids.get("session") or None,
        task=bids["task"],
        datatype=bids["datatype"],
        suffix=bids["datatype"],
        extension=bids["extension"],
    )
    warnings.simplefilter("default")
    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        back = mne_bids.read_raw_bids(path, verbose="error")
    if back.info["meas_date"] != raw.info["meas_date"]:
        fail("BIDS scans.tsv and data file disagree about the first sample time")
    if not np.array_equal(back.get_data(), raw.get_data()):
        fail("mne_bids.read_raw_bids returns other data")
    if "bids_ch_types" in spec and back.get_channel_types() != spec["bids_ch_types"]:
        fail(f"read_raw_bids ch_types {back.get_channel_types()} != {spec['bids_ch_types']}")
    if caught:
        fail(f"read_raw_bids warns: {caught[0].message}")
    validator = shutil.which("bids-validator-deno")
    if validator is None:
        print("SKIP bids-validator-deno")
        sys.exit(2)
    run = subprocess.run([validator, "--ignoreNiftiHeaders", bids["root"]], capture_output=True, text=True, check=False)
    if run.returncode != 0:
        fail(f"BIDS validator:\n{run.stdout}\n{run.stderr}")


def main():
    spec = json.loads(Path(sys.argv[1]).read_text())
    mne.set_log_level("ERROR")
    raw = check_mne(spec)
    if spec.get("bids"):
        check_bids(spec, raw)
    print("OK")


if __name__ == "__main__":
    main()
