# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/release/make_manifest.py, launcher_signing.py and validate_launcher_manifest.py.
"""The components and the signed manifest of MNE Launcher (T28.1, D63)."""

from __future__ import annotations

import base64
import contextlib
import importlib.util
import io
import json
import os
import sys
import tarfile
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO_ROOT / "scripts" / "release"))


def _load(name: str):
    spec = importlib.util.spec_from_file_location(name, REPO_ROOT / "scripts" / "release" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


signing = _load("launcher_signing")
make = _load("make_manifest")
validator = _load("validate_launcher_manifest")

# RFC 8032, section 7.1: TEST 1, TEST 2 and TEST 3
RFC8032 = [
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7", "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"),
]


def _stage(root: Path, platform: str) -> Path:
    stage = root / f"stage-{platform}"
    exe = ".exe" if platform == "windows" else ""
    files = {
        f"bin/mne_show_fiff{exe}": "tool", f"bin/mne_mcp{exe}": "gateway", "bin/mne_mcp.json": "{}", f"bin/mne_launcher{exe}": "launcher",
        "lib/cmake/MNE-CPP/MNECPPConfig.cmake": "cmake", "include/mne/base/base.h": "header", "resources/settings.json": "{}",
    }
    if platform == "windows":
        files.update({"bin/mne_base.dll": "dll", "bin/mne_scan.exe": "scan", "lib/mne_base.lib": "import", "bin/platforms/qwindows.dll": "qt"})
    elif platform == "macos":
        files.update({"lib/libmne_base.dylib": "library", "bin/mne_scan.app/Contents/MacOS/mne_scan": "scan", "lib/libmne_static.a": "static"})
    else:
        files.update({"lib/libmne_base.so": "library", "bin/mne_scan": "scan"})
    for relative, content in files.items():
        path = stage / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        if relative.startswith("bin/") and "." not in Path(relative).name or relative.endswith(".exe") or "/MacOS/" in relative:
            path.chmod(0o755)
    return stage


def _build(stage: Path, out: Path, *extra: str) -> dict:
    stdout = io.StringIO()
    with redirect_stdout(stdout):
        code = make.main(["build", "--stage", str(stage), "--out", str(out), "--version", "3.0.0", "--channel", "nightly", "--serial", "12",
                          "--published", "2026-12-13T00:00:00Z", *extra])
    if code != 0:
        raise AssertionError(f"make_manifest build failed with {code}")
    return json.loads((out / "manifest.json").read_text(encoding="utf-8"))


class LauncherSigningTest(unittest.TestCase):
    def test_rfc8032_vectors(self) -> None:
        for seed, key, message, signature in RFC8032:
            self.assertEqual(signing.public_key(bytes.fromhex(seed)).hex(), key)
            self.assertEqual(signing.sign(bytes.fromhex(seed), bytes.fromhex(message)).hex(), signature)
            self.assertTrue(signing.verify(bytes.fromhex(key), bytes.fromhex(message), bytes.fromhex(signature)))
            self.assertFalse(signing.verify(bytes.fromhex(key), bytes.fromhex(message) + b"\0", bytes.fromhex(signature)))

    def test_signature_file_and_rotation(self) -> None:
        old, new = signing.new_seed(), signing.new_seed()
        manifest = b'{"schema": "mne-cpp.launcher-manifest/1"}\n'
        text = signing.signature_file(manifest, [old, new])
        self.assertEqual(signing.verify_signature_file(manifest, text, [signing.public_key(new)]), signing.key_id(signing.public_key(new)))
        self.assertIsNone(signing.verify_signature_file(manifest + b" ", text, [signing.public_key(old)]))
        self.assertIsNone(signing.verify_signature_file(manifest, text, [signing.public_key(signing.new_seed())]))
        bent = json.loads(text)
        bent["signatures"][0]["ed25519"] = base64.b64encode(b"\0" * 64).decode()
        self.assertIsNone(signing.verify_signature_file(manifest, json.dumps(bent), [signing.public_key(old)]))
        with self.assertRaises(ValueError):
            signing.sign(b"short", manifest)


class MakeManifestTest(unittest.TestCase):
    def test_components_of_each_platform(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            linux = make.plan_components(_stage(root, "linux"), "linux")
            self.assertEqual(sorted(linux), ["launcher", "mne_scan", "runtime", "sdk", "tools"])
            self.assertEqual(linux["tools"], ["bin/mne_mcp", "bin/mne_mcp.json", "bin/mne_show_fiff"])
            self.assertEqual(linux["runtime"], ["lib/libmne_base.so", "resources"])
            self.assertEqual(sorted(linux["sdk"]), ["include", "lib/cmake"])
            windows = make.plan_components(_stage(root, "windows"), "windows")
            self.assertEqual(windows["mne_scan"], ["bin/mne_scan.exe"])
            self.assertIn("bin/mne_base.dll", windows["runtime"])
            self.assertIn("bin/platforms", windows["runtime"])
            self.assertIn("lib/mne_base.lib", windows["sdk"])
            macos = make.plan_components(_stage(root, "macos"), "macos")
            self.assertEqual(macos["mne_scan"], ["bin/mne_scan.app"])
            self.assertIn("lib/libmne_static.a", macos["sdk"])

    def test_anonymize_window_is_the_application(self) -> None:
        # mne_anonymize is the command-line tool; the component MNE Anonymize holds its window mne_anonymize_gui
        with tempfile.TemporaryDirectory() as scratch:
            for platform, window, tool in (("linux", "bin/mne_anonymize_gui", "bin/mne_anonymize"),
                                           ("macos", "bin/mne_anonymize_gui.app", "bin/mne_anonymize"),
                                           ("windows", "bin/mne_anonymize_gui.exe", "bin/mne_anonymize.exe")):
                stage = _stage(Path(scratch) / platform, platform)
                program = stage / (window + "/Contents/MacOS/mne_anonymize_gui" if window.endswith(".app") else window)
                program.parent.mkdir(parents=True, exist_ok=True)
                program.write_text("window")
                program.chmod(0o755)
                (stage / tool).write_text("tool")
                (stage / tool).chmod(0o755)
                plan = make.plan_components(stage, platform)
                self.assertEqual(plan["mne_anonymize"], [window], platform)
                self.assertIn(tool, plan["tools"], platform)

    def test_the_runtime_bundles_sdl3_with_the_sdl_backend(self) -> None:
        # D65: wherever mne_viz_sdl ships, the pinned SDL3 ships next to it in the runtime
        for libraries, missing in ((["lib/libmne_viz_sdl.so", "lib/libSDL3.so.0"], []), (["lib/libmne_viz_sdl.dylib", "lib/libSDL3.0.dylib"], []),
                                   (["bin/mne_viz_sdl.dll", "bin/SDL3.dll"], []), (["lib/libmne_viz_sdl.so"], ["SDL3 (for mne_viz_sdl)"]),
                                   (["bin/mne_viz_sdl.dll", "bin/SDL2.dll"], ["SDL3 (for mne_viz_sdl)"]), (["lib/libmne_base.so"], [])):
            self.assertEqual(make.missing_bundled_libraries({"runtime": libraries}), missing, libraries)
        with tempfile.TemporaryDirectory() as scratch:
            stage = _stage(Path(scratch), "linux")
            (stage / "lib" / "libmne_viz_sdl.so").write_text("library")
            with redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as errors:
                code = make.main(["build", "--stage", str(stage), "--out", str(Path(scratch) / "repo"), "--version", "3.0.0", "--channel", "nightly"])
            self.assertEqual(code, 1)
            self.assertIn("lacks SDL3 (for mne_viz_sdl)", errors.getvalue())

    def test_build_sign_validate_and_merge(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            stage = _stage(root, "linux")
            key_file = root / "key.hex"
            with redirect_stdout(io.StringIO()):
                make.main(["keygen", "--out", str(key_file)])
            key = signing.public_key(signing.read_seed(path=str(key_file)))
            manifest = _build(stage, root / "repo", "--platform", "linux", "--arch", "x86_64", "--key", str(key_file))
            self.assertEqual([c["id"] for c in manifest["components"]], ["launcher", "mne_scan", "runtime", "sdk", "tools"])
            tools = next(c for c in manifest["components"] if c["id"] == "tools")
            self.assertEqual(tools["dependencies"], [{"id": "runtime", "version": "3.0.0"}])
            self.assertEqual(tools["executables"], ["mne_mcp", "mne_show_fiff"])
            runtime = next(c for c in manifest["components"] if c["id"] == "runtime")
            self.assertEqual(runtime["exports"], ["lib", "resources"])
            self.assertEqual(validator.validate(root / "repo" / "manifest.json", [key], True), [])
            with tarfile.open(root / "repo" / tools["archives"][0]["url"]) as tar:
                self.assertEqual(sorted(tar.getnames()), ["bin/mne_mcp", "bin/mne_mcp.json", "bin/mne_show_fiff"])
                self.assertTrue(tar.getmember("bin/mne_show_fiff").mode & 0o100)
            sums = (root / "repo" / "SHA256SUMS").read_text(encoding="utf-8")
            self.assertIn("manifest.json.sig", sums)
            self.assertIn(tools["archives"][0]["sha256"], sums)

            # The same stage gives the same archives
            again = _build(stage, root / "again", "--platform", "linux", "--arch", "x86_64")
            self.assertEqual(next(c for c in again["components"] if c["id"] == "tools")["archives"][0]["sha256"], tools["archives"][0]["sha256"])
            self.assertFalse((root / "again" / "manifest.json.sig").exists())

            # Another platform's archives join the same manifest
            merged = _build(_stage(root, "windows"), root / "repo", "--platform", "windows", "--arch", "x86_64", "--merge",
                            str(root / "repo" / "manifest.json"), "--key", str(key_file))
            tools = next(c for c in merged["components"] if c["id"] == "tools")
            self.assertEqual(sorted(a["platform"] for a in tools["archives"]), ["linux", "windows"])
            self.assertEqual(validator.validate(root / "repo" / "manifest.json", [key], True), [])

            # A changed manifest no longer matches its signature
            path = root / "repo" / "manifest.json"
            path.write_text(path.read_text(encoding="utf-8").replace('"serial": 12', '"serial": 13'), encoding="utf-8")
            self.assertTrue(any("signature" in problem for problem in validator.validate(path, [key], False)))

    @unittest.skipIf(os.name == "nt", "links need a privilege on Windows")
    def test_links_inside_stay_links_outside_are_followed(self) -> None:
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            stage = root / "stage"
            (stage / "lib").mkdir(parents=True)
            (stage / "lib" / "libmne_base.so.3").write_text("library")
            (stage / "lib" / "libmne_base.so").symlink_to("libmne_base.so.3")
            (root / "outside").mkdir()
            (root / "outside" / "data.txt").write_text("data")
            (stage / "resources").symlink_to(root / "outside")
            make.write_archive(stage, ["lib", "resources"], root / "a.tar.gz", 0)
            with tarfile.open(root / "a.tar.gz") as tar:
                link = tar.getmember("lib/libmne_base.so")
                self.assertTrue(link.issym())
                self.assertEqual(link.linkname, "libmne_base.so.3")
                self.assertTrue(tar.getmember("resources").isdir())
                self.assertEqual(tar.extractfile("resources/data.txt").read(), b"data")

    def test_rules_beyond_the_schema(self) -> None:
        component = {"id": "tools", "name": "Tools", "kind": "tool", "version": "1.0.0", "archives": [],
                     "dependencies": [{"id": "runtime", "version": "2.0.0"}]}
        runtime = {"id": "runtime", "name": "Runtime", "kind": "runtime", "version": "1.0.0", "archives": []}
        manifest = {"schema": "mne-cpp.launcher-manifest/1", "channel": "stable", "serial": 1, "components": [component, runtime]}
        self.assertTrue(any("needs runtime 2.0.0" in p for p in make.check_manifest(manifest)))
        manifest["components"] = [component]
        self.assertTrue(any("not in the manifest" in p for p in make.check_manifest(manifest)))
        manifest["components"] = [dict(runtime, id="lib")]
        self.assertTrue(any("reserved" in p for p in make.check_manifest(manifest)))

    def test_self_test(self) -> None:
        with redirect_stdout(io.StringIO()):
            self.assertEqual(validator.self_test(), [])


if __name__ == "__main__":
    unittest.main()
