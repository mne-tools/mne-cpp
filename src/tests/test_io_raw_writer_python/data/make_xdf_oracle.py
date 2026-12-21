#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write what pyxdf reads from the XDF files of MNE-CPP's XDFWriter (T3.16).

pyxdf is not in the pinned reference environment: run this script in the pinned reference environment with pyxdf 1.18 and
MNE-Python 1.13.2 (the versions xdf_oracle.json records). For mnecpp.xdf (the recording of raw_writer_fixture.h,
write_raw) and mnecpp_streams.xdf (the recording and an fNIRS stream at 10 Hz whose clock runs 0.25 s behind,
with clock offsets, LabRecorder's layout) it records per stream what pyxdf.load_xdf gives: name, type, channel
count, nominal rate, channel format, the labels, units and types of the channels, the number of samples, the
first and last time stamps without and with clock synchronisation, the largest difference of the time series from
the recording (mnecpp_truth_raw.fif, voltages in microvolts) or from the fNIRS values, the footer, and the markers
with their time stamps. mnecpp_streams_cut.xdf, the first 60 % of the bytes of mnecpp_streams.xdf, is the file
of a recording cut off by a crash.

    python make_xdf_oracle.py
"""

import json
import sys
import warnings
from pathlib import Path

import mne
import numpy as np
import pyxdf

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
HERE = Path(__file__).resolve().parent


def nirs_values():
    s = np.arange(35)
    return np.array([1e-6 * (c + np.sin(0.1 * s)) for c in range(4)]).T


def describe(path, expected):
    out = {}
    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter("always")
        streams, header = pyxdf.load_xdf(str(path), synchronize_clocks=False, dejitter_timestamps=False)
        synced, _ = pyxdf.load_xdf(str(path), synchronize_clocks=True, dejitter_timestamps=False)
    out["warnings"] = [str(w.message) for w in caught]
    out["datetime"] = header["info"]["datetime"][0]
    out["streams"] = []
    for stream, sync in zip(streams, synced):
        info = stream["info"]
        channels = info["desc"][0]["channels"][0]["channel"] if info["desc"] and info["desc"][0] else []
        entry = {
            "name": info["name"][0],
            "type": info["type"][0],
            "channel_count": int(info["channel_count"][0]),
            "nominal_srate": float(info["nominal_srate"][0]),
            "channel_format": info["channel_format"][0],
            "labels": [ch["label"][0] for ch in channels],
            "units": [ch.get("unit", [""])[0] for ch in channels],
            "types": [ch["type"][0] for ch in channels],
            "n_samples": int(len(stream["time_stamps"])),
            "first_time_stamp": float(stream["time_stamps"][0]) if len(stream["time_stamps"]) else None,
            "last_time_stamp": float(stream["time_stamps"][-1]) if len(stream["time_stamps"]) else None,
            "first_time_stamp_synced": float(sync["time_stamps"][0]) if len(sync["time_stamps"]) else None,
            "clock_offsets": int(len(stream["clock_times"])),
            "footer_sample_count": int(stream["footer"]["info"]["sample_count"][0]) if stream.get("footer") else None,
        }
        if entry["channel_format"] == "string":
            entry["markers"] = [list(sample) for sample in stream["time_series"]]
            entry["marker_time_stamps"] = [float(t) for t in stream["time_stamps"]]
        else:
            values = np.asarray(stream["time_series"], dtype=np.float64)
            want = expected[entry["type"]][: len(values)]
            entry["max_abs_error"] = [float(np.max(np.abs(values[:, c] - want[:, c]))) for c in range(values.shape[1])]
        out["streams"].append(entry)
    return out


def main():
    raw = mne.io.read_raw_fif(HERE / "mnecpp_truth_raw.fif", preload=True, verbose="error")
    truth = raw.get_data().T.copy()
    volts = np.array([ch["unit"] == mne.io.constants.FIFF.FIFF_UNIT_V and ch["kind"] != mne.io.constants.FIFF.FIFFV_STIM_CH for ch in raw.info["chs"]])
    truth[:, volts] *= 1e6  # microvolts, the LSL convention
    expected = {"EEG": truth, "NIRS": nirs_values()}
    data = (HERE / "mnecpp_streams.xdf").read_bytes()
    (HERE / "mnecpp_streams_cut.xdf").write_bytes(data[: len(data) * 3 // 5])
    oracle = {
        "pyxdf_version": pyxdf.__version__,
        "mne_version": mne.__version__,
        "files": {name: describe(HERE / name, expected) for name in ("mnecpp.xdf", "mnecpp_streams.xdf", "mnecpp_streams_cut.xdf")},
    }
    (HERE / "xdf_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
