#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    The SDL3 pin of mne_viz_sdl, its subsystems and archive names (D65).
"""SDL3 is pinned like Qt, Eigen and ONNX Runtime and built with only what mne_viz_sdl uses (D65).

The pin names the tag and its full commit and the version of external_deps.env; every SDL subsystem is either built
or switched off, and mne_viz_sdl calls none that is off; the archive names are those download_toolchain.sh and .bat
ask for; a configure log of MNE-CPP is checked for the pinned SDL3 and, without Qt, for applications on sdl only.
"""

from __future__ import annotations

import copy
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

_REPO_ROOT = Path(__file__).resolve().parents[3]
_CI = _REPO_ROOT / "scripts" / "ci"

_spec = importlib.util.spec_from_file_location("sdl_build", _CI / "sdl_build.py")
sdl_build = importlib.util.module_from_spec(_spec)
sys.modules["sdl_build"] = sdl_build
_spec.loader.exec_module(sdl_build)


class TestSdlPin(unittest.TestCase):
    def test_pin_matches_the_dependency_versions(self) -> None:
        pin = sdl_build.load_pin()
        self.assertEqual(pin["version"], sdl_build.external_version("SDL_VERSION"))
        self.assertEqual(pin["tag"], f"release-{pin['version']}")
        self.assertRegex(pin["commit"], r"^[0-9a-f]{40}$")
        self.assertTrue(pin["repository"].startswith("https://github.com/libsdl-org/"))

    def test_every_subsystem_is_built_or_switched_off(self) -> None:
        pin = sdl_build.load_pin()
        self.assertEqual(set(pin["subsystems"]["not_used"]), {"Audio", "Camera", "Joystick", "Haptic", "Hidapi", "Power", "Sensor"})
        broken = copy.deepcopy(pin)
        broken["cmake"]["common"]["SDL_AUDIO"] = "ON"
        with tempfile.TemporaryDirectory() as scratch:
            path = Path(scratch) / "pin.json"
            path.write_text(json.dumps(broken), encoding="utf-8")
            with self.assertRaisesRegex(sdl_build.PinError, "SDL_AUDIO must be OFF"):
                sdl_build.load_pin(path)

    def test_mne_viz_sdl_calls_only_subsystems_the_pin_builds(self) -> None:
        pin = sdl_build.load_pin()
        calls = sdl_build.sdl_calls()
        self.assertIn("SDL_CreateGPUDevice", calls)
        self.assertEqual(sdl_build.unbuilt_calls(pin, calls), [])
        # A call into a subsystem that is off fails the pin check
        self.assertEqual(sdl_build.subsystem_of("SDL_OpenAudioDevice"), "Audio")
        self.assertEqual(sdl_build.subsystem_of("SDL_GL_CreateContext"), "OpenGL")
        self.assertEqual(len(sdl_build.unbuilt_calls(pin, {"SDL_OpenAudioDevice": {"x.cpp"}, "SDL_GL_SwapWindow": {"y.cpp"}})), 2)

    def test_archive_names_are_those_the_downloads_ask_for(self) -> None:
        pin = sdl_build.load_pin()
        token = pin["version"].replace(".", "")
        self.assertEqual(sdl_build.asset_name(pin, "linux", "dynamic"), f"sdl3_{token}_dynamic_linux.tar.gz")
        self.assertEqual(sdl_build.asset_name(pin, "macos_arm64", "static"), f"sdl3_{token}_static_macos_arm64.tar.gz")
        self.assertEqual(sdl_build.asset_name(pin, "windows", "dynamic"), f"sdl3_{token}_dynamic_windows.zip")
        shell = (_CI / "download_toolchain.sh").read_text(encoding="utf-8")
        self.assertIn('ASSET_NAME="sdl3_${VERSION_TOKEN}_${LINKAGE}_macos_arm64.${ARCHIVE_EXTENSION}"', shell)
        self.assertIn('ASSET_NAME="sdl3_${VERSION_TOKEN}_${LINKAGE}_${PLATFORM}.${ARCHIVE_EXTENSION}"', shell)
        batch = (_CI / "download_toolchain.bat").read_text(encoding="utf-8")
        self.assertIn('set "ASSET_NAME=sdl3_%VERSION_TOKEN%_%LINKAGE%_windows.zip"', batch)

    def test_configure_check(self) -> None:
        version = sdl_build.load_pin()["version"]
        good = (f"-- [MNE-CPP] MNE_BUILD_QT is OFF: building ...\n-- mne_viz_sdl: SDL3 {version} from /sdl/lib/cmake/SDL3\n"
                "-- mne_analyze window backends: sdl\n-- mne_scan window backends: sdl\n")
        cases = {
            good: 0,
            good.replace(version, "3.2.0"): 1,
            good.replace("mne_scan window backends: sdl", "mne_scan window backends: qt sdl"): 1,
            good.replace("-- mne_viz_sdl: SDL3", "-- other: SDL3"): 1,
        }
        with tempfile.TemporaryDirectory() as scratch:
            for text, code in cases.items():
                log = Path(scratch) / "configure.log"
                log.write_text(text, encoding="utf-8")
                with self.subTest(text=text):
                    self.assertEqual(sdl_build.main(["configure-check", str(log), "--without-qt"]), code)
            # With Qt the applications may have both backends
            log.write_text(good.replace("MNE_BUILD_QT is OFF", "Qt 6.12.1 found").replace("backends: sdl", "backends: qt sdl"), encoding="utf-8")
            self.assertEqual(sdl_build.main(["configure-check", str(log)]), 0)


if __name__ == "__main__":
    unittest.main()
