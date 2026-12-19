#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Check the files MNE Anonymize writes with MNE-Python.
"""Check the files MNE Anonymize writes with MNE-Python.

Runs the built ``mne_anonymize`` (the command line of MNE Anonymize, which runs the command ``anonymize.run`` of its
window and of agents, so all three write the same bytes - ``test_anonymize_paths``) on test files with several
options, in a time zone with daylight saving time (the dates it writes are UTC dates whatever the zone), and reads
every output with MNE-Python:

* MNE-Python reads the anonymized file without an error, and its data, channels, digitizer points, projectors and
  annotations' onsets equal those of the input (MNE Anonymize changes no measurement);
* the identifying fields are gone: names, hospital ID, experimenter, description, the UTC offset, device serial and
  site, the helium info's file GUID and the MAC addresses of the file and measurement IDs;
* the dates are what the options say: 2000-01-01 01:01:00 UTC by default, a given date, or the input's shifted back by
  whole days with the time of day kept; the birthday likewise;
* brute mode clears the subject's sex, handedness, weight and height and the project's ID and name;
* where the conventions overlap, the result equals ``mne.io.anonymize_info`` (``Raw.anonymize(daysback=N)``): with
  ``--mdo N --sbo N --brute`` the measurement date, the birthday and the helium info's date are MNE-Python's.

Files: ``src/tests/test_mne_anonymize/data/phi_raw.fif`` (every piece of personal information MNE-Python stores, made
by ``make_anonymize_oracle.py``) and, when present, ``mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif`` and
``MNE-sample-data/MEG/sample/sample_audvis_raw.fif`` under ``resources/data``.

Usage
-----
    python3 scripts/parity/check_anonymize.py [--tool out/Release/bin/mne_anonymize] [--work build/parity-anonymize]
"""

from __future__ import annotations

import argparse
import datetime
import os
import subprocess
import sys
import warnings
from pathlib import Path

import numpy as np

import mne

ROOT = Path(__file__).resolve().parents[2]
UTC = datetime.timezone.utc
JULIAN_DAY_OF_ORDINAL_0 = 1721425
DEFAULT_TEXT = "mne_anonymize"


def candidates() -> list[Path]:
    files = [ROOT / "src" / "tests" / "test_mne_anonymize" / "data" / "phi_raw.fif",
             ROOT / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif",
             ROOT / "resources" / "data" / "MNE-sample-data" / "MEG" / "sample" / "sample_audvis_raw.fif"]
    return [f for f in files if f.exists()]


CASES = {
    "default": [],
    "dates": ["--md", "05042001", "--sb", "03021980"],
    "brute_his": ["--brute", "--his", "SUBJ-01", "--mne_environment"],
    "daysback": ["--mdo", "35", "--sbo", "35", "--brute"],
}


def read(path: Path) -> mne.io.Raw:
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        return mne.io.read_raw_fif(path, preload=True, verbose="error")


class Checker:
    def __init__(self) -> None:
        self.failures: list[str] = []
        self.checks = 0

    def check(self, ok: bool, what: str) -> None:
        self.checks += 1
        if not ok:
            self.failures.append(what)
            print(f"    FAIL {what}")


def machid_zero(fiff_id) -> bool:
    return fiff_id is None or not np.any(np.asarray(fiff_id["machid"]))


def check_case(c: Checker, name: str, source: Path, out: Path, args: list[str]) -> None:
    where = f"{source.name} [{name}]"
    try:
        raw_in, raw_out = read(source), read(out)
    except Exception as error:  # noqa: BLE001 - any error of MNE-Python fails the check
        c.check(False, f"{where}: MNE-Python cannot read the output: {error}")
        return
    info_in, info_out = raw_in.info, raw_out.info

    # No measurement changes
    c.check(np.array_equal(raw_in.get_data(), raw_out.get_data()), f"{where}: data equal")
    c.check(raw_in.ch_names == raw_out.ch_names, f"{where}: channel names equal")
    c.check(all(np.array_equal(a["loc"], b["loc"], equal_nan=True) for a, b in zip(info_in["chs"], info_out["chs"])), f"{where}: channel locations equal")
    dig_in, dig_out = info_in["dig"] or [], info_out["dig"] or []
    c.check(len(dig_in) == len(dig_out) and all(np.array_equal(a["r"], b["r"]) for a, b in zip(dig_in, dig_out)), f"{where}: digitizer points equal")
    c.check(len(info_in["projs"]) == len(info_out["projs"]), f"{where}: projectors kept")
    c.check(np.allclose(raw_in.annotations.onset, raw_out.annotations.onset), f"{where}: annotation onsets kept")

    # The identifying fields are gone
    subject_in = dict(info_in.get("subject_info") or {})
    subject_out = dict(info_out.get("subject_info") or {})
    his = args[args.index("--his") + 1] if "--his" in args else DEFAULT_TEXT
    for key, expected in (("first_name", DEFAULT_TEXT), ("middle_name", "mne"), ("last_name", DEFAULT_TEXT), ("his_id", his)):
        if key in subject_in:
            c.check(subject_out.get(key) == expected, f"{where}: subject {key} {subject_in[key]!r} -> {subject_out.get(key)!r}, expected {expected!r}")
    if "id" in subject_in:
        c.check(subject_out.get("id") == 0, f"{where}: subject id -> 0")
    if info_in["experimenter"]:
        c.check(info_out["experimenter"] == DEFAULT_TEXT, f"{where}: experimenter replaced")
    if info_in["description"]:
        c.check(info_out["description"] == DEFAULT_TEXT, f"{where}: description replaced")
    # As MNE-Python's anonymize_info: the UTC offset, which tells where the measurement was made, is removed
    c.check(info_out.get("utc_offset") is None, f"{where}: UTC offset {info_in.get('utc_offset')!r} -> {info_out.get('utc_offset')!r}, expected None")
    device_in, device_out = info_in.get("device_info") or {}, info_out.get("device_info") or {}
    for key in ("serial", "site"):
        if key in device_in:
            c.check(device_out.get(key) == DEFAULT_TEXT, f"{where}: device {key} replaced")
    helium_in, helium_out = info_in.get("helium_info") or {}, info_out.get("helium_info") or {}
    if "orig_file_guid" in helium_in:
        c.check(helium_out.get("orig_file_guid") == DEFAULT_TEXT, f"{where}: helium file GUID replaced")
    c.check(machid_zero(info_out.get("meas_id")), f"{where}: MAC address of the measurement ID cleared")
    c.check(machid_zero(info_out.get("file_id")), f"{where}: MAC address of the file ID cleared")

    # The dates
    meas_in, meas_out = info_in["meas_date"], info_out["meas_date"]
    if "--mdo" in args:
        days = int(args[args.index("--mdo") + 1])
        expected = meas_in - datetime.timedelta(days=days)
    elif "--md" in args:
        text = args[args.index("--md") + 1]
        expected = datetime.datetime(int(text[4:]), int(text[2:4]), int(text[:2]), 1, 1, tzinfo=UTC)
    else:
        expected = datetime.datetime(2000, 1, 1, 1, 1, tzinfo=UTC)
    if meas_in is not None:
        c.check(meas_out == expected, f"{where}: measurement date {meas_in} -> {meas_out}, expected {expected}")
    if "birthday" in subject_in:
        if "--sbo" in args:
            birthday = subject_in["birthday"] - datetime.timedelta(days=int(args[args.index("--sbo") + 1]))
        elif "--sb" in args:
            text = args[args.index("--sb") + 1]
            birthday = datetime.date(int(text[4:]), int(text[2:4]), int(text[:2]))
        else:
            birthday = datetime.date(2000, 1, 1)
        c.check(subject_out.get("birthday") == birthday, f"{where}: birthday {subject_in['birthday']} -> {subject_out.get('birthday')}, expected {birthday}")

    # Brute mode
    if "--brute" in args:
        for key in ("sex", "hand", "weight", "height"):
            if key in subject_in:
                c.check(not subject_out.get(key), f"{where}: subject {key} cleared ({subject_out.get(key)!r})")
        if info_in["proj_id"] is not None:
            c.check(int(info_out["proj_id"] or 0) == 0, f"{where}: project ID cleared")
        if info_in["proj_name"]:
            c.check(info_out["proj_name"] == DEFAULT_TEXT, f"{where}: project name replaced")
    else:
        for key in ("sex", "weight", "height"):
            if key in subject_in:
                c.check(subject_out.get(key) == subject_in[key], f"{where}: subject {key} kept without brute mode")

    # Where the conventions overlap: MNE-Python's anonymize_info with the same days back
    if "--mdo" in args and "--sbo" in args and args[args.index("--mdo") + 1] == args[args.index("--sbo") + 1] and meas_in is not None:
        days = int(args[args.index("--mdo") + 1])
        reference = mne.io.anonymize_info(info_in.copy(), daysback=days, verbose="error")
        c.check(meas_out == reference["meas_date"], f"{where}: measurement date equals anonymize_info(daysback={days}): {meas_out} vs {reference['meas_date']}")
        subject_ref = reference.get("subject_info") or {}
        if "birthday" in subject_ref:
            c.check(subject_out.get("birthday") == subject_ref["birthday"], f"{where}: birthday equals anonymize_info")
        helium_ref = reference.get("helium_info") or {}
        if helium_ref.get("meas_date") is not None:
            c.check(helium_out.get("meas_date") == helium_ref["meas_date"], f"{where}: helium date equals anonymize_info: {helium_out.get('meas_date')} vs {helium_ref['meas_date']}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tool", type=Path, default=ROOT / "out" / "Release" / "bin" / "mne_anonymize")
    parser.add_argument("--work", type=Path, default=ROOT / "build" / "parity-anonymize")
    args = parser.parse_args()
    tool = args.tool if args.tool.exists() else args.tool.with_suffix(".exe")
    if not tool.exists():
        print(f"error: {args.tool} is not built", file=sys.stderr)
        return 2
    args.work.mkdir(parents=True, exist_ok=True)
    # In a time zone with daylight saving time: the dates written are UTC dates whatever the zone
    env = dict(os.environ, TZ="CET-1CEST,M3.5.0,M10.5.0/3")
    checker = Checker()
    files = candidates()
    print(f"MNE-Python {mne.__version__}, {tool}")
    for source in files:
        for name, options in CASES.items():
            out = args.work / f"{source.stem}_{name}.fif"
            run = subprocess.run([str(tool), "--in", str(source), "--out", str(out), "--silent", *options], env=env, capture_output=True, text=True)
            before = len(checker.failures)
            checker.check(run.returncode == 0 and out.exists(), f"{source.name} [{name}]: mne_anonymize {' '.join(options)} exits with 0 ({run.stderr.strip()[:200]})")
            if out.exists():
                check_case(checker, name, source, out, options)
            print(f"  {'ok  ' if len(checker.failures) == before else 'FAIL'} {source.name:<32} {name:<10} {' '.join(options)}")
    print(f"{checker.checks} checks on {len(files)} files, {len(checker.failures)} failed")
    return 1 if checker.failures else 0


if __name__ == "__main__":
    sys.exit(main())
