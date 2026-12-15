#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of read_beamformer and write_beamformer (TASK 29, T29.2).

Computes beamformers of the auditory response of the MNE sample data on the gradiometers over both temporal
lobes (MNE-Python's "Left-temporal" and "Right-temporal" selections) and the oct-6 sources of the transverse temporal
gyri (Heschl's gyri, the primary auditory cortex) of both hemispheres (aparc), and saves them with
MNE-Python:

- lcmv-lcmv.h5: LCMV, pick_ori="max-power", weight_norm="unit-noise-gain", noise covariance;
- lcmv_vector-lcmv.h5: LCMV, pick_ori="vector", weight_norm="unit-noise-gain-invariant";
- dics-dics.h5: DICS of the 8-12 Hz CSD of the epochs (its mean over the band, csd.h5), pick_ori="max-power",
  real filter.

beamformer_oracle.json holds what read_beamformer reads (kind, channels, vertices, pick_ori, weight_norm,
inversion, the SHA-256 of weights, whitener and proj) and MNE-Python's apply_lcmv of the evoked response
(evoked.h5) and apply_dics_csd of the CSD (csd.h5): the estimate and where its peak lands (vertex, hemisphere,
time, aparc label).

``--verify`` reads the filters MNE-CPP wrote (mnecpp_*.h5, written by test_inv_beamformer_io_python when
MNE_CPP_BEAMFORMER_FIXTURE_DIR names this directory) with read_beamformer, applies them as above and writes
mnecpp_written_oracle.json.

Run from this directory with the pinned reference environment and the MNE sample data:

    python make_beamformer_oracle.py            # the filters, evoked.h5, csd.h5 and beamformer_oracle.json
    python make_beamformer_oracle.py --verify   # mnecpp_written_oracle.json from the files MNE-CPP wrote
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import h5io
import mne
import numpy as np
from mne.beamformer import apply_dics_csd, apply_lcmv, make_dics, make_lcmv, read_beamformer
from mne.time_frequency import csd_morlet, read_csd

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
LABELS = ("transversetemporal",)


def sha256(array):
    array = np.asarray(array)
    if np.iscomplexobj(array) and not np.any(array.imag):
        array = array.real
    return hashlib.sha256(np.ascontiguousarray(array, dtype="<c16" if np.iscomplexobj(array) else "<f8")
                          .tobytes()).hexdigest()


def sample_paths():
    sample = Path(mne.datasets.sample.data_path(download=False))
    return sample / "MEG" / "sample", sample / "subjects"


def labels(subjects_dir):
    return [lab for lab in mne.read_labels_from_annot("sample", "aparc", subjects_dir=subjects_dir)
            if lab.name.split("-")[0] in LABELS]


def peak_of(stc, subjects_dir):
    data = np.linalg.norm(stc.data, axis=1) if stc.data.ndim == 3 else np.abs(stc.data)
    row, time_index = np.unravel_index(np.argmax(data), data.shape)
    hemi = 0 if row < len(stc.vertices[0]) else 1
    vertex = int(np.concatenate(stc.vertices)[row])
    label = next(lab.name for lab in mne.read_labels_from_annot("sample", "aparc", hemi=("lh", "rh")[hemi],
                                                                subjects_dir=subjects_dir) if vertex in lab.vertices)
    return {"row": int(row), "vertex": vertex, "hemi": hemi, "time_index": int(time_index),
            "value": float(data[row, time_index] if stc.data.ndim == 3 else stc.data[row, time_index]),
            "label": label}


def stc_entry(stc, subjects_dir):
    # MNE-Python keeps the weights complex with zero imaginary parts, and so the estimate
    assert not np.iscomplexobj(stc.data) or not np.any(stc.data.imag)
    stc.data = np.real(stc.data)
    return {"shape": list(stc.data.shape), "data": stc.data.ravel().tolist(), "tmin": float(stc.tmin),
            "tstep": float(stc.tstep), "vertices": [int(v) for v in np.concatenate(stc.vertices)],
            "space_sizes": [len(v) for v in stc.vertices], "peak": peak_of(stc, subjects_dir)}


def describe(filters, evoked, csd, subjects_dir):
    out = {"kind": filters["kind"], "ch_names": list(filters["ch_names"]), "pick_ori": filters["pick_ori"],
           "weight_norm": filters["weight_norm"], "inversion": filters["inversion"],
           "is_free_ori": bool(filters["is_free_ori"]), "n_sources": int(filters["n_sources"]),
           "src_type": filters["src_type"], "subject": filters["subject"], "rank": filters.get("rank"),
           "vertices": [int(v) for v in np.concatenate(filters["vertices"])],
           "space_sizes": [len(v) for v in filters["vertices"]],
           "weights": {"shape": list(np.shape(filters["weights"])), "sha256": sha256(filters["weights"])},
           "whitener": {"shape": list(np.shape(filters["whitener"])), "sha256": sha256(filters["whitener"])},
           "proj": {"shape": list(np.shape(filters["proj"])), "sha256": sha256(filters["proj"])},
           "source_nn": {"shape": list(np.shape(filters["source_nn"])), "data": np.asarray(filters["source_nn"]).ravel().tolist()}}
    if filters.get("max_power_ori") is not None:
        out["max_power_ori"] = {"shape": list(np.shape(filters["max_power_ori"])), "sha256": sha256(filters["max_power_ori"])}
    if filters["kind"] == "LCMV":
        out["applied"] = stc_entry(apply_lcmv(evoked, filters), subjects_dir)
    else:
        out["frequencies"] = [float(f) for f in np.atleast_1d(filters["frequencies"])] if "frequencies" in filters else None
        stc, freqs = apply_dics_csd(csd, filters)
        out["applied"] = stc_entry(stc, subjects_dir)
        out["applied"]["frequencies"] = [float(f) for f in freqs]
    return out


def make_inputs():
    meg, subjects_dir = sample_paths()
    raw = mne.io.read_raw_fif(meg / "sample_audvis_raw.fif").load_data()
    events = mne.find_events(raw, stim_channel="STI 014")
    selection = mne.read_vectorview_selection(["Left-temporal", "Right-temporal"], info=raw.info)
    grads = [name for name in selection if name in raw.ch_names and name.endswith(("2", "3"))
             and name not in raw.info["bads"]]
    raw.pick(grads)
    # Keep the files small: no HPI fits, acquisition parameters, events or digitization, and one SSP projector
    # of these channels (h5io stores every list element as a group of its own)
    with raw.info._unlock():
        raw.info["hpi_meas"] = []
        raw.info["hpi_results"] = []
        raw.info["events"] = []
        raw.info["acq_pars"] = None
        raw.info["dig"] = None
    raw.del_proj()
    projs = mne.compute_proj_raw(raw.copy().crop(0, 60), n_grad=1, n_mag=0, n_eeg=0)
    for proj in projs:  # as a FIFF file stores it, so the evoked file and the filters agree (rtol 1e-13)
        proj["data"]["data"] = proj["data"]["data"].astype(np.float32).astype(np.float64)
    raw.add_proj(projs)
    epochs = mne.Epochs(raw, events, event_id={"auditory/left": 1}, tmin=-0.2, tmax=0.5, baseline=(None, 0),
                        preload=True, reject=dict(grad=4000e-13))
    evoked = epochs.average()
    noise_cov = mne.compute_covariance(epochs, tmin=None, tmax=0, method="empirical")
    data_cov = mne.compute_covariance(epochs, tmin=0.05, tmax=0.25, method="empirical")
    fwd = mne.read_forward_solution(meg / "sample_audvis-meg-oct-6-fwd.fif")
    fwd = mne.forward.restrict_forward_to_label(fwd, labels(subjects_dir))
    csd = csd_morlet(epochs, frequencies=[8.0, 10.0, 12.0], tmin=0.0, tmax=0.4, n_cycles=3).mean()
    return evoked, noise_cov, data_cov, fwd, csd, subjects_dir, epochs


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--verify", action="store_true", help="read the filters MNE-CPP wrote with MNE-Python")
    args = parser.parse_args()
    _, subjects_dir = sample_paths()
    if args.verify:
        evoked = mne.read_evokeds(HERE / "evoked-ave.fif")[0]
        csd = read_csd(str(HERE / "csd.h5"))
        files = sorted(HERE.glob("mnecpp_*.h5"))
        if not files:
            sys.exit("no mnecpp_*.h5 here: run test_inv_beamformer_io_python with MNE_CPP_BEAMFORMER_FIXTURE_DIR set")
        oracle = {"generator": "make_beamformer_oracle.py --verify", "mne": mne.__version__,
                  "filters": {p.name: describe(read_beamformer(p), evoked, csd, subjects_dir) for p in files}}
        (HERE / "mnecpp_written_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
        return
    evoked, noise_cov, data_cov, fwd, csd, subjects_dir, epochs = make_inputs()
    evoked.crop(0.05, 0.15)
    evoked.save(HERE / "evoked-ave.fif", overwrite=True)
    csd.save(HERE / "csd.h5", overwrite=True)
    make_lcmv(evoked.info, fwd, data_cov, reg=0.05, noise_cov=noise_cov, pick_ori="max-power",
              weight_norm="unit-noise-gain", rank=None).save(HERE / "lcmv-lcmv.h5", overwrite=True)
    make_lcmv(evoked.info, fwd, data_cov, reg=0.05, noise_cov=noise_cov, pick_ori="vector",
              weight_norm="unit-noise-gain-invariant", rank=None).save(HERE / "lcmv_vector-lcmv.h5", overwrite=True)
    make_dics(epochs.info, fwd, csd, reg=0.05, pick_ori="max-power", weight_norm="unit-noise-gain",
              real_filter=True).save(HERE / "dics-dics.h5", overwrite=True)
    evoked = mne.read_evokeds(HERE / "evoked-ave.fif")[0]
    csd = read_csd(str(HERE / "csd.h5"))
    oracle = {"generator": "make_beamformer_oracle.py", "mne": mne.__version__,
              "filters": {name: describe(read_beamformer(HERE / name), evoked, csd, subjects_dir)
                          for name in ("lcmv-lcmv.h5", "lcmv_vector-lcmv.h5", "dics-dics.h5")}}
    (HERE / "beamformer_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
