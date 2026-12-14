#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""Build ONNX Runtime from its pinned source (scripts/ci/onnxruntime_pin.json) into MNE-CPP's archives.

Used by .github/workflows/toolchain.yml (toolchain onnxruntime); runs the same locally. Subcommands:

  pin-check                       validate the pin file; with --upstream, print what upstream has at the tag
  checkout <dir>                  fetch upstream (microsoft/onnxruntime; --repository: the mirror or another copy)
                                  at the pinned commit with its submodules and verify them
  build <platform> <src> <stage>  run tools/ci_build/build.py with the pinned arguments and install into <stage>
  package <platform> <src> <stage> <out>
                                  lay <stage> out like Microsoft's release archives, add the licences and
                                  BUILD_INFO.json, write the archive onnxruntime_<token>_<platform>.<ext> to <out>
  checksums <out>                 write SHA256SUMS for the archives in <out>
  review-approved                 exit 0 if the pin's review is approved, 1 otherwise

Platforms: linux, macos_arm64, windows, wasm. Every check fails closed: a commit, submodule or deps.txt that
differs from the pin stops the build.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform as host
import shutil
import subprocess
import sys
import tarfile
import time
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
PIN_FILE = REPO_ROOT / "scripts" / "ci" / "onnxruntime_pin.json"
DEPS_ENV = REPO_ROOT / "src" / "3rdparty" / "external_deps.env"
PLATFORMS = ("linux", "macos_arm64", "windows", "wasm")
LICENCE_FILES = ("LICENSE", "ThirdPartyNotices.txt", "README.md", "VERSION_NUMBER", "docs/Privacy.md")


class PinError(RuntimeError):
    """A source or build that does not match the pin."""


def load_pin(path: Path = PIN_FILE) -> dict:
    pin = json.loads(path.read_text(encoding="utf-8"))
    for key in ("version", "upstream", "mirror", "source", "review", "build"):
        if key not in pin:
            raise PinError(f"{path}: missing '{key}'")
    for where, commit in (("upstream", pin["upstream"]["commit"]), ("mirror", pin["mirror"]["commit"])):
        if len(commit) != 40 or any(c not in "0123456789abcdef" for c in commit):
            raise PinError(f"{path}: {where}.commit '{commit}' is not a full lower-case SHA-1")
    if pin["mirror"]["commit"] != pin["upstream"]["commit"]:
        raise PinError(f"{path}: the mirror commit differs from the upstream commit; record the patches in the review first")
    if set(pin["build"]["platforms"]) != set(PLATFORMS):
        raise PinError(f"{path}: build.platforms must be {', '.join(PLATFORMS)}")
    return pin


def external_version(name: str) -> str:
    for line in DEPS_ENV.read_text(encoding="utf-8").splitlines():
        if line.startswith(f"{name}="):
            return line.split("=", 1)[1].strip()
    raise PinError(f"{DEPS_ENV}: no {name}")


def token(pin: dict) -> str:
    return pin["version"].replace(".", "")


def asset_name(pin: dict, platform: str) -> str:
    return pin["build"]["platforms"][platform]["asset"].format(token=token(pin))


def run(command: list[str], cwd: Path | None = None, capture: bool = False) -> str:
    print("+", " ".join(command), flush=True)
    result = subprocess.run(command, cwd=cwd, check=True, text=True, stdout=subprocess.PIPE if capture else None)
    return result.stdout.rstrip() if capture else ""


def run_bytes(command: list[str], cwd: Path | None = None) -> bytes:
    print("+", " ".join(command), flush=True)
    return subprocess.run(command, cwd=cwd, check=True, stdout=subprocess.PIPE).stdout


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def submodule_commits(source: Path) -> dict[str, str]:
    """Every submodule, recursively, by path relative to the source, with its checked-out commit."""
    status = run(["git", "submodule", "status", "--recursive"], cwd=source, capture=True)
    commits = {}
    for line in status.splitlines():
        fields = line[1:].split()
        if line[:1] in "-U":
            raise PinError(f"submodule {fields[1]} is not checked out cleanly: '{line}'")
        commits[fields[1]] = fields[0]
    return commits


def verify_source(pin: dict, source: Path) -> dict:
    """Check the commit, the submodules and deps.txt against the pin; return the source record."""
    head = run(["git", "rev-parse", "HEAD"], cwd=source, capture=True)
    if head != pin["upstream"]["commit"]:
        raise PinError(f"checked-out commit {head} is not the pinned {pin['upstream']['commit']}")
    if run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=source, capture=True):
        raise PinError(f"{source} has local changes")
    commits = submodule_commits(source)
    if commits != pin["source"]["submodules"]:
        raise PinError(f"submodules {json.dumps(commits, sort_keys=True)} differ from the pin {json.dumps(pin['source']['submodules'], sort_keys=True)}")
    # The committed file (git status above found the checkout clean): ONNX Runtime's .gitattributes (text=auto)
    # checks text out with native line endings, CRLF on Windows
    deps = hashlib.sha256(run_bytes(["git", "cat-file", "blob", "HEAD:cmake/deps.txt"], cwd=source)).hexdigest()
    if deps != pin["source"]["deps_txt_sha256"]:
        raise PinError(f"cmake/deps.txt has SHA-256 {deps}, the pin {pin['source']['deps_txt_sha256']}")
    origin = run(["git", "remote", "get-url", "origin"], cwd=source, capture=True)
    return {"repository": origin, "commit": head, "submodules": commits, "deps_txt_sha256": deps}


def command_pin_check(args: argparse.Namespace) -> int:
    pin = load_pin()
    print(f"{PIN_FILE.name}: ONNX Runtime {pin['version']} at {pin['upstream']['commit']}, review {pin['review']['status']}")
    if external_version("ONNXRUNTIME_VERSION") != pin["version"]:
        raise PinError(f"ONNXRUNTIME_VERSION in {DEPS_ENV.name} is {external_version('ONNXRUNTIME_VERSION')}, the pin {pin['version']}")
    if args.upstream:
        tag = pin["upstream"]["tag"]
        refs = run(["git", "ls-remote", pin["upstream"]["repository"], f"refs/tags/{tag}", f"refs/tags/{tag}^{{}}"], capture=True)
        commits = {ref: sha for sha, ref in (line.split() for line in refs.splitlines())}
        commit = commits.get(f"refs/tags/{tag}^{{}}", commits.get(f"refs/tags/{tag}"))
        print(f"upstream {tag}: {commit}")
        if commit != pin["upstream"]["commit"]:
            raise PinError(f"upstream {tag} is {commit}, the pin {pin['upstream']['commit']}")
    return 0


def command_checkout(args: argparse.Namespace) -> int:
    pin = load_pin()
    source = Path(args.dir).resolve()
    if source.exists() and any(source.iterdir()):
        raise PinError(f"{source} is not empty")
    source.mkdir(parents=True, exist_ok=True)
    commit = pin["upstream"]["commit"]
    run(["git", "init", "--quiet"], cwd=source)
    run(["git", "remote", "add", "origin", args.repository or pin["upstream"]["repository"]], cwd=source)
    run(["git", "fetch", "--depth", "1", "origin", commit], cwd=source)
    run(["git", "checkout", "--quiet", "--detach", "FETCH_HEAD"], cwd=source)
    run(["git", "submodule", "update", "--init", "--recursive", "--depth", "1"], cwd=source)
    record = verify_source(pin, source)
    print(json.dumps(record, indent=2, sort_keys=True))
    if args.record:
        Path(args.record).write_text(json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return 0


def build_arguments(pin: dict, platform: str, build_dir: Path) -> list[str]:
    settings = pin["build"]["platforms"][platform]
    common = [] if settings.get("replace_common") else list(pin["build"]["common"])
    values = {"emscripten_version": external_version("EMSCRIPTEN_VERSION")}
    arguments = [argument.format(**values) for argument in common + settings["arguments"]]
    return ["--build_dir", str(build_dir), "--update", "--build", *arguments]


def command_build(args: argparse.Namespace) -> int:
    pin = load_pin()
    source = Path(args.source).resolve()
    stage = Path(args.stage).resolve()
    build_dir = Path(args.build_dir).resolve() if args.build_dir else source / "build" / "mne-cpp"
    record = verify_source(pin, source)
    if args.platform == "wasm":
        # build.py installs --emsdk_version into the emsdk submodule, whose pinned checkout may predate it: move it
        # to the emsdk tag of that version (EMSCRIPTEN_VERSION) and record the commit
        version = external_version("EMSCRIPTEN_VERSION")
        emsdk = source / "cmake" / "external" / "emsdk"
        run(["git", "fetch", "--depth", "1", "origin", f"refs/tags/{version}:refs/tags/{version}"], cwd=emsdk)
        run(["git", "checkout", "--quiet", "--detach", f"refs/tags/{version}"], cwd=emsdk)
        record["emsdk_tag"] = {version: run(["git", "rev-parse", "HEAD"], cwd=emsdk, capture=True)}
        run([sys.executable, str(REPO_ROOT / "scripts" / "ci" / "patch_ort_mlas_fp16_wasm.py")], cwd=source)
        record["patches"] = {"scripts/ci/patch_ort_mlas_fp16_wasm.py": run(["git", "diff", "--stat"], cwd=source, capture=True)}
    arguments = build_arguments(pin, args.platform, build_dir)
    if args.jobs:
        arguments[arguments.index("--parallel")] = f"--parallel={args.jobs}"
    # FetchContent downloads the dependencies of cmake/deps.txt (each checked against its SHA-1); GitHub refuses
    # archive downloads now and then, so a failed build is retried in the same build directory
    for attempt in range(1, args.attempts + 1):
        try:
            run([sys.executable, str(source / "tools" / "ci_build" / "build.py"), *arguments], cwd=source)
            break
        except subprocess.CalledProcessError:
            if attempt == args.attempts:
                raise
            print(f"build attempt {attempt}/{args.attempts} failed, retrying", flush=True)
            time.sleep(30)
    config = build_dir / "Release"
    if args.platform == "wasm":
        stage.mkdir(parents=True, exist_ok=True)
        (stage / "include").mkdir(exist_ok=True)
        (stage / "lib").mkdir(exist_ok=True)
        for header in (source / "include" / "onnxruntime" / "core" / "session").iterdir():
            if header.suffix in (".h", ".inc"):
                shutil.copy2(header, stage / "include")
        # The bundle of every static library of the runtime, under the name find_library(onnxruntime) looks for
        bundle = config / "libonnxruntime_webassembly.a"
        if not bundle.exists():
            raise PinError(f"{bundle} is missing")
        shutil.copy2(bundle, stage / "lib" / "libonnxruntime.a")
    else:
        run(["cmake", "--install", str(config), "--config", "Release", "--prefix", str(stage)])
    record["arguments"] = arguments
    record["runner"] = {"system": host.system(), "machine": host.machine(), "image": os.environ.get("ImageOS", ""), "image_version": os.environ.get("ImageVersion", "")}
    (stage / "BUILD_INFO.json").write_text(json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return 0


def layout(platform: str, source: Path, stage: Path) -> None:
    """Microsoft's archive layout: headers flat in include/, libraries in lib/, licences at the top."""
    nested = stage / "include" / "onnxruntime"
    if nested.is_dir():
        for header in nested.iterdir():
            shutil.move(str(header), stage / "include" / header.name)
        nested.rmdir()
    lib64 = stage / "lib64"
    if lib64.is_dir() and not (stage / "lib").exists():
        lib64.rename(stage / "lib")
    if platform == "macos_arm64":
        shutil.copy2(source / "include" / "onnxruntime" / "core" / "providers" / "coreml" / "coreml_provider_factory.h", stage / "include")
    if platform == "windows":
        # The CMake package refers to bin/*.dll; FindOnnxRuntime and mne_ml_onnx look next to the import library
        for dll in (stage / "bin").glob("*.dll"):
            shutil.copy2(dll, stage / "lib" / dll.name)
    for name in LICENCE_FILES:
        shutil.copy2(source / name, stage / Path(name).name)
    (stage / "GIT_COMMIT_ID").write_text(run(["git", "rev-parse", "HEAD"], cwd=source, capture=True) + "\n", encoding="utf-8")

    library = {"linux": "lib/libonnxruntime.so", "macos_arm64": "lib/libonnxruntime.dylib", "windows": "lib/onnxruntime.lib", "wasm": "lib/libonnxruntime.a"}[platform]
    for required in (stage / "include" / "onnxruntime_cxx_api.h", stage / library):
        if not required.exists():
            raise PinError(f"{required} is missing")


def command_package(args: argparse.Namespace) -> int:
    pin = load_pin()
    source = Path(args.source).resolve()
    stage = Path(args.stage).resolve()
    output = Path(args.output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    layout(args.platform, source, stage)
    archive = output / asset_name(pin, args.platform)
    files = sorted(path for path in stage.rglob("*") if path.is_file() or path.is_symlink())
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as stream:
            for path in files:
                stream.write(path, path.relative_to(stage).as_posix())
    else:
        with tarfile.open(archive, "w:gz") as stream:
            for path in files:
                stream.add(path, path.relative_to(stage).as_posix(), recursive=False)
    print(f"{archive} ({archive.stat().st_size} bytes, {len(files)} files) SHA-256 {sha256(archive)}")
    return 0


def command_checksums(args: argparse.Namespace) -> int:
    output = Path(args.output).resolve()
    archives = sorted(path for path in output.iterdir() if path.name.startswith("onnxruntime_") and path.name.endswith((".tar.gz", ".zip")))
    if not archives:
        raise PinError(f"no archives in {output}")
    lines = [f"{sha256(path)}  {path.name}" for path in archives]
    (output / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
    return 0


def command_review_approved(_: argparse.Namespace) -> int:
    review = load_pin()["review"]
    approved = review["status"] == "approved" and all(review["reviewed"].get(key) for key in ("by", "date", "scope"))
    print(f"review {review['status']}" + ("" if approved else ": the archives are built but not published"))
    return 0 if approved else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    pin_check = commands.add_parser("pin-check")
    pin_check.add_argument("--upstream", action="store_true", help="also compare the commit with upstream's tag (network)")
    pin_check.set_defaults(func=command_pin_check)
    checkout = commands.add_parser("checkout")
    checkout.add_argument("dir")
    checkout.add_argument("--record", help="write the verified source record (JSON) here")
    checkout.add_argument("--repository", help="fetch the pinned commit from another repository than upstream, e.g. the mirror when upstream is unreachable")
    checkout.set_defaults(func=command_checkout)
    build = commands.add_parser("build")
    build.add_argument("platform", choices=PLATFORMS)
    build.add_argument("source")
    build.add_argument("stage")
    build.add_argument("--build-dir")
    build.add_argument("--jobs", type=int, help="parallel jobs instead of one per core, e.g. on a shared machine")
    build.add_argument("--attempts", type=int, default=5, help="tries of build.py (default 5)")
    build.set_defaults(func=command_build)
    package = commands.add_parser("package")
    package.add_argument("platform", choices=PLATFORMS)
    package.add_argument("source")
    package.add_argument("stage")
    package.add_argument("output")
    package.set_defaults(func=command_package)
    checksums = commands.add_parser("checksums")
    checksums.add_argument("output")
    checksums.set_defaults(func=command_checksums)
    approved = commands.add_parser("review-approved")
    approved.set_defaults(func=command_review_approved)
    args = parser.parse_args()
    try:
        return args.func(args)
    except PinError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
