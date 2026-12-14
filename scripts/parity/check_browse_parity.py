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
    ``browse.raw.save`` read by ``mne.io.read_raw_fif``: the same bad channels; ``browse.bads.apply`` on a copy of the
    file: the bad channels in the file and its data unchanged.
filter
    ``browse.filter`` (1-40 Hz band-pass, notch at 60, 120 and 180 Hz) saved with 64-bit samples against
    ``raw.filter(1, 40).notch_filter([60, 120, 180])`` (FIR, firwin, Hamming, zero phase, MNE's automatic lengths);
    the samples the traces show (``browse.data``, filtered over a window with margins) against the same.
projectors
    The traces with the three projectors of the file on (``browse.data``) against ``raw.apply_proj()``, off against
    the raw data; ``browse.proj.compute`` against ``mne.compute_proj_raw(raw, n_grad=2, n_mag=2, n_eeg=2)`` (vectors up
    to their sign) and their operators; ``edit.undo`` takes them back.
averages
    ``browse.average`` of the four conditions with MNE's standard epochs (tmin -0.2, tmax 0.5, baseline (None, 0),
    reject grad 4000e-13, mag 4e-12, eog 150e-6) against ``mne.Epochs(...)[condition].average()``: nave and the
    evoked data (stored as 32-bit floats in -ave.fif); with a BAD annotation the dropped epochs of
    ``reject_by_annotation``.
covariance
    ``browse.covariance.epochs`` (tmax 0) against ``mne.compute_covariance(epochs, tmax=0, method="empirical")`` and
    ``browse.covariance.raw`` against ``mne.compute_raw_covariance(raw, method="empirical")``: channels, nfree and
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
    raw = mne.io.read_raw_fif(RAW, preload=True)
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
        saved = mne.io.read_raw_fif(work / "browse_bads_raw.fif", preload=True)
        report.equal("bad channels (raw file)", sorted(saved.info["bads"]), sorted(["MEG 2443", "EEG 053", "MEG 0113"]))
        report.equal("projectors (raw file, inactive)", [(p["desc"], p["active"]) for p in saved.info["projs"]],
                     [(p["desc"], False) for p in raw.info["projs"]])
        report.compare("raw data written unchanged", saved.get_data(), raw.get_data(), 1e-12)
        del saved
        browse.call("edit.undo")
        report.equal("edit.undo of browse.bads.set", browse.call("browse.info")["bads"], ["MEG 2443", "EEG 053"])

        # Bad channels applied to the file itself (a copy of it)
        copy = work / "sample_copy_raw.fif"
        shutil.copyfile(RAW, copy)
        browse.call("browse.open", {"file": str(copy)})
        browse.call("browse.bads.set", {"channel": "EEG 001", "bad": True})
        browse.call("browse.bads.apply")
        applied = mne.io.read_raw_fif(copy, preload=True)
        report.equal("bad channels (browse.bads.apply)", sorted(applied.info["bads"]), sorted(["MEG 2443", "EEG 053", "EEG 001"]))
        report.compare("data of the file after browse.bads.apply", applied.get_data(), raw.get_data(), 1e-6)
        del applied
        browse.call("browse.open", {"file": str(RAW)})
        browse.call("browse.events.find", {"stim_channel": "STI 014"})
        os.remove(copy)

        # Filter: the saved data and the samples the traces show
        browse.call("browse.filter", {"highpass": 1.0, "lowpass": 40.0, "notch": [60.0, 120.0, 180.0], "active": True})
        response = browse.call("browse.filter.response")
        browse.call("browse.raw.save", {"file": str(work / "browse_filt_raw.fif"), "filtered": True, "precision": "double"})
        filtered = raw.copy().filter(1.0, 40.0).notch_filter([60.0, 120.0, 180.0])
        mine = mne.io.read_raw_fif(work / "browse_filt_raw.fif", preload=True)
        for kind in ("grad", "mag", "eeg", "eog", "stim"):
            picks = mne.pick_types(raw.info, meg=kind if kind in ("grad", "mag") else False, eeg=kind == "eeg", eog=kind == "eog", stim=kind == "stim")
            report.compare(f"filtered data ({kind}, 1-40 Hz, notch 60/120/180 Hz, {response['taps']} taps)", mine.get_data(picks=picks),
                           filtered.get_data(picks=picks), 1e-9)
        del mine
        browse.call("browse.proj.all", {"on": False})
        start, duration = 100.0, 2.0
        names = ["MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "EEG 030", "EOG 061"]
        shown = data_of(browse.call("browse.data", {"start": start, "duration": duration, "channels": names}))
        first = int(round(start * raw.info["sfreq"]))
        want = filtered.get_data(picks=names, start=first, stop=first + shown.shape[1])
        report.compare("traces, filtered (browse.data)", shown, want, 1e-9)

        # Projectors: their effect on the traces
        browse.call("browse.filter", {"active": False})
        browse.call("browse.proj.all", {"on": True})
        names = [raw.ch_names[k] for k in mne.pick_types(raw.info, meg=True, eeg=True, exclude=[])[::7]]
        shown = data_of(browse.call("browse.data", {"start": start, "duration": duration, "channels": names}))
        projected = raw.copy().apply_proj()
        want = projected.get_data(picks=names, start=first, stop=first + shown.shape[1])
        report.compare("traces with the 3 projectors of the file (raw.apply_proj)", shown, want, 1e-12)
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
        listed = browse.call("browse.average", {"conditions": [{"name": name, "id": id} for name, id in CONDITIONS.items()]})["averages"]
        browse.call("browse.average.save", {"file": str(work / "browse-ave.fif")})
        epochs = mne.Epochs(raw, events, CONDITIONS, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True)
        evokeds = {e.comment: e for e in mne.read_evokeds(work / "browse-ave.fif", proj=False)}
        for average in listed:
            reference = epochs[average["name"]].average()
            report.equal(f"nave {average['name']}", average["nave"], reference.nave)
            got = evokeds[average["name"]]
            report.equal(f"channels {average['name']}", got.ch_names, reference.ch_names)
            report.compare(f"evoked {average['name']} (32-bit -ave.fif)", got.data, reference.data, 1e-6)

        # Covariance of the epochs before the stimulus and of the raw data
        browse.call("browse.covariance.epochs", {"event_ids": list(CONDITIONS.values()), "tmax": 0.0})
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

        # A BAD annotation drops the epochs that overlap it (reject_by_annotation)
        browse.call("browse.annotations.add", {"onset": 50.0, "duration": 12.5, "description": "BAD_parity"})
        listed = browse.call("browse.average", {"conditions": [{"name": "auditory/left", "id": 1}]})["averages"]
        annotated = raw.copy().set_annotations(mne.Annotations([50.0], [12.5], ["BAD_parity"], orig_time=None))
        reference = mne.Epochs(annotated, events, {"auditory/left": 1}, tmin=-0.2, tmax=0.5, baseline=(None, 0), reject=REJECT, preload=True).average()
        report.equal("nave auditory/left with a BAD annotation", listed[0]["nave"], reference.nave)
        browse.call("edit.undo")
    finally:
        browse.quit()

    if args.json:
        args.json.write_text(json.dumps(report.rows, indent=2) + "\n")
    print(("all " if report.ok else "NOT all ") + f"{len(report.rows)} comparisons agree with MNE-Python {mne.__version__}")
    return 0 if report.ok else 1


if __name__ == "__main__":
    sys.exit(main())
