#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Split a raw FIFF recording into two parts as MNE-Python's Raw.save(split_size=...) does (data.prepare).
"""Split a raw FIFF recording into two parts as MNE-Python's ``Raw.save(split_size=...)`` writes them.

For the ``data.prepare`` step of a workflow scenario that needs a split recording without MNE-Python. Both parts hold
the measurement info of the input; the first part ends its raw data block with a reference to the next part (by its
file name), the second starts it with its first sample and a reference to the previous part, written as MNE-Python
1.13 writes it: with its absolute folder. The data buffers are divided between the parts, a single buffer at its
middle sample. The input must be a sequential FIFF file (no directory), as MNE-Python and MNE-CPP write them; MNE-Python
reads the first part as the whole recording.

Usage
-----
    python3 scripts/workflows/split_fiff.py <input_raw.fif> <first_part.fif>

The second part is named as MNE-Python names it: ``<first_part>-1.fif``.

Exit codes
----------
    0   both parts were written
    1   the input is no raw FIFF file this script splits, or a part cannot be written
    2   wrong arguments
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path
from typing import List, Optional, Tuple

FIFF_DIR_POINTER, FIFF_BLOCK_START, FIFF_BLOCK_END = 101, 104, 105
FIFF_NCHAN, FIFF_FIRST_SAMPLE, FIFF_DATA_BUFFER = 200, 208, 300
FIFF_PARENT_BLOCK_ID, FIFF_REF_ROLE, FIFF_REF_FILE_ID, FIFF_REF_FILE_NUM, FIFF_REF_FILE_NAME = 111, 115, 116, 117, 118
FIFFB_RAW_DATA, FIFFB_IAS_RAW_DATA, FIFFB_MEAS_INFO, FIFFB_REF = 102, 112, 101, 118
FIFFT_INT, FIFFT_STRING, FIFFT_ID_STRUCT = 3, 10, 31
FIFFV_ROLE_PREV_FILE, FIFFV_ROLE_NEXT_FILE = 1, 2
# Bytes per value of the buffer types: short, int, float, double, dau_pack16
SAMPLE_BYTES = {2: 2, 3: 4, 4: 4, 5: 8, 16: 2}

Tag = Tuple[int, int, bytes]


def read_tags(data: bytes) -> List[Tag]:
    tags: List[Tag] = []
    pos = 0
    while pos + 16 <= len(data):
        kind, kind_type, size, next_pos = struct.unpack(">iiii", data[pos : pos + 16])
        if next_pos > 0 or size < 0 or pos + 16 + size > len(data):
            raise ValueError("the file is not sequential")
        tags.append((kind, kind_type, data[pos + 16 : pos + 16 + size]))
        pos += 16 + size
        if next_pos == -1:
            break
    return tags


def tag(kind: int, kind_type: int, data: bytes) -> bytes:
    return struct.pack(">iiii", kind, kind_type, len(data), 0) + data


def integer(kind: int, value: int) -> bytes:
    return tag(kind, FIFFT_INT, struct.pack(">i", value))


def reference(role: int, name: str, number: int, meas_id: Optional[bytes]) -> bytes:
    out = integer(FIFF_BLOCK_START, FIFFB_REF) + integer(FIFF_REF_ROLE, role) + tag(FIFF_REF_FILE_NAME, FIFFT_STRING, name.encode())
    if meas_id is not None:
        out += tag(FIFF_REF_FILE_ID, FIFFT_ID_STRUCT, meas_id)
    return out + integer(FIFF_REF_FILE_NUM, number) + integer(FIFF_BLOCK_END, FIFFB_REF)


def split(tags: List[Tag], first: Path, second: Path) -> Tuple[bytes, bytes]:
    blocks: List[int] = []
    start = end = None
    nchan = 0
    first_sample = 0
    meas_id: Optional[bytes] = None
    for index, (kind, kind_type, data) in enumerate(tags):
        if kind == FIFF_BLOCK_START:
            blocks.append(struct.unpack(">i", data[:4])[0])
            if blocks[-1] in (FIFFB_RAW_DATA, FIFFB_IAS_RAW_DATA) and start is None:
                start = index
        elif kind == FIFF_BLOCK_END:
            if blocks and blocks[-1] in (FIFFB_RAW_DATA, FIFFB_IAS_RAW_DATA) and end is None:
                end = index
            blocks = blocks[:-1]
        elif kind == FIFF_NCHAN and blocks and blocks[-1] == FIFFB_MEAS_INFO:
            nchan = struct.unpack(">i", data[:4])[0]
        elif kind == FIFF_PARENT_BLOCK_ID and blocks and blocks[-1] == FIFFB_MEAS_INFO:
            meas_id = data
        elif kind == FIFF_FIRST_SAMPLE and start is not None and end is None:
            first_sample = struct.unpack(">i", data[:4])[0]
    if start is None or end is None or nchan <= 0:
        raise ValueError("the file holds no raw data block")
    body = [t for t in tags[start + 1 : end] if t[0] != FIFF_FIRST_SAMPLE]
    buffers = [t for t in body if t[0] == FIFF_DATA_BUFFER]
    if any(t[0] != FIFF_DATA_BUFFER for t in body) or not buffers or buffers[0][1] not in SAMPLE_BYTES:
        raise ValueError("the raw data block holds more than data buffers")
    frame = nchan * SAMPLE_BYTES[buffers[0][1]]
    if len(buffers) == 1:
        samples = len(buffers[0][2]) // frame
        if samples < 2:
            raise ValueError("the recording has fewer than two samples")
        middle = samples // 2 * frame
        buffers = [(FIFF_DATA_BUFFER, buffers[0][1], buffers[0][2][:middle]), (FIFF_DATA_BUFFER, buffers[0][1], buffers[0][2][middle:])]
    half = len(buffers) // 2
    # Without a directory: every tag follows the one before
    head = b"".join(tag(*((k, kt, struct.pack(">i", -1)) if k == FIFF_DIR_POINTER else (k, kt, d))) for k, kt, d in tags[: start + 1])
    tail = b"".join(tag(*t) for t in tags[end:])
    # The end of the file names no next tag
    tail = tail[: -len(tag(*tags[-1]))] + struct.pack(">iiii", tags[-1][0], tags[-1][1], len(tags[-1][2]), -1) + tags[-1][2]

    def data_of(parts: List[Tag]) -> bytes:
        return b"".join(tag(*t) for t in parts)

    part0 = head + (integer(FIFF_FIRST_SAMPLE, first_sample) if first_sample else b"")
    part0 += data_of(buffers[:half]) + reference(FIFFV_ROLE_NEXT_FILE, second.name, 1, meas_id) + tail
    second_first = first_sample + sum(len(t[2]) // frame for t in buffers[:half])
    part1 = head + integer(FIFF_FIRST_SAMPLE, second_first)
    # MNE-Python 1.13 writes the previous part with its absolute folder
    part1 += reference(FIFFV_ROLE_PREV_FILE, str(first.resolve()), 0, meas_id) + data_of(buffers[half:]) + tail
    return part0, part1


def main(argv: Optional[List[str]] = None) -> int:
    arguments = sys.argv[1:] if argv is None else argv
    if len(arguments) != 2:
        print(__doc__.strip().split("\n\n")[3], file=sys.stderr)
        return 2
    source, first = Path(arguments[0]), Path(arguments[1])
    second = first.with_name(f"{first.name.split('.')[0]}-1.{first.name.split('.', 1)[1]}" if "." in first.name else f"{first.name}-1")
    try:
        part0, part1 = split(read_tags(source.read_bytes()), first, second)
        first.parent.mkdir(parents=True, exist_ok=True)
        first.write_bytes(part0)
        second.write_bytes(part1)
    except (OSError, ValueError, struct.error) as error:
        print(f"{source} cannot be split: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
