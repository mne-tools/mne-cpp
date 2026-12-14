#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the MNE-Python oracle of mne.channels.read_meg_canonical_info.

canonical_oracle.json holds, for "neuromag", "ctf151" and "ctf275", every channel of the Info MNE-Python returns: its
name, kind, coil type, unit, unit_mul, cal, range, coordinate frame and loc (position, ex, ey, ez), with the
sampling frequency and the device to head transform.

Run from this directory with the pinned reference environment: python make_canonical_oracle.py
"""

import json
import sys
from pathlib import Path

import mne

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()
mne.set_log_level("ERROR")

HERE = Path(__file__).resolve().parent


def main():
    systems = {}
    for system in ("neuromag", "ctf151", "ctf275"):
        info = mne.channels.read_meg_canonical_info(system)
        systems[system] = dict(
            sfreq=float(info["sfreq"]),
            dev_head_t=info["dev_head_t"]["trans"].tolist(),
            chs=[
                dict(
                    name=ch["ch_name"],
                    kind=int(ch["kind"]),
                    coil_type=int(ch["coil_type"]),
                    unit=int(ch["unit"]),
                    unit_mul=int(ch["unit_mul"]),
                    cal=float(ch["cal"]),
                    range=float(ch["range"]),
                    coord_frame=int(ch["coord_frame"]),
                    loc=[float(f"{v:.7g}") for v in ch["loc"][:12]],
                )
                for ch in info["chs"]
            ],
        )
    with open(HERE / "canonical_oracle.json", "w") as out:
        json.dump(dict(mne_version=mne.__version__, systems=systems), out)
        out.write("\n")
    print({name: len(system["chs"]) for name, system in systems.items()})


if __name__ == "__main__":
    main()
