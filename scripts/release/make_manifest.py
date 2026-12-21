#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Build the components and the signed manifest of MNE Launcher from a staged installation.
"""Build the archives and the signed manifest of a channel of MNE Launcher (T28.1, T28.5, D63).

From a staged installation (``cmake --install`` or the build tree's ``out/Release``: ``bin``, ``lib``, ``plugins``,
``resources``, ``include``, ``share``) it cuts the components the launcher installs:

=============  ===========  ==========================================================================================
id             kind         holds
=============  ===========  ==========================================================================================
runtime        runtime      the shared libraries, plugins and resources (on Windows the DLLs of ``bin``); exported
                            to every other component, which links them into its version folder
tools          tool         the command-line tools of ``bin``
<application>  application  an application (``mne_scan``, ``mne_analyze``, ...): its program or app bundle
launcher       application  MNE Launcher (``mne_launcher``)
sdk            sdk          ``include``, ``share``, CMake files and static and import libraries
=============  ===========  ==========================================================================================

Each becomes ``<out>/archives/<id>-<version>-<platform>-<arch>.tar.gz``; ``<out>/manifest.json`` lists them
(schema ``mne-cpp.launcher-manifest/1``, doc/schemas/launcher-manifest.schema.json), ``<out>/manifest.json.sig``
signs it, ``<out>/SHA256SUMS`` sums everything. ``--merge`` adds the archives of this platform to a manifest built
on another runner, so one manifest covers every platform.

Keys: releases sign with MNE-CPP's release key from the CI secret ``MNE_LAUNCHER_SIGNING_KEY`` (``--key-env``),
whose public key is pinned in mne_engine (``launcher_pinned_keys()``); tests and CI make a throwaway key with
``keygen`` and trust it through the policy (``launcher.trusted_keys``). No private key is ever committed.

Usage
-----
    python3 scripts/release/make_manifest.py build --stage out/Release --out repo --version 3.0.0 --channel nightly \\
        [--serial N] [--components tools,runtime] [--tools mne_show_fiff] [--key key.hex | --key-env VAR] \\
        [--base-url URL] [--archive-prefix component-] [--merge repo/manifest.json] [--min-launcher-version V] [--platform P --arch A]
    python3 scripts/release/make_manifest.py demo --out channels [--version 3.0.0 --next-version 3.0.1] [--installable all|id,...]
    python3 scripts/release/make_manifest.py keygen --out key.hex      # prints the public key (hex)
    python3 scripts/release/make_manifest.py public-key --key key.hex

Exit codes
----------
    0   written
    1   the stage holds nothing to package, or the manifest is not valid
    2   usage error
"""

from __future__ import annotations

import argparse
import datetime
import gzip
import hashlib
import io
import json
import os
import platform as host_platform
import re
import shutil
import stat
import sys
import tarfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import launcher_signing  # noqa: E402

SCHEMA = "mne-cpp.launcher-manifest/1"
REPO_ROOT = Path(__file__).resolve().parents[2]
SCHEMA_FILE = REPO_ROOT / "doc" / "schemas" / "launcher-manifest.schema.json"

APPLICATIONS = {
    "mne_scan": ("MNE Scan", "Real-time acquisition and processing of MEG and EEG."),
    "mne_analyze": ("MNE Analyze", "Analysis of MEG and EEG from raw data to sources."),
    "mne_browse": ("MNE Browse", "Browsing and annotating raw MEG and EEG."),
    "mne_anonymize": ("MNE Anonymize", "Removing personal information from recordings."),
    "mne_digitize": ("MNE Digitize", "Head digitization with a Polhemus Fastrak, live."),
    "mne_inspect": ("MNE Inspect", "A light look at a folder of recordings."),
}
# The program of each application whose component is named otherwise: mne_anonymize is the command-line tool of MNE
# Anonymize (in the component tools), its window is mne_anonymize_gui
APPLICATION_PROGRAMS = {**{cid: cid for cid in APPLICATIONS if cid != "mne_anonymize"}, "mne_anonymize_gui": "mne_anonymize"}
LAUNCHER_PROGRAMS = ("mne_launcher", "mne_launcher_gui")
RELEASE_NOTES_URL = "https://github.com/mne-tools/mne-cpp/releases"
DESCRIPTIONS = {
    "runtime": ("MNE-CPP runtime", "The shared libraries, plugins and resources of the applications and tools."),
    "tools": ("Command-line tools", "The command-line tools of MNE-CPP."),
    "launcher": ("MNE Launcher", "Installs, updates and opens every part of MNE-CPP."),
    "sdk": ("C++ SDK", "Headers, libraries and CMake files to build against MNE-CPP."),
}

# The components of the catalog that no build cuts yet (D63: data, AI models, the Python bridge), for the demo channel
CATALOG_EXTRAS = {
    "sample-data": ("MNE sample data", "The MEG, EEG and MRI of the MNE sample subject, for the tutorials.", "data"),
    "models": ("AI models", "The UBM and the ONNX models of the ml library.", "model"),
    "python-env": ("Python environment", "Python with MNE-Python for the bridge of MNE Analyze.", "python-env"),
}
# Sizes of the downloads of a release, for the entries of the demo channel that are not to be installed
DEMO_SIZES = {
    "runtime": 148_400_000, "tools": 41_500_000, "launcher": 3_100_000, "sdk": 66_400_000, "mne_scan": 7_300_000,
    "mne_analyze": 6_100_000, "mne_browse": 2_600_000, "mne_anonymize": 1_400_000, "mne_digitize": 2_200_000,
    "mne_inspect": 1_900_000, "sample-data": 1_650_000_000, "models": 212_000_000, "python-env": 486_000_000,
}
DEMO_EXECUTABLES = {"launcher": ["mne_launcher", "mne_launcher_gui"], "tools": ["mne_process_raw", "mne_show_fiff"], "sdk": [], "runtime": [],
                    "mne_anonymize": ["mne_anonymize_gui"]}


def host_platform_name() -> str:
    if sys.platform == "darwin":
        return "macos"
    if sys.platform.startswith("win"):
        return "windows"
    return "linux"


def host_architecture() -> str:
    machine = host_platform.machine().lower()
    if machine in ("arm64", "aarch64"):
        return "arm64"
    if machine in ("x86_64", "amd64"):
        return "x86_64"
    return machine


def _program_name(name: str, platform: str) -> str:
    return name[:-4] if platform == "windows" and name.lower().endswith(".exe") else name


def _ignored(name: str) -> bool:
    """Whether an entry is metadata of the macOS Finder, not part of the installation: AppleDouble files (``._name``, which
    bsdtar writes for extended attributes) and ``.DS_Store``."""
    return name.startswith("._") or name == ".DS_Store"


def plan_components(stage: Path, platform: str) -> dict[str, list[str]]:
    """The files (relative POSIX paths, folders as their top entry) of each component of a staged installation."""
    plan: dict[str, list[str]] = {}

    def put(component: str, relative: str) -> None:
        plan.setdefault(component, []).append(relative)

    for top in sorted(p.name for p in stage.iterdir() if not _ignored(p.name)):
        path = stage / top
        if top == "bin" and path.is_dir():
            for entry in sorted((p for p in path.iterdir() if not _ignored(p.name)), key=lambda p: p.name):
                relative = f"bin/{entry.name}"
                if entry.is_dir() and not entry.is_symlink():
                    if entry.name.endswith(".app") and entry.name[:-4] in APPLICATION_PROGRAMS:
                        put(APPLICATION_PROGRAMS[entry.name[:-4]], relative)
                    elif entry.name.endswith(".app") and entry.name[:-4] in LAUNCHER_PROGRAMS:
                        put("launcher", relative)
                    elif not entry.name.endswith(".app"):
                        put("runtime", relative)
                    continue
                program = _program_name(entry.name, platform)
                if platform == "windows" and entry.name.lower().endswith(".dll"):
                    put("runtime", relative)
                elif program in APPLICATION_PROGRAMS:
                    put(APPLICATION_PROGRAMS[program], relative)
                elif program in LAUNCHER_PROGRAMS:
                    put("launcher", relative)
                elif platform == "windows" and entry.name.lower().endswith((".pdb", ".ilk")):
                    continue
                else:
                    put("tools", relative)
        elif top == "lib" and path.is_dir():
            for entry in sorted((p for p in path.iterdir() if not _ignored(p.name)), key=lambda p: p.name):
                relative = f"lib/{entry.name}"
                if entry.name == "cmake" or entry.name.endswith((".a", ".lib")):
                    put("sdk", relative)
                else:
                    put("runtime", relative)
        elif top in ("plugins", "resources"):
            put("runtime", top)
        elif top in ("include", "share"):
            put("sdk", top)
    return plan


# Third-party libraries a library of MNE-CPP loads at run time, which the runtime must hold next to it: the pinned SDL3
# of mne_viz_sdl (SDL_VERSION, D65). Patterns of the file names on Linux, macOS and Windows.
BUNDLED_LIBRARIES = {
    "mne_viz_sdl": ("SDL3", re.compile(r"^(libSDL3\.so\.0(\.\d+)*|libSDL3\.0\.dylib|SDL3\.dll)$")),
}


def missing_bundled_libraries(plan: dict[str, list[str]]) -> list[str]:
    """The third-party libraries (BUNDLED_LIBRARIES) the runtime lacks for the MNE-CPP libraries it holds."""
    names = [Path(f).name for f in plan.get("runtime", [])]
    missing = []
    for library, (third_party, pattern) in BUNDLED_LIBRARIES.items():
        holds = any(re.match(rf"^(lib)?{library}\.(so|dylib|dll)", name) for name in names)
        if holds and not any(pattern.match(name) for name in names):
            missing.append(f"{third_party} (for {library})")
    return missing


def _executables(stage: Path, files: list[str], platform: str) -> list[str]:
    names = []
    for relative in files:
        if not relative.startswith("bin/"):
            continue
        name = relative[4:]
        if name.endswith(".app"):
            names.append(name[:-4])
            continue
        path = stage / relative
        if platform == "windows":
            if name.lower().endswith(".exe"):
                names.append(name[:-4])
        elif path.is_file() and os.access(path, os.X_OK):
            names.append(name)
    return sorted(names)


def _entries(stage: Path, relative: str):
    """(relative path, path, whether it stays a link) of an entry and its content. A link inside the stage stays a link
    (made relative); one that leads out of the stage is replaced by what it points to."""
    path = stage / relative
    if path.is_symlink():
        target = path.resolve()
        if target == stage or stage in target.parents:
            yield relative, path, True
            return
    yield relative, path, False
    if path.is_dir():
        for child in sorted(name for name in os.listdir(path) if not _ignored(name)):
            yield from _entries(stage, f"{relative}/{child}")


def write_archive(stage: Path, files: list[str], archive: Path, mtime: int) -> None:
    """A reproducible .tar.gz of *files* (and the folders' content) relative to *stage*."""
    # Resolved, so that a link inside a stage reached through a link (macOS: /var -> /private/var) counts as inside
    stage = stage.resolve()
    members: dict[str, tuple[Path, bool]] = {}
    for relative in files:
        for name, path, link in _entries(stage, relative):
            members[name] = (path, link)
    archive.parent.mkdir(parents=True, exist_ok=True)
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.PAX_FORMAT) as tar:
        for relative in sorted(members):
            path, link = members[relative]
            info = tar.gettarinfo(str(path) if link else str(path.resolve()), arcname=relative)
            if link:
                info.type = tarfile.SYMTYPE
                info.linkname = Path(os.path.relpath(path.resolve(), path.parent)).as_posix()
                info.size = 0
            elif info.islnk():
                # A second name of a file already in the archive is stored as a file of its own
                info.type = tarfile.REGTYPE
                info.size = path.resolve().stat().st_size
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mtime = mtime
            if info.isreg():
                with open(path.resolve(), "rb") as handle:
                    tar.addfile(info, handle)
            else:
                tar.addfile(info)
    with open(archive, "wb") as out, gzip.GzipFile(filename="", mode="wb", fileobj=out, mtime=mtime) as zipped:
        zipped.write(raw.getvalue())


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def build(args: argparse.Namespace) -> int:
    stage = Path(args.stage).resolve()
    out = Path(args.out).resolve()
    platform = args.platform or host_platform_name()
    arch = args.arch or host_architecture()
    published = args.published or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    mtime = int(datetime.datetime.strptime(published, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc).timestamp())
    plan = plan_components(stage, platform)
    if args.tools:
        wanted = {name.strip() for name in args.tools.split(",") if name.strip()}
        plan["tools"] = [f for f in plan.get("tools", []) if _program_name(Path(f).name, platform) in wanted]
    if args.components:
        wanted = {name.strip() for name in args.components.split(",") if name.strip()}
        plan = {cid: files for cid, files in plan.items() if cid in wanted}
    plan = {cid: files for cid, files in plan.items() if files}
    if not plan:
        print(f"make_manifest: {stage} holds nothing to package", file=sys.stderr)
        return 1
    if missing := missing_bundled_libraries(plan):
        print(f"make_manifest: the runtime of {stage} lacks {', '.join(missing)}", file=sys.stderr)
        return 1

    manifest = {"schema": SCHEMA, "channel": args.channel, "serial": args.serial if args.serial is not None else int(time.time()),
                "published": published, "min_launcher_version": args.min_launcher_version, "release_notes_url": args.release_notes_url,
                "components": []}
    if args.merge and Path(args.merge).is_file():
        merged = json.loads(Path(args.merge).read_text(encoding="utf-8"))
        manifest["components"] = merged.get("components", [])
    by_id = {component["id"]: component for component in manifest["components"]}
    runtime_exports = sorted({Path(f).parts[0] for f in plan.get("runtime", [])})

    for cid, files in sorted(plan.items()):
        name = f"{args.archive_prefix}{cid}-{args.version}-{platform}-{arch}.tar.gz"
        archive = out / "archives" / name
        write_archive(stage, files, archive, mtime)
        url = (args.base_url.rstrip("/") + "/" if args.base_url else "archives/") + name
        entry = {"platform": platform, "arch": arch, "url": url, "size": archive.stat().st_size, "sha256": sha256_of(archive)}
        if cid in APPLICATIONS:
            title, description, kind = APPLICATIONS[cid][0], APPLICATIONS[cid][1], "application"
        else:
            title, description = DESCRIPTIONS.get(cid, (cid, ""))
            kind = {"runtime": "runtime", "sdk": "sdk", "launcher": "application"}.get(cid, "tool")
        component = by_id.get(cid)
        if component is None or component.get("version") != args.version:
            component = {"id": cid, "name": title, "description": description, "kind": kind, "version": args.version, "archives": [],
                         "dependencies": [] if cid == "runtime" or "runtime" not in plan and "runtime" not in by_id else [{"id": "runtime", "version": args.version}],
                         "exports": runtime_exports if cid == "runtime" else [], "executables": _executables(stage, files, platform), "suite": True}
            by_id[cid] = component
        component["archives"] = [a for a in component["archives"] if not (a["platform"] == platform and a["arch"] == arch)] + [entry]
        if cid == "runtime":
            component["exports"] = sorted(set(component.get("exports", [])) | set(runtime_exports))
        component["executables"] = sorted(set(component.get("executables", [])) | set(_executables(stage, files, platform)))
    manifest["components"] = [by_id[cid] for cid in sorted(by_id)]

    problems = check_manifest(manifest)
    if problems:
        for problem in problems:
            print(f"make_manifest: {problem}", file=sys.stderr)
        return 1
    text = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
    out.mkdir(parents=True, exist_ok=True)
    (out / "manifest.json").write_bytes(text)
    seeds = [launcher_signing.read_seed(path=path) for path in args.key] + [launcher_signing.read_seed(variable=name) for name in args.key_env]
    if seeds:
        (out / "manifest.json.sig").write_text(launcher_signing.signature_file(text, seeds), encoding="utf-8")
    else:
        print("make_manifest: no key given; the manifest is not signed and no launcher installs from it", file=sys.stderr)
    sums = []
    for path in sorted(out.rglob("*")):
        if path.is_file() and path.name != "SHA256SUMS":
            sums.append(f"{sha256_of(path)}  {path.relative_to(out).as_posix()}")
    (out / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")
    print(json.dumps({"manifest": str(out / "manifest.json"), "components": sorted(plan), "signed": bool(seeds)}))
    return 0


def demo(args: argparse.Namespace) -> int:
    """A local catalog of every component with its real name, description and kind, in the channels stable (--version),
    beta and nightly (--next-version), signed with a throwaway key that the written policy trusts: for tests, the doc
    shots and the workflow scenarios. Archives of placeholder files are written for --installable; the other entries
    carry the size of a release's download and are never downloaded."""
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    key_file = out / "demo.key"
    seed = launcher_signing.new_seed()
    key_file.write_text(seed.hex() + "\n", encoding="utf-8")
    if os.name != "nt":
        key_file.chmod(stat.S_IRUSR | stat.S_IWUSR)
    public = launcher_signing.public_key(seed)
    platform = host_platform_name()
    arch = host_architecture()
    catalog = {cid: (title, description, "application") for cid, (title, description) in APPLICATIONS.items()}
    catalog.update({cid: (title, description, {"runtime": "runtime", "sdk": "sdk", "launcher": "application"}.get(cid, "tool")) for cid, (title, description) in DESCRIPTIONS.items()})
    catalog.update(CATALOG_EXTRAS)
    def chosen(listed: str) -> set[str]:
        return set(catalog) if listed == "all" else {cid.strip() for cid in listed.split(",") if cid.strip()}
    installable = chosen(args.installable)
    installable_next = chosen(args.installable_next) if args.installable_next is not None else installable
    mtime = 1765584000
    channels = {"stable": (args.version, 1), "beta": (args.next_version, 2), "nightly": (f"{args.next_version}-nightly.20261213", 3)}
    for channel, (version, serial) in channels.items():
        folder = out / channel
        components = []
        for cid in sorted(catalog):
            title, description, kind = catalog[cid]
            executables = DEMO_EXECUTABLES.get(cid, [cid] if kind == "application" else [])
            files = {f"bin/{_program_file(name, platform)}": f"#!/bin/sh\necho 'MNE-CPP demo component {cid} {version}'\n" for name in executables}
            if cid == "runtime":
                files = {"lib/README-runtime.txt": f"The shared libraries of MNE-CPP {version}.\n", "resources/README.txt": "Resources.\n"}
            files[f"share/mne-cpp/{cid}/VERSION"] = version + "\n"
            name = f"{cid}-{version}-{platform}-{arch}.tar.gz"
            if cid in (installable if channel == "stable" else installable_next):
                stage = out / ".stage" / channel / cid
                for relative, content in files.items():
                    path = stage / relative
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(content, encoding="utf-8")
                    if relative.startswith("bin/"):
                        path.chmod(0o755)
                archive = folder / "archives" / name
                write_archive(stage, sorted({relative.split("/")[0] for relative in files}), archive, mtime)
                entry = {"platform": platform, "arch": arch, "url": f"archives/{name}", "size": archive.stat().st_size, "sha256": sha256_of(archive)}
            else:
                entry = {"platform": platform, "arch": arch, "url": f"archives/{name}", "size": DEMO_SIZES.get(cid, 1_000_000),
                         "sha256": hashlib.sha256(f"{cid}-{version}-not-published".encode()).hexdigest()}
            depends = kind in ("application", "tool", "sdk")
            components.append({"id": cid, "name": title, "description": description, "kind": kind, "version": version, "archives": [entry],
                               "dependencies": [{"id": "runtime", "version": version}] if depends else [],
                               "exports": ["lib", "resources"] if cid == "runtime" else [], "executables": executables, "suite": cid not in CATALOG_EXTRAS})
        manifest = {"schema": SCHEMA, "channel": channel, "serial": serial, "published": f"2026-12-{10 + serial:02d}T06:00:00Z",
                    "min_launcher_version": "", "release_notes_url": RELEASE_NOTES_URL, "components": components}
        problems = check_manifest(manifest)
        if problems:
            for problem in problems:
                print(f"make_manifest: {problem}", file=sys.stderr)
            return 1
        text = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "manifest.json").write_bytes(text)
        (folder / "manifest.json.sig").write_text(launcher_signing.signature_file(text, [seed]), encoding="utf-8")
    shutil.rmtree(out / ".stage", ignore_errors=True)
    policy = {"launcher": {"manifest_url": (out / "{channel}" / "manifest.json").as_posix(), "trusted_keys": [public.hex()]}}
    (out / "policy.json").write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"policy": str(out / "policy.json"), "public_key": public.hex(), "channels": sorted(channels), "installable": sorted(installable)}))
    return 0


def _program_file(name: str, platform: str) -> str:
    return f"{name}.exe" if platform == "windows" else name


def check_manifest(manifest: dict) -> list[str]:
    """What is wrong with a manifest: the JSON Schema (when jsonschema is installed) and the rules the launcher checks."""
    problems: list[str] = []
    try:
        import jsonschema  # noqa: PLC0415

        schema = json.loads(SCHEMA_FILE.read_text(encoding="utf-8"))
        validator = jsonschema.Draft202012Validator(schema)
        problems += [f"{'/'.join(str(p) for p in error.absolute_path)}: {error.message}" for error in validator.iter_errors(manifest)]
    except ImportError:
        pass
    reserved = {"bin", "lib", "lib64", "include", "share", "plugins", "resources", "doc", "licenses", "current", "downloads", "launcher-state"}
    ids = [component.get("id") for component in manifest.get("components", [])]
    versions = {component.get("id"): component.get("version") for component in manifest.get("components", [])}
    if len(ids) != len(set(ids)):
        problems.append("component ids are not unique")
    # Program names as the launcher accepts them (is_safe_name in component_manifest.cpp)
    program = re.compile(r"^[A-Za-z0-9_+][A-Za-z0-9._+-]{0,63}$")
    for component in manifest.get("components", []):
        if component.get("id") in reserved:
            problems.append(f"'{component.get('id')}' is a reserved id")
        for executable in component.get("executables", []):
            if not program.match(executable):
                problems.append(f"{component.get('id')}: '{executable}' is no program name")
        for dependency in component.get("dependencies", []):
            if dependency.get("id") not in versions:
                problems.append(f"{component.get('id')} depends on {dependency.get('id')}, which is not in the manifest")
            elif dependency.get("version") and dependency["version"] != versions[dependency["id"]]:
                problems.append(f"{component.get('id')} needs {dependency['id']} {dependency['version']}, the manifest has {versions[dependency['id']]}")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("build", help="build the archives and the manifest")
    make.add_argument("--stage", required=True, help="a staged installation (bin, lib, ...)")
    make.add_argument("--out", required=True, help="the folder of the channel's repository")
    make.add_argument("--version", required=True, help="the version of the components")
    make.add_argument("--channel", required=True, choices=["stable", "beta", "nightly"])
    make.add_argument("--serial", type=int, help="the manifest's serial (default: the time in seconds)")
    make.add_argument("--platform", choices=["macos", "windows", "linux"], help="default: this one")
    make.add_argument("--arch", choices=["x86_64", "arm64", "universal"], help="default: this one")
    make.add_argument("--components", help="only these components, comma-separated")
    make.add_argument("--tools", help="only these tools in the component tools, comma-separated")
    make.add_argument("--key", action="append", default=[], help="a file with a private key (64 hex digits); may be repeated (key rotation)")
    make.add_argument("--key-env", action="append", default=[], help="an environment variable with a private key; may be repeated")
    make.add_argument("--base-url", help="where the archives will be (default: archives/ beside the manifest)")
    make.add_argument("--merge", help="a manifest of another platform to add these archives to")
    make.add_argument("--published", help="the publication time, YYYY-MM-DDTHH:MM:SSZ (default: now)")
    make.add_argument("--min-launcher-version", default="", help="the oldest launcher that may install from it")
    make.add_argument("--release-notes-url", default=RELEASE_NOTES_URL, help="the release notes")
    make.add_argument("--archive-prefix", default="", help="put before the name of every archive, e.g. component- for the assets of a GitHub release")
    keygen = commands.add_parser("keygen", help="make a private key and print its public key")
    keygen.add_argument("--out", required=True, help="the file for the private key; keep it out of the repository")
    sample = commands.add_parser("demo", help="a local catalog of every component in three channels, signed with a throwaway key (tests, doc shots, workflow scenarios)")
    sample.add_argument("--out", required=True, help="the folder of the channels, demo.key and policy.json")
    sample.add_argument("--version", default="3.0.0", help="the version of the channel stable")
    sample.add_argument("--next-version", default="3.0.1", help="the version of the channels beta and nightly")
    sample.add_argument("--installable", default="all", help="the components with archives (comma-separated, or all); the others are never downloaded")
    sample.add_argument("--installable-next", help="the same for the channels beta and nightly (default: --installable)")
    public = commands.add_parser("public-key", help="print the public key of a private key")
    public.add_argument("--key", help="a file with the private key")
    public.add_argument("--key-env", help="an environment variable with the private key")
    args = parser.parse_args(argv)

    if args.command == "build":
        return build(args)
    if args.command == "demo":
        return demo(args)
    if args.command == "keygen":
        seed = launcher_signing.new_seed()
        path = Path(args.out)
        path.write_text(seed.hex() + "\n", encoding="utf-8")
        if os.name != "nt":
            path.chmod(stat.S_IRUSR | stat.S_IWUSR)
        key = launcher_signing.public_key(seed)
        print(json.dumps({"public_key": key.hex(), "key_id": launcher_signing.key_id(key), "private_key_file": str(path)}))
        return 0
    seed = launcher_signing.read_seed(path=args.key, variable=args.key_env)
    key = launcher_signing.public_key(seed)
    print(json.dumps({"public_key": key.hex(), "key_id": launcher_signing.key_id(key)}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
