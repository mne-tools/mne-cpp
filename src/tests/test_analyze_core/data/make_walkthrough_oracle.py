#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of the whole cookbook walk-through of MNE Analyze, from the subject's anatomy to the movie
(src/tests/workflows/mne-analyze/cookbook-walkthrough.scenario.json, TASK 16 A6, T23.4).

Every step uses what the steps before it computed, as a beginner following the MNE cookbook
(doc/documentation/cookbook.rst) and the tutorials "Head model and forward computation", "Using an automated approach
to coregistration" and "Source localization with MNE, dSPM, sLORETA, and eLORETA" does it on the MNE sample data:

- anatomy: mne.setup_source_space("sample", "oct6", add_dist="patch"); mne.make_bem_model("sample", ico=4,
  conductivity=(0.3,)) for MEG and (0.3, 0.006, 0.3) for MEG and EEG, each with mne.make_bem_solution; the dense head
  surface is surf/lh.seghead (mne make_scalp_surfaces);
- alignment: coreg = mne.coreg.Coregistration(info, "sample", fiducials="estimated"); coreg.fit_fiducials();
  coreg.fit_icp(n_iterations=6, nasion_weight=2.0); coreg.omit_head_shape_points(distance=5.0 / 1000);
  coreg.fit_icp(n_iterations=20, nasion_weight=10.0) - the tutorial verbatim; coreg.trans is the -trans.fif;
- forward: mne.make_forward_solution(raw.info, coreg.trans, src, bem (three layers), meg=True, eeg=True, mindist=5.0);
- covariance and evoked response as the tutorial "Source localization with MNE, dSPM, sLORETA, and eLORETA":
  epochs = mne.Epochs(raw, events, dict(aud_l=1), tmin=-0.2, tmax=0.5, proj=True, picks=("meg", "eog"),
  baseline=(None, 0), reject=dict(grad=4000e-13, mag=4e-12, eog=150e-6)) of sample_audvis_filt-0-40_raw.fif;
  mne.compute_covariance(epochs, tmax=0.0, method=["shrunk", "empirical"], rank=None) (the chosen estimator, not
  regularised again); evoked = epochs.average().pick("meg");
- inverse: mne.minimum_norm.make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8);
- estimates: apply_inverse(evoked, inv, 1 / 9, method, pick_ori=None) for dSPM, sLORETA, eLORETA and MNE;
- labels: extract_label_time_course of the dSPM with pick_ori="normal" for four aparc labels in four modes;
- morph: mne.compute_source_morph(inv["src"], "sample", "fsaverage", spacing=5, smooth=None).apply(stc) of the dSPM.

walkthrough_oracle.json holds what the scenario compares: per source space hemisphere the sources, the triangles of
the sources and the SHA-256 of the source vertex numbers; per BEM the unknowns and the Frobenius norm of the
solution; the head's vertices; per coregistration stage the head -> MRI transform, its rotation (degrees) and
translation (mm), the iterations, the distances of the points to the scalp and where the digitized fiducials land in
the MRI, and the final fit against sample_audvis_raw-trans.fif (the angle between them, the translation and how far
the points move); the forward solution's channels, sources and the Frobenius norm of its MEG and its EEG gain; the
covariance's epochs, nfree and the mean of its diagonal per channel type; the operator's channels, sources and five
largest singular values; per estimate the peak (largest |value| from 0 s: time, sample, hemisphere, vertex, aparc
label, value, position in MRI surface RAS in mm) and the largest source of each hemisphere at that time; per label and
mode the peak of its time course from 0 s; the morphed estimate's peak on fsaverage.

Run from this directory with the pinned reference environment (scripts/parity/reference_lock.json) and the MNE
sample data in resources/data/MNE-sample-data: python make_walkthrough_oracle.py
"""

import hashlib
import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.io.constants import FIFF
from mne.label import _read_annot
from mne.minimum_norm import apply_inverse, make_inverse_operator
from mne.transforms import _angle_between_quats, apply_trans, rot_to_quat

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent
SAMPLE = Path(__file__).resolve().parents[4] / "resources" / "data" / "MNE-sample-data"
SUBJECTS = SAMPLE / "subjects"
MEG_DIR = SAMPLE / "MEG" / "sample"
LAMBDA2 = 1.0 / 3.0**2
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)
METHODS = ["dSPM", "sLORETA", "eLORETA", "MNE"]
LABELS = ["superiortemporal-lh", "transversetemporal-lh", "superiortemporal-rh", "transversetemporal-rh"]
MODES = ["mean", "mean_flip", "pca_flip", "max"]


def number(v, digits=9):
    return float(f"{float(v):.{digits}g}")


def numbers(a, digits=9):
    return [number(v, digits) for v in np.ravel(a)]


def sha(values):
    return hashlib.sha256(np.ascontiguousarray(np.asarray(values, dtype="<i4")).tobytes()).hexdigest()


def aparc_names(subject):
    out = []
    for hemi in ("lh", "rh"):
        annot, ctab, names = _read_annot(SUBJECTS / f"{subject}/label/{hemi}.aparc.annot")
        ids = {int(ctab[i, 4]): names[i].decode() for i in range(len(names))}
        out.append([ids.get(int(a), "unknown") for a in annot])
    return out


def stats_mm(distances):
    d = np.asarray(distances) * 1000.0
    return {"n": int(d.size), "mean": number(d.mean()), "median": number(np.median(d)), "max": number(d.max())}


def coreg_stage(coreg, iterations=None):
    t = coreg.trans["trans"]
    landing = {name: numbers(apply_trans(t, coreg._dig_dict[name])[0] * 1000.0) for name in ("lpa", "nasion", "rpa")}
    out = {
        "head_mri_t": [numbers(row) for row in t],
        "rotation_deg": numbers(np.rad2deg(coreg._rotation)),
        "translation_mm": numbers(np.asarray(coreg._translation) * 1000.0),
        "distances_mm": stats_mm(coreg.compute_dig_mri_distances()),
        "fiducials_in_mri_mm": landing,
    }
    if iterations is not None:
        out["iterations"] = int(iterations)
    return out


def fit_icp(coreg, n_iterations, nasion_weight):
    done = []
    coreg.fit_icp(n_iterations=n_iterations, nasion_weight=nasion_weight, callback=lambda i, n: done.append(i))
    return len(done)


def bem_oracle(model, solution):
    sol = np.asarray(solution["solution"], dtype=np.float64)
    return {"surfaces": len(model), "unknowns": int(sol.shape[0]), "solution_norm": number(np.linalg.norm(sol))}


def estimate_oracle(stc, inv, labels):
    first = int(np.searchsorted(stc.times, 0.0))
    magnitude = np.abs(stc.data[:, first:])
    row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
    col += first
    nlh = len(stc.vertices[0])
    hemi = 0 if row < nlh else 1
    vertex = int(stc.vertices[hemi][row - (0 if hemi == 0 else nlh)])
    head_to_mri = mne.transforms.invert_transform(inv["mri_head_t"])
    assert int(inv["src"][hemi]["coord_frame"]) == FIFF.FIFFV_COORD_HEAD
    position = apply_trans(head_to_mri, inv["src"][hemi]["rr"][vertex]) * 1000.0
    per_hemi = []
    for h in (0, 1):
        rows = range(0, nlh) if h == 0 else range(nlh, stc.data.shape[0])
        best = max(rows, key=lambda r: abs(stc.data[r, col]))
        v = int(stc.vertices[h][best - (0 if h == 0 else nlh)])
        per_hemi.append({"hemi": "lh" if h == 0 else "rh", "vertex": v, "label": labels[h][v], "value": number(stc.data[best, col])})
    return {
        "peak": {
            "hemisphere": "lh" if hemi == 0 else "rh",
            "vertex": vertex,
            "label": labels[hemi][vertex],
            "value": number(stc.data[row, col]),
            "time": number(stc.times[col]),
            "sample": int(col),
            "position_mm": numbers(position),
        },
        "hemispheres": per_hemi,
    }


def main():
    labels = aparc_names("sample")
    oracle = {"mne_version": mne.__version__, "subject": "sample"}

    # Anatomy
    src = mne.setup_source_space("sample", "oct6", add_dist="patch", subjects_dir=SUBJECTS)
    oracle["source_space"] = {
        "hemispheres": [
            {"hemi": "lh" if i == 0 else "rh", "vertices": int(s["np"]), "sources": int(s["nuse"]), "triangles": int(s["nuse_tri"]),
             "patches": len(s["pinfo"]), "vertno_sha256": sha(s["vertno"])}
            for i, s in enumerate(src)
        ]
    }
    model1 = mne.make_bem_model("sample", ico=4, conductivity=(0.3,), subjects_dir=SUBJECTS)
    bem1 = mne.make_bem_solution(model1)
    model3 = mne.make_bem_model("sample", ico=4, conductivity=(0.3, 0.006, 0.3), subjects_dir=SUBJECTS)
    bem3 = mne.make_bem_solution(model3)
    oracle["bem_single"] = bem_oracle(model1, bem1)
    oracle["bem_three"] = bem_oracle(model3, bem3)
    seghead, _ = mne.read_surface(SUBJECTS / "sample" / "surf" / "lh.seghead")
    oracle["head"] = {"vertices": int(len(seghead))}
    print("anatomy:", oracle["source_space"], oracle["bem_single"], oracle["bem_three"], oracle["head"])

    # Alignment, as the tutorial "Using an automated approach to coregistration"
    info = mne.io.read_info(MEG_DIR / "sample_audvis_raw.fif")
    coreg = mne.coreg.Coregistration(info, "sample", SUBJECTS, fiducials="estimated")
    dig = coreg._dig_dict
    stages = {"start": coreg_stage(coreg)}
    coreg.fit_fiducials()
    stages["fit_fiducials"] = coreg_stage(coreg)
    stages["fit_icp"] = coreg_stage(coreg, fit_icp(coreg, 6, 2.0))
    coreg.omit_head_shape_points(distance=5.0 / 1000)
    stages["omit"] = coreg_stage(coreg)
    stages["refit_icp"] = coreg_stage(coreg, fit_icp(coreg, 20, 10.0))
    oracle["coreg"] = {
        "points": {"hsp": int(len(dig["hsp"])), "eeg": int(len(dig["dig_ch_pos_location"])), "hpi": int(len(dig["hpi"]))},
        "omitted": int(np.sum(~coreg._extra_points_filter)) if coreg._extra_points_filter is not None else 0,
        "scalp_vertices": int(len(coreg._bem_high_res["rr"])),
        "mri_fiducials_mm": {name: numbers(coreg.fiducials.dig[i]["r"] * 1000.0) for i, name in enumerate(("lpa", "nasion", "rpa"))},
        "stages": stages,
    }
    trans = coreg.trans
    # The fit against the transform shipped with the sample data: the angle between them, how far the origin moves and
    # how far the digitized points move from one to the other
    shipped = mne.read_trans(MEG_DIR / "sample_audvis_raw-trans.fif")
    head_points = np.vstack([dig["hsp"], dig["dig_ch_pos_location"], dig["hpi"]])
    shift = np.linalg.norm(apply_trans(trans["trans"], head_points) - apply_trans(shipped["trans"], head_points), axis=1) * 1000.0
    oracle["coreg"]["shipped"] = {
        "angle_deg": number(np.rad2deg(_angle_between_quats(rot_to_quat(trans["trans"][:3, :3]), rot_to_quat(shipped["trans"][:3, :3])))),
        "translation_mm": number(np.linalg.norm(trans["trans"][:3, 3] - shipped["trans"][:3, 3]) * 1000.0),
        "point_shift_mm": {"mean": number(shift.mean()), "max": number(shift.max())},
    }
    print("coreg:", stages["refit_icp"], oracle["coreg"]["shipped"])

    # Forward with the computed source space, three-layer BEM and transform
    fwd = mne.make_forward_solution(info, trans, src, bem3, meg=True, eeg=True, mindist=5.0)
    types = np.array(fwd["info"].get_channel_types())
    gain = fwd["sol"]["data"]
    oracle["forward"] = {
        "channels": {"meg": int(np.isin(types, ["mag", "grad"]).sum()), "eeg": int((types == "eeg").sum())},
        "sources": [int(s["nuse"]) for s in fwd["src"]],
        "omitted": [int(a["nuse"] - b["nuse"]) for a, b in zip(src, fwd["src"])],
        "gain_norm": {"meg": number(np.linalg.norm(gain[np.isin(types, ["mag", "grad"])])), "eeg": number(np.linalg.norm(gain[types == "eeg"]))},
    }
    print("forward:", oracle["forward"])

    # Covariance and evoked response of the left-ear tones as the tutorial
    raw = mne.io.read_raw_fif(MEG_DIR / "sample_audvis_filt-0-40_raw.fif", preload=True)
    events = mne.find_events(raw, stim_channel="STI 014")
    raw.info["bads"] = ["MEG 2443", "EEG 053"]
    epochs = mne.Epochs(raw, events, dict(aud_l=1), -0.2, 0.5, proj=True, picks=("meg", "eog"), baseline=(None, 0), reject=REJECT, preload=True)
    covs = mne.compute_covariance(epochs, tmax=0.0, method=["shrunk", "empirical"], rank=None, return_estimators=True)
    cov = covs[0]
    cov_types = np.array([mne.channel_type(epochs.info, epochs.ch_names.index(name)) for name in cov.ch_names])
    diag = np.diag(cov.data)
    oracle["covariance"] = {
        "epochs": len(epochs),
        "channels": len(cov.ch_names),
        "nfree": int(cov["nfree"]),
        "method": cov["method"],
        "loglik": number(cov["loglik"]),
        "estimators": [{"method": c["method"], "loglik": number(c["loglik"])} for c in covs],
        "diagonal_mean": {kind: number(diag[cov_types == kind].mean()) for kind in ("grad", "mag")},
    }
    print("covariance:", oracle["covariance"])
    evoked = epochs.average().pick("meg")
    oracle["evoked"] = {"nave": int(evoked.nave), "channels": len(evoked.ch_names), "comment": evoked.comment, "samples": len(evoked.times)}
    print("evoked:", oracle["evoked"])

    # Inverse operator and estimates of the response to the left-ear tones
    inv = make_inverse_operator(evoked.info, fwd, cov, loose=0.2, depth=0.8)
    sing = np.sort(inv["sing"])[::-1]
    oracle["inverse"] = {"channels": int(inv["eigen_fields"]["ncol"]), "sources": int(inv["nsource"]), "singular_values": numbers(sing[:5])}
    print("inverse:", oracle["inverse"])
    oracle["estimates"] = {}
    for method in METHODS:
        stc = apply_inverse(evoked, inv, LAMBDA2, method, pick_ori=None)
        oracle["estimates"][method] = estimate_oracle(stc, inv, labels)
        print(method, oracle["estimates"][method])

    # Label time courses of the signed dSPM
    stc_normal = apply_inverse(evoked, inv, LAMBDA2, "dSPM", pick_ori="normal")
    aparc = {label.name: label for label in mne.read_labels_from_annot("sample", parc="aparc", subjects_dir=SUBJECTS)}
    first = int(np.searchsorted(stc_normal.times, 0.0))
    courses = []
    for name in LABELS:
        for mode in MODES:
            tc = mne.extract_label_time_course(stc_normal, [aparc[name]], inv["src"], mode=mode)[0]
            at = first + int(np.abs(tc[first:]).argmax())
            courses.append({"label": name, "mode": mode, "peak_sample": at, "peak_time": number(stc_normal.times[at]), "peak_value": number(tc[at])})
    oracle["labels"] = {"names": LABELS, "modes": MODES, "courses": courses}

    # The dSPM morphed to fsaverage
    stc = apply_inverse(evoked, inv, LAMBDA2, "dSPM", pick_ori=None)
    morph = mne.compute_source_morph(inv["src"], subject_from="sample", subject_to="fsaverage", subjects_dir=SUBJECTS, spacing=5, smooth=None)
    morphed = morph.apply(stc)
    fs_labels = aparc_names("fsaverage")
    magnitude = np.abs(morphed.data[:, first:])
    row, col = np.unravel_index(int(magnitude.argmax()), magnitude.shape)
    col += first
    nlh = len(morphed.vertices[0])
    hemi = 0 if row < nlh else 1
    vertex = int(morphed.vertices[hemi][row - (0 if hemi == 0 else nlh)])
    white = mne.read_surface(SUBJECTS / "fsaverage" / "surf" / ("lh.white" if hemi == 0 else "rh.white"))[0]
    oracle["morph"] = {
        "peak": {
            "hemisphere": "lh" if hemi == 0 else "rh",
            "vertex": vertex,
            "label": fs_labels[hemi][vertex],
            "value": number(morphed.data[row, col]),
            "time": number(morphed.times[col]),
            "sample": int(col),
            "position_mm": numbers(white[vertex]),
        }
    }
    print("morph:", oracle["morph"])

    (HERE / "walkthrough_oracle.json").write_text(json.dumps(oracle, indent=1) + "\n", encoding="utf-8")
    print("wrote", HERE / "walkthrough_oracle.json")


if __name__ == "__main__":
    main()
