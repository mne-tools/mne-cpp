#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of editing, annotating, SSP and interpolation on the MNE sample data
(test_dsp_preprocessing_python).

The data are the first 30 s of sample_audvis_raw.fif (60 s for the SSP projectors), PICKS the channels whose data
are compared. preprocessing_oracle.json holds

raw
    first_samp, n_times, sfreq, the bad channels and the measurement date;
channel_types
    raw.get_channel_types() of every channel;
pick
    the channel names of raw.pick(...) by types and by names, raw.pick_types(...) and raw.pick_channels(...);
crop
    raw.crop(tmin, tmax) and with include_tmax=False: first_samp, n_times and the data of PICKS;
rename, set_channel_types, drop, reorder, rescale, add_channels, append, set_meas_date
    raw.rename_channels, raw.set_channel_types (kind, unit, unit multiplier, coil type and type of every channel
    changed), raw.drop_channels, raw.reorder_channels, raw.rescale, raw.add_channels, raw.append (with its
    boundary annotations) and raw.set_meas_date;
crop_by_annotations
    the first_samp and n_times of every crop of raw.crop_by_annotations() of ANNOTATIONS;
annotate_nan, annotate_break
    mne.preprocessing.annotate_nan of PICKS with NaN spans and mne.preprocessing.annotate_break on events with a
    gap and on ANNOTATIONS;
ssp
    mne.preprocessing.compute_proj_ecg(raw, n_grad=1, n_mag=1, n_eeg=1, reject=None) and
    compute_proj_eog(raw, n_grad=1, n_mag=1, n_eeg=1, reject=None) as the SSP tutorial: the events and the new
    projectors (description, channels, vector);
proj_ops, create_epochs, set_annotations, load_bad_channels, head_pos
    raw.add_proj and raw.del_proj of the ECG projectors; create_ecg_epochs and create_eog_epochs (their events and
    epochs); raw.set_annotations (clipped to the recording); raw.load_bad_channels of bads.txt and, with force, of
    bads_force.txt (written here); mne.chpi.write_head_pos (head_pos.pos, written here), read_head_pos and
    head_pos_to_trans_rot_t;
lof
    mne.preprocessing.find_bad_channels_lof(raw, picks=..., return_scores=True) of the EEG, the magnetometers and
    the gradiometers (default n_neighbors=20, threshold=1.5), and of the EEG with n_neighbors=5, threshold=1.2;
fix_stim_artifact
    mne.preprocessing.fix_stim_artifact of PICKS at the events of STI 014 with event_id 1, tmin=-0.005,
    tmax=0.02 in the modes linear, window and constant (baseline=(-0.05, -0.01));
muscle
    mne.preprocessing.annotate_muscle_zscore(raw, ch_type=..., threshold=3, min_length_good=0.2) for the
    automatic choice and for the gradiometers and the EEG (raw.pick(ch_type) keeps the bad MEG 2443 and
    EEG 053): the annotations and every STRIDE-th score;
movement
    head positions every 0.25 s over the 30 s with a turn and a shift (MOVEMENT_POS): compute_average_dev_head_t
    without and with a BAD_ annotation, and annotate_movement with rotation_velocity_limit=20,
    translation_velocity_limit=0.04, mean_distance_limit=0.02 against the average and the info dev_head_t: the
    annotations and the displacement of the HPI coils (info["hpi_results"][-1]["dig_points"]);
interpolate_bads
    raw.interpolate_bads() of the EEG channels with the bad EEG 053, and with EEG 010 bad too: the spherical
    spline matrix (mne.channels.interpolation._make_interpolation_matrix about the head-shape origin), the
    interpolated channels and the bad channels left.

Onsets are in seconds from the first sample. Of the data, per row: the sum, the sum of squares and every STRIDE-th
sample.

Run from this directory with the pinned reference environment and the MNE sample data in
resources/data/MNE-sample-data: python make_preprocessing_oracle.py
"""

import json
import sys
from pathlib import Path

import numpy as np

import mne
from mne.channels.interpolation import _make_interpolation_matrix
from mne.chpi import head_pos_to_trans_rot_t, read_head_pos, write_head_pos
from mne.preprocessing import (
    annotate_break,
    annotate_movement,
    annotate_muscle_zscore,
    annotate_nan,
    compute_average_dev_head_t,
    compute_proj_ecg,
    compute_proj_eog,
    create_ecg_epochs,
    create_eog_epochs,
    find_bad_channels_lof,
    fix_stim_artifact,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SAMPLE = HERE.parents[3] / "resources" / "data" / "MNE-sample-data"
RAW = SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif"
OUT = HERE / "preprocessing_oracle.json"
BADS = HERE / "bads.txt"
BADS_FORCE = HERE / "bads_force.txt"
HEAD_POS = HERE / "head_pos.pos"
PICKS = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EOG 061"]
STRIDE = 97
ANNOTATIONS = {"onset": [1.0, 4.5, 12.25], "duration": [0.5, 2.0, 1.0], "description": ["BAD_a", "good", "BAD_b"]}


def num(value) -> float:
    return float(f"{float(value):.15g}")


def values(vector) -> list:
    return [num(v) for v in np.ravel(vector)]


def stats(data) -> dict:
    data = np.atleast_2d(data)
    return {
        "shape": list(data.shape),
        "sum": values(np.nansum(data, axis=1)),
        "sum_squares": values(np.nansum(data ** 2, axis=1)),
        "traces": [values(row[::STRIDE]) for row in data],
    }


def annotations(annot, raw) -> dict:
    """Onsets from the first sample."""
    onsets = annot.onset - (raw.first_time if annot.orig_time is not None else 0.0)
    return {"onset": values(onsets), "duration": values(annot.duration), "description": list(annot.description),
            "ch_names": [list(names) for names in annot.ch_names]}


def channels(raw, names) -> dict:
    out = {}
    for name in names:
        ch = raw.info["chs"][raw.ch_names.index(name)]
        out[name] = {"kind": int(ch["kind"]), "unit": int(ch["unit"]), "unit_mul": int(ch["unit_mul"]),
                     "coil_type": int(ch["coil_type"]), "type": raw.get_channel_types(picks=[name])[0]}
    return out


def projectors(projs) -> list:
    return [{"desc": p["desc"], "col_names": list(p["data"]["col_names"]), "data": values(p["data"]["data"][0])}
            for p in projs]


def movement_pos(raw) -> np.ndarray:
    """Head positions every 0.25 s: a slow drift, a turn about z from 10 s to 11 s and a shift of 1 cm at 20 s."""
    times = np.arange(0.0, 30.0, 0.25)
    angle = np.deg2rad(0.2 * times + 30.0 * np.clip(times - 10.0, 0.0, 1.0))
    quats = np.zeros((len(times), 3))
    quats[:, 0] = 0.01 * np.sin(0.3 * times)
    quats[:, 2] = np.sin(angle / 2.0)
    trans = np.array([0.002, -0.004, 0.041]) + np.outer(times, [1e-5, 2e-5, -1e-5])
    trans[times >= 20.0] += [0.01, 0.0, 0.0]
    gof = np.full(len(times), 0.99)
    return np.column_stack([times + raw.first_time, quats, trans, gof, np.full(len(times), 1e-3),
                            np.zeros(len(times))])


def movement(raw) -> dict:
    pos = movement_pos(raw)
    coils = sorted(raw.info["hpi_results"][-1]["dig_points"], key=lambda d: d["ident"])
    out = {"pos": [values(row) for row in pos], "coils": [values(d["r"]) for d in coils],
           "dev_head_t": values(raw.info["dev_head_t"]["trans"])}
    out["average"] = values(compute_average_dev_head_t(raw, pos)["trans"])
    annotated = raw.copy()
    annotated.set_annotations(mne.Annotations(onset=[raw.first_time + 9.0], duration=[4.0], description=["BAD_move"],
                                              orig_time=raw.info["meas_date"]))
    out["bad_annotation"] = {"onset": 9.0, "duration": 4.0}
    out["average_bad"] = values(compute_average_dev_head_t(annotated, pos)["trans"])
    for key, use in (("annotate_average", "average"), ("annotate_info", "info")):
        annot, disp = annotate_movement(raw, pos, rotation_velocity_limit=20.0, translation_velocity_limit=0.04,
                                        mean_distance_limit=0.02, use_dev_head_trans=use)
        out[key] = {"annotations": annotations(annot, raw), "displacement": [values(row) for row in disp]}
    return out


def main() -> None:
    full = mne.io.read_raw_fif(RAW, verbose="error")
    raw = full.copy().crop(tmax=30).load_data()
    meas = raw.info["meas_date"]
    oracle = {
        "mne": mne.__version__,
        "raw": {"first_samp": int(raw.first_samp), "n_times": int(raw.n_times), "sfreq": raw.info["sfreq"],
                "bads": raw.info["bads"], "meas_date": [int(meas.timestamp()), int(meas.microsecond)]},
        "picks": PICKS,
        "stride": STRIDE,
        "channel_types": raw.get_channel_types(),
        "pick": {
            "eeg_eog": raw.copy().pick(["eeg", "eog"]).ch_names,
            "names": raw.copy().pick(["EEG 003", "MEG 0111"]).ch_names,
            "meg": raw.copy().pick("meg").ch_names,
            "data": raw.copy().pick("data").ch_names,
            "types_grad": raw.copy().pick_types(meg="grad").ch_names,
            "types_mag_eog": raw.copy().pick_types(meg="mag", eog=True).ch_names,
            "channels": raw.copy().pick_channels(["EEG 003", "MEG 0111", "MEG 2443"], ordered=True).ch_names,
        },
    }
    crops = {}
    for key, include_tmax in (("include", True), ("exclude", False)):
        cropped = raw.copy().crop(tmin=2.5, tmax=7.5, include_tmax=include_tmax)
        crops[key] = {"first_samp": int(cropped.first_samp), "n_times": int(cropped.n_times),
                      "data": stats(cropped.get_data(picks=PICKS))}
    oracle["crop"] = crops

    # rename_channels of MNE-Python (1.11 to 1.13) renames in the projectors that copies share, so it gets a recording of its own
    renamed = mne.io.read_raw_fif(RAW, verbose="error").crop(tmax=30).load_data()
    renamed.rename_channels({"MEG 0111": "M0111", "MEG 2443": "BAD2443", "EEG 001": "Fp1"})
    oracle["rename"] = {"ch_names": renamed.ch_names, "bads": renamed.info["bads"],
                        "proj_col_names": [list(p["data"]["col_names"]) for p in renamed.info["projs"]]}
    mapping = {"EEG 001": "eog", "EOG 061": "misc", "EEG 002": "emg", "STI 001": "stim", "EEG 003": "seeg",
               "EEG 004": "ecg", "MISC 201": "resp"}
    mapping = {k: v for k, v in mapping.items() if k in raw.ch_names}
    typed = raw.copy().set_channel_types(mapping, on_unit_change="ignore")
    oracle["set_channel_types"] = {"mapping": mapping, "channels": channels(typed, list(mapping))}
    dropped = raw.copy().drop_channels(["EEG 053", "STI 001", "MEG 0111"])
    oracle["drop"] = {"ch_names": dropped.ch_names, "bads": dropped.info["bads"]}
    order = ["EOG 061", "EEG 003", "EEG 001", "MEG 0113"]
    reordered = raw.copy().reorder_channels(order)
    oracle["reorder"] = {"order": order, "ch_names": reordered.ch_names, "data": stats(reordered.get_data())}
    scalings = {"eeg": 2.0, "eog": 0.5, "grad": 1.5}
    oracle["rescale"] = {"scalings": scalings, "data": stats(raw.copy().pick(PICKS).rescale(scalings).get_data())}
    added = raw.copy().pick(["MEG 0111", "MEG 0112"]).add_channels([raw.copy().pick(["EEG 001", "EOG 061"])])
    oracle["add_channels"] = {"ch_names": added.ch_names, "data": stats(added.get_data())}
    first = raw.copy().crop(0, 5)
    first.append(raw.copy().crop(10, 15))
    oracle["append"] = {"first_samp": int(first.first_samp), "n_times": int(first.n_times),
                        "annotations": annotations(first.annotations, first),
                        "data": stats(first.get_data(picks=PICKS))}
    dated = raw.copy().set_meas_date((1577836800, 123456))
    oracle["set_meas_date"] = {"meas_date": [int(dated.info["meas_date"].timestamp()),
                                             int(dated.info["meas_date"].microsecond)]}

    annotated = raw.copy()
    annotated.set_annotations(mne.Annotations(onset=np.array(ANNOTATIONS["onset"]) + raw.first_time,
                                              duration=ANNOTATIONS["duration"],
                                              description=ANNOTATIONS["description"], orig_time=meas))
    # The onsets as the recording keeps them (relative to the measurement date, in microseconds)
    oracle["annotations"] = {"onset": values(annotated.annotations.onset - raw.first_time),
                             "duration": values(annotated.annotations.duration),
                             "description": list(annotated.annotations.description)}
    oracle["crop_by_annotations"] = [{"first_samp": int(c.first_samp), "n_times": int(c.n_times)}
                                     for c in annotated.crop_by_annotations()]

    nan_raw = raw.copy().pick(PICKS)
    nan_raw._data[1, 100:250] = np.nan
    nan_raw._data[3, -40:] = np.nan
    nan_raw._data[0, 0:10] = np.nan
    nan_raw._data[0, 500:501] = np.nan
    oracle["annotate_nan"] = annotations(annotate_nan(nan_raw), nan_raw)

    events = mne.find_events(raw, stim_channel="STI 014", verbose="error")
    times = (events[:, 0] - raw.first_samp) / raw.info["sfreq"]
    gap = events[(times < 8.0) | (times > 22.0)]
    oracle["annotate_break"] = {
        "events": gap.tolist(),
        "events_breaks": annotations(annotate_break(raw, events=gap, min_break_duration=5.0, t_start_after_previous=1.0,
                                                    t_stop_before_next=1.0, verbose="error"), raw),
        "annotation_breaks": annotations(annotate_break(annotated, min_break_duration=3.0, t_start_after_previous=0.5,
                                                        t_stop_before_next=0.5, verbose="error"), annotated),
    }

    long = full.copy().crop(tmax=60).load_data()
    ssp = {"first_samp": int(long.first_samp), "n_times": int(long.n_times), "n_projs": len(long.info["projs"])}
    ecg_projs, ecg_events = compute_proj_ecg(long, n_grad=1, n_mag=1, n_eeg=1, reject=None, verbose="error")
    eog_projs, eog_events = compute_proj_eog(long, n_grad=1, n_mag=1, n_eeg=1, reject=None, verbose="error")
    ssp["ecg"] = {"events": ecg_events[:, 0].tolist(), "projs": projectors(ecg_projs[len(long.info["projs"]):])}
    ssp["eog"] = {"events": eog_events[:, 0].tolist(), "projs": projectors(eog_projs[len(long.info["projs"]):])}
    oracle["ssp"] = ssp

    # raw.add_proj and raw.del_proj with the ECG projectors
    projected = mne.io.read_raw_fif(RAW, verbose="error").crop(tmax=30).load_data()
    new_projs = ecg_projs[len(long.info["projs"]):]
    steps = {}
    projected.add_proj(new_projs)
    steps["add"] = [p["desc"] for p in projected.info["projs"]]
    projected.add_proj(new_projs)
    steps["add_again"] = [p["desc"] for p in projected.info["projs"]]
    projected.del_proj(0)
    steps["del_0"] = [p["desc"] for p in projected.info["projs"]]
    projected.add_proj(new_projs[:1], remove_existing=True)
    steps["remove_existing"] = [p["desc"] for p in projected.info["projs"]]
    projected.del_proj("all")
    steps["del_all"] = [p["desc"] for p in projected.info["projs"]]
    oracle["proj_ops"] = steps

    # create_ecg_epochs and create_eog_epochs (60 s): the events and the epochs of PICKS
    epochs = {}
    for kind, create in (("ecg", create_ecg_epochs), ("eog", create_eog_epochs)):
        made = create(long, verbose="error")
        data = made.get_data(picks=PICKS)
        epochs[kind] = {"events": (made.events[:, 0] - long.first_samp).tolist(), "n_times": int(data.shape[2]),
                        "data": stats(np.transpose(data, (1, 0, 2)).reshape(len(PICKS), -1))}
    oracle["create_epochs"] = epochs

    # raw.set_annotations: one inside, one over the end (clipped), one after it (dropped)
    kept = raw.copy()
    kept.set_annotations(mne.Annotations(onset=np.array([2.0, 28.0, 45.0]) + raw.first_time, duration=[1.0, 5.0, 1.0],
                                         description=["inside", "over_end", "after"], orig_time=meas), verbose="error")
    oracle["set_annotations"] = annotations(kept.annotations, kept)

    # raw.load_bad_channels(bad_file) and with force=True
    BADS.write_text("MEG 2443\nEEG 053\nEEG 010\n")
    BADS_FORCE.write_text("MEG 2443\nEEG 999\n\nEEG 010\n")
    loaded = raw.copy()
    loaded.load_bad_channels(BADS)
    forced = raw.copy()
    forced.load_bad_channels(BADS_FORCE, force=True)
    oracle["load_bad_channels"] = {"bads": loaded.info["bads"], "forced": forced.info["bads"]}

    # mne.chpi.write_head_pos, read_head_pos and head_pos_to_trans_rot_t of three positions
    pos = np.array([[42.956, 0.0123, -0.0456, 0.0789, 0.00321, -0.00654, 0.0398, 0.995, 0.0012, 0.0005],
                    [43.956, -0.0201, 0.0302, -0.0103, 0.00311, -0.00664, 0.0401, 0.993, 0.0011, 0.0021],
                    [44.956, 0.0301, 0.0102, 0.0203, 0.00301, -0.00674, 0.0405, 0.991, 0.0013, 0.0007]])
    write_head_pos(HEAD_POS, pos)
    read = read_head_pos(HEAD_POS)
    trans, rot, t = head_pos_to_trans_rot_t(read)
    oracle["head_pos"] = {"read": [values(row) for row in read], "trans": [values(v) for v in trans],
                          "rot": [values(m) for m in rot], "t": values(t)}

    lof = {}
    for key, picks, kwargs in (("eeg", "eeg", {}), ("mag", "mag", {}), ("grad", "grad", {}),
                               ("eeg_k5", "eeg", {"n_neighbors": 5, "threshold": 1.2})):
        bads, scores = find_bad_channels_lof(raw, picks=picks, return_scores=True, verbose="error", **kwargs)
        lof[key] = {"picks": picks, "n_neighbors": kwargs.get("n_neighbors", 20),
                    "threshold": kwargs.get("threshold", 1.5), "bads": bads, "scores": values(scores)}
    oracle["lof"] = lof

    stim_events = mne.find_events(raw, stim_channel="STI 014", verbose="error")
    fixed = {"events": [values(row) for row in stim_events], "event_id": 1, "tmin": -0.005, "tmax": 0.02,
             "baseline": [-0.05, -0.01]}
    for mode in ("linear", "window", "constant"):
        repaired = raw.copy().pick(PICKS)
        baseline = tuple(fixed["baseline"]) if mode == "constant" else None
        fix_stim_artifact(repaired, events=stim_events, event_id=1, tmin=-0.005, tmax=0.02, mode=mode,
                          baseline=baseline)
        fixed[mode] = stats(repaired.get_data())
    oracle["fix_stim_artifact"] = fixed

    muscle = {}
    for key, ch_type in (("auto", None), ("grad", "grad"), ("eeg", "eeg")):
        annot, scores = annotate_muscle_zscore(raw, ch_type=ch_type, threshold=3.0, min_length_good=0.2,
                                               verbose="error")
        muscle[key] = {"ch_type": ch_type or "", "annotations": annotations(annot, raw),
                       "scores": values(scores[::STRIDE]), "n_scores": int(len(scores))}
    oracle["muscle"] = muscle

    oracle["movement"] = movement(raw)

    origin = mne.bem.fit_sphere_to_headshape(raw.info, units="m", verbose="error")[1]
    interp = {"origin": values(origin)}
    for key, bads in (("one", ["EEG 053"]), ("two", ["EEG 053", "EEG 010"])):
        eeg = raw.copy().pick("eeg")
        eeg.info["bads"] = bads
        picks = mne.pick_types(eeg.info, meg=False, eeg=True, exclude=[])
        pos = np.array([eeg.info["chs"][k]["loc"][:3] for k in picks])
        good = [eeg.ch_names[k] not in bads for k in picks]
        matrix = _make_interpolation_matrix(pos[good] - origin, pos[np.logical_not(good)] - origin)
        eeg.interpolate_bads(reset_bads=True, verbose="error")
        interp[key] = {"bads": bads, "matrix": [values(row) for row in matrix], "bads_left": eeg.info["bads"],
                       "data": stats(eeg.get_data(picks=bads))}
    oracle["interpolate_bads"] = interp

    OUT.write_text(json.dumps(oracle, separators=(",", ":")) + "\n")
    print("ecg events", len(ecg_events), "eog events", len(eog_events), [p["desc"] for p in ssp["ecg"]["projs"]])
    print(f"wrote {OUT.name}: {OUT.stat().st_size} bytes")


if __name__ == "__main__":
    main()
