#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-BIDS oracle of mne_bids.copyfiles.copyfile_mef.

A MEF3 session is a directory (.mefd) of channel directories (.timd) of segment directories (.segd) of files; the one
written here (ieeg.mefd, with the layout of the MEF3 test session of the MNE testing data and small stand-in files)
is copied with copyfile_mef into a directory that does not exist yet, two levels deep. copyfile_mef_oracle.json holds
every directory and file of the copy (relative path, size, SHA-256) and the permissions MNE-BIDS gives them (files
rw-rw----, directories rwxrwx---, on POSIX).

Run from this directory with the pinned reference environment (MNE-BIDS 0.21.0): python make_copyfile_mef_oracle.py
"""

import hashlib
import json
import os
import stat
import sys
import tempfile
from pathlib import Path

import mne
import mne_bids
from mne_bids.copyfiles import copyfile_mef

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SESSION = HERE / "ieeg.mefd"


def write_session():
    for channel in ("C3", "C4"):
        segment = SESSION / f"{channel}.timd" / f"{channel}-000000.segd"
        segment.mkdir(parents=True, exist_ok=True)
        for suffix in ("tmet", "tdat", "tidx"):
            (segment / f"{channel}-000000.{suffix}").write_bytes(f"{channel} {suffix} ".encode() * 8)
    (SESSION / "C3.timd" / "C3.rdat").write_bytes(b"records")


def listing(root):
    out = []
    for path in sorted(root.rglob("*")):
        entry = dict(path=path.relative_to(root).as_posix(), directory=path.is_dir(), mode=oct(stat.S_IMODE(path.stat().st_mode)))
        if path.is_file():
            entry.update(size=path.stat().st_size, sha256=hashlib.sha256(path.read_bytes()).hexdigest())
        out.append(entry)
    return out


def main():
    write_session()
    for path in SESSION.rglob("*"):
        os.chmod(path, 0o555 if path.is_dir() else 0o444)  # read-only source: the copy is writable
    with tempfile.TemporaryDirectory() as temp:
        dest = Path(temp) / "sub-01" / "ieeg" / "sub-01_task-rest_ieeg.mefd"
        copyfile_mef(SESSION, dest)
        copied = listing(dest)
        root_mode = oct(stat.S_IMODE(dest.stat().st_mode))
    for path in sorted(SESSION.rglob("*"), reverse=True):
        os.chmod(path, 0o755 if path.is_dir() else 0o644)
    oracle = dict(mne_version=mne.__version__, mne_bids_version=mne_bids.__version__, session=SESSION.name, root_mode=root_mode, copy=copied)
    with open(HERE / "copyfile_mef_oracle.json", "w") as out:
        json.dump(oracle, out, indent=1)
        out.write("\n")
    print(len(copied), "entries; root", root_mode)


if __name__ == "__main__":
    main()
