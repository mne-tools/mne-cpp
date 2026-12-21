#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Publish the channels of MNE Launcher from a release's dynamic archives, and check a published channel.
"""The channels of MNE Launcher (stable, beta, nightly) from the release pipelines (T28.5, D63).

A launcher reads ``https://mne-cpp.github.io/launcher/<channel>/manifest.json`` and its signature; the archives the
manifest names lie on the GitHub release of the build (a Pages site takes no file over 100 MB, the runtime is larger).
The release workflows (``_reusable-release-launcher.yml``) run three steps:

``plan``
    Which channels a ref publishes and as which version: a version tag ``v3.0.1`` the channels stable and beta (beta
    never lags behind stable), a pre-release tag ``v3.1.0-rc.1`` the channel beta, the branch staging (the rolling
    release ``dev_build``) the channel nightly as ``<version>-nightly.<UTC stamp>``, so every night is newer than the
    last and older than its release. Anything else publishes nothing.
``cut``
    Unpacks the dynamic archives of every platform (``mne-cpp-<x>-<platform>-dynamic-<arch>.tar.gz`` / ``.zip``),
    cuts each into the launcher's components with ``make_manifest.py build`` (merged into one manifest), and writes
    ``<out>/archives/`` (to upload to the release) and ``<out>/<channel>/`` (``manifest.json``, ``manifest.json.sig``,
    ``SHA256SUMS``, to publish on the Pages site) for each channel, signed with ``--key-env``.
``verify``
    Reads a published channel the way a launcher does (https, file URL or path): the manifest and its signature by a
    pinned or given key, the schema and the launcher's rules, the channel's name, and with ``--check-archives`` that
    every archive for which it lists a URL is there (HEAD; local files by size and SHA-256). A 404 is reported as
    "the channel is not published", not as a network failure.

Usage
-----
    python3 scripts/release/launcher_channel.py plan --ref refs/tags/v3.0.1 [--version 3.0.1] [--stamp 202612210400]
    python3 scripts/release/launcher_channel.py cut --out channels --version 3.0.1 --channel stable --channel beta \\
        --archive assets/mne-cpp-3.0.1-macos-dynamic-arm64.tar.gz [--archive ...] \\
        --base-url https://github.com/mne-tools/mne-cpp/releases/download/v3.0.1 --key-env MNE_LAUNCHER_SIGNING_KEY
    python3 scripts/release/launcher_channel.py verify https://mne-cpp.github.io/launcher/stable/manifest.json \\
        [--channel stable] [--public-key HEX] [--check-archives]

Exit codes
----------
    0   done, or the channel is valid
    1   a problem (listed), e.g. the channel is not published
    2   usage error
"""

from __future__ import annotations

import argparse
import contextlib
import datetime
import io
import json
import os
import re
import shutil
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import launcher_signing  # noqa: E402
import make_manifest  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
PINNED_KEYS_SOURCE = REPO_ROOT / "src" / "libs" / "mne" / "engine" / "launcher" / "component_manifest.cpp"
DEFAULT_URL = "https://mne-cpp.github.io/launcher/{channel}/manifest.json"
CHANNELS = ("stable", "beta", "nightly")
ARCHIVE_NAME = re.compile(r"-(?P<platform>linux|macos|windows)-dynamic-(?P<arch>x86_64|arm64|universal)\.(tar\.gz|zip)$")
ARCHIVE_PREFIX = "component-"
USER_AGENT = "MNE-Launcher-release-check"


def project_version() -> str:
    text = (REPO_ROOT / "src" / "CMakeLists.txt").read_text(encoding="utf-8")
    return ".".join(re.search(rf"^set\(MNE_CPP_VERSION_{part} (\d+)\)", text, re.M).group(1) for part in ("MAJOR", "MINOR", "PATCH"))


def plan(ref: str, version: str, stamp: str) -> dict:
    """The channels a ref publishes, the version of its components and the release that holds the archives."""
    if ref.startswith("refs/tags/v"):
        tag = ref.removeprefix("refs/tags/")
        tagged = tag[1:]
        prerelease = "-" in tagged
        return {"channels": ["beta"] if prerelease else ["stable", "beta"], "version": tagged, "tag": tag,
                "release_notes_url": f"{make_manifest.RELEASE_NOTES_URL}/tag/{tag}"}
    if ref == "refs/heads/staging":
        return {"channels": ["nightly"], "version": f"{version}-nightly.{stamp}", "tag": "dev_build",
                "release_notes_url": f"{make_manifest.RELEASE_NOTES_URL}/tag/dev_build"}
    return {"channels": [], "version": version, "tag": "", "release_notes_url": make_manifest.RELEASE_NOTES_URL}


def payload_root(extracted: Path) -> Path:
    """The folder holding bin/: the archive itself (macOS, Windows) or the one folder it holds (Linux: mne-cpp/)."""
    if (extracted / "bin").is_dir():
        return extracted
    nested = [p.parent for p in extracted.glob("*/bin") if p.is_dir()]
    if len(nested) != 1:
        raise ValueError(f"no single bin/ folder in the archive ({len(nested)} found)")
    return nested[0]


def unpack(archive: Path, into: Path) -> Path:
    into.mkdir(parents=True, exist_ok=True)
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(into)
    else:
        with tarfile.open(archive) as t:
            t.extractall(into, filter="tar")
    return payload_root(into)


def platform_of(archive: Path) -> tuple[str, str]:
    match = ARCHIVE_NAME.search(archive.name)
    if not match:
        raise ValueError(f"{archive.name} is not a dynamic release archive (<prefix>-<platform>-dynamic-<arch>.tar.gz or .zip)")
    return match["platform"], match["arch"]


def _sums(folder: Path, archives: list[Path]) -> None:
    lines = [f"{make_manifest.sha256_of(path)}  {path.name}" for path in sorted(folder.iterdir()) if path.is_file() and path.name != "SHA256SUMS"]
    lines += [f"{make_manifest.sha256_of(path)}  {path.name}" for path in archives]
    (folder / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")


def cut(args: argparse.Namespace) -> int:
    out = Path(args.out).resolve()
    work = out / ".work"
    shutil.rmtree(work, ignore_errors=True)
    build = work / "build"
    published = args.published or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    serial = args.serial if args.serial is not None else int(datetime.datetime.now(datetime.timezone.utc).timestamp())
    first = args.channel[0]
    try:
        for archive in (Path(a).resolve() for a in args.archive):
            platform, arch = platform_of(archive)
            extracted = work / f"stage-{platform}-{arch}"
            stage = unpack(archive, extracted)
            command = ["build", "--stage", str(stage), "--out", str(build), "--version", args.version, "--channel", first, "--serial", str(serial),
                       "--published", published, "--platform", platform, "--arch", arch, "--archive-prefix", ARCHIVE_PREFIX,
                       "--release-notes-url", args.release_notes_url, "--min-launcher-version", args.min_launcher_version, "--merge", str(build / "manifest.json")]
            if args.base_url:
                command += ["--base-url", args.base_url]
            for key in args.key:
                command += ["--key", key]
            for variable in args.key_env:
                command += ["--key-env", variable]
            with contextlib.redirect_stdout(io.StringIO()):
                code = make_manifest.main(command)
            if code != 0:
                print(f"launcher_channel: {archive.name} could not be cut into components", file=sys.stderr)
                return 1
            shutil.rmtree(extracted, ignore_errors=True)
    except (OSError, ValueError, tarfile.TarError, zipfile.BadZipFile) as error:
        print(f"launcher_channel: {error}", file=sys.stderr)
        return 1
    archives_dir = out / "archives"
    archives_dir.mkdir(parents=True, exist_ok=True)
    archives = []
    for path in sorted((build / "archives").iterdir()):
        target = archives_dir / path.name
        shutil.move(str(path), target)
        archives.append(target)
    seeds = [launcher_signing.read_seed(path=path) for path in args.key] + [launcher_signing.read_seed(variable=name) for name in args.key_env]
    manifest = json.loads((build / "manifest.json").read_text(encoding="utf-8"))
    for channel in args.channel:
        folder = out / channel
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        manifest["channel"] = channel
        text = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
        (folder / "manifest.json").write_bytes(text)
        if seeds:
            (folder / "manifest.json.sig").write_text(launcher_signing.signature_file(text, seeds), encoding="utf-8")
        _sums(folder, archives)
    shutil.rmtree(work, ignore_errors=True)
    print(json.dumps({"channels": list(args.channel), "version": args.version, "archives": [p.name for p in archives], "signed": bool(seeds),
                      "components": sorted(c["id"] for c in manifest["components"])}))
    return 0


def pinned_keys() -> list[bytes]:
    """The public keys pinned in mne_engine (kPinnedKeys of component_manifest.cpp)."""
    text = PINNED_KEYS_SOURCE.read_text(encoding="utf-8")
    block = re.search(r"kPinnedKeys\{(.*?)\};", text, re.S)
    return [bytes.fromhex(key) for key in re.findall(r'"([0-9a-f]{64})"', block.group(1) if block else "")]


class NotPublished(Exception):
    """The server answered that the file does not exist (HTTP 404 or 410)."""


def _curl(url: str, head: bool, timeout: float) -> tuple[int, bytes]:
    """(HTTP status, body) of an https or http URL with curl, as the launcher reads it; status 0 without an answer."""
    import subprocess  # noqa: PLC0415

    command = ["curl", "--location", "--silent", "--show-error", "--max-time", str(int(timeout)), "--user-agent", USER_AGENT,
               "--write-out", "\n%{http_code}", "--output", "-"]
    if head:
        command.append("--head")
    result = subprocess.run([*command, url], capture_output=True, check=False)  # noqa: S603 (a fixed program)
    body, _, status = result.stdout.rpartition(b"\n")
    if result.returncode != 0 and not status.strip().isdigit():
        raise OSError(f"{url}: {result.stderr.decode('utf-8', 'replace').strip() or f'curl exit code {result.returncode}'}")
    return int(status.strip() or b"0"), body


def fetch(url: str, timeout: float = 30.0) -> bytes:
    """The bytes of an https or http URL (curl, else urllib), a file URL or a path."""
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme in ("http", "https"):
        if shutil.which("curl"):
            status, body = _curl(url, False, timeout)
            if status in (404, 410):
                raise NotPublished(f"{url}: HTTP {status}")
            if not 200 <= status < 300:
                raise OSError(f"{url}: HTTP {status}")
            return body
        request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        try:
            with urllib.request.urlopen(request, timeout=timeout) as response:  # noqa: S310 (https and http only)
                return response.read()
        except urllib.error.HTTPError as error:
            if error.code in (404, 410):
                raise NotPublished(f"{url}: HTTP {error.code}") from error
            raise OSError(f"{url}: HTTP {error.code}") from error
        except urllib.error.URLError as error:
            raise OSError(f"{url}: {error.reason}") from error
    path = Path(urllib.request.url2pathname(parsed.path)) if parsed.scheme == "file" else Path(url)
    if not path.is_file():
        raise NotPublished(f"{path}: no such file")
    return path.read_bytes()


def exists(url: str, timeout: float = 30.0) -> bool:
    """Whether an https or http URL answers (HEAD, redirects followed)."""
    if shutil.which("curl"):
        try:
            return 200 <= _curl(url, True, timeout)[0] < 400
        except OSError:
            return False
    request = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:  # noqa: S310 (https and http only)
            return 200 <= response.status < 400
    except urllib.error.URLError:
        return False


def verify(args: argparse.Namespace) -> int:
    url = args.url.replace("{channel}", args.channel or "stable").replace("%7Bchannel%7D", args.channel or "stable")
    problems: list[str] = []
    try:
        text = fetch(url)
        signature = fetch(url + ".sig")
    except NotPublished as error:
        print(f"launcher_channel: the channel is not published: {error}", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"launcher_channel: cannot read the channel: {error}", file=sys.stderr)
        return 1
    keys = [bytes.fromhex(key) for key in args.public_key] or pinned_keys()
    signer = launcher_signing.verify_signature_file(text, signature.decode("utf-8"), keys)
    if signer is None:
        problems.append(f"{url}.sig: no signature of a trusted key ({', '.join(launcher_signing.key_id(k) for k in keys)})")
    try:
        manifest = json.loads(text)
    except ValueError as error:
        print(f"launcher_channel: {url} is not JSON: {error}", file=sys.stderr)
        return 1
    problems += make_manifest.check_manifest(manifest)
    if args.channel and manifest.get("channel") != args.channel:
        problems.append(f"{url} is the manifest of the channel {manifest.get('channel')}, not {args.channel}")
    archives = 0
    if args.check_archives:
        base = url.rsplit("/", 1)[0] + "/"
        for component in manifest.get("components", []):
            for archive in component.get("archives", []):
                archives += 1
                relative = archive.get("url", "")
                if "://" in relative:
                    target = relative
                else:
                    target = urllib.parse.urljoin(base, relative) if "://" in base else str(Path(base) / relative)
                parsed = urllib.parse.urlparse(target)
                if parsed.scheme in ("http", "https"):
                    if not exists(target):
                        problems.append(f"the archive {target} of {component.get('id')} is not there")
                    continue
                local = Path(urllib.request.url2pathname(parsed.path)) if parsed.scheme == "file" else Path(target)
                if not local.is_file():
                    problems.append(f"the archive {local} of {component.get('id')} is not there")
                elif local.stat().st_size != archive.get("size") or make_manifest.sha256_of(local) != archive.get("sha256"):
                    problems.append(f"the archive {local} of {component.get('id')} does not match its size and SHA-256")
    for problem in problems:
        print(f"launcher_channel: {problem}", file=sys.stderr)
    if problems:
        return 1
    print(json.dumps({"url": url, "channel": manifest.get("channel"), "serial": manifest.get("serial"), "published": manifest.get("published"),
                      "signed_by": signer, "components": len(manifest.get("components", [])), "archives_checked": archives}))
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    planned = commands.add_parser("plan", help="the channels and the version a ref publishes, as JSON")
    planned.add_argument("--ref", required=True, help="the Git ref of the build, e.g. refs/tags/v3.0.1 or refs/heads/staging")
    planned.add_argument("--version", default="", help="the version of the build (default: src/CMakeLists.txt)")
    planned.add_argument("--stamp", default="", help="the UTC stamp of a nightly, YYYYMMDDHHMM (default: now)")
    cutting = commands.add_parser("cut", help="the components and the signed manifests of the channels")
    cutting.add_argument("--out", required=True, help="the folder for archives/ and one folder per channel")
    cutting.add_argument("--version", required=True, help="the version of the components")
    cutting.add_argument("--channel", action="append", required=True, choices=CHANNELS, help="a channel; may be repeated (the same components)")
    cutting.add_argument("--archive", action="append", required=True, help="a dynamic release archive; one per platform")
    cutting.add_argument("--base-url", default="", help="where the archives will be (the release's download URL)")
    cutting.add_argument("--key", action="append", default=[], help="a file with a private key")
    cutting.add_argument("--key-env", action="append", default=[], help="an environment variable with a private key")
    cutting.add_argument("--serial", type=int, help="the manifests' serial (default: the time in seconds)")
    cutting.add_argument("--published", help="the publication time, YYYY-MM-DDTHH:MM:SSZ (default: now)")
    cutting.add_argument("--release-notes-url", default=make_manifest.RELEASE_NOTES_URL, help="the release notes")
    cutting.add_argument("--min-launcher-version", default="", help="the oldest launcher that may install from it")
    checking = commands.add_parser("verify", help="read a published channel as a launcher does")
    checking.add_argument("url", nargs="?", default=DEFAULT_URL, help="the manifest's URL or path; {channel} is replaced")
    checking.add_argument("--channel", choices=CHANNELS, help="the channel it must be")
    checking.add_argument("--public-key", action="append", default=[], help="a trusted public key (default: the keys pinned in mne_engine)")
    checking.add_argument("--check-archives", action="store_true", help="also check that every archive is there")
    args = parser.parse_args(argv)
    if args.command == "plan":
        stamp = args.stamp or datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d%H%M")
        print(json.dumps(plan(args.ref, args.version or project_version(), stamp)))
        return 0
    if args.command == "cut":
        return cut(args)
    return verify(args)


if __name__ == "__main__":
    sys.exit(main())
