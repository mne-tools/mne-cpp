#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MEF3 sessions and the MNE-Python oracle of read_raw_mef (MNE-Python 1.12, pymef).

- generated (committed): small MEF3 sessions written here with pymef's writer (MefSession.write_*):
  plain.mefd: three channels of 256 Hz in two segments with a time discontinuity of 2 s between them, blocks of
  128 samples (a partial last block per segment), differences beyond a byte (keysamples), one RED NaN sample,
  units uV, microvolts (with a negative units conversion factor) and mV, section 3 with GMT offset and subject,
  records of every type pymef writes at the session level, a Note of one channel and an EDF annotation of a segment
  after the discontinuity.
  encrypted.mefd: two channels of 512 Hz, one segment, a level 1 password (technical data: section 2 and the data
  blocks) and a level 2 password (section 3: subject and recording time offset), a recording time offset, records.
- testing: MNE-Python's testing session MEF/sub-ieegModulator_ses-ieeg01_task-photicstim_run-01_ieeg.mefd
  (OpenNeuro ds006392, CC0; 32 MB, not committed); the test reads it where MNE's testing data is.

mef_oracle.json holds, per session and password, what pymef and MNE-Python 1.13.2 read: the channels, sfreq, the
number of samples, cal, meas_date (us), utc_offset, description, subject_info, the native samples of every channel
as pymef decodes them (RED decompression; null for RED NaN) or, for the testing session, the SHA-256 of each
channel's native samples as little-endian float64, the SHA-256 of each channel of raw.get_data() and the
annotations.

MNE-Python bugs (1.13.2), whose correct values the oracle holds next to MNE-Python's:
- a negative units conversion factor is treated as missing (1.0), though the MEF 3 specification states that negative
  factors invert the values (Section 2, Units Conversion Factor): "cal" holds factor x unit, "cal_mne_python" what
  MNE-Python uses; the data of such channels differs by the factor (also in MNE's testing session, factor -0.266).
- records are placed at (time - start) / 1e6 seconds, which after a time discontinuity is later than the sample they
  belong to (the segments are read one after the other, without the gap): "annotations" holds the onsets mapped
  through the discontinuity, "annotations_mne_python" MNE-Python's (which drops a record it places beyond the end
  of the data).

Run from this directory with the pinned reference environment (with pymef):

    python make_mef_oracle.py
"""

import hashlib
import json
import os
import shutil
import sys
from pathlib import Path

import mne
import numpy as np
import pymef
from mne.io.mef._utils import _convert_record, _iter_records, _mef_get
from pymef.mef_session import MefSession

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
TESTING = "MEF/sub-ieegModulator_ses-ieeg01_task-photicstim_run-01_ieeg.mefd"
START = 1_600_000_000_000_000  # 2020-09-13 12:26:40 UTC in us
RED_NAN = -(2**31)
PLAIN_GAP = (START + int(1e6 * 1000 / 256.0) + 2_000_000, 1000)  # second segment: its time and first sample


def walk(rng, n, step):
    """A random walk of samples with steps up to +-step."""
    return np.cumsum(rng.integers(-step, step + 1, n)).astype(np.int64)


def write_plain(path):
    """plain.mefd: three channels in two segments with a discontinuity, unencrypted."""
    s = MefSession(str(path), "", new_session=True)
    fs = 256.0
    lengths = [1000, 600]
    starts = [START, PLAIN_GAP[0]]
    units = {"LA1": ("uV", 0.5), "LA2": ("microvolts", -0.25), "ECG": ("mV", 0.001)}
    rng = np.random.default_rng(20261216)
    for name, (unit, factor) in units.items():
        first = 0
        for k, n in enumerate(lengths):
            data = walk(rng, n, 60 if name != "ECG" else 4000)
            data[n // 3] += 70_000  # a keysample and back
            if k == 1:
                data[n // 3 + 1:] += 3_000_000
            if name == "LA1" and k == 0:
                data[17] = RED_NAN
            section_2 = {"sampling_frequency": fs, "units_conversion_factor": factor, "units_description": unit,
                         "channel_description": f"{name} contact", "session_description": "photic stimulation",
                         "start_sample": first}
            section_3 = {"GMT_offset": 3600, "subject_ID": "sub-01", "subject_name_1": "Jane",
                         "subject_name_2": "Doe", "recording_time_offset": 0}
            t0 = starts[k]
            s.write_mef_ts_segment_metadata(name, k, "", "", t0, t0 + int(1e6 * n / fs), section_2, section_3)
            s.write_mef_ts_segment_data(name, k, "", "", 128, data.astype(np.int32))
            first += n
    end = starts[1] + int(1e6 * 600 / fs)
    s.write_mef_records("", "", START, end, 0, [
        {"type": "Note", "time": START + 1_000_000, "text": "lights off"},
        {"type": "EDFA", "time": START + 1_500_000, "duration": 250_000, "text": "photic 10 Hz"},
        {"type": "Seiz", "time": START + 2_000_000, "earliest_onset": START + 2_000_000,
         "latest_offset": START + 2_750_000, "duration": 750_000, "number_of_channels": 1, "onset_code": 1,
         "marker_name_1": "on", "marker_name_2": "off", "annotation": "focal onset",
         "channels": [{"name": "LA1", "onset": START + 2_000_000, "offset": START + 2_750_000}]},
        {"type": "Epoc", "time": START + 2_500_000, "id_number": 7, "timestamp": START + 2_500_000,
         "end_timestamp": START + 3_000_000, "duration": 500_000, "epoch_type": "stage", "text": "N2"},
        {"type": "Curs", "time": START + 3_000_000, "id_number": 3, "trace_timestamp": START + 3_000_000,
         "latency": 1000, "value": 1.5, "name": "cursor A"},
        {"type": "CSti", "time": START + 3_100_000, "task_type": "naming", "stimulus_duration": 200_000,
         "stimulus_type": "picture", "patient_response": "dog"},
        {"type": "ESti", "time": START + 3_200_000, "amplitude": 2.0, "frequency": 50.0, "pulse_width": 300,
         "ampunit_code": 1, "mode_code": 1, "waveform": "biphasic", "anode": "LA1", "catode": "LA2"},
        {"type": "SyLg", "time": START + 3_300_000, "text": "amplifier reset"},
    ])
    s.write_mef_records("", "", START, end, 0, [{"type": "Note", "time": START + 600_000, "text": "LA2 noisy"}],
                        channel="LA2")
    s.write_mef_records("", "", starts[1], end, 0,
                        [{"type": "EDFA", "time": starts[1] + 500_000, "duration": 100_000, "text": "after gap"}],
                        channel="LA1", segment_n=1)
    s.close()


def write_encrypted(path):
    """encrypted.mefd: level 1 and level 2 passwords, a recording time offset."""
    s = MefSession(str(path), "", new_session=True)
    fs = 512.0
    n = 700
    offset = 1_000_000_000
    rng = np.random.default_rng(16122026)
    for name in ("RH1", "RH2"):
        data = walk(rng, n, 300)
        section_2 = {"sampling_frequency": fs, "units_conversion_factor": 0.1, "units_description": "uV",
                     "start_sample": 0, "session_description": "encrypted"}
        section_3 = {"GMT_offset": -18000, "subject_ID": "sub-02", "subject_name_1": "John",
                     "subject_name_2": "Roe", "recording_time_offset": offset}
        s.write_mef_ts_segment_metadata(name, 0, "chan-L1", "subj-L2", START, START + int(1e6 * n / fs),
                                        section_2, section_3)
        s.write_mef_ts_segment_data(name, 0, "chan-L1", "subj-L2", 100, data.astype(np.int32))
    s.write_mef_records("chan-L1", "subj-L2", START, START + 2_000_000, offset,
                        [{"type": "Note", "time": START + 400_000, "text": "encrypted note"},
                         {"type": "EDFA", "time": START + 800_000, "duration": 50_000, "text": "spike"}])
    s.close()


def sha(array):
    return hashlib.sha256(np.ascontiguousarray(array, dtype="<f8").tobytes()).hexdigest()


def number(value):
    """A float for JSON: None for NaN."""
    return None if np.isnan(value) else float(value)


def annotations_of(ann):
    return [{"onset": float(o), "duration": float(d), "description": desc, "ch_names": list(ch)}
            for o, d, desc, ch in zip(ann.onset, ann.duration, ann.description, ann.ch_names)]


def read(path, password, native_values):
    """What pymef and MNE-Python read from a session."""
    out = {"password": password}
    try:
        raw = mne.io.read_raw_mef(path, password=password, preload=True)
    except Exception as err:  # noqa: BLE001 - the oracle records what MNE-Python raises
        out["error"] = f"{type(err).__name__}: {err}"
        return out, None
    session = raw._raw_extras[0]["session"]
    names = raw.ch_names
    md = session.session_md["time_series_channels"]
    data = raw.get_data()
    factors = [float(md[c]["section_2"]["units_conversion_factor"][0]) for c in names]
    mne_cals = [float(ch["cal"]) for ch in raw.info["chs"]]
    out.update({
        "ch_names": names,
        "kinds": [int(ch["kind"]) for ch in raw.info["chs"]],
        "coil_types": [int(ch["coil_type"]) for ch in raw.info["chs"]],
        "units": [int(ch["unit"]) for ch in raw.info["chs"]],
        "sfreq": raw.info["sfreq"],
        "n_times": raw.n_times,
        "units_conversion_factor": factors,
        "cal_mne_python": mne_cals,
        # MNE-Python's cal is the unit scale times the factor, or the unit scale alone when it took the factor
        # for missing; the correct cal multiplies a negative factor as well (0 is no entry: 1)
        "cal": [c if f > 0 else (f if f != 0 else 1.0) * c for c, f in zip(mne_cals, factors)],
        "meas_date_us": None if raw.info["meas_date"] is None else
        int(round(raw.info["meas_date"].timestamp() * 1e6)),
        "utc_offset": raw.info.get("utc_offset"),
        "description": raw.info["description"],
        "subject_info": dict(raw.info["subject_info"] or {}),
        "data_sha256_mne_python": [sha(row) for row in data],
        "data_first_mne_python": [number(v) for v in data[:, 1]],
        "annotations_mne_python": annotations_of(raw.annotations),
    })
    native = session.read_ts_channels_sample(names, [0, raw.n_times])
    if native_values:
        out["native"] = [[number(v) for v in row] for row in native]
    else:
        out["native_sha256"] = [sha(row) for row in native]
    return out, session


def corrected_annotations(session, result, gaps):
    """The annotations with the records mapped through the discontinuities (gaps: [(time_us, first sample)])."""
    md = session.session_md
    start = int(md["session_specific_metadata"]["earliest_start_time"][0])
    sfreq = result["sfreq"]
    entries = []
    for record, channel, _ in _iter_records(session, md["time_series_channels"]):
        record = _convert_record(record, session)
        rtype = _mef_get(record, "type", kind="text", default="")
        detail = ""
        for key in ("text", "annotation", "epoch_type", "name"):
            detail = _mef_get(record, key, kind="text", default="")
            if detail:
                break
        desc = f"{rtype}: {detail}" if detail else (rtype or "MEF")
        t = _mef_get(record, "time") or _mef_get(record, "timestamp") or _mef_get(record, "earliest_onset")
        duration = _mef_get(record, "duration")
        if duration is None:
            if _mef_get(record, "end_timestamp") is not None and _mef_get(record, "timestamp") is not None:
                duration = _mef_get(record, "end_timestamp") - _mef_get(record, "timestamp")
            elif _mef_get(record, "latest_offset") is not None and _mef_get(record, "earliest_onset") is not None:
                duration = _mef_get(record, "latest_offset") - _mef_get(record, "earliest_onset")
            else:
                duration = 0
        onset = (float(t) - float(start)) / 1e6
        for gap_time, gap_sample in gaps:
            if t >= gap_time:
                onset = gap_sample / sfreq + (float(t) - float(gap_time)) / 1e6
        entries.append((onset, max(float(duration), 0.0) / 1e6, desc, [channel] if channel else []))
    entries.sort(key=lambda e: e[0])
    raw = mne.io.RawArray(np.zeros((len(result["ch_names"]), result["n_times"])),
                          mne.create_info(result["ch_names"], sfreq, "seeg"))
    raw.set_annotations(mne.Annotations([e[0] for e in entries], [e[1] for e in entries],
                                        [e[2] for e in entries], ch_names=[e[3] for e in entries]))
    result["annotations"] = annotations_of(raw.annotations)


def main():
    oracle = {"mne": mne.__version__, "pymef": pymef.__version__, "sessions": {}}
    os.chdir(HERE)
    for name, writer in (("plain.mefd", write_plain), ("encrypted.mefd", write_encrypted)):
        shutil.rmtree(HERE / name, ignore_errors=True)
        writer(HERE / name)
    sessions = {"plain.mefd": [("", [PLAIN_GAP])], "encrypted.mefd": [("subj-L2", []), ("chan-L1", []), ("", [])]}
    for name, passwords in sessions.items():
        results = []
        for password, gaps in passwords:
            result, session = read(str(HERE / name), password, native_values=True)
            if session is not None:
                corrected_annotations(session, result, gaps)
            results.append(result)
        oracle["sessions"][name] = results
    testing = Path(os.environ.get("MNE_DATA", Path.home() / "mne_data")) / "MNE-testing-data" / TESTING
    if testing.exists():
        result, session = read(str(testing), "", native_values=False)
        corrected_annotations(session, result, [])
        oracle["testing"] = result
    (HERE / "mef_oracle.json").write_text(json.dumps(oracle, indent=1, default=lambda v: v.item()) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
