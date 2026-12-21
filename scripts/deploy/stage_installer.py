#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Stage the Qt Installer Framework config and packages for one platform from a
# dynamic release archive, ready for binarycreator.
"""Stage the MNE-CPP installer from a dynamic release archive.

The archive is split by path into the installer components: desktop applications,
command-line tools, the C++ SDK and the shared runtime. Without --archive the
archive of --release-tag is downloaded with the GitHub CLI.

Every installation follows a channel (T17.1): stable (tags v*), preview (main) or
dev (staging). The installer's <RemoteRepositories> name the channel's online
repository (<repository base>/<channel>/<platform>, published with repogen), so
the maintenance tool updates from it; resources/installation.json of the runtime
tells the in-app update check (UpdateInstallation of mne_engine) the channel in
MNE Launcher's words (stable, beta, nightly), whose catalog it reads. The components of the preview and dev channels
are versioned <version>-<build stamp>, so each build is newer than the one before
and than its release.

Usage
-----
    python3 scripts/deploy/stage_installer.py --platform macos --archive mne-cpp-macos-dynamic-arm64.tar.gz
    python3 scripts/deploy/stage_installer.py --platform linux --release-tag dev_build --channel dev
    binarycreator -c build_installer/staging/config/config.xml -p build_installer/staging/packages MNE-CPP-Installer
    repogen -p build_installer/staging/packages repository/dev/linux
"""

from __future__ import annotations

import argparse
import datetime
import json
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

REPO_ROOT = Path(__file__).resolve().parents[2]
TEMPLATE = REPO_ROOT / "scripts" / "packaging" / "installer"
ICONS = REPO_ROOT / "doc" / "website" / "static" / "img"

GUI_APPS = {"mne_scan", "mne_analyze", "mne_inspect", "mne_browse", "mne_anonymize_gui", "mne_digitize"}
# Developer utilities that are built and deployed but are of no use to installer users
EXCLUDED = {"mne_screenshot_regression"}
LINUX_ICONS = {
    "mne_scan": "icon_mne_scan_256x256.png",
    "mne_analyze": "icon_mne-analyze_256x256.png",
    "mne_inspect": "icon_mne_inspect_256x256.png",
    "mne_browse": "icon_mne-browse_256x256.png",
    "mne_digitize": "icon_mne_digitize_256x256.png",
}
ARCHIVES = {
    "linux": "{prefix}-linux-dynamic-x86_64.tar.gz",
    "macos": "{prefix}-macos-dynamic-arm64.tar.gz",
    "windows": "{prefix}-windows-dynamic-x86_64.zip",
}
CHANNELS = ("stable", "preview", "dev")
# The channel of MNE Launcher each repository's builds belong to: installation.json names it for the in-app update
# check, which reads the launcher's catalog of that channel (LA-006, one vocabulary: stable, beta, nightly)
LAUNCHER_CHANNELS = {"stable": "stable", "preview": "beta", "dev": "nightly"}
# The online repositories, published by _reusable-release-installer.yml
REPOSITORY_BASE = "https://mne-cpp.github.io/installer"
RELEASE_NOTES = "https://github.com/mne-tools/mne-cpp/releases"


def project_version() -> str:
    text = (REPO_ROOT / "src" / "CMakeLists.txt").read_text(encoding="utf-8")
    parts = [re.search(rf"^set\(MNE_CPP_VERSION_{p} (\d+)\)", text, re.M).group(1) for p in ("MAJOR", "MINOR", "PATCH")]
    return ".".join(parts)


def channel_for_tag(tag: str) -> str:
    """The channel of a release tag: dev_build is dev, latest is preview, a version tag is stable."""
    return {"dev_build": "dev", "latest": "preview"}.get(tag, "stable")


def package_version(version: str, channel: str, build_stamp: str) -> str:
    """The version of the components: the release on stable, the release and the build stamp on the other channels."""
    if channel == "stable":
        return version
    if not re.fullmatch(r"\d{8,14}", build_stamp):
        raise SystemExit(f"error: the {channel} channel needs a build stamp of digits (YYYYMMDDhhmm), not {build_stamp!r}")
    return f"{version}-{build_stamp}"


def repository_url(base: str, channel: str, platform: str) -> str:
    return f"{base.rstrip('/')}/{channel}/{platform}"


def installation_description(channel: str, version: str) -> dict:
    """resources/installation.json of an installation made by the installer: the channel in MNE Launcher's words."""
    return {
        "kind": "installer",
        "channel": LAUNCHER_CHANNELS[channel],
        "version": version,
        "release_notes": RELEASE_NOTES,
    }


def asset_prefix(tag: str) -> str:
    return {"dev_build": "mne-cpp-dev", "latest": "mne-cpp-latest"}.get(tag, f"mne-cpp-{tag.removeprefix('v')}")


def component_for(rel: PurePosixPath) -> str | None:
    """Installer component of a top-level entry, or of a direct child of bin/ or lib/."""
    top = rel.parts[0]
    if top in {"include", "share"}:
        return "sdk"
    if top == "lib":
        return "sdk" if len(rel.parts) > 1 and rel.parts[1] == "cmake" else "runtime"
    if top != "bin" or len(rel.parts) < 2:
        return "runtime"
    name = PurePosixPath(rel.parts[1])
    if name.suffix not in {"", ".app", ".exe"}:
        return "runtime"
    stem = name.stem if name.suffix else name.name
    if stem in EXCLUDED:
        return None
    if stem in GUI_APPS:
        return "apps"
    return "tools" if stem.startswith("mne_") else "runtime"


def payload_root(extracted: Path) -> Path:
    """Directory holding bin/, which the Linux archive nests one level down."""
    if (extracted / "bin").is_dir():
        return extracted
    nested = [p.parent for p in extracted.glob("*/bin") if p.is_dir()]
    if len(nested) != 1:
        raise SystemExit(f"error: no single bin/ folder in the archive ({len(nested)} found)")
    return nested[0]


def extract(archive: Path, into: Path) -> Path:
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as z:
            z.extractall(into)
    else:
        with tarfile.open(archive) as t:
            t.extractall(into, filter="tar")
    return payload_root(into)


def split_payload(root: Path, packages: Path) -> dict[str, int]:
    """Move every entry of *root* into packages/org.mnecpp.<component>/data; return files per component."""
    entries = []
    for top in sorted(root.iterdir()):
        if top.name in {"bin", "lib"} and top.is_dir() and not top.is_symlink():
            entries += sorted(top.iterdir())
        else:
            entries.append(top)
    counts: dict[str, int] = {}
    for entry in entries:
        rel = PurePosixPath(entry.relative_to(root).as_posix())
        component = component_for(rel)
        if component is None:
            continue
        target = packages / f"org.mnecpp.{component}" / "data" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(entry), str(target))
        counts[component] = counts.get(component, 0) + (sum(1 for _ in target.rglob("*")) if target.is_dir() else 1)
    return counts


def render(staging: Path, values: dict[str, str], package_values: dict[str, str]) -> None:
    """Fill the placeholders: *values* in the config, *package_values* over them in the packages."""
    for path in staging.rglob("*"):
        parts = path.relative_to(staging).parts
        if path.suffix in {".xml", ".qs", ".ui"} and "data" not in parts:
            text = path.read_text(encoding="utf-8")
            for key, value in ({**values, **package_values} if parts[0] == "packages" else values).items():
                text = text.replace(f"@{key}@", value)
            path.write_text(text, encoding="utf-8")


def stage(archive: Path, platform: str, output: Path, date: str, channel: str = "stable", build_stamp: str = "",
          repository_base: str = REPOSITORY_BASE) -> dict[str, int]:
    if channel not in CHANNELS:
        raise SystemExit(f"error: unknown channel {channel!r} (one of {', '.join(CHANNELS)})")
    version = project_version()
    components_version = package_version(version, channel, build_stamp)
    if output.exists():
        shutil.rmtree(output)
    shutil.copytree(TEMPLATE / "config", output / "config")
    shutil.copytree(TEMPLATE / "packages", output / "packages", ignore=shutil.ignore_patterns("data"))
    packages = output / "packages"

    with tempfile.TemporaryDirectory(dir=output) as tmp:
        counts = split_payload(extract(archive, Path(tmp)), packages)
    missing = {"apps", "tools", "sdk", "runtime"} - counts.keys()
    if missing:
        raise SystemExit(f"error: the archive has nothing for {', '.join(sorted(missing))}")

    scripts = packages / "org.mnecpp.pathconfig" / "data" / "scripts"
    scripts.mkdir(parents=True)
    script = "configure_environment.ps1" if platform == "windows" else "configure_environment.sh"
    shutil.copy2(TEMPLATE / "scripts" / script, scripts / script)
    if platform == "linux":
        icons = packages / "org.mnecpp.apps" / "data" / "resources" / "icons"
        icons.mkdir(parents=True)
        for app in GUI_APPS:
            source = ICONS / LINUX_ICONS[app] if app in LINUX_ICONS else TEMPLATE / "config" / "installer.png"
            shutil.copy2(source, icons / f"{app}.png")
    for empty in ("org.mnecpp.pathconfig", "org.mnecpp.downloads", "org.mnecpp.sampledata", "org.mnecpp.mnepython"):
        (packages / empty / "data").mkdir(exist_ok=True)

    description = installation_description(channel, components_version)
    resources = packages / "org.mnecpp.runtime" / "data" / "resources"
    resources.mkdir(parents=True, exist_ok=True)
    (resources / "installation.json").write_text(json.dumps(description, indent=2) + "\n", encoding="utf-8")

    values = {"MNE_CPP_VERSION": version, "MNE_CPP_RELEASE_DATE": date, "MNE_CPP_CHANNEL": channel,
              "MNE_CPP_REPOSITORY": repository_url(repository_base, channel, platform)}
    render(output, values, {"MNE_CPP_VERSION": components_version})
    for junk in output.rglob(".DS_Store"):
        junk.unlink()
    return counts


def download(tag: str, platform: str, into: Path) -> Path:
    name = ARCHIVES[platform].format(prefix=asset_prefix(tag))
    subprocess.run(["gh", "release", "download", tag, "-p", name, "-D", str(into), "--clobber"], check=True)
    return into / name


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--platform", required=True, choices=sorted(ARCHIVES))
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--archive", type=Path, help="dynamic release archive (.tar.gz or .zip)")
    source.add_argument("--release-tag", help="download the dynamic archive of this GitHub release")
    parser.add_argument("--output-dir", type=Path, default=REPO_ROOT / "build_installer" / "staging")
    parser.add_argument("--release-date", default=datetime.date.today().isoformat())
    parser.add_argument("--channel", choices=CHANNELS,
                        help="the channel the installation follows (default: from --release-tag, else stable)")
    parser.add_argument("--build-stamp", default=datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d%H%M"),
                        help="appended to the version of the components on the preview and dev channels (default: now, UTC)")
    parser.add_argument("--repository-base", default=REPOSITORY_BASE,
                        help=f"where the online repositories are published (default {REPOSITORY_BASE})")
    args = parser.parse_args(argv)

    channel = args.channel or (channel_for_tag(args.release_tag) if args.release_tag else "stable")
    output = args.output_dir.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        archive = args.archive.resolve() if args.archive else download(args.release_tag, args.platform, Path(tmp))
        counts = stage(archive, args.platform, output, args.release_date, channel, args.build_stamp, args.repository_base)
    print(f"Staged MNE-CPP {package_version(project_version(), channel, args.build_stamp)} ({channel}) for {args.platform} in {output}")
    print(f"  repository: {repository_url(args.repository_base, channel, args.platform)}")
    for component in sorted(counts):
        print(f"  org.mnecpp.{component}: {counts[component]} files")
    return 0


if __name__ == "__main__":
    sys.exit(main())
