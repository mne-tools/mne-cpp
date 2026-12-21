# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Tests for scripts/packaging/linux/build_linux_packages.py.
"""The .deb, .rpm and AppImage trees carry the release archive, the channel and the programs."""

from __future__ import annotations

import importlib.util
import json
import os
import stat
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("build_linux_packages", REPO_ROOT / "scripts/packaging/linux/build_linux_packages.py")
packages = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(packages)

PAYLOAD = {"bin/mne_scan": True, "bin/mne_analyze": True, "bin/mne_inspect": True, "bin/mne_show_fiff": True, "bin/qt.conf": False,
           "bin/mne_rt_server_plugins/libplugin.so": False, "lib/libmne_fiff.so.3": False, "resources/mne_scan/x.json": False,
           "plugins/platforms/libqxcb.so": False}


def _archive(tmp: Path) -> Path:
    """A Linux release archive with its root one folder down, as deploy.sh packs it."""
    archive = tmp / "mne-cpp-linux-dynamic-x86_64.tar.gz"
    for rel, executable in PAYLOAD.items():
        path = tmp / "src" / "mne-cpp" / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(rel)
        if executable:
            path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    with tarfile.open(archive, "w:gz") as tar:
        tar.add(tmp / "src" / "mne-cpp", arcname="mne-cpp")
    return archive


class LinuxPackagesTest(unittest.TestCase):
    def test_versions_follow_the_channel(self) -> None:
        self.assertEqual(packages.versions("3.0.0", "stable", "202612110900"),
                         {"installation": "3.0.0", "deb": "3.0.0", "rpm_version": "3.0.0", "rpm_release": "1"})
        self.assertEqual(packages.versions("3.0.0", "dev", "202612110900"),
                         {"installation": "3.0.0-202612110900", "deb": "3.0.0+202612110900", "rpm_version": "3.0.0",
                          "rpm_release": "202612110900"})
        self.assertIn("|dev_build|mne-cpp-dev-linux-x86_64.AppImage.zsync", packages.update_information("dev_build", "mne-cpp-dev"))
        self.assertIn("|latest|mne-cpp-*-linux-x86_64", packages.update_information("v3.0.0", "mne-cpp-3.0.0"))

    def test_package_trees(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp).resolve()
            out = tmp / "out"
            packages.main(["--archive", str(_archive(tmp)), "--release-tag", "dev_build", "--build-stamp", "202612110900",
                           "--output-dir", str(out), "--layout-only"])
            work = out / "work"
            version = packages.stage_installer.project_version()

            # .deb and .rpm: /opt/mne-cpp, the programs linked into /usr/bin, desktop entries of the applications
            tree = work / "tree"
            opt = tree / "opt" / "mne-cpp"
            self.assertTrue((opt / "lib" / "libmne_fiff.so.3").is_file())
            self.assertTrue((opt / "plugins" / "platforms" / "libqxcb.so").is_file())
            self.assertEqual(sorted(p.name for p in (tree / "usr" / "bin").iterdir()), ["mne_analyze", "mne_inspect", "mne_scan", "mne_show_fiff"])
            self.assertEqual(os.readlink(tree / "usr" / "bin" / "mne_scan"), "/opt/mne-cpp/bin/mne_scan")
            desktop = sorted(p.name for p in (tree / "usr" / "share" / "applications").iterdir())
            self.assertEqual(desktop, ["org.mnecpp.mne_analyze.desktop", "org.mnecpp.mne_inspect.desktop", "org.mnecpp.mne_scan.desktop"])
            entry = (tree / "usr" / "share" / "applications" / "org.mnecpp.mne_scan.desktop").read_text()
            self.assertIn("Exec=/opt/mne-cpp/bin/mne_scan %F", entry)
            self.assertNotIn("MimeType=", entry)
            # MNE Inspect opens the files MNE reads on a double click, by the MIME types the package defines
            inspect = (tree / "usr" / "share" / "applications" / "org.mnecpp.mne_inspect.desktop").read_text()
            self.assertIn("MimeType=application/x-fiff;application/x-mne-stc;application/x-freesurfer-mgz;", inspect)
            mime = (tree / "usr" / "share" / "mime" / "packages" / "org.mnecpp.mne-cpp.xml").read_text()
            self.assertIn('<mime-type type="application/x-fiff">', mime)
            self.assertIn('<glob pattern="*.fif"/>', mime)
            self.assertTrue((tree / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps" / "org.mnecpp.mne_scan.png").is_file())
            installation = json.loads((opt / "resources" / "installation.json").read_text())
            self.assertEqual(installation, {"kind": "package", "channel": "nightly", "version": f"{version}-202612110900",
                                            "release_notes": packages.stage_installer.RELEASE_NOTES})
            self.assertTrue((opt / "resources" / "mne_scan" / "x.json").is_file())

            control = (work / "deb" / "DEBIAN" / "control").read_text()
            self.assertIn("Package: mne-cpp\n", control)
            self.assertIn(f"Version: {version}+202612110900\n", control)
            self.assertIn("Architecture: amd64\n", control)
            self.assertIn("libxcb-cursor0", control)
            spec = (work / "rpmbuild" / "SPECS" / "mne-cpp.spec").read_text()
            self.assertIn(f"Version:        {version}\n", spec)
            self.assertIn("Release:        202612110900\n", spec)
            self.assertIn(f'cp -a "{tree}/." %{{buildroot}}/', spec)
            self.assertIn("/usr/share/mime/packages/*.xml", spec)

            # AppImage: the archive with AppRun, its desktop entry, icon and installation
            appdir = work / "MNE-CPP.AppDir"
            self.assertTrue((appdir / "bin" / "mne_scan").is_file() and (appdir / "lib" / "libmne_fiff.so.3").is_file())
            self.assertTrue(os.access(appdir / "AppRun", os.X_OK))
            self.assertIn("Icon=mne-cpp", (appdir / "mne-cpp.desktop").read_text())
            self.assertTrue((appdir / "mne-cpp.png").is_file() and os.readlink(appdir / ".DirIcon") == "mne-cpp.png")
            self.assertEqual(json.loads((appdir / "resources" / "installation.json").read_text())["kind"], "appimage")

    def test_app_run_chooses_the_program(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "bin").mkdir()
            for name in ("mne_scan", "mne_analyze"):
                program = root / "bin" / name
                program.write_text(f"#!/bin/sh\necho {name} \"$@\"\n")
                program.chmod(0o755)
            (root / "bin" / "mne_rt_server_plugins").mkdir()
            run = root / "AppRun"
            run.write_text(packages.APP_RUN)
            run.chmod(0o755)
            environment = dict(os.environ)
            environment.pop("ARGV0", None)

            def output(*args: str, argv0: str | None = None) -> str:
                env = dict(environment, **({"ARGV0": argv0} if argv0 else {}))
                return subprocess.run([str(run), *args], capture_output=True, text=True, env=env, check=True).stdout.strip()

            self.assertEqual(output(), "mne_scan")
            self.assertEqual(output("mne_analyze", "--help"), "mne_analyze --help")
            self.assertEqual(output("recording.fif"), "mne_scan recording.fif")
            self.assertEqual(output("mne_rt_server_plugins"), "mne_scan mne_rt_server_plugins")
            self.assertEqual(output(argv0="/home/me/mne_analyze"), "mne_analyze")
            self.assertEqual(output(argv0="/home/me/MNE-CPP.AppImage"), "mne_scan")


if __name__ == "__main__":
    unittest.main()
