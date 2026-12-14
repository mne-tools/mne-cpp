#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Inventory of the public API of MNE-Python, mne-bids and mne-connectivity for the parity matrix (T24.1).
"""Inventory of the public API that the parity matrix (T24.1, D58) measures MNE-CPP against.

One record per public class, function and method of the pinned reference packages:

* **MNE-Python** is imported from the pinned reference environment (``reference_lock.json``). The namespaces are the
  ones of its API reference (``doc/api/*.rst`` of the release): the declared ``__all__`` where a namespace has one,
  otherwise every public name *defined* in that module. A class or function exported under several names is listed
  once, under the first namespace of :data:`MNE_NAMESPACES` (``mne.Covariance``, not ``mne.cov.Covariance``).
  The public methods of the core classes (:data:`MNE_METHOD_CLASSES`) are listed as ``<class>.<method>``.
* **mne-bids** and **mne-connectivity** are read from their source trees with :mod:`ast` (nothing is imported or
  installed), at the versions ``doc/parity/mne_python_parity.json`` pins.

The inventory is committed as ``doc/parity/mne_python_inventory.json``, so the Quality job can check the matrix
without MNE-Python. ``scripts/parity/parity_matrix.py --check`` re-runs the MNE-Python part whenever the pinned
``mne`` is importable and fails if the committed snapshot differs.

Usage::

    # in the pinned reference environment (scripts/parity/reference.py)
    python3 scripts/parity/parity_inventory.py \\
        --source mne-bids=<mne-bids-0.21.0 source tree> \\
        --source mne-connectivity=<mne_connectivity-0.9.0 sdist>
"""

from __future__ import annotations

import argparse
import ast
import importlib
import inspect
import json
import sys
import types
from pathlib import Path
from typing import Any, Dict, Iterable, List, Optional, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
DATA_FILE = REPO_ROOT / "doc" / "parity" / "mne_python_parity.json"
INVENTORY_FILE = REPO_ROOT / "doc" / "parity" / "mne_python_inventory.json"
SCHEMA = "mne-cpp.parity-inventory/1"

# The namespaces of MNE-Python's API reference, in the order that decides the canonical name of a symbol that several
# namespaces export.
MNE_NAMESPACES: List[str] = [
    "mne",
    "mne.io",
    "mne.io.kit",
    "mne.export",
    "mne.channels",
    "mne.preprocessing",
    "mne.preprocessing.eyetracking",
    "mne.preprocessing.ieeg",
    "mne.preprocessing.nirs",
    "mne.filter",
    "mne.chpi",
    "mne.baseline",
    "mne.event",
    "mne.epochs",
    "mne.evoked",
    "mne.annotations",
    "mne.cov",
    "mne.proj",
    "mne.rank",
    "mne.forward",
    "mne.bem",
    "mne.surface",
    "mne.transforms",
    "mne.coreg",
    "mne.source_space",
    "mne.source_estimate",
    "mne.morph",
    "mne.label",
    "mne.dipole",
    "mne.minimum_norm",
    "mne.beamformer",
    "mne.inverse_sparse",
    "mne.time_frequency",
    "mne.time_frequency.tfr",
    "mne.decoding",
    "mne.stats",
    "mne.stats.erp",
    "mne.simulation",
    "mne.simulation.metrics",
    "mne.viz",
    "mne.viz.eyetracking",
    "mne.viz.ui_events",
    "mne.report",
    "mne.gui",
    "mne.datasets",
    "mne.utils",
    "mne.cuda",
]

# Core classes whose public methods are rows of their own: an operation on a recording is a method in MNE-Python.
MNE_METHOD_CLASSES: List[str] = [
    "mne.io.Raw",
    "mne.Epochs",
    "mne.Evoked",
    "mne.SourceEstimate",
    "mne.Covariance",
    "mne.Info",
    "mne.Annotations",
    "mne.Forward",
    "mne.SourceSpaces",
    "mne.Label",
    "mne.Dipole",
    "mne.SourceMorph",
    "mne.preprocessing.ICA",
    "mne.time_frequency.Spectrum",
    "mne.time_frequency.AverageTFR",
    "mne.Report",
]

# Namespaces of the add-on packages, read from their source trees. ``__init__`` namespaces list what they import;
# module namespaces list the public names they define.
ADDON_NAMESPACES: Dict[str, List[Tuple[str, str]]] = {
    "mne-bids": [
        ("mne_bids", "mne_bids/__init__.py"),
        ("mne_bids.stats", "mne_bids/stats.py"),
        ("mne_bids.copyfiles", "mne_bids/copyfiles.py"),
    ],
    "mne-connectivity": [
        ("mne_connectivity", "mne_connectivity/__init__.py"),
        ("mne_connectivity.viz", "mne_connectivity/viz/__init__.py"),
    ],
}


class InventoryError(Exception):
    """The reference cannot be inventoried as pinned."""


# ---------------------------------------------------------------------------
# MNE-Python (imported).
# ---------------------------------------------------------------------------
def _is_deprecated(obj: Any) -> bool:
    if hasattr(obj, "_deprecated_original"):
        return True
    doc = inspect.getdoc(obj) or ""
    return doc.lstrip().startswith("DEPRECATED")


def _public_objects(module: types.ModuleType, namespace: str) -> Iterable[Tuple[str, Any]]:
    declared = getattr(module, "__all__", None)
    names = sorted(declared) if declared else sorted(dir(module))
    for name in names:
        if name.startswith("_"):
            continue
        try:
            obj = getattr(module, name)
        except ImportError as error:
            raise InventoryError(f"cannot import {namespace}.{name} ({error}); install the optional dependencies of "
                                 "the pinned MNE-Python (scikit-learn, nibabel)") from error
        if isinstance(obj, types.ModuleType) or not (inspect.isclass(obj) or inspect.isfunction(obj)):
            continue
        if not declared:
            # Without __all__ a namespace exports what it defines (or its private submodules define), not what it
            # imports from elsewhere.
            defined_in = getattr(obj, "__module__", "") or ""
            if defined_in != namespace and not defined_in.startswith(namespace + "."):
                continue
        yield name, obj


def _defining_class(cls: type, name: str) -> Optional[type]:
    for klass in cls.__mro__:
        if name in klass.__dict__:
            return klass
    return None


def _public_methods(cls: type) -> List[Tuple[str, Any]]:
    """Public methods of @p cls that MNE-Python defines (not those of dict, object or scikit-learn)."""
    methods = []
    for name in sorted(dir(cls)):
        if name.startswith("_"):
            continue
        owner = _defining_class(cls, name)
        if owner is None or not owner.__module__.startswith("mne"):
            continue
        raw = owner.__dict__[name]
        if isinstance(raw, property):
            continue
        member = getattr(cls, name)
        if not callable(member):
            continue
        methods.append((name, member))
    return methods


def _datasets_modules(mne: types.ModuleType) -> List[Tuple[str, types.ModuleType]]:
    """The dataset modules under mne.datasets (mne.datasets.sample, mne.datasets.brainstorm.bst_raw, ...)."""
    found: List[Tuple[str, types.ModuleType]] = []

    def walk(module: types.ModuleType, prefix: str, depth: int) -> None:
        for name in sorted(dir(module)):
            if name.startswith("_"):
                continue
            child = getattr(module, name, None)
            if not isinstance(child, types.ModuleType) or not child.__name__.startswith(prefix + "."):
                continue
            found.append((f"{prefix}.{name}", child))
            if depth < 2:
                walk(child, f"{prefix}.{name}", depth + 1)

    walk(mne.datasets, "mne.datasets", 1)
    return found


def mne_inventory(mne: types.ModuleType) -> List[Dict[str, Any]]:
    """One record per public class, function and core-class method of the imported @p mne."""
    records: Dict[str, Dict[str, Any]] = {}
    seen: Dict[int, str] = {}

    def add(namespace: str, name: str, obj: Any) -> None:
        if id(obj) in seen:
            return
        python = f"{namespace}.{name}"
        seen[id(obj)] = python
        records[python] = {
            "python": python,
            "package": "mne",
            "namespace": namespace,
            "kind": "class" if inspect.isclass(obj) else "function",
            "deprecated": _is_deprecated(obj),
        }

    modules: List[Tuple[str, types.ModuleType]] = []
    for namespace in MNE_NAMESPACES:
        module = mne if namespace == "mne" else importlib.import_module(namespace)
        modules.append((namespace, module))
        if namespace == "mne.datasets":
            modules.extend(_datasets_modules(mne))
    for namespace, module in modules:
        for name, obj in _public_objects(module, namespace):
            add(namespace, name, obj)

    for qualified in MNE_METHOD_CLASSES:
        namespace, _, class_name = qualified.rpartition(".")
        module = mne if namespace == "mne" else importlib.import_module(namespace)
        cls = getattr(module, class_name)
        canonical = seen.get(id(cls), qualified)
        for name, member in _public_methods(cls):
            python = f"{canonical}.{name}"
            records[python] = {
                "python": python,
                "package": "mne",
                "namespace": canonical,
                "kind": "method",
                "deprecated": _is_deprecated(member),
            }
    return [records[key] for key in sorted(records)]


# ---------------------------------------------------------------------------
# Add-on packages (read with ast from their source trees).
# ---------------------------------------------------------------------------
def _decorated_deprecated(node: ast.AST) -> bool:
    for decorator in getattr(node, "decorator_list", []):
        target = decorator.func if isinstance(decorator, ast.Call) else decorator
        name = target.attr if isinstance(target, ast.Attribute) else getattr(target, "id", "")
        if name == "deprecated":
            return True
    return False


def _definitions(path: Path) -> Dict[str, Dict[str, Any]]:
    """Top-level public classes and functions defined in the module at @p path."""
    tree = ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
    out: Dict[str, Dict[str, Any]] = {}
    for node in tree.body:
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)) and not node.name.startswith("_"):
            out[node.name] = {
                "kind": "class" if isinstance(node, ast.ClassDef) else "function",
                "deprecated": _decorated_deprecated(node),
            }
    return out


def _module_path(root: Path, package_dir: Path, node: ast.ImportFrom) -> Optional[Path]:
    """File of the module an ``from ... import`` in ``package_dir/__init__.py`` names."""
    if node.level:
        base = package_dir
        for _ in range(node.level - 1):
            base = base.parent
        parts = (node.module or "").split(".") if node.module else []
    else:
        parts = (node.module or "").split(".")
        base = root
    target = base.joinpath(*parts) if parts else base
    if target.with_suffix(".py").is_file():
        return target.with_suffix(".py")
    if (target / "__init__.py").is_file():
        return target / "__init__.py"
    return None


def _resolve(root: Path, path: Path, name: str, depth: int = 0) -> Optional[Dict[str, Any]]:
    """Kind of @p name as the module at @p path defines or re-exports it."""
    defined = _definitions(path)
    if name in defined:
        return defined[name]
    if depth > 4:
        return None
    tree = ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
    for node in tree.body:
        if isinstance(node, ast.ImportFrom) and any((alias.asname or alias.name) == name for alias in node.names):
            source = _module_path(root, path.parent, node)
            if source is not None:
                original = next(alias.name for alias in node.names if (alias.asname or alias.name) == name)
                return _resolve(root, source, original, depth + 1)
    return None


def addon_inventory(package: str, source: Path) -> List[Dict[str, Any]]:
    """Public classes and functions of an add-on package, read from its source tree @p source."""
    if package not in ADDON_NAMESPACES:
        raise InventoryError(f"unknown package {package}; known: {', '.join(sorted(ADDON_NAMESPACES))}")
    records: Dict[str, Dict[str, Any]] = {}
    for namespace, relative in ADDON_NAMESPACES[package]:
        path = source / relative
        if not path.is_file():
            raise InventoryError(f"{package}: {path} does not exist; is {source} the source tree of {package}?")
        if path.name == "__init__.py":
            tree = ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
            names = [alias.asname or alias.name for node in tree.body if isinstance(node, ast.ImportFrom)
                     for alias in node.names]
            for name in names:
                if name.startswith("_"):
                    continue
                kind = _resolve(source, path, name)
                if kind is None:
                    continue  # a submodule such as mne_bids.commands
                records[f"{namespace}.{name}"] = {"python": f"{namespace}.{name}", "package": package,
                                                  "namespace": namespace, **kind}
        else:
            for name, kind in _definitions(path).items():
                records[f"{namespace}.{name}"] = {"python": f"{namespace}.{name}", "package": package,
                                                  "namespace": namespace, **kind}
    return [records[key] for key in sorted(records)]


def source_version(source: Path) -> Optional[str]:
    """Version recorded in a source distribution (PKG-INFO), or None for a plain checkout."""
    info = source / "PKG-INFO"
    if not info.is_file():
        return None
    for line in info.read_text(encoding="utf-8").splitlines():
        if line.startswith("Version:"):
            return line.split(":", 1)[1].strip()
    return None


# ---------------------------------------------------------------------------
# Snapshot.
# ---------------------------------------------------------------------------
def pinned_packages(data_file: Path = DATA_FILE) -> Dict[str, str]:
    return dict(json.loads(data_file.read_text(encoding="utf-8"))["packages"])


def build_snapshot(packages: Dict[str, str], apis: List[Dict[str, Any]]) -> Dict[str, Any]:
    by_package: Dict[str, int] = {}
    for record in apis:
        by_package[record["package"]] = by_package.get(record["package"], 0) + 1
    return {
        "schema": SCHEMA,
        "generated_by": "scripts/parity/parity_inventory.py",
        "packages": packages,
        "namespaces": {
            "mne": MNE_NAMESPACES + ["mne.datasets.*"],
            **{package: [namespace for namespace, _ in spaces] for package, spaces in ADDON_NAMESPACES.items()},
        },
        "method_classes": MNE_METHOD_CLASSES,
        "summary": {"total": len(apis), "by_package": dict(sorted(by_package.items()))},
        "apis": sorted(apis, key=lambda record: record["python"]),
    }


def dump(snapshot: Dict[str, Any]) -> str:
    return json.dumps(snapshot, indent=1, ensure_ascii=False) + "\n"


def import_pinned_mne(version: str) -> types.ModuleType:
    """The installed mne if it is the pinned major.minor version."""
    import mne  # noqa: PLC0415 (only the inventory needs MNE-Python)

    if mne.__version__.split(".")[:2] != version.split(".")[:2]:
        raise InventoryError(f"the parity matrix pins MNE-Python {version} but {mne.__version__} is installed")
    return mne


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--source", action="append", default=[], metavar="PACKAGE=DIR",
                        help="source tree of an add-on package (mne-bids, mne-connectivity)")
    parser.add_argument("--out", type=Path, default=INVENTORY_FILE)
    args = parser.parse_args(argv)

    packages = pinned_packages()
    sources: Dict[str, Path] = {}
    for spec in args.source:
        package, _, directory = spec.partition("=")
        sources[package] = Path(directory)
    try:
        apis = mne_inventory(import_pinned_mne(packages["mne"]))
        for package in ADDON_NAMESPACES:
            if package not in sources:
                raise InventoryError(f"give the source tree of {package} {packages[package]} with "
                                     f"--source {package}=<dir>")
            found = source_version(sources[package])
            if found is not None and found != packages[package]:
                raise InventoryError(f"{sources[package]} is {package} {found}, the matrix pins {packages[package]}")
            apis.extend(addon_inventory(package, sources[package]))
    except InventoryError as error:
        sys.stderr.write(f"ERROR: {error}\n")
        return 2
    snapshot = build_snapshot(packages, apis)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(dump(snapshot), encoding="utf-8")
    print(f"Wrote {args.out}: {snapshot['summary']['total']} APIs {snapshot['summary']['by_package']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
