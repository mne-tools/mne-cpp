#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Check the files MNE Anonymize writes, field by field, against MNE-Python's anonymize_info.
"""Check the files MNE Anonymize writes, field by field, against MNE-Python's ``anonymize_info``.

Runs the built ``mne_anonymize`` (the command line of MNE Anonymize, which runs the command ``anonymize.run`` of its
window and of agents, so all three write the same bytes - ``test_anonymize_paths``) on copies of FIFF files of the
MNE sample data, MNE-CPP's test data and MNE-testing-data, with several options and in two time zones, and checks:

* the bytes written are the same in Central European and in New York time;
* MNE-Python reads every output, and its ``Info`` equals - every field, compared with ``mne.utils.object_diff`` - the
  ``Info`` of the input after ``mne.io.anonymize_info`` with the same options (``daysback``, ``keep_his``); the
  differences that remain are listed and must be among the known ones below;
* no text MNE-Python's ``anonymize_info`` removes (names, hospital ID, experimenter, description, project name,
  device serial and site, helium GUID, UTC offset) nor the MNE environment is left anywhere in the bytes written;
* raw data, annotations and digitizer points are unchanged (annotations as ``Raw.anonymize()`` moves them);
* a forward solution keeps the FreeSurfer subject of its source spaces (``compute_source_morph`` works);
* a split recording written by ``Raw.save(split_size=...)`` is anonymized as a whole: the anonymized parts, alone in
  another folder, are read as the recording; no part, also one anonymized alone, keeps the folder MNE-Python's
  ``Raw.save`` writes into the reference to the previous part;
* a file with MRI data is refused without ``--allow_mri``, invalid dates with exit code 2.

Known differences (MNE Anonymize is right, MNE-Python is not, or MNE-Python adds what the file does not hold):

* ``description``/``experimenter``: MNE-Python sets them even when the file has none; MNE Anonymize adds no tag;
* ``hpi_meas[*].block_id``/``parent_id`` and the cross-talk compensation's ``block_id``/``date`` of MaxFilter:
  MNE-Python's ``anonymize_info`` leaves their dates and MAC addresses, MNE Anonymize shifts them and clears the MAC
  address as for every other ID;
* IDs that, shifted with the measurement date, leave the dates FIFF holds (an empty room recording dated 1970 with
  IDs of 2016): MNE-Python refuses the file, MNE Anonymize writes them as MNE's placeholder of an unknown date.

Usage
-----
    python3 scripts/parity/check_anonymize.py [--tool out/Release/bin/mne_anonymize] [--work build/parity-anonymize]
                                              [--quick] [--json report.json]
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import warnings
from pathlib import Path

import numpy as np

import mne
from mne.utils import object_diff

ROOT = Path(__file__).resolve().parents[2]
UTC = datetime.timezone.utc
DEFAULT_TEXT = "mne_anonymize"
ZONES = ("CET-1CEST,M3.5.0,M10.5.0/3", "EST5EDT,M3.2.0,M11.1.0")
TESTING = Path(os.environ.get("MNE_TESTING_DATA", Path.home() / "mne_data" / "MNE-testing-data"))
SAMPLE = ROOT / "resources" / "data" / "MNE-sample-data"

# Files with measurement info, read with mne.io.read_info
INFO_FILES = [
    ROOT / "src" / "tests" / "test_mne_anonymize" / "data" / "phi_raw.fif",
    ROOT / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif",
    SAMPLE / "MEG" / "sample" / "sample_audvis_raw.fif",
    SAMPLE / "MEG" / "sample" / "sample_audvis-ave.fif",
    TESTING / "SSS" / "test_move_anon_raw.fif",
    TESTING / "SSS" / "sample_audvis_trunc_raw_sss.fif",
    TESTING / "SSS" / "TRIUX" / "triux_bmlhus_erm_raw.fif",
    TESTING / "SSS" / "chpi5_raw.fif",
    TESTING / "misc" / "sample_invalid_birthday_raw.fif",
    TESTING / "misc" / "test_elekta-ave.fif",
    TESTING / "misc" / "neuromag122_test_file-raw.fif",
    TESTING / "CTF" / "testdata_ctf_short.ds_raw.fif",
    TESTING / "montage" / "bv_dig_raw.fif",
    TESTING / "montage" / "egi_dig_raw.fif",
    TESTING / "OPM" / "opm-evoked-ave.fif",
]
QUICK = {"phi_raw.fif", "sample_audvis_trunc_raw.fif", "test_move_anon_raw.fif", "triux_bmlhus_erm_raw.fif"}

# The options of mne_anonymize and the arguments of anonymize_info they correspond to
CASES = {
    "default": ([], {}),
    "daysback": (["--mdo", "140"], {"daysback": 140}),
    "date": (["--md", "2010-05-06"], {"date": datetime.date(2010, 5, 6)}),
    "keep_his": (["--mdo", "35", "--keep_his", "all"], {"daysback": 35, "keep_his": True}),
}

KNOWN = [
    (r"^\['(description|experimenter)'\] type mismatch \(<class 'NoneType'>, <class 'str'>\)$", "MNE-Python adds a description and experimenter the file has not"),
    (r"^\['hpi_meas'\]\[\d+\]\['(block_id|parent_id)'\]", "MNE-Python's anonymize_info leaves the HPI measurement IDs (MNE-Python bug)"),
    (r"\['(cross_talk|sss_ctc)'\]\['(block_id|date)'\]", "MNE-Python's anonymize_info leaves the ID (date, MAC address) of MaxFilter's cross-talk compensation (MNE-Python bug)"),
]


def read_info(path: Path):
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        return mne.io.read_info(path, verbose="error")


def reference_info(info, options: dict, refused: list | None = None):
    """@return ``info`` anonymized by MNE-Python as mne_anonymize is asked to.

    MNE-Python refuses a file whose IDs, shifted with the measurement date, leave the dates FIFF holds (e.g. an empty
    room recording dated 1970-01-01 with IDs of 2016); mne_anonymize writes such an ID as MNE's placeholder of an
    unknown date. The reference then is MNE-Python's with those IDs set to the placeholder first.
    """
    try:
        return _reference_info(info, options)
    except RuntimeError:
        if refused is not None:
            refused.append(True)
        info = info.copy()
        if info["meas_date"] is not None:
            target = datetime.datetime(2000, 1, 1, tzinfo=UTC) if "daysback" not in options else info["meas_date"] - datetime.timedelta(days=options["daysback"])
            if "date" in options:
                target = datetime.datetime.combine(options["date"], datetime.time(), UTC)
            delta = info["meas_date"] - target
            for key in ("file_id", "meas_id"):
                value = info.get(key)
                if value is not None and (value["secs"], value["usecs"]) != (0, 2**31 - 1):
                    shifted = datetime.datetime.fromtimestamp(0, UTC) + datetime.timedelta(seconds=int(value["secs"]), microseconds=int(value["usecs"])) - delta
                    if not -(2**31) <= int(shifted.timestamp() // 1) < 2**31:
                        value["secs"], value["usecs"] = 0, 2**31 - 1
        return _reference_info(info, options)


def _reference_info(info, options: dict):
    info = info.copy()
    keep = options.get("keep_his", False)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        if "date" in options:
            # Another day than 2000-01-01: the default, then every date moved by whole days
            mne.io.anonymize_info(info, keep_his=keep, verbose="error")
            if info["meas_date"] is not None:
                days = (options["date"] - datetime.date(2000, 1, 1)).days
                mne.io.anonymize_info(info, daysback=-days, keep_his=True, verbose="error")
        else:
            mne.io.anonymize_info(info, daysback=options.get("daysback"), keep_his=keep, verbose="error")
    return info


def phi_texts(info) -> list[str]:
    """@return The texts of ``info`` that anonymize_info removes and must not be left in the output."""
    texts = [info.get("experimenter"), info.get("description"), info.get("proj_name"), info.get("utc_offset")]
    subject = info.get("subject_info") or {}
    texts += [subject.get(k) for k in ("first_name", "middle_name", "last_name", "his_id")]
    texts += [(info.get("device_info") or {}).get(k) for k in ("serial", "site")]
    texts.append((info.get("helium_info") or {}).get("orig_file_guid"))
    # What anonymize_info writes itself
    return [t for t in texts if isinstance(t, str) and t and t not in (DEFAULT_TEXT, "0", "Anonymized using a time shift to preserve age at acquisition")]


def field_count(data: bytes, text: str) -> int:
    """@return How many tags of ``data`` hold exactly ``text`` (type FIFFT_STRING, the size of the text)."""
    encoded = text.encode()
    header = re.escape(b"\x00\x00\x00\x0a" + len(encoded).to_bytes(4, "big"))
    return len(re.findall(b"(?s)" + header + b".{4}" + re.escape(encoded), data))


class Checker:
    def __init__(self) -> None:
        self.failures: list[str] = []
        self.known: dict[str, set[str]] = {}
        self.checks = 0

    def check(self, ok: bool, what: str) -> bool:
        self.checks += 1
        if not ok:
            self.failures.append(what)
            print(f"    FAIL {what}")
        return ok


def run_tool(tool: Path, args: list[str], zone: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(tool), "--silent", *args], env=dict(os.environ, TZ=zone), capture_output=True, text=True)


def compare_info(c: Checker, where: str, out_info, expected) -> None:
    diff = object_diff(out_info, expected)
    for line in [d for d in diff.splitlines() if d.strip()]:
        reason = next((why for pattern, why in KNOWN if re.search(pattern, line)), None)
        if reason is None:
            c.check(False, f"{where}: {line}")
        else:
            c.known.setdefault(reason, set()).add(where.split(" ")[0])
    c.checks += 1


def check_info_file(c: Checker, tool: Path, source: Path, work: Path, cases: dict) -> None:
    copy = work / "in" / source.name
    copy.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, copy)
    info_in = read_info(copy)
    for name, (args, options) in cases.items():
        where = f"{source.name} [{name}]"
        outs = []
        for k, zone in enumerate(ZONES):
            out = work / f"{zone[:3]}" / f"{copy.stem.replace('-', '_')}_{name}{'-ave' if source.name.endswith('-ave.fif') else ''}.fif"
            out.parent.mkdir(parents=True, exist_ok=True)
            run = run_tool(tool, ["--in", str(copy), "--out", str(out), *args], zone)
            if not c.check(run.returncode == 0 and out.exists(), f"{where} TZ={zone[:3]}: exit {run.returncode} {run.stderr.strip()[:300]}"):
                break
            outs.append(out)
        if len(outs) != 2:
            continue
        c.check(outs[0].read_bytes() == outs[1].read_bytes(), f"{where}: the same bytes in both time zones")
        out_info = read_info(outs[0])
        refused: list = []
        compare_info(c, where, out_info, reference_info(info_in, options, refused))
        if refused:
            c.known.setdefault("MNE-Python's anonymize_info refuses IDs that leave the FIFF dates when shifted; mne_anonymize writes them as unknown (MNE-Python bug)", set()).add(source.name)
        data = outs[0].read_bytes()
        # No tag holds a text anonymize_info removes (it may still be part of another text, e.g. of the DACQ parameters)
        for text in phi_texts(info_in) if not options.get("keep_his") else []:
            c.check(field_count(data, text) == 0, f"{where}: a tag still holds {text!r}")
        if not options.get("keep_his"):
            for env in (b"/autofs/", b"/home/"):
                c.check(env not in data, f"{where}: a path {env!r} of the MNE environment is left")
        if source.name.endswith("_raw.fif") or source.name.endswith("-raw.fif"):
            with warnings.catch_warnings():
                warnings.simplefilter("ignore")
                raw_in = mne.io.read_raw_fif(copy, allow_maxshield=True, verbose="error")
                raw_out = mne.io.read_raw_fif(outs[0], allow_maxshield=True, verbose="error")
                reference = raw_in.copy()
                if "date" not in options:
                    try:
                        reference.anonymize(daysback=options.get("daysback"), keep_his=options.get("keep_his", False), verbose="error")
                    except RuntimeError:
                        reference.set_meas_date(reference_info(raw_in.info, options)["meas_date"])
            c.check(np.array_equal(raw_in.get_data(stop=2000), raw_out.get_data(stop=2000)), f"{where}: data unchanged")
            c.check(np.allclose(raw_in.annotations.onset, raw_out.annotations.onset), f"{where}: annotation onsets unchanged")
            if "date" not in options:
                c.check(raw_out.annotations.orig_time == reference.annotations.orig_time, f"{where}: annotations' orig_time {raw_out.annotations.orig_time} vs {reference.annotations.orig_time}")
        print(f"  {'ok  ' if not any(f.startswith(where) for f in c.failures) else 'FAIL'} {where}")


def check_solutions(c: Checker, tool: Path, work: Path) -> None:
    fwd_file = SAMPLE / "MEG" / "sample" / "sample_audvis-eeg-oct-6-fwd.fif"
    if not fwd_file.exists():
        return
    copy = work / "in" / fwd_file.name
    shutil.copyfile(fwd_file, copy)
    out = work / "sample_audvis_anonymized-eeg-oct-6-fwd.fif"
    run = run_tool(tool, ["--in", str(copy), "--out", str(out)], ZONES[0])
    where = f"{fwd_file.name} [default]"
    if not c.check(run.returncode == 0, f"{where}: exit {run.returncode} {run.stderr[:300]}"):
        return
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        fwd_in = mne.read_forward_solution(copy, verbose="error")
        fwd_out = mne.read_forward_solution(out, verbose="error")
    c.check(fwd_out["src"][0]["subject_his_id"] == fwd_in["src"][0]["subject_his_id"] == "sample", f"{where}: the FreeSurfer subject stays")
    c.check(np.array_equal(fwd_in["sol"]["data"], fwd_out["sol"]["data"]), f"{where}: the gain matrix is unchanged")
    data = out.read_bytes()
    c.check(b"/autofs/" not in data and b"mluessi" not in data, f"{where}: the MNE environment is replaced")
    morph = mne.compute_source_morph(fwd_out["src"], subject_to="fsaverage", subjects_dir=SAMPLE / "subjects", spacing=4, verbose="error")
    c.check(morph.subject_from == "sample", f"{where}: compute_source_morph finds the subject")
    renamed = work / "renamed-fwd.fif"
    run_tool(tool, ["--in", str(copy), "--out", str(renamed), "--source_space_subject", "sub-01"], ZONES[0])
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        c.check(mne.read_forward_solution(renamed, verbose="error")["src"][0]["subject_his_id"] == "sub-01", f"{where}: --source_space_subject renames it")
    print(f"  {'ok  ' if not any(f.startswith(fwd_file.name) for f in c.failures) else 'FAIL'} {where}")

    # An inverse operator: MNE-Python's anonymize_info cannot anonymize the Info of a solution (it has no meas_date
    # key), so the files it was computed from are checked directly
    inv_file = SAMPLE / "MEG" / "sample" / "sample_audvis-meg-oct-6-meg-inv.fif"
    if not inv_file.exists():
        return
    copy = work / "in" / inv_file.name
    shutil.copyfile(inv_file, copy)
    out = work / "sample_audvis_anonymized-meg-oct-6-meg-inv.fif"
    run = run_tool(tool, ["--in", str(copy), "--out", str(out)], ZONES[0])
    where = f"{inv_file.name} [default]"
    if not c.check(run.returncode == 0, f"{where}: exit {run.returncode} {run.stderr[:300]}"):
        return
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        inv_in = mne.minimum_norm.read_inverse_operator(copy, verbose="error")
        inv_out = mne.minimum_norm.read_inverse_operator(out, verbose="error")
    c.check(inv_out["src"][0]["subject_his_id"] == inv_in["src"][0]["subject_his_id"] == "sample", f"{where}: the FreeSurfer subject stays")
    c.check(inv_in["info"]["meas_file"] == "sample_audvis_raw.fif" and inv_out["info"]["meas_file"] == DEFAULT_TEXT, f"{where}: the measurement file is replaced")
    c.check(inv_out["info"]["mri_file"] == DEFAULT_TEXT, f"{where}: the MRI-head transformation file is replaced")
    c.check(np.array_equal(inv_in["eigen_fields"]["data"], inv_out["eigen_fields"]["data"]), f"{where}: the operator is unchanged")
    print(f"  {'ok  ' if not any(f.startswith(inv_file.name) for f in c.failures) else 'FAIL'} {where}")


def check_split(c: Checker, tool: Path, work: Path) -> None:
    source = ROOT / "resources" / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif"
    if not source.exists():
        return
    folder, alone = work / "split", work / "split_alone"
    shutil.rmtree(folder, ignore_errors=True)
    shutil.rmtree(alone, ignore_errors=True)
    folder.mkdir(parents=True)
    alone.mkdir()
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        raw = mne.io.read_raw_fif(source, verbose="error")
        raw.save(folder / "s_raw.fif", split_size="6MB", buffer_size_sec=0.5, verbose="error")
    parts = sorted(p.name for p in folder.iterdir())
    run = run_tool(tool, ["--in", str(folder / "s_raw-1.fif")], ZONES[0])
    where = f"split recording ({len(parts)} parts)"
    c.check(run.returncode == 0, f"{where}: exit {run.returncode} {run.stderr[:300]}")
    # MNE-Python's Raw.save names the previous part with its folder (FIFF_REF_FILE_NAME), which may name the person
    folder_text = str(folder.resolve()).encode()
    c.check(any(folder_text in (folder / p).read_bytes() for p in parts), f"{where}: MNE-Python wrote the folder into the parts")
    for written in folder.glob("*anonymized*"):
        c.check(folder_text not in written.read_bytes(), f"{where}: {written.name} names no folder")
        shutil.copyfile(written, alone / written.name)
    # A later part anonymized without the others keeps only the file name of the part before it
    lonely = work / "split_lonely"
    shutil.rmtree(lonely, ignore_errors=True)
    lonely.mkdir()
    shutil.copyfile(folder / "s_raw-2.fif", lonely / "s_raw-2.fif")
    run = run_tool(tool, ["--in", str(lonely / "s_raw-2.fif"), "--out", str(lonely / "out_raw-2.fif")], ZONES[0])
    c.check(run.returncode == 0 and folder_text not in (lonely / "out_raw-2.fif").read_bytes(), f"{where}: a part alone names no folder")
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        out = mne.io.read_raw_fif(alone / "s_raw_anonymized.fif", preload=True, verbose="error")
        original = mne.io.read_raw_fif(folder / "s_raw.fif", preload=True, verbose="error")
    c.check(len(out.filenames) == len(parts) and all(f.parent == alone for f in out.filenames), f"{where}: read from the anonymized parts alone")
    c.check(np.array_equal(out.get_data(), original.get_data()), f"{where}: the data of every part unchanged")
    compare_info(c, where, out.info, reference_info(original.info, {}))
    print(f"  {'ok  ' if not any(f.startswith('split') for f in c.failures) else 'FAIL'} {where}")


def check_refusals(c: Checker, tool: Path, work: Path) -> None:
    phi = work / "in" / "phi_raw.fif"
    for args in (["--md", "31022000"], ["--md", "2000-13-45"], ["--md", "1850-01-01"], ["--mdo", "forty"]):
        run = run_tool(tool, ["--in", str(phi), "--out", str(work / "refused.fif"), *args], ZONES[0])
        c.check(run.returncode == 2 and not (work / "refused.fif").exists(), f"{' '.join(args)}: exit {run.returncode}, nothing written")
    cor = SAMPLE / "subjects" / "sample" / "mri" / "T1-neuromag" / "sets" / "COR.fif"
    if cor.exists():
        run = run_tool(tool, ["--in", str(cor), "--out", str(work / "cor.fif")], ZONES[0])
        c.check(run.returncode != 0 and "MRI data" in run.stderr and not (work / "cor.fif").exists(), f"COR.fif without --allow_mri: exit {run.returncode}")
    print(f"  {'ok  ' if not any(f.startswith('--') or f.startswith('COR') for f in c.failures) else 'FAIL'} invalid dates and MRI data refused")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tool", type=Path, default=ROOT / "out" / "Release" / "bin" / "mne_anonymize")
    parser.add_argument("--work", type=Path, default=ROOT / "build" / "parity-anonymize")
    parser.add_argument("--quick", action="store_true", help="only the small files")
    parser.add_argument("--json", type=Path, help="write the results here")
    args = parser.parse_args()
    # Absolute, as MNE-Python names the files of a split recording it reads
    args.work = args.work.resolve()
    tool = args.tool if args.tool.exists() else args.tool.with_suffix(".exe")
    if not tool.exists():
        print(f"error: {args.tool} is not built", file=sys.stderr)
        return 2
    shutil.rmtree(args.work, ignore_errors=True)
    args.work.mkdir(parents=True)
    mne.set_log_level("ERROR")
    checker = Checker()
    files = [f for f in INFO_FILES if f.exists() and (not args.quick or f.name in QUICK)]
    print(f"MNE-Python {mne.__version__}, {tool}, {len(files)} files")
    for source in files:
        check_info_file(checker, tool, source, args.work, CASES)
    check_solutions(checker, tool, args.work)
    check_split(checker, tool, args.work)
    check_refusals(checker, tool, args.work)
    for reason, where in checker.known.items():
        print(f"  known difference: {reason}: {', '.join(sorted(where))}")
    print(f"{checker.checks} checks on {len(files)} files, {len(checker.failures)} failed")
    if args.json:
        args.json.write_text(json.dumps({"mne_python": mne.__version__, "files": [f.name for f in files], "checks": checker.checks,
                                         "failures": checker.failures, "known": {k: sorted(v) for k, v in checker.known.items()}}, indent=1) + "\n")
    return 1 if checker.failures else 0


if __name__ == "__main__":
    sys.exit(main())
