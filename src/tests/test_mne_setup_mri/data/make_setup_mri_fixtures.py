#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Write the small MGH volumes for test_mne_setup_mri.

T1.mgz (gzip-compressed) and brain.mgh (uncompressed) are 8 x 6 x 5 uchar volumes whose voxel (i, j, k) holds
(i + 8 * j + 3 * k) % 256 and (200 - i - j - k) % 256. mne_setup_mri writes one COR.fif slice per k, x fastest, so
the test checks every pixel against these formulas (MNE-C's mne_make_cor_set keeps the voxel values unchanged).

Run from this directory: python make_setup_mri_fixtures.py
"""

import gzip
import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts" / "parity"))
from reference import require_reference  # noqa: E402

require_reference()

HERE = Path(__file__).resolve().parent
SHAPE = (8, 6, 5)


def mgh_bytes(data, vox_size, mdc, c_ras):
    """An uchar MGH volume (format version 1); mdc rows are the x, y, z direction cosines."""
    header = struct.pack(">7i", 1, *data.shape, 1, 0, 0)
    header += struct.pack(">h", 1)
    header += struct.pack(">3f", *vox_size)
    header += struct.pack(">9f", *np.asarray(mdc, float).ravel())
    header += struct.pack(">3f", *c_ras)
    header += b"\0" * (284 - len(header))
    return header + np.asarray(data, ">u1").ravel(order="F").tobytes()


i, j, k = np.meshgrid(*(np.arange(n) for n in SHAPE), indexing="ij")
lia = [[-1, 0, 0], [0, 0, -1], [0, 1, 0]]
with gzip.GzipFile(HERE / "T1.mgz", "wb", mtime=0) as fid:
    fid.write(mgh_bytes((i + 8 * j + 3 * k) % 256, (2.0, 2.0, 2.0), lia, (1.0, -2.0, 3.0)))
(HERE / "brain.mgh").write_bytes(mgh_bytes((200 - i - j - k) % 256, (2.0, 2.0, 2.0), lia, (0.0, 0.0, 0.0)))
