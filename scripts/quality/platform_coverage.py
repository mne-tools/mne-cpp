#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

"""Export native Metal/AppKit or Windows driver counters without uploading unrelated SDK headers."""

from __future__ import annotations

import argparse
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

from summarize_coverage import FileCoverage, SDL_BACKEND, parse_lcov, write_lcov

MACOS = {SDL_BACKEND + name for name in (
    'renderer/sdl_gpu_renderer.cpp', 'renderer/sdl_offscreen_renderer.cpp',
    'services/sdl_mac_menus_appkit.mm', 'services/sdl_mac_menus.cpp', 'services/sdl_tray.cpp',
)}
WINDOWS = {f'src/libs/mne/acq/devices/{device}/{device}_driver_win32.cpp' for device in ('gusbamp', 'tmsi')}


def windows_files(report: Path) -> list[FileCoverage]:
    """Read Cobertura class lines; a header, another module, or a basename alone is not a binding."""
    files = {name: FileCoverage(name) for name in WINDOWS}
    for cls in ET.parse(report).iter('class'):
        filename = '/' + cls.get('filename', '').replace('\\', '/').lower()
        item = next((entry for name, entry in files.items() if filename.endswith('/' + name)), None)
        if item is None:
            continue
        for line in cls.findall('lines/line'):
            number = int(line.attrib['number'])
            hits = int(line.attrib['hits'])
            if number > 0:
                item.lines[number] = max(item.lines.get(number, 0), hits)
    return list(files.values())


def export(platform: str, report: Path, output: Path) -> None:
    """Fail if a required source disappeared or the device probes or GPU renderer never ran."""
    if platform == 'windows':
        expected = required = WINDOWS
        files = windows_files(report)
    else:
        expected = MACOS
        required = {SDL_BACKEND + 'renderer/sdl_gpu_renderer.cpp', SDL_BACKEND + 'services/sdl_mac_menus_appkit.mm'}
        files = [item for item in parse_lcov(report) if item.path in expected]
    missing = expected - {item.path for item in files if item.lines_found}
    if missing:
        raise ValueError('missing source counters: ' + ', '.join(sorted(missing)))
    idle = required - {item.path for item in files if item.lines_hit}
    if idle:
        raise ValueError('no executed lines: ' + ', '.join(sorted(idle)))
    files.sort(key=lambda item: item.path)
    for item in files:
        print(f'{item.path}: {item.lines_hit} / {item.lines_found} lines')
    write_lcov(files, output)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('platform', choices=('windows', 'macos'))
    parser.add_argument('report', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    try:
        export(args.platform, args.report, args.output)
    except (OSError, ET.ParseError, ValueError) as exc:
        print(f'Platform coverage: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
