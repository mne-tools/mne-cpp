#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     November, 2026
#
#
# @brief    Fail when two MNE-CPP shared libraries define the same mne:: symbol or two headers the same class.
"""Check that no function or variable in namespace ``mne`` is defined by more than one library, and that every
class name is unique and named by meaning (``--classes``).

All libraries share the namespace ``mne``, so two libraries can define the same function by accident.
A dynamic build still links (each client binds to whichever library it finds first), but a static build
fails and the dynamic one silently runs whichever copy the loader picks. This lists the exported, strong
(non-weak) ``mne::`` symbols of every built ``libmne_*`` shared library and reports those defined twice.
Inline functions and template instantiations are weak and are not reported.

``--classes`` checks the sources and needs no build (D30, T13.8). It collects every class, struct and enum class
defined at namespace scope in the headers under ``src/libs`` (nested classes, forward declarations, template
specialisations and classes in a ``detail`` or anonymous namespace do not count; private headers do, because names
are unique across the SDK) and fails

* when a name is defined in two different headers (both locations are listed), and
* when a name starts with a library abbreviation (``library_abbreviations`` in
  ``scripts/quality/class_name_policy.json``) as a CamelCase prefix: ``InvOperator`` starts with ``Inv``,
  ``InverseOperator`` does not; the all-capitals form counts too (``PreprocessingOperator``). Real names of formats, standards
  and tools (``Fiff``, ``Edf``, ``BrainVision``, ``Bids``, ``Lsl``, ``FreeSurfer``) are not abbreviations.

Today's prefix offenders are listed in ``prefix_offenders``; the list may only shrink. A class that is not listed
fails, and so does a listed class that is gone or no longer an offender (the entry is stale: delete it, or run
``--update``, which only drops stale entries).

Usage
-----
    python3 scripts/quality/check_duplicate_symbols.py out/Release/lib    # built libraries
    python3 scripts/quality/check_duplicate_symbols.py --classes          # class names in the sources
    python3 scripts/quality/check_duplicate_symbols.py --classes --update # drop stale prefix offenders

Exit codes
----------
    0   every mne:: symbol is defined once; class names are unique and none is a new prefix offender
    1   duplicates, a new prefix offender or a stale ratchet entry (they are listed)
    2   no libraries found, nm failed, nothing to check or an unreadable policy
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpp_declarations  # noqa: E402

PREFIXES = ("_ZN3mne", "__ZN3mne", "_ZNK3mne", "__ZNK3mne")
CLASS_POLICY = Path(__file__).resolve().parent / "class_name_policy.json"


def strong_symbols_darwin(nm_output: str) -> set[str]:
    """Strong external definitions from ``nm -gUm`` output (Mach-O)."""
    symbols = set()
    for line in nm_output.splitlines():
        if "weak" in line or " external " not in line:
            continue
        name = line.rsplit(" ", 1)[-1]
        if name.startswith(PREFIXES):
            symbols.add(name)
    return symbols


def strong_symbols_elf(nm_output: str) -> set[str]:
    """Strong external definitions from ``nm -D --defined-only`` output (ELF): types T, D, B, R."""
    symbols = set()
    for line in nm_output.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[1] in "TDBR" and parts[2].startswith(PREFIXES):
            symbols.add(parts[2])
    return symbols


def library_symbols(library: Path) -> set[str]:
    if sys.platform == "darwin":
        out = subprocess.run(["nm", "-gUm", str(library)], capture_output=True, text=True, check=True).stdout
        return strong_symbols_darwin(out)
    out = subprocess.run(["nm", "-D", "--defined-only", str(library)], capture_output=True, text=True, check=True).stdout
    return strong_symbols_elf(out)


def duplicates(per_library: dict[str, set[str]]) -> dict[str, list[str]]:
    owners: dict[str, list[str]] = defaultdict(list)
    for library, symbols in per_library.items():
        for symbol in symbols:
            owners[symbol].append(library)
    return {symbol: sorted(libs) for symbol, libs in owners.items() if len(libs) > 1}


def demangle(symbols: list[str]) -> list[str]:
    try:
        out = subprocess.run(["c++filt"], input="\n".join(symbols), capture_output=True, text=True, check=True).stdout
        return out.splitlines()
    except (OSError, subprocess.CalledProcessError):
        return symbols


def check_libraries(lib_dir: Path) -> int:
    libraries = sorted(p for p in lib_dir.glob("libmne_*") if p.suffix in (".so", ".dylib") and not p.is_symlink())
    if not libraries:
        print(f"no libmne_* shared libraries in {lib_dir}")
        return 2
    try:
        per_library = {lib.name: library_symbols(lib) for lib in libraries}
    except (OSError, subprocess.CalledProcessError) as exc:
        print(f"nm failed: {exc}")
        return 2

    found = duplicates(per_library)
    if not found:
        print(f"PASS: {len(libraries)} libraries, every mne:: symbol defined once.")
        return 0
    names = sorted(found)
    for name, readable in zip(names, demangle(names)):
        print(f"  {readable}: {', '.join(found[name])}")
    print(f"FAIL: {len(found)} mne:: symbol(s) defined by more than one library; keep one definition.")
    return 1


# ----------------------------------------------------------------------------------------------------------------
# Class names (D30)
# ----------------------------------------------------------------------------------------------------------------


def duplicate_classes(decls: list[cpp_declarations.ClassDecl]) -> dict[str, list[cpp_declarations.ClassDecl]]:
    """Class names defined in more than one header, with every definition."""
    by_name: dict[str, list[cpp_declarations.ClassDecl]] = defaultdict(list)
    for decl in decls:
        by_name[decl.name].append(decl)
    return {name: sorted(found, key=lambda d: (d.header, d.line)) for name, found in sorted(by_name.items())
            if len({d.header for d in found}) > 1}


def abbreviation_prefix(name: str, abbreviations: list[str], real_names: list[str] = ()) -> str | None:
    """The library abbreviation ``name`` starts with as a CamelCase prefix, or None.

    ``Inv`` matches ``InvOperator`` and ``INVOperator`` but not ``Inverse`` or ``Invalid``; a name that starts with
    a real name (``FreeSurferSurface``) never matches.
    """
    if any(name.startswith(real) for real in real_names):
        return None
    for abbreviation in abbreviations:
        size = len(abbreviation)
        if name.startswith(abbreviation) and len(name) > size and (name[size].isupper() or name[size].isdigit()):
            return abbreviation
        upper = abbreviation.upper()
        if (size > 1 and upper != abbreviation and name.startswith(upper) and len(name) > size + 1
                and name[size].isupper() and name[size + 1].islower()):
            return abbreviation
    return None


def prefix_offenders(decls: list[cpp_declarations.ClassDecl], policy: dict[str, Any]) -> list[dict[str, str]]:
    """Every class whose name starts with a library abbreviation."""
    abbreviations = list(policy.get("library_abbreviations", []))
    real_names = list(policy.get("real_names", []))
    found = []
    for decl in decls:
        prefix = abbreviation_prefix(decl.name, abbreviations, real_names)
        if prefix is not None:
            found.append({"name": decl.name, "header": decl.header, "library": decl.library, "prefix": prefix})
    return sorted(found, key=lambda e: (e["library"], e["header"], e["name"]))


def ratchet(offenders: list[dict[str, str]], policy: dict[str, Any]) -> tuple[list[dict[str, str]], list[dict[str, str]]]:
    """(new offenders not listed, stale listed entries)."""
    listed = {(e.get("name"), e.get("header")) for e in policy.get("prefix_offenders", [])}
    current = {(e["name"], e["header"]) for e in offenders}
    new = [e for e in offenders if (e["name"], e["header"]) not in listed]
    stale = [e for e in policy.get("prefix_offenders", []) if (e.get("name"), e.get("header")) not in current]
    return new, stale


def load_class_policy(path: Path) -> dict[str, Any]:
    return json.loads(path.read_text(encoding="utf-8"))


def check_classes(libs_dir: Path, root: Path, policy_path: Path, update: bool = False) -> int:
    try:
        policy = load_class_policy(policy_path)
    except (OSError, ValueError) as exc:
        print(f"unreadable policy {policy_path}: {exc}")
        return 2
    decls = cpp_declarations.collect_classes(libs_dir, root)
    if not decls:
        print(f"no class definitions in the headers under {libs_dir}")
        return 2
    status = 0
    found = duplicate_classes(decls)
    for name, places in found.items():
        print(f"  {name}: " + ", ".join(f"{d.header}:{d.line}" for d in places))
    if found:
        print(f"FAIL: {len(found)} class name(s) defined in more than one header; class names are unique across "
              "the SDK (D30).")
        status = 1

    offenders = prefix_offenders(decls, policy)
    new, stale = ratchet(offenders, policy)
    if update and stale:
        stale_keys = {(e.get("name"), e.get("header")) for e in stale}
        policy["prefix_offenders"] = [e for e in policy.get("prefix_offenders", [])
                                      if (e.get("name"), e.get("header")) not in stale_keys]
        policy_path.write_text(json.dumps(policy, indent=2) + "\n", encoding="utf-8")
        print(f"dropped {len(stale)} stale prefix offender(s) from {policy_path.name}")
        stale = []
    for entry in new:
        print(f"  {entry['header']}: {entry['name']} starts with the library abbreviation '{entry['prefix']}'")
    if new:
        print(f"FAIL: {len(new)} class name(s) start with a library abbreviation; name the class for what it is "
              "(D30, T13.8).")
        status = 1
    for entry in stale:
        print(f"  {entry.get('header')}: {entry.get('name')} is listed but no longer a prefix offender")
    if stale:
        print(f"FAIL: {len(stale)} stale entr(y/ies) in prefix_offenders of {policy_path.name}; delete them "
              "(or run --classes --update).")
        status = 1
    if status == 0:
        print(f"PASS: {len(decls)} classes, every name defined once; {len(offenders)} listed prefix offender(s) "
              "left (T13.8).")
    return status


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("lib_dir", type=Path, nargs="?", help="directory with the built libmne_* shared libraries")
    ap.add_argument("--classes", action="store_true", help="check the class names in the sources (no build needed)")
    ap.add_argument("--libs-dir", type=Path, default=cpp_declarations.LIBS_DIR, help="library sources (src/libs)")
    ap.add_argument("--root", type=Path, default=cpp_declarations.REPO_ROOT, help="paths are reported relative to it")
    ap.add_argument("--policy", type=Path, default=CLASS_POLICY, help="class_name_policy.json")
    ap.add_argument("--update", action="store_true", help="with --classes: drop stale prefix offenders")
    args = ap.parse_args(argv)

    if args.lib_dir is None and not args.classes:
        ap.print_usage()
        print("nothing to check: give a library directory and/or --classes")
        return 2
    status = 0
    if args.classes:
        status = max(status, check_classes(args.libs_dir, args.root, args.policy, args.update))
    if args.lib_dir is not None:
        status = max(status, check_libraries(args.lib_dir))
    return status


if __name__ == "__main__":
    sys.exit(main())
