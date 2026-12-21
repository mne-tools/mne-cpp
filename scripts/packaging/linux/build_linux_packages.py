#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Build the Linux packages of MNE-CPP (AppImage with .zsync, .deb, .rpm) from the dynamic release archive.
"""Build the AppImage (with its .zsync), the .deb and the .rpm of MNE-CPP (T17.2).

The dynamic release archive is relocatable (every program finds its libraries
through $ORIGIN), so each package carries it unchanged:

- .deb and .rpm install it to /opt/mne-cpp, link every program into /usr/bin and
  add desktop entries and icons for the applications; the package manager
  updates them.
- The AppImage runs MNE Scan, or the program named by its first argument
  (``MNE-CPP.AppImage mne_analyze``) or by the name of a link to it. Its update
  information points AppImageUpdate at the .zsync of the channel's release.

resources/installation.json says how MNE-CPP was installed ("package" or
"appimage") and its channel in MNE Launcher's words (preview is beta, dev is
nightly), for the in-app update check (UpdateInstallation of mne_engine). Versions follow the channel as the installer's do: the release on
stable, the release and the build stamp on preview and dev (deb 3.0.0+<stamp>,
rpm 3.0.0-<stamp>).

Usage
-----
    python3 scripts/packaging/linux/build_linux_packages.py --archive mne-cpp-linux-dynamic-x86_64.tar.gz \\
        --release-tag dev_build --output-dir linux-packages --appimagetool ./appimagetool-x86_64.AppImage
    python3 scripts/packaging/linux/build_linux_packages.py --archive ... --layout-only   # trees, no tools
"""

from __future__ import annotations

import argparse
import datetime
import importlib.util
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
_SPEC = importlib.util.spec_from_file_location("stage_installer", REPO_ROOT / "scripts" / "deploy" / "stage_installer.py")
stage_installer = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(stage_installer)

PACKAGE = "mne-cpp"
PREFIX = "/opt/mne-cpp"
FORMATS = ("deb", "rpm", "appimage")
MAINTAINER = "MNE-CPP <christoph.dinh@mne-cpp.org>"
HOMEPAGE = "https://mne-cpp.github.io"
SUMMARY = "MEG and EEG acquisition, analysis and source localization"
DESCRIPTION = ("MNE-CPP: MNE Scan, MNE Analyze, MNE Inspect, MNE Browse, MNE Anonymize and MNE Digitize, the command-line tools and the C++ SDK "
               "for magnetoencephalography and electroencephalography.")
APPLICATIONS = {
    "mne_scan": ("MNE Scan", "Real-time MEG and EEG acquisition and processing"),
    "mne_analyze": ("MNE Analyze", "MEG and EEG analysis and source localization"),
    "mne_inspect": ("MNE Inspect", "Quick viewer of MEG, EEG and MRI files"),
    "mne_browse": ("MNE Browse", "Browse and filter MEG and EEG recordings"),
    "mne_anonymize_gui": ("MNE Anonymize", "Remove personal data from FIFF recordings"),
    "mne_digitize": ("MNE Digitize", "Digitize a head with a Polhemus Fastrak before a measurement"),
}
DEFAULT_PROGRAM = "mne_scan"
# The files MNE Inspect, the quick viewer, opens on a double click: MIME type, description, glob
MIME_TYPES = [
    ("application/x-fiff", "MEG and EEG data (FIFF)", "*.fif"),
    ("application/x-mne-stc", "MNE source estimate", "*.stc"),
    ("application/x-freesurfer-mgz", "FreeSurfer MRI volume", "*.mgz"),
    ("application/x-freesurfer-mgh", "FreeSurfer MRI volume", "*.mgh"),
    ("application/x-mne-dip", "MNE dipoles", "*.dip"),
    ("application/x-mne-bdip", "MNE dipoles (xfit)", "*.bdip"),
    ("application/x-mne-mna", "MNA project", "*.mna"),
]
MIME_HANDLER = "mne_inspect"
# The system libraries the bundled Qt needs; the archive brings every other library
DEB_DEPENDS = ["libc6 (>= 2.35)", "libstdc++6", "libgl1", "libegl1", "libfontconfig1", "libfreetype6", "libdbus-1-3",
               "libxkbcommon0", "libxkbcommon-x11-0", "libx11-xcb1", "libxcb-cursor0", "libxcb-icccm4", "libxcb-image0",
               "libxcb-keysyms1", "libxcb-randr0", "libxcb-render-util0", "libxcb-shape0", "libxcb-xinerama0",
               "libxcb-xkb1"]
APP_RUN = """#!/bin/sh
# Runs MNE Scan, or the MNE-CPP program named by the first argument or by the name of a link to the AppImage
here="$(dirname "$(readlink -f "$0")")"
name="$(basename "${ARGV0:-$0}" .AppImage)"
if [ -n "$1" ] && [ -f "$here/bin/$1" ] && [ -x "$here/bin/$1" ]; then
    name="$1"
    shift
fi
if [ ! -f "$here/bin/$name" ] || [ ! -x "$here/bin/$name" ]; then
    name=""" + DEFAULT_PROGRAM + """
fi
exec "$here/bin/$name" "$@"
"""


def versions(version: str, channel: str, build_stamp: str) -> dict[str, str]:
    """The version of the channel for the update check, the .deb and the .rpm (version and release)."""
    full = stage_installer.package_version(version, channel, build_stamp)
    stamped = channel != "stable"
    return {
        "installation": full,
        "deb": f"{version}+{build_stamp}" if stamped else version,
        "rpm_version": version,
        "rpm_release": build_stamp if stamped else "1",
    }


def installation_description(kind: str, channel: str, version: str) -> dict:
    return {"kind": kind, "channel": stage_installer.LAUNCHER_CHANNELS[channel], "version": version, "release_notes": stage_installer.RELEASE_NOTES}


def programs(payload: Path) -> list[str]:
    """The programs of bin/ (executable files, not the folders of plugins nor developer utilities)."""
    return [entry.name for entry in sorted((payload / "bin").iterdir())
            if entry.is_file() and os.access(entry, os.X_OK) and entry.suffix in {"", ".sh"}
            and entry.name not in stage_installer.EXCLUDED]


def desktop_entry(name: str, comment: str, exec_line: str, icon: str, mime_types: list[str] | None = None) -> str:
    mime = f"MimeType={';'.join(mime_types)};\n" if mime_types else ""
    return (f"[Desktop Entry]\nType=Application\nName={name}\nComment={comment}\nExec={exec_line}\nIcon={icon}\n"
            f"Terminal=false\nCategories=Science;MedicalSoftware;\n{mime}")


def mime_package() -> str:
    """The shared-mime-info package of the files MNE-CPP reads, so the desktop opens them in MNE Inspect."""
    types = "".join(f'  <mime-type type="{mime}">\n    <comment>{comment}</comment>\n    <glob pattern="{glob}"/>\n  </mime-type>\n'
                    for mime, comment, glob in MIME_TYPES)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<mime-info xmlns="http://www.freedesktop.org/standards/shared-mime-info">\n' + types + "</mime-info>\n")


def icon_source(program: str) -> Path:
    if program in stage_installer.LINUX_ICONS:
        return stage_installer.ICONS / stage_installer.LINUX_ICONS[program]
    return stage_installer.TEMPLATE / "config" / "installer.png"


def write_installation(root: Path, kind: str, channel: str, version: str) -> None:
    resources = root / "resources"
    resources.mkdir(exist_ok=True)
    (resources / "installation.json").write_text(
        json.dumps(installation_description(kind, channel, version), indent=2) + "\n", encoding="utf-8")


def system_tree(payload: Path, root: Path, channel: str, version: str) -> None:
    """The files of the .deb and the .rpm under *root*: /opt/mne-cpp, links in /usr/bin, desktop entries and icons."""
    target = root / PREFIX.lstrip("/")
    shutil.copytree(payload, target, symlinks=True)
    write_installation(target, "package", channel, version)
    usr_bin = root / "usr" / "bin"
    usr_bin.mkdir(parents=True)
    for program in programs(target):
        (usr_bin / program).symlink_to(f"{PREFIX}/bin/{program}")
    applications = root / "usr" / "share" / "applications"
    icons = root / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps"
    mime = root / "usr" / "share" / "mime" / "packages"
    applications.mkdir(parents=True)
    icons.mkdir(parents=True)
    mime.mkdir(parents=True)
    (mime / "org.mnecpp.mne-cpp.xml").write_text(mime_package(), encoding="utf-8")
    for program, (name, comment) in APPLICATIONS.items():
        if (target / "bin" / program).is_file():
            types = [entry[0] for entry in MIME_TYPES] if program == MIME_HANDLER else None
            (applications / f"org.mnecpp.{program}.desktop").write_text(
                desktop_entry(name, comment, f"{PREFIX}/bin/{program} %F", f"org.mnecpp.{program}", types), encoding="utf-8")
            shutil.copy2(icon_source(program), icons / f"org.mnecpp.{program}.png")


def deb_control(deb_version: str, installed_kib: int) -> str:
    return (f"Package: {PACKAGE}\nVersion: {deb_version}\nSection: science\nPriority: optional\nArchitecture: amd64\n"
            f"Maintainer: {MAINTAINER}\nInstalled-Size: {installed_kib}\nDepends: {', '.join(DEB_DEPENDS)}\n"
            f"Homepage: {HOMEPAGE}\nDescription: {SUMMARY}\n {DESCRIPTION}\n")


def rpm_spec(version: str, release: str, tree: Path) -> str:
    # The bundled libraries neither provide anything to the system nor need to be provided by it
    return f"""%global debug_package %{{nil}}
%global __os_install_post %{{nil}}
%global _build_id_links none
%global __provides_exclude_from ^{PREFIX}/.*$
%global __requires_exclude ^lib(Qt6|mne_|onnxruntime|icu|SDL3).*$

Name:           {PACKAGE}
Version:        {version}
Release:        {release}
Summary:        {SUMMARY}
License:        BSD-3-Clause
URL:            {HOMEPAGE}
ExclusiveArch:  x86_64

%description
{DESCRIPTION}

%install
mkdir -p %{{buildroot}}
cp -a "{tree}/." %{{buildroot}}/

%files
{PREFIX}
/usr/bin/*
/usr/share/applications/*.desktop
/usr/share/icons/hicolor/256x256/apps/*.png
/usr/share/mime/packages/*.xml
"""


def app_dir(payload: Path, root: Path, channel: str, version: str) -> None:
    """The AppDir of the AppImage: the archive, AppRun, the desktop entry and the icon."""
    shutil.copytree(payload, root, symlinks=True)
    write_installation(root, "appimage", channel, version)
    run = root / "AppRun"
    run.write_text(APP_RUN, encoding="utf-8")
    run.chmod(0o755)
    (root / "mne-cpp.desktop").write_text(desktop_entry("MNE-CPP", APPLICATIONS[DEFAULT_PROGRAM][1], f"{DEFAULT_PROGRAM} %F", "mne-cpp"),
                                          encoding="utf-8")
    shutil.copy2(icon_source(DEFAULT_PROGRAM), root / "mne-cpp.png")
    (root / ".DirIcon").symlink_to("mne-cpp.png")


def update_information(tag: str, asset_prefix: str) -> str:
    """AppImageUpdate's pointer to the .zsync of the channel's newest release."""
    if tag in {"dev_build", "latest"}:
        return f"gh-releases-zsync|mne-tools|mne-cpp|{tag}|{asset_prefix}-linux-x86_64.AppImage.zsync"
    return "gh-releases-zsync|mne-tools|mne-cpp|latest|mne-cpp-*-linux-x86_64.AppImage.zsync"


def directory_kib(path: Path) -> int:
    return sum(p.lstat().st_size for p in path.rglob("*") if p.is_file() and not p.is_symlink()) // 1024 + 1


def build(archive: Path, output: Path, tag: str, channel: str, build_stamp: str, formats: list[str],
          appimagetool: Path | None, layout_only: bool) -> list[Path]:
    numbers = versions(stage_installer.project_version(), channel, build_stamp)
    prefix = stage_installer.asset_prefix(tag)
    output.mkdir(parents=True, exist_ok=True)
    work = output / "work"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir()
    payload = stage_installer.extract(archive, work / "archive")
    built: list[Path] = []

    if "deb" in formats or "rpm" in formats:
        tree = work / "tree"
        system_tree(payload, tree, channel, numbers["installation"])
        if "deb" in formats:
            deb_root = work / "deb"
            shutil.copytree(tree, deb_root, symlinks=True)
            (deb_root / "DEBIAN").mkdir()
            (deb_root / "DEBIAN" / "control").write_text(deb_control(numbers["deb"], directory_kib(tree)), encoding="utf-8")
            deb = output / f"{prefix}-linux-x86_64.deb"
            if not layout_only:
                subprocess.run(["dpkg-deb", "--root-owner-group", "-Zxz", "--build", str(deb_root), str(deb)], check=True)
                built.append(deb)
        if "rpm" in formats:
            top = work / "rpmbuild"
            (top / "SPECS").mkdir(parents=True)
            spec = top / "SPECS" / f"{PACKAGE}.spec"
            spec.write_text(rpm_spec(numbers["rpm_version"], numbers["rpm_release"], tree), encoding="utf-8")
            if not layout_only:
                subprocess.run(["rpmbuild", "-bb", "--define", f"_topdir {top}", str(spec)], check=True)
                made = sorted((top / "RPMS").rglob("*.rpm"))
                if len(made) != 1:
                    raise SystemExit(f"error: rpmbuild made {len(made)} packages")
                rpm = output / f"{prefix}-linux-x86_64.rpm"
                shutil.move(str(made[0]), rpm)
                built.append(rpm)

    if "appimage" in formats:
        root = work / "MNE-CPP.AppDir"
        app_dir(payload, root, channel, numbers["installation"])
        image = output / f"{prefix}-linux-x86_64.AppImage"
        if not layout_only:
            if appimagetool is None:
                raise SystemExit("error: --appimagetool is needed for the AppImage")
            environment = dict(os.environ, ARCH="x86_64", APPIMAGE_EXTRACT_AND_RUN="1")
            subprocess.run([str(appimagetool), "--no-appstream", "-u", update_information(tag, prefix), str(root), str(image)],
                           check=True, cwd=output, env=environment)
            zsync = Path(f"{image}.zsync")
            if not zsync.is_file():
                raise SystemExit(f"error: appimagetool wrote no {zsync.name}")
            built += [image, zsync]
    if not layout_only:
        shutil.rmtree(work)
    return built


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--archive", type=Path, required=True, help="the dynamic Linux release archive (.tar.gz)")
    parser.add_argument("--release-tag", default="dev_build", help="the release the packages belong to (default dev_build)")
    parser.add_argument("--channel", choices=stage_installer.CHANNELS, help="default: from --release-tag")
    parser.add_argument("--build-stamp", default=datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d%H%M"),
                        help="appended to the version on the preview and dev channels (default: now, UTC)")
    parser.add_argument("--formats", default=",".join(FORMATS), help=f"comma-separated, of {', '.join(FORMATS)}")
    parser.add_argument("--appimagetool", type=Path, help="appimagetool (for the AppImage and its .zsync)")
    parser.add_argument("--output-dir", type=Path, default=Path("linux-packages"))
    parser.add_argument("--layout-only", action="store_true", help="only lay out the package trees in <output>/work")
    args = parser.parse_args(argv)

    formats = [f.strip() for f in args.formats.split(",") if f.strip()]
    unknown = set(formats) - set(FORMATS)
    if unknown:
        parser.error(f"unknown formats: {', '.join(sorted(unknown))}")
    channel = args.channel or stage_installer.channel_for_tag(args.release_tag)
    built = build(args.archive.resolve(), args.output_dir.resolve(), args.release_tag, channel, args.build_stamp, formats,
                  args.appimagetool.resolve() if args.appimagetool else None, args.layout_only)
    for path in built:
        print(path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
