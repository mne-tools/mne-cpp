#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Compare what MNE Browse computes on the MNE sample data with MNE-Python (T21.1, D45).
"""Compare what MNE Browse computes on the MNE sample data with MNE-Python.

Starts ``mne_browse --headless --control --grant-agents``, drives it over the control channel with ``browse.*``
commands as an agent would (JSON-RPC over loopback TCP, the instance file of ``MNE_CPP_SETTINGS_DIR``), lets it write
its results and repeats every computation in MNE-Python on ``sample_audvis_raw.fif``:

events
    ``browse.events.find`` and ``-eve.fif`` against ``mne.find_events(raw)``: every event equal.
bad channels
    ``browse.bads.set``, the text file of ``browse.bads.save`` read by ``raw.load_bad_channels`` and the raw file of
    ``browse.raw.save`` read by ``mne.io.read_raw_fif``: the same bad channels; ``browse.bads.apply`` (confirmed) on a copy of the
    file: the bad channels in the file and its data unchanged.
filter
    ``browse.filter`` (1-40 Hz band-pass, notch at 60, 120 and 180 Hz) saved with 64-bit samples against
    ``raw.filter(1, 40).notch_filter([60, 120, 180])`` (FIR, firwin, Hamming, zero phase, MNE's automatic lengths);
    the samples the traces show (``browse.data``, filtered over a window with margins) against the same.
projectors
    The traces with the three projectors of the file on (``browse.data``) against ``raw.apply_proj()``, off against
    the raw data; ``browse.proj.compute`` against ``mne.compute_proj_raw(raw, n_grad=2, n_mag=2, n_eeg=2)`` (vectors up
    to their sign) and their operators; ``edit.undo`` takes them back.
annotations
    ``browse.annotations.save`` as -annot.fif, .txt and .csv read by ``mne.read_annotations`` and ``raw.set_annotations``,
    MNE-Python's files loaded by ``browse.annotations.load``, and the annotations of ``browse.raw.save``.
averages
    ``browse.average`` of the four conditions with MNE's standard epochs (tmin -0.2, tmax 0.5, baseline (None, 0),
    reject grad 4000e-13, mag 4e-12, eog 150e-6) against ``mne.Epochs(...)[condition].average()``: nave and the
    evoked data (stored as 32-bit floats in -ave.fif), drop logs, merged preferences and baseline validation;
    the pooled auditory condition and its peak channels and samples; rejection by BAD annotations.
covariance
    ``browse.covariance.epochs`` (tmax 0) against ``mne.compute_covariance(epochs, tmax=0, method="empirical")`` and
    ``browse.covariance.raw`` before and after filtering against ``mne.compute_raw_covariance(raw, method="empirical")``: channels, nfree and
    every value.

Every comparison prints the largest absolute difference and its ratio to the largest value; the script fails when
one exceeds its tolerance. It needs MNE-Python (any 1.13 environment) and the MNE sample data in
``resources/data/MNE-sample-data``.

Usage
-----
    python3 scripts/parity/check_browse_parity.py --bin out/Release/bin --work build/browse-parity
    python3 scripts/parity/check_browse_parity.py --bin out/Release/bin --work build/browse-parity --json report.json
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

import mne

REPO = Path(__file__).resolve().parents[2]
SAMPLE = REPO / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample"
RAW = SAMPLE / "sample_audvis_raw.fif"
CONDITIONS = {"auditory/left": 1, "auditory/right": 2, "visual/left": 3, "visual/right": 4}
REJECT = dict(grad=4000e-13, mag=4e-12, eog=150e-6)


class Browse:
    """mne_browse --headless --control, driven over its control channel as an operator."""

    def __init__(self, executable: Path, settings: Path):
        settings.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, MNE_CPP_SETTINGS_DIR=str(settings))
        self.log = open(settings / "mne_browse.log", "w")
        self.process = subprocess.Popen([str(executable), "--headless", "--control", "--grant-agents"], env=env, stdout=self.log,
                                        stderr=subprocess.STDOUT)
        instance = None
        deadline = time.time() + 120
        while instance is None and time.time() < deadline and self.process.poll() is None:
            for file in (settings / "instances").glob(f"*-{self.process.pid}.json"):
                instance = json.loads(file.read_text())
            time.sleep(0.1)
        if instance is None:
            raise RuntimeError("mne_browse --headless did not start; see " + str(settings / "mne_browse.log"))
        self.socket = socket.create_connection((instance["host"], instance["port"]))
        self.stream = self.socket.makefile("rwb")
        self.id = 0
        self.call("control.hello", {"token": instance["token"], "client": {"name": "check_browse_parity", "kind": "operator"}})

    def call(self, method: str, params: dict | None = None):
        self.id += 1
        message = {"jsonrpc": "2.0", "id": self.id, "method": method, "params": params or {}}
        self.stream.write((json.dumps(message) + "\n").encode())
        self.stream.flush()
        while True:
            line = self.stream.readline()
            if not line:
                raise RuntimeError(f"{method}: the connection closed")
            reply = json.loads(line)
            if reply.get("id") == self.id:
                if "error" in reply:
                    raise RuntimeError(f"{method}: {reply['error']}")
                return reply["result"]

    def quit(self):
        try:
            self.call("app.quit")
        except (RuntimeError, OSError):
            pass
        self.process.wait(timeout=60)
        self.log.close()


class Report:
    """The comparisons and whether each is within its tolerance."""

    def __init__(self):
        self.rows: list[dict] = []

    def compare(self, name: str, got: np.ndarray, want: np.ndarray, rtol: float):
        got = np.asarray(got, float)
        want = np.asarray(want, float)
        if got.shape != want.shape:
            self.rows.append(dict(name=name, ok=False, detail=f"shape {got.shape} != {want.shape}"))
            print(f"FAIL {name}: shape {got.shape} != {want.shape}")
            return
        diff = float(np.abs(got - want).max()) if got.size else 0.0
        scale = float(np.abs(want).max()) if want.size else 0.0
        self.difference(name, diff, scale, rtol)

    def compare_raw(self, name: str, got, want, rtol: float, picks=None):
        """Check every sample using the same global scale as compare, without simultaneous recording-sized arrays."""
        if got.ch_names != want.ch_names or (got.first_samp, got.last_samp) != (want.first_samp, want.last_samp):
            self.equal(name + " (channels and sample range)", (got.ch_names, got.first_samp, got.last_samp),
                       (want.ch_names, want.first_samp, want.last_samp))
            return
        diff = scale = 0.0
        for start in range(0, want.n_times, 4000):
            stop = min(start + 4000, want.n_times)
            reference = want.get_data(picks=picks, start=start, stop=stop)
            delta = got.get_data(picks=picks, start=start, stop=stop) - reference
            diff = float(np.maximum(diff, np.abs(delta).max()))
            scale = float(np.maximum(scale, np.abs(reference).max()))
        self.difference(name, diff, scale, rtol)

    def difference(self, name: str, diff: float, scale: float, rtol: float):
        relative = diff / scale if scale > 0 else diff
        ok = relative <= rtol
        self.rows.append(dict(name=name, ok=ok, max_abs=diff, max_value=scale, relative=relative, tolerance=rtol))
        print(f"{'ok  ' if ok else 'FAIL'} {name}: max |diff| {diff:.3e} of max {scale:.3e} (relative {relative:.2e}, tolerance {rtol:.0e})")

    def equal(self, name: str, got, want):
        ok = got == want
        self.rows.append(dict(name=name, ok=bool(ok), got=str(got), want=str(want)))
        print(f"{'ok  ' if ok else 'FAIL'} {name}: {shorten(got)}" + ("" if ok else f" != {shorten(want)}"))

    @property
    def ok(self) -> bool:
        return all(row["ok"] for row in self.rows)


def shorten(value, width: int = 100) -> str:
    text = str(value)
    if isinstance(value, list) and len(text) > width:
        text = f"{len(value)} items, {value[0]!r} ... {value[-1]!r}"
    return text


def data_of(result: dict) -> np.ndarray:
    return np.array(result["data"], float)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bin", type=Path, default=REPO / "out" / "Release" / "bin", help="the folder of mne_browse")
    parser.add_argument("--work", type=Path, default=REPO / "build" / "parity" / "browse", help="a folder for the files written")
    parser.add_argument("--json", type=Path, help="write the comparisons as JSON")
    args = parser.parse_args()
    if not RAW.exists():
        print(f"skip: {RAW} is not there")
        return 0
    executable = args.bin / ("mne_browse.exe" if os.name == "nt" else "mne_browse")
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)

    mne.set_log_level("WARNING")
    raw = mne.io.read_raw_fif(RAW)
    report = Report()
    browse = Browse(executable, work / "settings")
    try:
        info = browse.call("browse.open", {"file": str(RAW)})
        report.equal("channels", info["channels"], len(raw.ch_names))
        report.equal("first sample", info["first_sample"], raw.first_samp)

        # Events
        found = browse.call("browse.events.find", {"stim_channel": "STI 014"})
        browse.call("browse.events.save", {"file": str(work / "browse-eve.fif")})
        events = mne.find_events(raw, stim_channel="STI 014")
        got = mne.read_events(work / "browse-eve.fif")
        report.equal("events (count)", int(len(got)), int(len(events)))
        report.equal("events (all equal)", bool(np.array_equal(got, events)), True)
        report.equal("events (by id)", {int(k): int(v) for k, v in zip(*np.unique(got[:, 2], return_counts=True))},
                     {int(k): int(v) for k, v in zip(*np.unique(events[:, 2], return_counts=True))})
        del found

        # Bad channels: the text file and the raw file
        browse.call("browse.bads.set", {"channel": "MEG 0113", "bad": True})
        browse.call("browse.bads.save", {"file": str(work / "browse_bads.txt")})
        loaded = raw.copy().crop(0, 1)
        loaded.load_bad_channels(work / "browse_bads.txt")
        report.equal("bad channels (text file, raw.load_bad_channels)", sorted(loaded.info["bads"]), sorted(["MEG 2443", "EEG 053", "MEG 0113"]))
        browse.call("browse.raw.save", {"file": str(work / "browse_bads_raw.fif"), "filtered": False, "precision": "double"})
        saved = mne.io.read_raw_fif(work / "browse_bads_raw.fif")
        report.equal("bad channels (raw file)", sorted(saved.info["bads"]), sorted(["MEG 2443", "EEG 053", "MEG 0113"]))
        report.equal("projectors (raw file, inactive)", [(p["desc"], p["active"]) for p in saved.info["projs"]],
                     [(p["desc"], False) for p in raw.info["projs"]])
        report.compare_raw("raw data written unchanged", saved, raw, 1e-12)
        del saved
        browse.call("edit.undo")
        report.equal("edit.undo of browse.bads.set", browse.call("browse.info")["bads"], ["MEG 2443", "EEG 053"])

        # Bad channels applied to the file itself (a copy of it with annotations), as mne_mark_bad_channels: only after
        # confirmation, and only the list of bad channels changes
        copy = work / "sample_copy_raw.fif"
        annotations = mne.Annotations([10.0 + raw.first_time, 50.5 + raw.first_time], [2.0, 0.0], ["BAD_test", "eyes closed"],
                                      orig_time=raw.info["meas_date"])
        raw.copy().set_annotations(annotations).save(copy, overwrite=True, fmt="short" if raw.orig_format == "short" else "single")
        size = copy.stat().st_size
        browse.call("browse.open", {"file": str(copy), "discard": True})
        browse.call("browse.bads.set", {"channel": "EEG 001", "bad": True})
        try:
            browse.call("browse.bads.apply")
            report.equal("browse.bads.apply without confirm refused", False, True)
        except RuntimeError:
            report.equal("browse.bads.apply without confirm refused", True, True)
        browse.call("browse.bads.apply", {"confirm": True})
        applied = mne.io.read_raw_fif(copy)
        report.equal("bad channels (browse.bads.apply)", sorted(applied.info["bads"]), sorted(["MEG 2443", "EEG 053", "EEG 001"]))
        report.compare_raw("data of the file after browse.bads.apply", applied, raw, 1e-6)
        report.equal("annotations of the file after browse.bads.apply", (list(applied.annotations.description), list(applied.annotations.onset)),
                     (["BAD_test", "eyes closed"], list(raw.copy().set_annotations(annotations).annotations.onset)))
        report.equal("file size after browse.bads.apply (bytes more)", 0 <= copy.stat().st_size - size < 256, True)
        del applied
        browse.call("browse.open", {"file": str(RAW)})
        browse.call("browse.events.find", {"stim_channel": "STI 014"})
        os.remove(copy)

        # Annotations: files Browse writes read by MNE-Python, files MNE-Python writes read by Browse, and the raw file
        browse.call("browse.annotations.add", {"onset": 10.0, "duration": 2.0, "description": "BAD_test"})
        browse.call("browse.annotations.add", {"onset": 50.5, "duration": 0.0, "description": "eyes closed"})
        same = raw.copy().set_annotations(mne.Annotations([10.0, 50.5], [2.0, 0.0], ["BAD_test", "eyes closed"], orig_time=None)).annotations
        for name in ("browse-annot.fif", "browse.txt", "browse.csv"):
            browse.call("browse.annotations.save", {"file": str(work / name)})
            placed = raw.copy().set_annotations(mne.read_annotations(work / name)).annotations
            # raw.set_annotations crops in microseconds; FIFF holds 32-bit onsets
            report.compare(f"annotation onsets from the first sample ({name} read by mne.read_annotations, raw.set_annotations)",
                           placed.onset - raw.first_time, [10.0, 50.5], 1e-6 if name.endswith(".fif") else 1e-7)
            report.equal(f"annotation descriptions ({name})", list(placed.description), ["BAD_test", "eyes closed"])
            if not name.endswith(".fif"):
                same.save(work / f"mne-same{Path(name).suffix}", overwrite=True)
                report.equal(f"{name} byte for byte as raw.annotations.save writes it", (work / name).read_bytes() == (work / f"mne-same{Path(name).suffix}").read_bytes(), True)
        browse.call("browse.raw.save", {"file": str(work / "browse_annot_raw.fif"), "filtered": False})
        saved = mne.io.read_raw_fif(work / "browse_annot_raw.fif")
        report.compare("annotation onsets of the raw file (browse.raw.save)", saved.annotations.onset - saved.first_time, [10.0, 50.5], 1e-6)
        del saved
        theirs = raw.copy().set_annotations(mne.Annotations([12.25, 100.125], [1.5, 0.0], ["BAD_mne", "mne marker"], orig_time=None)).annotations
        for name in ("mne-annot.fif", "mne.txt", "mne.csv"):
            theirs.save(work / name, overwrite=True)
            browse.call("browse.annotations.load", {"file": str(work / name)})
            listed = browse.call("browse.annotations.list")["annotations"]
            want = raw.copy().set_annotations(mne.read_annotations(work / name)).annotations
            report.compare(f"annotation onsets ({name} written by MNE-Python, browse.annotations.load)", [a["onset"] for a in listed], want.onset - raw.first_time, 1e-9)
            report.equal(f"annotation descriptions ({name} loaded)", [a["description"] for a in listed], list(want.description))
        browse.call("edit.undo")
        browse.call("edit.undo")
        browse.call("edit.undo")
        browse.call("edit.undo")
        browse.call("edit.undo")

        # An inactive filter is not applied to the saved data
        browse.call("browse.filter", {"highpass": 1.0, "lowpass": 40.0, "notch": [60.0, 120.0, 180.0], "active": False})
        browse.call("browse.raw.save", {"file": str(work / "browse_off_raw.fif"), "precision": "double"})
        unfiltered = mne.io.read_raw_fif(work / "browse_off_raw.fif")
        report.compare_raw("data saved with an inactive filter (as recorded)", unfiltered, raw, 1e-12)
        report.equal("band saved with an inactive filter", (unfiltered.info["highpass"], unfiltered.info["lowpass"]), (raw.info["highpass"], raw.info["lowpass"]))
        del unfiltered

        # Filter: the saved data and the samples the traces show
        browse.call("browse.filter", {"highpass": 1.0, "lowpass": 40.0, "notch": [60.0, 120.0, 180.0], "active": True})
        response = browse.call("browse.filter.response")
        browse.call("browse.raw.save", {"file": str(work / "browse_filt_raw.fif"), "filtered": True, "precision": "double"})
        filtered = raw.copy().load_data().filter(1.0, 40.0).notch_filter([60.0, 120.0, 180.0])
        mine = mne.io.read_raw_fif(work / "browse_filt_raw.fif")
        for kind in ("grad", "mag", "eeg", "eog", "stim"):
            picks = mne.pick_types(raw.info, meg=kind if kind in ("grad", "mag") else False, eeg=kind == "eeg", eog=kind == "eog", stim=kind == "stim")
            report.compare_raw(f"filtered data ({kind}, 1-40 Hz, notch 60/120/180 Hz, {response['band']['taps']} taps)",
                               mine, filtered, 1e-9, picks=picks)
        del mine
        browse.call("browse.proj.all", {"on": False})
        start, duration = 100.0, 2.0
        names = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EEG 030", "EOG 061"]
        shown = data_of(browse.call("browse.data", {"start": start, "duration": duration, "channels": names}))
        first = int(round(start * raw.info["sfreq"]))
        want = filtered.get_data(picks=names, start=first, stop=first + shown.shape[1])
        report.compare("traces, filtered (browse.data)", shown, want, 1e-9)

        # The raw covariance reads filtered blocks without the active SSP projection, even across block boundaries.
        browse.call("browse.proj.all", {"on": True})
        browse.call("browse.covariance.raw", {"tstep": 0.2})
        browse.call("browse.covariance.save", {"file": str(work / "browse_filtered-cov.fif")})
        got = mne.read_cov(work / "browse_filtered-cov.fif")
        reference = mne.compute_raw_covariance(filtered, tstep=0.2, method="empirical")
        report.equal("filtered covariance (channels)", got.ch_names, reference.ch_names)
        report.equal("filtered covariance (nfree)", int(got["nfree"]), int(reference["nfree"]))
        report.compare("filtered covariance", got.data, reference.data, 1e-10)
        del filtered

        # Projectors: their effect on the traces
        browse.call("browse.filter", {"active": False})
        names = [raw.ch_names[k] for k in mne.pick_types(raw.info, meg=True, eeg=True, exclude=[])[::7]]
        shown = data_of(browse.call("browse.data", {"start": start, "duration": duration, "channels": names}))
        projected = raw.copy().apply_proj()
        want = projected.get_data(picks=names, start=first, stop=first + shown.shape[1])
        report.compare("traces with the 3 projectors of the file (raw.apply_proj)", shown, want, 1e-12)
        del projected, want
        browse.call("browse.proj.all", {"on": False})
        shown = data_of(browse.call("browse.data", {"start": start, "duration": duration, "channels": names}))
        report.compare("traces without projectors", shown, raw.get_data(picks=names, start=first, stop=first + shown.shape[1]), 1e-12)

        # Projectors computed from the data, as mne.compute_proj_raw
        before = len(browse.call("browse.proj.list")["projectors"])
        browse.call("browse.proj.compute", {"duration": 1.0, "n_grad": 2, "n_mag": 2, "n_eeg": 2})
        listed = browse.call("browse.proj.list")["projectors"]
        browse.call("browse.proj.save", {"file": str(work / "browse-proj.fif")})
        computed = [p for p in mne.read_proj(work / "browse-proj.fif")][before:]
        reference = mne.compute_proj_raw(raw, n_grad=2, n_mag=2, n_eeg=2)
        report.equal("computed projectors (names)", [p["desc"] for p in computed], [p["desc"] for p in reference])
        for got_proj, want_proj in zip(computed, reference):
            u = np.asarray(got_proj["data"]["data"][0])
            v = np.asarray(want_proj["data"]["data"][0])
            report.equal(f"projector {want_proj['desc']} (channels)", got_proj["data"]["col_names"], want_proj["data"]["col_names"])
            report.compare(f"projector {want_proj['desc']} (vector, sign aligned, 32-bit file)", np.sign(u @ v) * u, v, 1e-6)
        operators = [mne.proj.make_projector(group, raw.ch_names, bads=raw.info["bads"])[0] for group in (computed, reference)]
        report.compare("operator of the computed projectors", operators[0], operators[1], 1e-6)
        browse.call("edit.undo")
        report.equal("edit.undo of browse.proj.compute", len(browse.call("browse.proj.list")["projectors"]), before)
        del listed

        # Averages with MNE's standard epochs
        browse.call("browse.proj.all", {"on": True})
        browse.call("browse.average.parameters", {"tmin": -0.2, "tmax": 0.5, "baseline": True, "baseline_max": 0.0, "reject_grad": 4000.0,
                                                  "reject_mag": 4000.0, "reject_eog": 150.0, "proj": True})
        patched = browse.call("browse.average.parameters", {"tmin": -0.15, "reject_eeg": 100.0, "baseline_min": -0.1, "flat_eog": 30.0})
        patched["tmax"] = 0.4
        report.equal("partial updates retain limits and baseline", browse.call("browse.average.parameters", {"tmax": 0.4}), patched)
        for bounds in [(-1.0, 0.0), (0.1, 0.6), (0.2, 0.1), (0.0001, 0.0012)]:
            try:
                mne.Epochs(raw, events, CONDITIONS, tmin=-0.15, tmax=0.4, baseline=bounds, preload=True)
                rejected = False
            except ValueError:
                rejected = True
            try:
                browse.call("browse.average.parameters", dict(zip(("baseline_min", "baseline_max"), bounds)))
                refused = False
            except RuntimeError:
                refused = True
            report.equal(f"baseline {bounds} refused", refused, rejected)
        report.equal("invalid baselines leave parameters unchanged", browse.call("browse.average.list")["parameters"], patched)
        browse.call("browse.average.parameters", {"tmin": -0.2, "tmax": 0.5, "baseline_min": None, "reject_eeg": 0, "flat_eog": 0})
        listed = browse.call("browse.average")["averages"]
        report.equal("default stimulus conditions", [(a["name"], a["ids"]) for a in listed], [(name, [code]) for name, code in CONDITIONS.items()])
        browse.call("browse.average.save", {"file": str(work / "browse-ave.fif")})
        epochs = mne.Epochs(raw, events, CONDITIONS, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True)
        evokeds = {e.comment: e for e in mne.read_evokeds(work / "browse-ave.fif", proj=False)}
        for average in listed:
            reference = epochs[average["name"]].average()
            report.equal(f"nave {average['name']}", average["nave"], reference.nave)
            dropped = [(int(event[0]), list(log)) for event, log in zip(events, epochs.drop_log) if event[2] in average["ids"] and log]
            report.equal(f"drop_log {average['name']}", [(d["sample"], d["reasons"]) for d in average["drop_log"]], dropped)
            got = evokeds[average["name"]]
            report.equal(f"channels {average['name']}", got.ch_names, reference.ch_names)
            report.compare(f"evoked {average['name']} (32-bit -ave.fif)", got.data, reference.data, 1e-6)
            report.compare(f"band of {average['name']} (highpass, lowpass)", [got.info["highpass"], got.info["lowpass"]],
                           [reference.info["highpass"], reference.info["lowpass"]], 1e-7)
            report.compare(f"baseline of {average['name']}", list(got.baseline), list(reference.baseline), 1e-6)

        # Covariance of the epochs before the stimulus and of the raw data
        report.equal("default covariance ids", browse.call("browse.covariance.epochs")["event_ids"], list(CONDITIONS.values()))
        browse.call("browse.covariance.save", {"file": str(work / "browse_epochs-cov.fif")})
        reference = mne.compute_covariance(epochs, tmax=0.0, method="empirical")
        got = mne.read_cov(work / "browse_epochs-cov.fif")
        report.equal("covariance of epochs (channels)", got.ch_names, reference.ch_names)
        report.equal("covariance of epochs (nfree)", int(got["nfree"]), int(reference["nfree"]))
        report.compare("covariance of epochs", got.data, reference.data, 1e-10)
        browse.call("browse.covariance.raw", {"tstep": 0.2})
        browse.call("browse.covariance.save", {"file": str(work / "browse_raw-cov.fif")})
        reference = mne.compute_raw_covariance(raw, tstep=0.2, method="empirical")
        got = mne.read_cov(work / "browse_raw-cov.fif")
        report.equal("covariance of raw data (channels)", got.ch_names, reference.ch_names)
        report.equal("covariance of raw data (nfree)", int(got["nfree"]), int(reference["nfree"]))
        report.compare("covariance of raw data", got.data, reference.data, 1e-10)

        # Name two event ids alike in the editor: pool the epochs, not the two evokeds.
        browse.call("browse.average.conditions", {"conditions": [{"name": "auditory", "ids": [1, 2]}]})
        pooled = browse.call("browse.average")["averages"][0]
        browse.call("browse.average.save", {"file": str(work / "auditory-ave.fif")})
        got = mne.read_evokeds(work / "auditory-ave.fif", proj=False)[0]
        reference = epochs["auditory"].average()
        report.equal("pooled condition", (got.comment, pooled["ids"], got.nave), ("auditory", [1, 2], reference.nave))
        report.equal("pooled channels", got.ch_names, reference.ch_names)
        for kind in ("grad", "mag", "eeg"):
            report.compare(f"pooled {kind}", got.get_data(picks=kind), reference.get_data(picks=kind), 1e-6)
            report.equal(f"pooled {kind} peak (channel, sample)", got.get_peak(ch_type=kind, time_as_index=True)[:2],
                         reference.get_peak(ch_type=kind, time_as_index=True)[:2])
        report.equal("covariance follows chosen ids", browse.call("browse.covariance.epochs")["event_ids"], [1, 2])
        browse.call("browse.covariance.save", {"file": str(work / "auditory-cov.fif")})
        got = mne.read_cov(work / "auditory-cov.fif")
        reference = mne.compute_covariance(epochs["auditory"], tmax=0.0, method="empirical")
        report.equal("auditory covariance nfree", int(got["nfree"]), int(reference["nfree"]))
        report.compare("auditory covariance", got.data, reference.data, 1e-10)

        # A BAD annotation drops the epochs that overlap it (reject_by_annotation)
        browse.call("browse.annotations.add", {"onset": 50.0, "duration": 12.5, "description": "BAD_parity"})
        listed = browse.call("browse.average", {"conditions": [{"name": "auditory/left", "id": 1}]})["averages"]
        annotated = raw.copy().set_annotations(mne.Annotations([50.0], [12.5], ["BAD_parity"], orig_time=None))
        reference = mne.Epochs(annotated, events, {"auditory/left": 1}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True).average()
        report.equal("nave auditory/left with a BAD annotation", listed[0]["nave"], reference.nave)
        browse.call("edit.undo")  # average
        browse.call("edit.undo")  # annotation
        del annotated, epochs

        # Averages of filtered data carry the band of the filter, as raw.filter sets it
        browse.call("browse.filter", {"highpass": 1.0, "lowpass": 40.0, "notch": [], "active": True})
        browse.call("browse.average", {"conditions": [{"name": "auditory/left", "id": 1}]})
        browse.call("browse.average.save", {"file": str(work / "browse_filt-ave.fif")})
        got = mne.read_evokeds(work / "browse_filt-ave.fif", proj=False)[0]
        reference = mne.Epochs(raw.copy().load_data().filter(1.0, 40.0), events, {"auditory/left": 1}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT,
                               preload=True).average()
        report.compare("band of the filtered average (highpass, lowpass)", [got.info["highpass"], got.info["lowpass"]], [1.0, 40.0], 1e-7)
        report.compare("filtered evoked auditory/left (32-bit -ave.fif)", got.data, reference.data, 1e-6)
        report.equal("filtered evoked sample range", (got.first, got.last), (reference.first, reference.last))
        for kind in ("grad", "mag", "eeg"):
            report.equal(f"filtered {kind} peak (channel, sample)", got.get_peak(ch_type=kind, time_as_index=True)[:2],
                         reference.get_peak(ch_type=kind, time_as_index=True)[:2])
    finally:
        browse.quit()

    if args.json:
        args.json.write_text(json.dumps(report.rows, indent=2) + "\n")
    print(("all " if report.ok else "NOT all ") + f"{len(report.rows)} comparisons agree with MNE-Python {mne.__version__}")
    return 0 if report.ok else 1


if __name__ == "__main__":
    sys.exit(main())
