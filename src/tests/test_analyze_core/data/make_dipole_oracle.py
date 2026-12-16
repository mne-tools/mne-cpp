#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the Dipoles step of MNE Analyze (test_analyze_headless).

The fit is that of the MNE-Python tutorial "Source localization with equivalent current dipole (ECD) fit" on the MNE
sample data, for both auditory conditions:

    evoked = mne.read_evokeds("sample_audvis-ave.fif", condition, baseline=(None, 0)).pick("meg").crop(0.07, 0.08)
    dip = mne.fit_dipole(evoked, "sample_audvis-cov.fif", "bem/sample-5120-bem-sol.fif", "sample_audvis_raw-trans.fif")[0]

dipole_oracle.json holds, per condition (left_auditory, right_auditory), every dipole: time (ms), position in head and MRI surface RAS coordinates (mm),
orientation, amplitude (nAm), goodness of fit (%), khi^2, degrees of freedom and confidence volume (mm^3); the dipole of
the best goodness of fit with its distance to the inner skull, the white-matter vertex nearest to it (hemisphere,
vertex, distance, aparc label) and its volume label in aparc+aseg and aparc.a2009s+aseg, as the tutorial names it.

"subsets" holds the same fits on subsets of the MEG channels (analyze.dipoles.fit with meg_type and selection), as

    evoked.pick("grad")                                                     # gradiometers only
    evoked.pick(mne.read_vectorview_selection("Right-temporal", info=evoked.info))   # a region

and "refit" a multi-dipole model of the 'Left Auditory' response (analyze.dipoles.refit): the best dipole of the
Right-temporal fit from 70 to 90 ms and that of the Left-temporal fit from 95 to 110 ms, their amplitudes fitted together
to every sample from 50 to 150 ms of all MEG channels. MNE-Python fits one dipole of fixed place and orientation with
mne.fit_dipole(evoked, cov, bem, trans, pos=pos, ori=ori) (kept here for each dipole alone); for both together the
whitened data and the whitened field of each dipole are taken from inside those fixed fits (mne.dipole._fit_dipole_fixed)
and the amplitudes are their least-squares fit (numpy.linalg.lstsq), each dipole's share of the goodness of fit
MNE-Python's _split_gof.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_dipole_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.transforms import apply_trans, invert_transform

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
SUBJECTS = SAMPLE / "subjects"
MEG_DIR = SAMPLE / "MEG" / "sample"
AVE = MEG_DIR / "sample_audvis-ave.fif"
COV = MEG_DIR / "sample_audvis-cov.fif"
BEM = SUBJECTS / "sample" / "bem" / "sample-5120-bem-sol.fif"
TRANS = MEG_DIR / "sample_audvis_raw-trans.fif"
CONDITIONS = {"left_auditory": "Left Auditory", "right_auditory": "Right Auditory"}
TMIN, TMAX = 0.07, 0.08


def number(v, digits=9):
    return float(f"{float(v):.{digits}g}")


def numbers(a, digits=9):
    return [number(v, digits) for v in np.ravel(a)]


def aparc_names(subject):
    names = []
    for hemi in ("lh", "rh"):
        labels = mne.read_labels_from_annot(subject, "aparc", hemi, subjects_dir=SUBJECTS)
        nvert = len(mne.read_surface(SUBJECTS / subject / "surf" / f"{hemi}.white")[0])
        per_vertex = ["unknown"] * nvert
        for label in labels:
            # Named as MNE Analyze names a vertex's label: without the hemisphere, which is given apart
            for v in label.vertices:
                per_vertex[v] = label.name.rsplit("-", 1)[0]
        names.append(per_vertex)
    return names


SUBSETS = {
    # key: (condition, channels, tmin, tmax)
    "left_grad": ("Left Auditory", "grad", 0.07, 0.08),
    "left_right_temporal": ("Left Auditory", "Right-temporal", 0.07, 0.09),
    "left_left_temporal": ("Left Auditory", "Left-temporal", 0.095, 0.11),
    "right_left_temporal": ("Right Auditory", "Left-temporal", 0.07, 0.08),
}
REFIT = ("Left Auditory", ["left_right_temporal", "left_left_temporal"], 0.05, 0.15)


def subset_evoked(condition, channels):
    evoked = mne.read_evokeds(AVE, condition=condition, baseline=(None, 0)).pick("meg")
    if channels == "grad":
        return evoked.pick("grad")
    return evoked.pick(mne.read_vectorview_selection(channels, info=evoked.info))


def place(pos_head, head_mri, white, labels):
    mri = apply_trans(head_mri, pos_head)
    nearest = []
    for hemi in (0, 1):
        d = np.linalg.norm(white[hemi] - mri, axis=1)
        nearest.append((float(d.min()), hemi, int(d.argmin())))
    dist, hemi, vertex = min(nearest)
    return mri, {"hemi": hemi, "vertex": vertex, "distance_mm": number(dist * 1000.0), "label": labels[hemi][vertex]}


def fixed_fit(evoked, pos, ori):
    """mne.fit_dipole with a fixed place and orientation, with the whitened data and field it fits."""
    captured = {"B": []}
    original = mne.dipole._fit_dipole_fixed

    def spy(min_dist, B_orig, t, guess_rrs, guess_data, *, whitener, **kwargs):
        captured["G"] = ori @ guess_data["fwd"]
        captured["B"].append(whitener @ B_orig)
        return original(min_dist, B_orig, t, guess_rrs, guess_data, whitener=whitener, **kwargs)

    mne.dipole._fit_dipole_fixed = spy
    try:
        fixed = mne.fit_dipole(evoked, COV, BEM, TRANS, pos=pos, ori=ori)[0]
    finally:
        mne.dipole._fit_dipole_fixed = original
    return fixed, captured["G"], np.array(captured["B"]).T


def main():
    trans = mne.read_trans(TRANS)
    head_mri = trans if trans["from"] == mne.io.constants.FIFF.FIFFV_COORD_HEAD else invert_transform(trans)
    labels = aparc_names("sample")
    white = [mne.read_surface(SUBJECTS / "sample" / "surf" / f"{hemi}.white")[0] / 1000.0 for hemi in ("lh", "rh")]
    inner_skull = mne.read_bem_surfaces(BEM)[0]["rr"]
    conditions = {}
    for key, condition in CONDITIONS.items():
        evoked = mne.read_evokeds(AVE, condition=condition, baseline=(None, 0)).pick("meg").crop(TMIN, TMAX)
        dip = mne.fit_dipole(evoked, COV, BEM, TRANS)[0]
        mri = apply_trans(head_mri, dip.pos)
        best = int(np.argmax(dip.gof))
        # The white-matter vertex nearest to the best dipole, in MRI surface RAS
        nearest = []
        for hemi in (0, 1):
            d = np.linalg.norm(white[hemi] - mri[best], axis=1)
            nearest.append((float(d.min()), hemi, int(d.argmin())))
        dist, hemi, vertex = min(nearest)
        volume = {aseg: dip.to_volume_labels(TRANS, subject="sample", subjects_dir=SUBJECTS, aseg=aseg)[best] for aseg in ("aparc+aseg", "aparc.a2009s+aseg")}
        conditions[key] = {
            "comment": condition,
            "nave": int(evoked.nave),
            "channels": len(evoked.ch_names) - len([b for b in evoked.info["bads"] if b in evoked.ch_names]),
            "times_ms": numbers(dip.times * 1000.0),
            "pos_head_mm": [numbers(p * 1000.0) for p in dip.pos],
            "pos_mri_mm": [numbers(p * 1000.0) for p in mri],
            "ori": [numbers(o) for o in dip.ori],
            "amplitude_nam": numbers(dip.amplitude * 1e9),
            "gof": numbers(dip.gof),
            "khi2": numbers(dip.khi2),
            "nfree": [int(n) for n in dip.nfree],
            "conf_vol_mm3": numbers(dip.conf["vol"] * 1e9),
            "best": {
                "index": best,
                "time_ms": number(dip.times[best] * 1000.0),
                "gof": number(dip.gof[best]),
                "pos_mri_mm": numbers(mri[best] * 1000.0),
                "inner_skull_mm": number(np.linalg.norm(inner_skull - mri[best], axis=1).min() * 1000.0),
                "nearest_white": {"hemi": hemi, "vertex": vertex, "distance_mm": number(dist * 1000.0), "label": labels[hemi][vertex]},
                "volume_labels": volume,
            },
        }
        print(condition, "best", dip.times[best] * 1000.0, "ms gof", dip.gof[best], "mri", mri[best] * 1000.0, conditions[key]["best"]["nearest_white"], volume)

    from mne.inverse_sparse.mxne_inverse import _split_gof

    subsets = {}
    fitted = {}
    for key, (condition, channels, tmin, tmax) in SUBSETS.items():
        evoked = subset_evoked(condition, channels)
        good = [c for c in evoked.ch_names if c not in evoked.info["bads"]]
        dip = mne.fit_dipole(evoked.copy().crop(tmin, tmax), COV, BEM, TRANS)[0]
        best = int(np.argmax(dip.gof))
        mri, nearest = place(dip.pos[best], head_mri, white, labels)
        fitted[key] = dip[best]
        subsets[key] = {
            "comment": condition, "channels": channels, "tmin": tmin, "tmax": tmax, "n_channels": len(good),
            "times_ms": numbers(dip.times * 1000.0),
            "pos_head_mm": [numbers(p * 1000.0) for p in dip.pos],
            "ori": [numbers(o) for o in dip.ori],
            "amplitude_nam": numbers(dip.amplitude * 1e9),
            "gof": numbers(dip.gof),
            "best": {"index": best, "time_ms": number(dip.times[best] * 1000.0), "gof": number(dip.gof[best]),
                     "pos_mri_mm": numbers(mri * 1000.0), "nearest_white": nearest},
        }
        print(key, len(good), "channels, best", dip.times[best] * 1000.0, "ms gof", dip.gof[best], "mri", mri * 1000.0, nearest)

    condition, keys, tmin, tmax = REFIT
    evoked = mne.read_evokeds(AVE, condition=condition, baseline=(None, 0)).pick("meg").crop(tmin, tmax)
    gains, data, alone = [], None, []
    for key in keys:
        dip = fitted[key]
        fixed, gain, data = fixed_fit(evoked, dip.pos[0], dip.ori[0])
        gains.append(gain)
        alone.append({"amplitude_nam": numbers(fixed.data[0] * 1e9), "gof": numbers(fixed.data[1])})
    gain = np.array(gains).T
    x = np.linalg.lstsq(gain, data, rcond=None)[0]
    residual = data - gain @ x
    total = 100.0 * (1.0 - (residual * residual).sum(0) / (data * data).sum(0))
    share = _split_gof(data, x, gain)
    peaks = []
    for k, key in enumerate(keys):
        peak = int(np.argmax(np.abs(x[k])))
        mri, nearest = place(fitted[key].pos[0], head_mri, white, labels)
        peaks.append({"from": key, "pos_head_mm": numbers(fitted[key].pos[0] * 1000.0), "ori": numbers(fitted[key].ori[0]),
                      "peak_time_ms": number(evoked.times[peak] * 1000.0), "peak_amplitude_nam": number(x[k, peak] * 1e9),
                      "pos_mri_mm": numbers(mri * 1000.0), "nearest_white": nearest})
        print("refit", key, "peak", evoked.times[peak] * 1000.0, "ms", x[k, peak] * 1e9, "nAm", nearest)
    refit = {
        "comment": condition, "tmin": tmin, "tmax": tmax, "times_ms": numbers(evoked.times * 1000.0),
        "dipoles": peaks,
        "amplitude_nam": [numbers(row * 1e9) for row in x],
        "gof": [numbers(row) for row in share],
        "total_gof": numbers(total),
        "explained_percent": number(100.0 * (1.0 - (residual * residual).sum() / (data * data).sum())),
        "alone": alone,
    }
    print("refit explained", refit["explained_percent"], "% , total gof max", total.max())

    oracle = {"mne_version": mne.__version__, "numpy_version": np.__version__, "tmin": TMIN, "tmax": TMAX, "conditions": conditions,
              "subsets": subsets, "refit": refit}
    (HERE / "dipole_oracle.json").write_text(json.dumps(oracle) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
