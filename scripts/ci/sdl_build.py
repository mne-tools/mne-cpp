#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Build SDL3 from its pinned source (scripts/ci/sdl_pin.json) into MNE-CPP's archives (D65).

Used by .github/workflows/toolchain.yml (toolchain sdl); runs the same locally. Subcommands:

  pin-check                                 validate the pin against SDL_VERSION of external_deps.env and the SDL
                                            calls of mne_viz_sdl; with --upstream, compare the tag's commit upstream
  usage                                     list the SDL calls of mne_viz_sdl by subsystem (the evidence for the
                                            subsystems the pin builds)
  checkout <dir>                            clone the pinned tag and verify its commit
  build <platform> <linkage> <src> <prefix> configure with the pinned options, check SDL_build_config.h against
                                            the pin (subsystems off, drivers on), build and install into <prefix>
  package <platform> <linkage> <prefix> <out>
                                            write sdl3_<token>_<linkage>_<platform>.<ext> to <out>
  checksums <out>                           write SHA256SUMS for the archives in <out>
  configure-check <log>                     an MNE-CPP configure log found the pinned SDL3 for mne_viz_sdl; with
                                            --without-qt also that Qt is off and every application has the sdl
                                            backend only (UI build (SDL backend) of the CI pipeline)

Platforms: linux, macos_arm64, windows. Linkage: dynamic, static. Every check fails closed.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform as host
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
PIN_FILE = REPO_ROOT / "scripts" / "ci" / "sdl_pin.json"
DEPS_ENV = REPO_ROOT / "src" / "3rdparty" / "external_deps.env"
# The only code that calls SDL: the backend and its white-box test (scripts/quality/check_headers.py, rule toolkit)
SDL_USERS = (REPO_ROOT / "src" / "libs" / "mne" / "viz" / "backends" / "sdl", REPO_ROOT / "src" / "tests" / "test_viz_sdl")
PLATFORMS = ("linux", "macos_arm64", "windows")
LINKAGES = ("dynamic", "static")
SUBSYSTEMS = ("Audio", "Video", "GPU", "Render", "Camera", "Joystick", "Haptic", "Hidapi", "Power", "Sensor", "Dialog", "Tray")

# The calls of each SDL subsystem by name (SDL 3.4's headers); a call of mne_viz_sdl that matches a subsystem the pin
# does not build fails pin-check. Everything else (SDL_Init, hints, properties, logging, timers, events) is SDL's core.
SUBSYSTEM_CALLS = {
    "Audio": re.compile(r"^SDL_(\w*Audio\w*|\w*AudioStream\w*|MixAudio|LoadWAV\w*)$"),
    "Camera": re.compile(r"^SDL_\w*Camera\w*$"),
    "Joystick": re.compile(r"^SDL_\w*(Joystick|Gamepad)\w*$"),
    "Haptic": re.compile(r"^SDL_\w*Haptic\w*$"),
    "Hidapi": re.compile(r"^SDL_hid_\w+$"),
    "Power": re.compile(r"^SDL_GetPowerInfo$"),
    "Sensor": re.compile(r"^SDL_\w*Sensor\w*$"),
    "GPU": re.compile(r"^SDL_\w*GPU\w*$"),
    "Render": re.compile(r"^SDL_(CreateRenderer|DestroyRenderer|CreateTexture|DestroyTexture|UpdateTexture|Render\w+|\w*Renderer\w*)$"),
    "Dialog": re.compile(r"^SDL_Show\w*FileDialog\w*$"),
    "Tray": re.compile(r"^SDL_\w*Tray\w*$"),
    "OpenGL": re.compile(r"^SDL_GL_\w+$"),
    "Video": re.compile(r"^SDL_(\w*Window\w*|\w*Display\w*|\w*Cursor\w*|\w*TextInput\w*|\w*Clipboard\w*|\w*Surface\w*|GetCurrentVideoDriver|GetMouseState|GetModState)$"),
}


class PinError(RuntimeError):
    """A source, configuration or archive that does not match the pin."""


def load_pin(path: Path = PIN_FILE) -> dict:
    pin = json.loads(path.read_text(encoding="utf-8"))
    for key in ("version", "repository", "tag", "commit", "subsystems", "cmake", "config", "linux_packages", "platforms"):
        if key not in pin:
            raise PinError(f"{path}: missing '{key}'")
    if len(pin["commit"]) != 40 or any(c not in "0123456789abcdef" for c in pin["commit"]):
        raise PinError(f"{path}: commit '{pin['commit']}' is not a full lower-case SHA-1")
    if pin["tag"] != f"release-{pin['version']}":
        raise PinError(f"{path}: tag '{pin['tag']}' is not release-{pin['version']}")
    if set(pin["platforms"]) != set(PLATFORMS) or set(pin["cmake"]["platforms"]) != set(PLATFORMS):
        raise PinError(f"{path}: platforms must be {', '.join(PLATFORMS)}")
    used = set(pin["subsystems"]["used"])
    unused = set(pin["subsystems"]["not_used"])
    if used & unused or used | unused != set(SUBSYSTEMS):
        raise PinError(f"{path}: every SDL subsystem ({', '.join(SUBSYSTEMS)}) is either used or not used")
    common = pin["cmake"]["common"]
    for name in SUBSYSTEMS:
        expected = "ON" if name in used else "OFF"
        if common.get(f"SDL_{name.upper()}") != expected:
            raise PinError(f"{path}: SDL_{name.upper()} must be {expected} in cmake.common")
        if name in unused and f"SDL_{name.upper()}_DISABLED" not in pin["config"]["common"]["defined"]:
            raise PinError(f"{path}: config.common.defined lacks SDL_{name.upper()}_DISABLED")
    return pin


def external_version(name: str) -> str:
    for line in DEPS_ENV.read_text(encoding="utf-8").splitlines():
        if line.startswith(f"{name}="):
            return line.split("=", 1)[1].strip()
    raise PinError(f"{DEPS_ENV}: no {name}")


def token(pin: dict) -> str:
    return pin["version"].replace(".", "")


def asset_name(pin: dict, platform: str, linkage: str) -> str:
    return pin["platforms"][platform]["asset"].format(token=token(pin), linkage=linkage)


def run(command: list[str], cwd: Path | None = None, capture: bool = False) -> str:
    print("+", " ".join(command), flush=True)
    result = subprocess.run(command, cwd=cwd, check=True, text=True, stdout=subprocess.PIPE if capture else None)
    return result.stdout.rstrip() if capture else ""


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def sdl_calls(roots: tuple[Path, ...] = SDL_USERS) -> dict[str, set[str]]:
    """The SDL functions (SDL_Xxx followed by an opening parenthesis) the sources under roots call, with the files."""
    calls: dict[str, set[str]] = {}
    pattern = re.compile(r"\b(SDL_[A-Za-z0-9_]+)\s*\(")
    for root in roots:
        for source in sorted(root.rglob("*")):
            if source.suffix in (".cpp", ".h") and source.is_file():
                for name in pattern.findall(source.read_text(encoding="utf-8")):
                    calls.setdefault(name, set()).add(source.relative_to(REPO_ROOT).as_posix())
    return calls


def subsystem_of(call: str) -> str:
    for name, pattern in SUBSYSTEM_CALLS.items():
        if pattern.match(call):
            return name
    return "core"


def calls_by_subsystem(calls: dict[str, set[str]]) -> dict[str, list[str]]:
    grouped: dict[str, list[str]] = {}
    for call in sorted(calls):
        grouped.setdefault(subsystem_of(call), []).append(call)
    return grouped


def unbuilt_calls(pin: dict, calls: dict[str, set[str]]) -> list[str]:
    """Calls of mne_viz_sdl into a subsystem the pinned build leaves out (OpenGL is off everywhere)."""
    used = set(pin["subsystems"]["used"])
    return [f"{call} ({subsystem_of(call)}) in {', '.join(sorted(files))}" for call, files in sorted(calls.items())
            if subsystem_of(call) not in used | {"core"}]


def command_pin_check(args: argparse.Namespace) -> int:
    pin = load_pin()
    print(f"{PIN_FILE.name}: SDL {pin['version']} at {pin['commit']}, subsystems {', '.join(pin['subsystems']['used'])}")
    if external_version("SDL_VERSION") != pin["version"]:
        raise PinError(f"SDL_VERSION in {DEPS_ENV.name} is {external_version('SDL_VERSION')}, the pin {pin['version']}")
    missing = unbuilt_calls(pin, sdl_calls())
    if missing:
        raise PinError("mne_viz_sdl calls subsystems the pinned SDL is built without:\n  " + "\n  ".join(missing))
    if args.upstream:
        tag = pin["tag"]
        refs = run(["git", "ls-remote", pin["repository"], f"refs/tags/{tag}", f"refs/tags/{tag}^{{}}"], capture=True)
        commits = {ref: sha for sha, ref in (line.split() for line in refs.splitlines())}
        commit = commits.get(f"refs/tags/{tag}^{{}}", commits.get(f"refs/tags/{tag}"))
        print(f"upstream {tag}: {commit}")
        if commit != pin["commit"]:
            raise PinError(f"upstream {tag} is {commit}, the pin {pin['commit']}")
    return 0


def command_usage(_: argparse.Namespace) -> int:
    for subsystem, names in calls_by_subsystem(sdl_calls()).items():
        print(f"{subsystem} ({len(names)}): {' '.join(names)}")
    return 0


def command_checkout(args: argparse.Namespace) -> int:
    pin = load_pin()
    source = Path(args.dir).resolve()
    if source.exists() and any(source.iterdir()):
        raise PinError(f"{source} is not empty")
    run(["git", "clone", "--quiet", "--depth", "1", "--branch", pin["tag"], pin["repository"], str(source)])
    verify_source(pin, source)
    return 0


def verify_source(pin: dict, source: Path) -> None:
    head = run(["git", "rev-parse", "HEAD"], cwd=source, capture=True)
    if head != pin["commit"]:
        raise PinError(f"checked-out commit {head} is not the pinned {pin['commit']}")
    if run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=source, capture=True):
        raise PinError(f"{source} has local changes")


def cmake_options(pin: dict, platform: str, linkage: str) -> dict[str, str]:
    options = dict(pin["cmake"]["common"])
    options.update(pin["cmake"]["platforms"][platform])
    options.update(pin["cmake"]["linkage"][linkage])
    return options


def defined_names(header: Path) -> set[str]:
    return set(re.findall(r"^\s*#\s*define\s+(\w+)", header.read_text(encoding="utf-8"), re.MULTILINE))


def check_config(pin: dict, platform: str, build_dir: Path) -> list[Path]:
    """SDL_build_config.h of every configuration matches the pin: the subsystems off, the drivers on."""
    headers = sorted(build_dir.rglob("SDL_build_config.h"))
    if not headers:
        raise PinError(f"no SDL_build_config.h in {build_dir}")
    expected = {"defined": set(pin["config"]["common"]["defined"]) | set(pin["config"][platform]["defined"]),
                "undefined": set(pin["config"]["common"]["undefined"]) | set(pin["config"][platform]["undefined"])}
    for header in headers:
        names = defined_names(header)
        missing = sorted(expected["defined"] - names)
        extra = sorted(expected["undefined"] & names)
        if missing or extra:
            raise PinError(f"{header}: not defined {missing}, defined {extra}")
        print(f"{header.relative_to(build_dir)}: {len(expected['defined'])} names defined and "
              f"{len(expected['undefined'])} undefined as the pin says")
    return headers


def installed_library(platform: str, linkage: str) -> list[str]:
    return {
        ("linux", "dynamic"): ["lib/libSDL3.so.0"],
        ("linux", "static"): ["lib/libSDL3.a"],
        ("macos_arm64", "dynamic"): ["lib/libSDL3.0.dylib"],
        ("macos_arm64", "static"): ["lib/libSDL3.a"],
        ("windows", "dynamic"): ["bin/SDL3.dll", "lib/SDL3.lib"],
        ("windows", "static"): ["lib/SDL3-static.lib"],
    }[(platform, linkage)]


def command_build(args: argparse.Namespace) -> int:
    pin = load_pin()
    source = Path(args.source).resolve()
    prefix = Path(args.prefix).resolve()
    build_dir = Path(args.build_dir).resolve() if args.build_dir else source / "build" / f"mne-cpp-{args.linkage}"
    verify_source(pin, source)
    options = cmake_options(pin, args.platform, args.linkage)
    configure = ["cmake", "-S", str(source), "-B", str(build_dir), f"-DCMAKE_INSTALL_PREFIX={prefix}"]
    if args.platform == "windows":
        configure += ["-A", "x64"]
    elif shutil.which("ninja"):
        configure += ["-G", "Ninja"]
    configure += [f"-D{name}={value}" for name, value in options.items()]
    run(configure)
    headers = check_config(pin, args.platform, build_dir)
    build = ["cmake", "--build", str(build_dir), "--config", "Release"]
    if args.jobs:
        build += ["--parallel", str(args.jobs)]
    else:
        build += ["--parallel"]
    run(build)
    if prefix.exists():
        shutil.rmtree(prefix)
    run(["cmake", "--install", str(build_dir), "--config", "Release", "--prefix", str(prefix)])
    for required in [*installed_library(args.platform, args.linkage), "lib/cmake/SDL3/SDL3Config.cmake", "include/SDL3/SDL.h"]:
        if not (prefix / required).exists():
            raise PinError(f"{prefix / required} is missing")
    record = {
        "version": pin["version"], "repository": pin["repository"], "tag": pin["tag"], "commit": pin["commit"],
        "platform": args.platform, "linkage": args.linkage, "cmake_options": options,
        "subsystems": pin["subsystems"]["used"], "config_checked": [h.relative_to(build_dir).as_posix() for h in headers],
        "runner": {"system": host.system(), "machine": host.machine(), "image": os.environ.get("ImageOS", ""),
                   "image_version": os.environ.get("ImageVersion", "")},
    }
    (prefix / "BUILD_INFO.json").write_text(json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return 0


def command_package(args: argparse.Namespace) -> int:
    pin = load_pin()
    prefix = Path(args.prefix).resolve()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    for required in [*installed_library(args.platform, args.linkage), "BUILD_INFO.json"]:
        if not (prefix / required).exists():
            raise PinError(f"{prefix / required} is missing; run build first")
    archive = output / asset_name(pin, args.platform, args.linkage)
    files = sorted(path for path in prefix.rglob("*") if path.is_file() or path.is_symlink())
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as stream:
            for path in files:
                stream.write(path, path.relative_to(prefix).as_posix())
    else:
        def anonymous(info: tarfile.TarInfo) -> tarfile.TarInfo:
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            return info

        # Symbolic links stay links (libSDL3.dylib -> libSDL3.0.dylib); no user or group of the build machine
        with tarfile.open(archive, "w:gz") as stream:
            for path in files:
                stream.add(path, path.relative_to(prefix).as_posix(), recursive=False, filter=anonymous)
    print(f"{archive} ({archive.stat().st_size} bytes, {len(files)} files) SHA-256 {sha256(archive)}")
    return 0


def command_checksums(args: argparse.Namespace) -> int:
    output = Path(args.output).resolve()
    archives = sorted(path for path in output.iterdir() if path.name.startswith("sdl3_") and path.name.endswith((".tar.gz", ".zip")))
    if not archives:
        raise PinError(f"no archives in {output}")
    lines = [f"{sha256(path)}  {path.name}" for path in archives]
    (output / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
    return 0


def command_configure_check(args: argparse.Namespace) -> int:
    pin = load_pin()
    log = Path(args.log).read_text(encoding="utf-8", errors="replace")
    found = re.findall(r"mne_viz_sdl: SDL3 (\S+) from (.+)", log)
    if not found:
        raise PinError(f"{args.log}: mne_viz_sdl found no SDL3")
    version, location = found[-1]
    if version != pin["version"]:
        raise PinError(f"{args.log}: mne_viz_sdl uses SDL3 {version} from {location.strip()}, the pin is {pin['version']}")
    print(f"mne_viz_sdl: SDL3 {version} from {location.strip()}")
    if args.without_qt:
        if "MNE_BUILD_QT is OFF" not in log:
            raise PinError(f"{args.log}: the configuration builds with Qt")
        backends = dict(re.findall(r"^-- (\S+) window backends: (.*)$", log, re.MULTILINE))
        if not backends:
            raise PinError(f"{args.log}: no application with a window backend")
        wrong = sorted(f"{app} ({names.strip() or 'none'})" for app, names in backends.items() if names.split() != ["sdl"])
        if wrong:
            raise PinError(f"{args.log}: applications without the sdl backend only: {', '.join(wrong)}")
        print(f"without Qt; {len(backends)} applications on the sdl backend: {', '.join(sorted(backends))}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    pin_check = commands.add_parser("pin-check")
    pin_check.add_argument("--upstream", action="store_true", help="also compare the commit with upstream's tag (network)")
    pin_check.set_defaults(func=command_pin_check)
    commands.add_parser("usage").set_defaults(func=command_usage)
    checkout = commands.add_parser("checkout")
    checkout.add_argument("dir")
    checkout.set_defaults(func=command_checkout)
    build = commands.add_parser("build")
    build.add_argument("platform", choices=PLATFORMS)
    build.add_argument("linkage", choices=LINKAGES)
    build.add_argument("source")
    build.add_argument("prefix")
    build.add_argument("--build-dir")
    build.add_argument("--jobs", type=int, help="parallel jobs instead of one per core, e.g. on a shared machine")
    build.set_defaults(func=command_build)
    package = commands.add_parser("package")
    package.add_argument("platform", choices=PLATFORMS)
    package.add_argument("linkage", choices=LINKAGES)
    package.add_argument("prefix")
    package.add_argument("output")
    package.set_defaults(func=command_package)
    checksums = commands.add_parser("checksums")
    checksums.add_argument("output")
    checksums.set_defaults(func=command_checksums)
    configure_check = commands.add_parser("configure-check")
    configure_check.add_argument("log")
    configure_check.add_argument("--without-qt", action="store_true", help="also require Qt off and sdl-only applications")
    configure_check.set_defaults(func=command_configure_check)
    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except PinError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
