#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write what mne.export.export_raw writes into EDF and BDF files of the recording (T3.16).

MNE-Python exports EDF and BDF through edfio, which the pinned reference environment does not hold; run this
script in the pinned reference environment with edfio 0.4.18 (the versions edf_export_oracle.json records).
It exports mnecpp_truth_raw.fif (the recording in float64) with physical_range="channelwise", the ranges
MNE-CPP's write_raw() gives EDF, and records per file the header fields of every signal but the annotations
(label, physical dimension, physical and digital minimum and maximum, prefiltering, samples per record), the
record duration, and the SHA-256 of the samples of those signals over all data records, which MNE-CPP's EDFWriter
must write byte for byte.

    python make_edf_export_oracle.py
"""

import hashlib
import json
import shutil
import sys
import warnings
from pathlib import Path

import edfio
import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
HERE = Path(__file__).resolve().parent


def signals(path):
    """The header fields of the signals and the SHA-256 of their samples, the annotation signal left out."""
    data = path.read_bytes()
    header_bytes = int(data[184:192])
    duration = data[244:252].decode().strip()
    ns = int(data[252:256])
    fields = {}
    offset = 256
    for name, width in [("label", 16), ("transducer", 80), ("dimension", 8), ("physical_min", 8), ("physical_max", 8),
                        ("digital_min", 8), ("digital_max", 8), ("prefiltering", 80), ("samples", 8), ("reserved", 32)]:
        fields[name] = [data[offset + i * width:offset + (i + 1) * width].decode("latin-1").rstrip() for i in range(ns)]
        offset += ns * width
    width = 3 if path.suffix == ".bdf" else 2
    samples = [int(n) for n in fields["samples"]]
    record = sum(samples) * width
    keep = [i for i in range(ns) if fields["label"][i] not in ("EDF Annotations", "BDF Annotations")]
    digest = hashlib.sha256()
    for start in range(header_bytes, len(data), record):
        at = start
        for i in range(ns):
            if i in keep:
                digest.update(data[at:at + samples[i] * width])
            at += samples[i] * width
    out = {key: [values[i] for i in keep] for key, values in fields.items() if key not in ("transducer", "reserved")}
    out["record_duration"] = duration
    out["samples_sha256"] = digest.hexdigest()
    return out


def main():
    warnings.simplefilter("ignore")  # export_raw warns about the padding of the last record
    raw = mne.io.read_raw_fif(HERE / "mnecpp_truth_raw.fif", preload=True, verbose="error")
    folder = HERE / "_export"
    folder.mkdir(exist_ok=True)
    files = {}
    try:
        for ext in ("edf", "bdf"):
            path = folder / f"export.{ext}"
            mne.export.export_raw(path, raw, fmt=ext, physical_range="channelwise", overwrite=True, verbose="error")
            files[ext] = signals(path)
    finally:
        shutil.rmtree(folder)
    oracle = {"mne_version": mne.__version__, "edfio_version": edfio.__version__, "files": files}
    (HERE / "edf_export_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
