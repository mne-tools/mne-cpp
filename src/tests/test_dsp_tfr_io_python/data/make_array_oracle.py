#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of EpochsSpectrumArray and EpochsTFRArray (EpochsSpectrum::fromArray and
EpochsTFR::fromArray in MNE-CPP).

The arrays are closed forms that MNE-CPP computes bit for bit the same (one sum, one division and one product of
small integers per value), on the info of the five channels of epochs-spectrum.h5 (make_tfr_oracle.py):

- spectra, 4 epochs x 5 channels x 6 frequencies:  (1 + e + 2 c) / (1 + f) * 1e-24 at 2 (f + 1) Hz;
- power, 3 epochs x 5 channels x 4 frequencies x 7 times:  (1 + e + 2 c + 3 f) / (1 + t) * 1e-22 at 3 (f + 2) Hz
  and (t - 2) * 0.01 s.

MNE-Python makes them into

- epochs_array-spectrum.h5: EpochsSpectrumArray(data, info, freqs), no events;
- epochs_array-tfr.h5: EpochsTFRArray(info, data, times, freqs), MNE-Python's default events, event_id,
  selection and drop log;
- EpochsTFRArray(..., events=[[100, 0, 1], [250, 0, 3], [400, 0, 1]], selection=[1, 2, 4]): event_id from the
  events and a drop log with the events not selected IGNORED (not saved: "selection" in array_oracle.json).

array_oracle.json holds what MNE-Python reads from the files (as tfr_oracle.json: class, values by SHA-256, axes,
method, data type, instance type, info, events) and their average(): values of all channels, nave, data type,
instance type and comment.

Run from this directory with the pinned reference environment: python make_array_oracle.py
"""

import json
import sys
from pathlib import Path

import mne
import numpy as np
from mne.time_frequency import EpochsSpectrumArray, EpochsTFRArray, read_spectrum, read_tfrs

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
from make_tfr_oracle import HERE, describe  # noqa: E402


def spectra():
    return np.fromfunction(lambda e, c, f: (1 + e + 2 * c) / (1 + f) * 1e-24, (4, 5, 6))


def power():
    return np.fromfunction(lambda e, c, f, t: (1 + e + 2 * c + 3 * f) / (1 + t) * 1e-22, (3, 5, 4, 7))


def average_entry(avg):
    data = avg._data  # every channel; get_data() leaves out the bad ones
    return {"values": data.reshape(data.shape[0], -1).tolist(), "nave": int(avg.nave), "data_type": avg._data_type,
            "inst_type_str": avg.__getstate__()["inst_type_str"], "comment": getattr(avg, "comment", None)}


def entry(obj):
    out = describe(obj)
    out["average"].update(average_entry(obj.average()))
    return out


def main():
    info = read_spectrum(HERE / "epochs-spectrum.h5").info
    freqs = 2.0 * (np.arange(6) + 1)
    EpochsSpectrumArray(spectra(), info, freqs).save(HERE / "epochs_array-spectrum.h5", overwrite=True)
    times = (np.arange(7) - 2) * 0.01
    tfr_freqs = 3.0 * (np.arange(4) + 2)
    EpochsTFRArray(info, power(), times, tfr_freqs).save(HERE / "epochs_array-tfr.h5", overwrite=True)
    events = np.array([[100, 0, 1], [250, 0, 3], [400, 0, 1]])
    selection = EpochsTFRArray(info, power(), times, tfr_freqs, events=events, selection=[1, 2, 4])
    oracle = {"generator": "make_array_oracle.py", "mne": mne.__version__,
              "files": {"epochs_array-spectrum.h5": entry(read_spectrum(HERE / "epochs_array-spectrum.h5")),
                        "epochs_array-tfr.h5": entry(read_tfrs(HERE / "epochs_array-tfr.h5"))},
              "selection": entry(selection)}
    (HERE / "array_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
