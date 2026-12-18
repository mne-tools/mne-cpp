#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_tfrs, read_spectrum, read_csd and their writers (TASK 29, T29.2).

Computes time-frequency power, spectra and cross-spectral densities of a few channels of the MNE sample data
(two gradiometers, a magnetometer, two EEG channels; the info keeps the channel locations, the SSP projectors,
ten digitization points, dev_head_t and two SSP projectors
of these channels) and saves them with MNE-Python:

- average-tfr.h5 (AverageTFR, Morlet), epochs-tfr.h5 (EpochsTFR), raw-tfr.h5 (RawTFR) and conditions-tfr.h5
  (write_tfrs of two AverageTFRs, "auditory" and "visual");
- raw-spectrum.h5 (Spectrum, Welch) and epochs-spectrum.h5 (EpochsSpectrum, multitaper);
- csd.h5 (csd_fourier) and csd_binned.h5 (its csd.mean() over two bands).

tfr_oracle.json holds what MNE-Python reads from them: shapes, the SHA-256 of the values in C order, axes, the
info (channels with their kinds, coil types, locations, frames; sfreq, bads, projectors, dev_head_t, dig,
filters, meas_date), the events of the epochs, MNE-Python's average() of the epochs objects and, for the CSDs,
the Hermitian matrix of every frequency as get_data() gives it. averages.h5 holds the values of average() of the
epochs objects, which test_dsp_tfr_io_python compares by value (MNE-CPP computes them on the machine it runs on).

``--verify`` reads the files MNE-CPP wrote (mnecpp_*.h5, written by test_dsp_tfr_io_python when
MNE_CPP_TFR_FIXTURE_DIR names this directory) with MNE-Python and writes mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment and the MNE sample data:

    python make_tfr_oracle.py            # the files and tfr_oracle.json
    python make_tfr_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import h5io
import mne
import numpy as np
from mne.time_frequency import (AverageTFR, EpochsSpectrum, EpochsTFR, RawTFR, Spectrum, csd_fourier, read_csd,
                                read_spectrum, read_tfrs, write_tfrs)

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
PICKS = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EEG 002"]


def sha256(array, dtype):
    return hashlib.sha256(np.ascontiguousarray(array, dtype=dtype).tobytes()).hexdigest()


def array_entry(array):
    array = np.asarray(array)
    dtype = "<c16" if np.iscomplexobj(array) else "<f8"
    return {"shape": list(array.shape), "sha256": sha256(array, dtype), "max_abs": float(np.max(np.abs(array)))}


def info_summary(info):
    out = {
        "sfreq": float(info["sfreq"]),
        "ch_names": list(info["ch_names"]),
        "bads": list(info["bads"]),
        "highpass": float(info["highpass"]),
        "lowpass": float(info["lowpass"]),
        "chs": [{"kind": int(ch["kind"]), "coil_type": int(ch["coil_type"]), "coord_frame": int(ch["coord_frame"]),
                 "unit": int(ch["unit"]), "cal": float(ch["cal"]), "range": float(ch["range"]),
                 "loc": [float(x) for x in ch["loc"]]} for ch in info["chs"]],
        "projs": [{"desc": p["desc"], "active": bool(p["active"]), "kind": int(p["kind"]),
                   "col_names": list(p["data"]["col_names"]), "data": array_entry(p["data"]["data"])}
                  for p in info["projs"]],
        "dev_head_t": None if info["dev_head_t"] is None else np.asarray(info["dev_head_t"]["trans"]).ravel().tolist(),
        "dig": [] if info["dig"] is None else [{"kind": int(d["kind"]), "ident": int(d["ident"]),
                                                "coord_frame": int(d["coord_frame"]),
                                                "r": [float(x) for x in d["r"]]} for d in info["dig"]],
        "meas_date": None if info["meas_date"] is None else [int(info["meas_date"].timestamp() // 1),
                                                            int(info["meas_date"].microsecond)],
    }
    return out


def epochs_entry(inst):
    # An EpochsSpectrumArray made without events keeps None for its events and event_id
    return {"events": None if inst.events is None else np.asarray(inst.events).ravel().tolist(),
            "event_id": None if inst.event_id is None else dict(inst.event_id),
            "selection": [int(s) for s in inst.selection], "drop_log": [list(d) for d in inst.drop_log]}


def describe(obj):
    if isinstance(obj, list):
        return [describe(o) for o in obj]
    out = {"class": type(obj).__name__, "data": array_entry(obj.get_data() if not hasattr(obj, "_data") else obj._data)}
    if hasattr(obj, "freqs"):
        out["freqs"] = [float(f) for f in obj.freqs]
        out["method"] = obj.method
        out["info"] = info_summary(obj.info)
        out["data_type"] = obj._data_type
        out["inst_type_str"] = obj.__getstate__()["inst_type_str"]
        out["sfreq"] = float(obj.sfreq)
    if hasattr(obj, "times") and not isinstance(obj, (Spectrum, EpochsSpectrum)):
        out["times"] = [float(t) for t in obj.times]
    if hasattr(obj, "nave"):
        out["nave"] = None if obj.nave is None else int(obj.nave)
    if hasattr(obj, "comment"):
        out["comment"] = obj.comment
    if isinstance(obj, (EpochsTFR, EpochsSpectrum)):
        out.update(epochs_entry(obj))
        avg = obj.average()
        out["average"] = {"data": array_entry(avg._data), "nave": int(avg.nave), "data_type": avg._data_type,
                          "comment": getattr(avg, "comment", None)}
    if isinstance(obj, mne.time_frequency.CrossSpectralDensity):
        out["ch_names"] = list(obj.ch_names)
        out["frequencies"] = [f if isinstance(f, (int, float)) else [float(g) for g in f] for f in obj.frequencies]
        out["n_fft"] = int(obj.n_fft)
        out["tmin"] = obj.tmin
        out["tmax"] = obj.tmax
        out["matrices"] = array_entry(np.array([obj.get_data(index=k) for k in range(len(obj.frequencies))]))
        out["projs"] = [p["desc"] for p in obj.projs]
    return out


def write_averages():
    """MNE-Python's average() of the epochs objects, by value: averages.h5 (h5io; a TFR as channels x (freqs*times))."""
    tfr = mne.time_frequency.read_tfrs(HERE / "epochs-tfr.h5").average()._data
    psd = mne.time_frequency.read_spectrum(HERE / "epochs-spectrum.h5").average()._data
    h5io.write_hdf5(HERE / "averages.h5", {"epochs-tfr": tfr.reshape(tfr.shape[0], -1), "epochs-spectrum": psd},
                    title="h5io", overwrite=True)


def make_files():
    sample = Path(mne.datasets.sample.data_path(download=False))
    raw = mne.io.read_raw_fif(sample / "MEG" / "sample" / "sample_audvis_raw.fif").crop(0, 15).load_data()
    events = mne.find_events(raw, stim_channel="STI 014")
    raw.pick(PICKS)
    raw.info["bads"] = ["EEG 002"]
    # Keep the files small: no HPI fits, acquisition parameters or events, ten digitization points, and
    # projectors of the picked channels only (h5io stores every list element as a group of its own)
    with raw.info._unlock():
        raw.info["hpi_meas"] = []
        raw.info["hpi_results"] = []
        raw.info["events"] = []
        raw.info["acq_pars"] = None
        raw.info["dig"] = raw.info["dig"][:10]
    raw.del_proj()
    raw.add_proj(mne.compute_proj_raw(raw, n_grad=1, n_mag=1, n_eeg=0))
    epochs = mne.Epochs(raw, events, event_id={"auditory/left": 1, "visual/left": 3}, tmin=-0.1, tmax=0.4,
                        baseline=None, preload=True, reject=dict(grad=4000e-13))
    freqs = np.array([15.0, 20.0, 30.0])
    avg = epochs.compute_tfr("morlet", freqs=freqs, n_cycles=2, decim=3, average=True)
    avg.comment = "auditory and visual"
    avg.save(HERE / "average-tfr.h5", overwrite=True)
    ep = epochs.compute_tfr("morlet", freqs=freqs, n_cycles=2, decim=6, average=False)
    ep.save(HERE / "epochs-tfr.h5", overwrite=True)
    rawtfr = raw.copy().crop(1, 2).compute_tfr("morlet", freqs=freqs, n_cycles=2, decim=10)
    rawtfr.save(HERE / "raw-tfr.h5", overwrite=True)
    aud = epochs["auditory"].compute_tfr("morlet", freqs=freqs, n_cycles=2, decim=6, average=True)
    aud.comment = "auditory"
    vis = epochs["visual"].compute_tfr("morlet", freqs=freqs, n_cycles=2, decim=6, average=True)
    vis.comment = "visual"
    write_tfrs(HERE / "conditions-tfr.h5", [aud, vis], overwrite=True)
    raw.compute_psd(fmax=40).save(HERE / "raw-spectrum.h5", overwrite=True)
    epochs.compute_psd(method="multitaper", fmax=40).save(HERE / "epochs-spectrum.h5", overwrite=True)
    csd = csd_fourier(epochs, fmin=8, fmax=13)
    csd.save(HERE / "csd.h5", overwrite=True)
    wide = csd_fourier(epochs, fmin=8, fmax=30)
    f = wide.frequencies
    half = len(f) // 2
    wide.mean(fmin=[f[0], f[half]], fmax=[f[half - 1], f[-1]]).save(HERE / "csd_binned.h5", overwrite=True)


def read(path):
    if path.name.endswith("-tfr.h5"):
        return read_tfrs(path)
    if "spectrum" in path.name:
        return read_spectrum(path)
    return read_csd(str(path))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the files MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    if args.verify:
        files = sorted(HERE.glob("mnecpp_*.h5"))
        if not files:
            sys.exit("no mnecpp_*.h5 here: run test_dsp_tfr_io_python with MNE_CPP_TFR_FIXTURE_DIR set first")
        oracle = {"generator": "make_tfr_oracle.py --verify", "mne": mne.__version__,
                  "files": {path.name: describe(read(path)) for path in files}}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    make_files()
    write_averages()
    names = ["average-tfr.h5", "epochs-tfr.h5", "raw-tfr.h5", "conditions-tfr.h5", "raw-spectrum.h5",
             "epochs-spectrum.h5", "csd.h5", "csd_binned.h5"]
    oracle = {"generator": "make_tfr_oracle.py", "mne": mne.__version__,
              "files": {name: describe(read(HERE / name)) for name in names}}
    (HERE / "tfr_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
