#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Validate manifests of MNE Launcher against their JSON Schema, their signature and their archives.
"""Validate manifests of MNE Launcher (T28.1, D63).

Checks each manifest against doc/schemas/launcher-manifest.schema.json (with the ``jsonschema`` package) and the rules
mne_engine's ``ComponentManifest::parse()`` adds (unique ids, no reserved ids, dependencies in the manifest at their
versions); with ``--public-key`` its signature file manifest.json.sig; with ``--check-archives`` the size and SHA-256 of
every archive that is a local file. ``--self-test`` (the Quality job) checks the schema itself and validates a manifest
that make_manifest.py builds from a small staged installation, signed with a throwaway key.

Usage
-----
    python3 scripts/release/validate_launcher_manifest.py repo/manifest.json [--public-key HEX] [--check-archives]
    python3 scripts/release/validate_launcher_manifest.py --self-test

Exit codes
----------
    0   valid
    1   problems were found (they are listed)
    2   a file cannot be read, or jsonschema is missing
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import launcher_signing  # noqa: E402
import make_manifest  # noqa: E402


def validate(path: Path, public_keys: list[bytes], check_archives: bool) -> list[str]:
    """The problems of one manifest."""
    try:
        text = path.read_bytes()
        manifest = json.loads(text)
    except (OSError, ValueError) as error:
        return [f"{path}: cannot be read ({error})"]
    problems = [f"{path}: {problem}" for problem in make_manifest.check_manifest(manifest)]
    if public_keys:
        signature = path.with_name(path.name + ".sig")
        if not signature.is_file():
            problems.append(f"{signature}: missing")
        elif launcher_signing.verify_signature_file(text, signature.read_text(encoding="utf-8"), public_keys) is None:
            problems.append(f"{signature}: no signature of the given keys matches")
    if check_archives:
        for component in manifest.get("components", []):
            for archive in component.get("archives", []):
                url = archive.get("url", "")
                if "://" in url:
                    continue
                local = (path.parent / url) if not os.path.isabs(url) else Path(url)
                if not local.is_file():
                    problems.append(f"{path}: the archive {url} of {component.get('id')} is missing")
                elif local.stat().st_size != archive.get("size") or make_manifest.sha256_of(local) != archive.get("sha256"):
                    problems.append(f"{path}: the archive {url} of {component.get('id')} does not match its size and SHA-256")
    return problems


def self_test() -> list[str]:
    """The schema is a valid JSON Schema and a manifest built from a small stage is valid and signed."""
    import jsonschema  # noqa: PLC0415

    jsonschema.Draft202012Validator.check_schema(json.loads(make_manifest.SCHEMA_FILE.read_text(encoding="utf-8")))
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch)
        stage = root / "stage"
        (stage / "bin").mkdir(parents=True)
        (stage / "lib").mkdir()
        (stage / "resources").mkdir()
        tool = stage / "bin" / "mne_show_fiff"
        tool.write_text("tool")
        tool.chmod(0o755)
        (stage / "lib" / "libmne_base.so").write_text("library")
        (stage / "resources" / "settings.json").write_text("{}")
        key_file = root / "key.hex"
        make_manifest.main(["keygen", "--out", str(key_file)])
        code = make_manifest.main(["build", "--stage", str(stage), "--out", str(root / "repo"), "--version", "3.0.0", "--channel", "nightly",
                                   "--serial", "1", "--platform", "linux", "--arch", "x86_64", "--key", str(key_file)])
        if code != 0:
            return ["make_manifest.py build failed"]
        key = launcher_signing.public_key(launcher_signing.read_seed(path=str(key_file)))
        return validate(root / "repo" / "manifest.json", [key], True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("manifests", nargs="*", help="manifest.json files")
    parser.add_argument("--public-key", action="append", default=[], help="a trusted public key (64 hex digits); may be repeated")
    parser.add_argument("--check-archives", action="store_true", help="check the local archives' size and SHA-256")
    parser.add_argument("--self-test", action="store_true", help="check the schema and a manifest built by make_manifest.py")
    args = parser.parse_args(argv)
    try:
        import jsonschema  # noqa: F401, PLC0415
    except ImportError:
        print("validate_launcher_manifest: the jsonschema package is missing (pip install jsonschema)", file=sys.stderr)
        return 2
    problems: list[str] = []
    if args.self_test:
        problems += self_test()
    keys = [bytes.fromhex(key) for key in args.public_key]
    for manifest in args.manifests:
        problems += validate(Path(manifest), keys, args.check_archives)
    for problem in problems:
        print(problem, file=sys.stderr)
    if not problems:
        print(f"OK: {len(args.manifests) + (1 if args.self_test else 0)} manifest(s) valid")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
