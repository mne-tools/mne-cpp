# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/release/launcher_channel.py.
"""The channels of MNE Launcher from a release's dynamic archives (LA-001, T28.5, D63)."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "scripts" / "release"))


def _load(name: str):
    spec = importlib.util.spec_from_file_location(name, REPO_ROOT / "scripts" / "release" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


signing = _load("launcher_signing")
channel = _load("launcher_channel")


def _archive(root: Path, platform: str, apple_double: bool = False) -> Path:
    """A dynamic release archive as deploy.sh packs it: macOS without a top folder, Linux in mne-cpp/, Windows a zip.
    With *apple_double* as bsdtar packs files with extended attributes without COPYFILE_DISABLE: a ._name beside each."""
    exe = ".exe" if platform == "windows" else ""
    files = {f"bin/mne_show_fiff{exe}": "tool", f"bin/mne_launcher_gui{exe}": "launcher", "resources/settings.json": "{}",
             "include/mne/base/base.h": "header"}
    if apple_double:
        files.update({"bin/._mne_show_fiff": "xattr", "lib/._libmne_base.dylib": "xattr", "._bin": "xattr", "bin/.DS_Store": "finder"})
    files[{"linux": "lib/libmne_base.so", "macos": "lib/libmne_base.dylib", "windows": "bin/mne_base.dll"}[platform]] = "library"
    files[{"linux": "bin/mne_inspect", "macos": "bin/mne_inspect.app/Contents/MacOS/mne_inspect", "windows": "bin/mne_inspect.exe"}[platform]] = "inspect"
    top = "mne-cpp/" if platform == "linux" else ""
    arch = "arm64" if platform == "macos" else "x86_64"
    if platform == "windows":
        path = root / f"mne-cpp-3.0.1-windows-dynamic-{arch}.zip"
        with zipfile.ZipFile(path, "w") as z:
            for name, text in files.items():
                z.writestr(name, text)
        return path
    path = root / f"mne-cpp-3.0.1-{platform}-dynamic-{arch}.tar.gz"
    with tarfile.open(path, "w:gz") as tar:
        for name, text in files.items():
            data = text.encode()
            info = tarfile.TarInfo(top + name)
            info.size = len(data)
            info.mode = 0o755 if name.startswith("bin/") else 0o644
            tar.addfile(info, io.BytesIO(data))
    return path


def _quiet(*argv: str) -> tuple[int, str, str]:
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = channel.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class PlanTest(unittest.TestCase):
    def test_channels_of_each_ref(self) -> None:
        self.assertEqual(channel.plan("refs/tags/v3.0.1", "3.0.1", "x")["channels"], ["stable", "beta"])
        candidate = channel.plan("refs/tags/v3.1.0-rc.1", "3.1.0", "x")
        self.assertEqual((candidate["channels"], candidate["version"], candidate["tag"]), (["beta"], "3.1.0-rc.1", "v3.1.0-rc.1"))
        nightly = channel.plan("refs/heads/staging", "3.1.0", "202612210113")
        self.assertEqual((nightly["channels"], nightly["version"], nightly["tag"]), (["nightly"], "3.1.0-nightly.202612210113", "dev_build"))
        self.assertEqual(channel.plan("refs/heads/feature", "3.1.0", "x")["channels"], [])

    def test_pinned_keys_are_those_of_the_engine(self) -> None:
        keys = channel.pinned_keys()
        self.assertGreaterEqual(len(keys), 1)
        self.assertTrue(all(len(key) == 32 for key in keys))


class CutAndVerifyTest(unittest.TestCase):
    def test_three_platforms_two_channels(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            key = root / "key.hex"
            key.write_text(signing.new_seed().hex())
            public = signing.public_key(signing.read_seed(path=str(key))).hex()
            out = root / "channels"
            argv = ["cut", "--out", str(out), "--version", "3.0.1", "--channel", "stable", "--channel", "beta", "--key", str(key),
                    "--base-url", (out / "archives").as_uri(), "--serial", "7", "--published", "2026-12-21T00:00:00Z"]
            for platform in ("macos", "linux", "windows"):
                argv += ["--archive", str(_archive(root, platform))]
            code, stdout, stderr = _quiet(*argv)
            self.assertEqual(code, 0, stderr)
            self.assertIn("component-mne_inspect-3.0.1-windows-x86_64.tar.gz", json.loads(stdout)["archives"])
            for name in ("stable", "beta"):
                manifest = json.loads((out / name / "manifest.json").read_text())
                self.assertEqual((manifest["channel"], manifest["serial"]), (name, 7))
                inspect = next(c for c in manifest["components"] if c["id"] == "mne_inspect")
                self.assertEqual(sorted((a["platform"], a["arch"]) for a in inspect["archives"]),
                                 [("linux", "x86_64"), ("macos", "arm64"), ("windows", "x86_64")])
                self.assertIn("component-runtime-3.0.1-linux-x86_64.tar.gz", (out / name / "SHA256SUMS").read_text())
                code, stdout, stderr = _quiet("verify", str(out / name / "manifest.json"), "--channel", name, "--public-key", public, "--check-archives")
                self.assertEqual(code, 0, stderr)
                self.assertEqual(json.loads(stdout)["archives_checked"], 15)
            self.assertFalse((out / ".work").exists())

            # Another key, the wrong channel, a missing archive: each is reported
            code, _, stderr = _quiet("verify", str(out / "beta" / "manifest.json"), "--public-key", signing.public_key(signing.new_seed()).hex())
            self.assertEqual(code, 1)
            self.assertIn("no signature of a trusted key", stderr)
            code, _, stderr = _quiet("verify", str(out / "beta" / "manifest.json"), "--channel", "stable", "--public-key", public)
            self.assertIn("of the channel beta, not stable", stderr)
            (out / "archives" / "component-tools-3.0.1-macos-arm64.tar.gz").unlink()
            code, _, stderr = _quiet("verify", str(out / "stable" / "manifest.json"), "--public-key", public, "--check-archives")
            self.assertEqual(code, 1)
            self.assertIn("component-tools-3.0.1-macos-arm64.tar.gz of tools is not there", stderr)

    def test_finder_metadata_is_no_part_of_a_component(self) -> None:
        # AppleDouble files would be listed as programs the launcher refuses ("'._mne_show_fiff' is no program name")
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            out = root / "channels"
            code, _, stderr = _quiet("cut", "--out", str(out), "--version", "3.0.1", "--channel", "stable", "--serial", "1",
                                     "--archive", str(_archive(root, "macos", apple_double=True)))
            self.assertEqual(code, 0, stderr)
            manifest = json.loads((out / "stable" / "manifest.json").read_text())
            self.assertEqual(next(c for c in manifest["components"] if c["id"] == "tools")["executables"], ["mne_show_fiff"])
            for archive in (out / "archives").iterdir():
                with tarfile.open(archive) as tar:
                    self.assertFalse([name for name in tar.getnames() if Path(name).name.startswith("._") or name.endswith(".DS_Store")], archive.name)
            # And a manifest that names one anyway is refused as the launcher refuses it
            manifest["components"][0]["executables"] = ["._mne_show_fiff"]
            self.assertTrue(any("is no program name" in problem for problem in channel.make_manifest.check_manifest(manifest)))

    def test_a_channel_not_published_is_named_so(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            code, _, stderr = _quiet("verify", (Path(scratch) / "{channel}" / "manifest.json").as_uri(), "--channel", "nightly")
            self.assertEqual(code, 1)
            self.assertIn("the channel is not published", stderr)
            self.assertIn("nightly", stderr)

    def test_an_archive_that_is_not_a_release_archive_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            other = Path(scratch) / "mne-cpp-3.0.1-linux-static-x86_64.tar.gz"
            other.write_bytes(b"")
            code, _, stderr = _quiet("cut", "--out", str(Path(scratch) / "out"), "--version", "3.0.1", "--channel", "stable", "--archive", str(other))
            self.assertEqual(code, 1)
            self.assertIn("not a dynamic release archive", stderr)


if __name__ == "__main__":
    unittest.main()
