#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Copy data files into the output folder of a workflow scenario (data.prepare).
"""Copy data files into a folder, for the ``data.prepare`` step of a workflow scenario.

A scenario that changes or writes next to its data works on copies in its output folder, never on the shared sample
data. The last argument is the folder (created if missing); a file of the same name in it is replaced. A source given
as ``<file>=<name>`` is copied under that name.

Usage
-----
    python3 scripts/workflows/copy_files.py <file>[=<name>]... <folder>

Exit codes
----------
    0   every file was copied
    1   a file is missing or cannot be copied
    2   wrong arguments
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path
from typing import List, Optional


def main(argv: Optional[List[str]] = None) -> int:
    arguments = sys.argv[1:] if argv is None else argv
    if len(arguments) < 2:
        print(__doc__.strip().split("\n\n")[2], file=sys.stderr)
        return 2
    folder = Path(arguments[-1])
    folder.mkdir(parents=True, exist_ok=True)
    for spec in arguments[:-1]:
        source, _, name = spec.partition("=")
        file = Path(source)
        if not file.is_file():
            print(f"{file} is no file", file=sys.stderr)
            return 1
        target = folder / (name or file.name)
        try:
            # A copy of its own, never a link: the scenario may change it
            shutil.copyfile(file, target)
        except OSError as error:
            print(f"{file} cannot be copied to {target}: {error}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
