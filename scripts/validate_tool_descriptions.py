#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Run every command-line tool with --describe-json and validate its description (T15.1, D50).
"""Run every command-line tool of a build with ``--describe-json`` and validate what it prints.

Every tool describes itself (``CommandLineParser::describe_json()``), so the MCP gateway ``mne_mcp`` can offer it to
agents with a typed input schema, and with annotations derived from its effects. This script checks each description:

1. The tool exits 0 and prints one JSON object ``{"schema": "mne-cpp.tool-description/1", "name": <the executable>,
   "version", "description", "effects", "effects_declared", "writes_files", "json_result", "progress",
   "input_schema", "options", "arguments"}`` (and ``"result_schema"`` with ``--json``).
2. ``effects`` are effect names of the command registry; a tool that only reads declares ``["observe"]``.
3. ``input_schema`` is a JSON Schema 2020-12 object schema: ``additionalProperties`` false, ``required`` names its
   properties, and every property says how it is spelled (``x-option``) or where it stands (``x-positional``), has
   a JSON type, a default of that type, and a path role (``x-path``) of ``input``, ``output`` or ``unknown``.
4. With the ``jsonschema`` package installed, ``input_schema`` and ``result_schema`` pass the 2020-12 meta-schema.
5. With ``--check-results``, run each structured tool on a small fixture and validate its output against
   ``result_schema``. All edits and generated files stay in a temporary directory.

The tools are those of ``mne_mcp.json`` in the folder (the manifest the build writes next to ``mne_mcp``), else every
``mne_*`` executable in it.

Usage
-----
    python3 scripts/validate_tool_descriptions.py out/Release/bin [--version 3.0.0] [--list-json] [--check-results]

Exit codes
----------
    0   every description is valid
    1   problems were found (they are listed)
    2   the folder holds no tools
"""

from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Dict, List, NoReturn, Optional, Tuple

SCHEMA_ID = "mne-cpp.tool-description/1"
JSON_SCHEMA_2020 = "https://json-schema.org/draft/2020-12/schema"
EFFECTS = {"observe", "configure", "acquire", "record", "stimulate", "write_file", "network", "consent"}
TYPES = {"object", "array", "string", "number", "integer", "boolean", "null"}
PATH_ROLES = {"input", "output", "unknown"}
FIELDS: Dict[str, type] = {
    "schema": str, "name": str, "version": str, "description": str, "effects": list, "effects_declared": bool,
    "writes_files": bool, "json_result": bool, "progress": bool, "input_schema": dict, "options": list, "arguments": list,
}
TIMEOUT_S = 60
StructuredTools = Dict[str, Tuple[Path, Dict[str, Any]]]


def tool_files(folder: Path) -> List[Path]:
    """The tools of a folder: those of its mne_mcp.json, else every mne_* executable."""
    suffix = ".exe" if os.name == "nt" else ""
    manifest = folder / "mne_mcp.json"
    if manifest.is_file():
        names = json.loads(manifest.read_text(encoding="utf-8")).get("tools", [])
        return [folder / f"{name}{suffix}" for name in names if (folder / f"{name}{suffix}").is_file()]
    found = []
    for path in sorted(folder.iterdir()):
        if path.name.startswith("mne_") and path.is_file() and os.access(path, os.X_OK) and path.name != f"mne_mcp{suffix}":
            found.append(path)
    return found


def matches_type(value: Any, json_type: Any) -> bool:
    """Whether a default value has the JSON type of its schema."""
    types = json_type if isinstance(json_type, list) else [json_type]
    for kind in types:
        if kind == "string" and isinstance(value, str):
            return True
        if kind == "boolean" and isinstance(value, bool):
            return True
        if kind == "integer" and isinstance(value, int) and not isinstance(value, bool):
            return True
        if kind == "number" and isinstance(value, (int, float)) and not isinstance(value, bool):
            return True
        if kind == "array" and isinstance(value, list):
            return True
        if kind == "object" and isinstance(value, dict):
            return True
    return False


def check_property(name: str, schema: Any, problems: List[str]) -> None:
    """Checks one property of an input schema."""
    where = f"input_schema.properties.{name}"
    if not isinstance(schema, dict):
        problems.append(f"{where}: not an object")
        return
    json_type = schema.get("type")
    if json_type not in TYPES:
        problems.append(f"{where}: type {json_type!r} is no JSON type")
        return
    option = schema.get("x-option")
    positional = schema.get("x-positional")
    if option is None and positional is None:
        problems.append(f"{where}: neither x-option nor x-positional")
    if option is not None and (not isinstance(option, str) or not option.startswith("-")):
        problems.append(f"{where}: x-option {option!r} is no option")
    if positional is not None and (not isinstance(positional, int) or positional < 0):
        problems.append(f"{where}: x-positional {positional!r} is no position")
    if json_type == "boolean" and option is None:
        problems.append(f"{where}: a flag needs x-option")
    if "x-path" in schema and schema["x-path"] not in PATH_ROLES:
        problems.append(f"{where}: x-path {schema['x-path']!r} is not one of {sorted(PATH_ROLES)}")
    item = schema.get("items", schema) if json_type == "array" else schema
    if "default" in schema and not matches_type(schema["default"], json_type):
        problems.append(f"{where}: default {schema['default']!r} is not of type {json_type}")
    if "enum" in item and (not isinstance(item["enum"], list) or not item["enum"]):
        problems.append(f"{where}: enum is no list of values")
    for bound in ("minimum", "maximum"):
        if bound in item and not isinstance(item[bound], (int, float)):
            problems.append(f"{where}: {bound} is no number")


def check_description(description: Any, executable: str, version: Optional[str], meta: Any) -> List[str]:
    """The problems of one description."""
    problems: List[str] = []
    if not isinstance(description, dict):
        return ["the description is no JSON object"]
    for field, kind in FIELDS.items():
        if not isinstance(description.get(field), kind):
            problems.append(f"{field}: missing or not a {kind.__name__}")
    if problems:
        return problems
    if description["schema"] != SCHEMA_ID:
        problems.append(f"schema is {description['schema']!r}, not {SCHEMA_ID!r}")
    if description["name"] != executable:
        problems.append(f"name is {description['name']!r}, not {executable!r}")
    if version and description["version"] != version:
        problems.append(f"version is {description['version']!r}, not {version!r}")
    if not description["description"].strip():
        problems.append("description is empty")
    effects = description["effects"]
    if not effects or any(effect not in EFFECTS for effect in effects):
        problems.append(f"effects {effects!r} are not effect names of the registry")
    if "write_file" in effects and not description["writes_files"]:
        problems.append("effects name write_file, writes_files is false")
    schema = description["input_schema"]
    if schema.get("$schema") != JSON_SCHEMA_2020:
        problems.append(f"input_schema.$schema is not {JSON_SCHEMA_2020}")
    if schema.get("type") != "object" or not isinstance(schema.get("properties"), dict):
        problems.append("input_schema is no object schema")
        return problems
    if schema.get("additionalProperties") is not False:
        problems.append("input_schema.additionalProperties is not false")
    properties = schema["properties"]
    for name in schema.get("required", []):
        if name not in properties:
            problems.append(f"input_schema.required names {name!r}, which is no property")
    for name, property_schema in properties.items():
        check_property(name, property_schema, problems)
    positions = sorted(p["x-positional"] for p in properties.values() if isinstance(p, dict) and isinstance(p.get("x-positional"), int))
    if positions != list(range(len(positions))):
        problems.append(f"input_schema: positions {positions} are not 0, 1, ...")
    if description["json_result"] != isinstance(description.get("result_schema"), dict):
        problems.append("result_schema must be there exactly when json_result is true")
    if meta is not None:
        for key in ("input_schema", "result_schema"):
            if isinstance(description.get(key), dict):
                try:
                    meta.check_schema(description[key])
                except Exception as error:  # jsonschema.exceptions.SchemaError
                    problems.append(f"{key} fails the JSON Schema 2020-12 meta-schema: {getattr(error, 'message', error)}")
    return problems


def result_cases(work: Path) -> Dict[str, List[str]]:
    """Provide one successful invocation per structured tool, including tools that edit FIFF in place."""
    root = Path(__file__).resolve().parents[1]
    tests = root / "src/tests"
    forward = tests / "test_tool_forward_surface/data"
    raw = str(forward / "fwd_meas.fif")
    preproc = tests / "test_tool_preproc_helpers/data"
    conversion = tests / "test_tool_conversion_extended/data"
    (work / "epoch-events.txt").write_text("50 0 1\n110 0 1\n200 0 2\n", encoding="utf-8")
    evoked = str(preproc / "evoked_nobase-ave.fif")
    shutil.copyfile(preproc / "run1_raw.fif", work / "add-raw.fif")
    shutil.copyfile(preproc / "run1_raw.fif", work / "history-raw.fif")
    shutil.copyfile(preproc / "stim16_raw.fif", work / "fix-raw.fif")
    shutil.copyfile(raw, work / "coil-raw.fif")
    (work / "triggers.txt").write_text("50 42\n1649 99\n", encoding="utf-8")
    shutil.copyfile(preproc / "skip_raw.fif", work / "skip-raw.fif")
    surfaces = work / "subjects/tiny/surf"
    surfaces.mkdir(parents=True)
    for hemi in ("lh", "rh"):
        shutil.copyfile(tests / f"test_tool_screenshot_regression/data/subjects/tiny/surf/{hemi}.white",
                        surfaces / f"{hemi}.white")
        shutil.copyfile(forward / f"subjects/from/surf/{hemi}.sphere.reg", surfaces / f"{hemi}.sphere")
    shutil.copyfile(raw, work / "compare-raw.fif")
    shutil.copyfile(raw, work / "mark-raw.fif")
    shutil.copyfile(raw, work / "rename-raw.fif")
    (work / "bad.txt").write_text("EEG 001\n", encoding="utf-8")
    (work / "aliases.txt").write_text("EEG 001:Cz\n", encoding="utf-8")
    (work / "points.txt").write_text("0.01 -0.02 0.03\n", encoding="utf-8")
    (work / "empty.mna").write_text('{"mna_version":"1.0","name":"empty","pipeline":[]}', encoding="utf-8")
    return {
        "mne_add_to_meas_info": ["--add", str(preproc / "meas_add.fif"), "--dest", "add-raw.fif"],
        "mne_add_triggers": ["--raw", str(preproc / "run1_raw.fif"), "--trg", "triggers.txt", "--out", "trigger-raw.fif"],
        "mne_average_forward_solutions": ["--fwd", str(forward / "fwd_a-fwd.fif"), "--fwd", str(forward / "fwd_b-fwd.fif"),
                                          "--weights", "1,3", "--out", "weighted-fwd.fif"],
        "mne_change_baselines": ["--meas", evoked, "--bmin", "-0.05", "--bmax", "0", "--out", "baseline-ave.fif"],
        "mne_change_nave": ["--meas", evoked, "--nave", "17", "--out", "changed-ave.fif"],
        "mne_check_eeg_locations": ["--meas", raw],
        "mne_check_surface": ["--surf", str(forward / "sphere_fit.surf")],
        "mne_collect_transforms": ["--meas", raw, "--out", "collected-trans.fif"],
        "mne_compare_fif_files": ["--file1", raw, "--file2", "compare-raw.fif"],
        "mne_compensate_data": ["--in", str(tests / "test_fwd_ctf_comp_python/data/ctf_grade3_raw.fif"),
                                "--grade", "0", "--out", "ctf-raw.fif"],
        "mne_copy_processing_history": ["--from", str(tests / "test_fiff_stream_python/data/sss_history_raw.fif"),
                                        "--to", "history-raw.fif"],
        "mne_cov2proj": ["--cov", str(preproc / "expected_run1-cov.fif"), "--nproj", "2", "--out", "cov-proj.fif"],
        "mne_create_comp_data": ["--in", str(preproc / "comp_matrix.txt"), "--kind", "101", "--out", "ctf-comp.fif"],
        "mne_dacq_annotator": ["--meas", str(preproc / "run1_raw.fif"), "--stim-ch", "STI 014", "--thresh", "0.5",
                               "--out", "events.eve"],
        "mne_evoked_data_summary": ["--meas", evoked],
        "mne_fit_sphere_to_surf": ["--surf", str(forward / "sphere_fit.surf"), "--out", "fit.txt"],
        "mne_convert_ctf_markers": ["--ds", str(conversion / "synth.ds"), "--out", "ctf-events.txt"],
        "mne_convert_lspcov": ["--meas", str(conversion / "lspcov-meas-raw.fif"),
                               "--lspcov", str(conversion / "lspcov.lsp"),
                               "--out", "converted-cov.fif", "--outasc", "converted.txt"],
        "mne_ctf2fiff": ["--ds", str(conversion / "synth.ds"), "--out", "ctf-raw.fif"],
        "mne_epochs2mat": ["--raw", str(preproc / "run1_raw.fif"), "--event", "epoch-events.txt",
                           "--event-id", "1", "--out", "epochs", "--tmin", "-0.0125", "--tmax", "0.0125"],
        "mne_eximia2fiff": ["--nxe", str(tests / "test_tool_data_pipeline/data/eximia.nxe"),
                            "--out", "eximia-raw.fif"],
        "mne_raw2mat": ["--raw", str(preproc / "run1_raw.fif"), "--from", "108", "--to", "112", "--out", "raw.mat"],
        "mne_fix_mag_coil_types": ["coil-raw.fif"],
        "mne_fix_stim14": ["fix-raw.fif"],
        "mne_forward_solution": ["--meg", "--eeg", "--accurate", "--src", str(forward / "fwd-src.fif"), "--meas", raw,
                                 "--notrans", "--origin", "0:0:40", "--eegrad", "90", "--mindist", "0", "--fwd", "sphere-fwd.fif"],
        "mne_list_bem": ["--bem", str(tests / "test_fwd_python/data/one-layer-bem.fif"), "--id", "1", "--out", "bem.txt"],
        "mne_list_coil_def": ["--coildef", str(root / "resources/general/coilDefinitions/coil_def.dat")],
        "mne_list_proj": ["--meas", raw],
        "mne_list_source_space": ["--src", str(forward / "fwd-src.fif")],
        "mne_make_derivations": ["--in", str(preproc / "derivations.txt"), "--out", "derivations.fif"],
        "mne_make_eeg_layout": ["--fif", raw, "--out", "eeg.lout"],
        "mne_make_morph_maps": ["--subjects_dir", str(forward / "subjects"), "--from", "from", "--to", "to",
                                "--out", "from-to-morph.fif"],
        "mne_make_source_space": ["--subjects_dir", "subjects", "--subject", "tiny", "--surf", "white",
                                  "--oct", "2", "--src", "tiny-oct-2-src.fif"],
        "mne_make_sphere_bem": ["--ico", "0", "--origin", "10,20,30", "--radii", "90,60,75",
                                "--conductivity", "0.4,0.3,0.005", "--out", "shells-bem.fif"],
        "mne_mark_bad_channels": ["--fif", "mark-raw.fif", "--bad", "bad.txt"],
        "mne_morph_labels": ["--subjects_dir", str(forward / "subjects"), "--from", "from", "--to", "to",
                             "--hemi", "lh", "--label", str(forward / "lh.input.label"), "--out", "mapped-lh.label"],
        "mne_prepare_bem_model": ["--bem", str(forward / "vol_bem.fif"), "--method", "constant", "--sol", "inner-sol.fif"],
        "mne_rename_channels": ["--fif", "rename-raw.fif", "--alias", "aliases.txt"],
        "mne_sensor_locations": ["--meas", raw, "--out", "sensors.txt"],
        "mne_show_fiff": ["--in", raw],
        "mne_show_mna": ["empty.mna"],
        "mne_toggle_skips": ["--raw", "skip-raw.fif"],
        "mne_transform_points": ["--trans", raw, "--from", "head", "--to", "device", "--in", "points.txt",
                                 "--out", "device.txt"],
        "mne_volume_source_space": ["--bem", str(forward / "vol_bem.fif"), "--grid", "20", "--mindist", "5",
                                    "--exclude", "11", "--out", "volume-src.fif"],
    }


def mat5_doubles(file: Path) -> Dict[str, Any]:
    """Read the real double matrices in the small, uncompressed MAT5 export fixtures."""
    data = file.read_bytes()
    if data[126:128] != b"IM":
        raise ValueError("expected little-endian MAT5 output")
    matrices = {}
    pos = 128
    while pos < len(data):
        kind, size = struct.unpack_from("<II", data, pos)
        end = pos + 8 + size
        if kind != 14 or end > len(data):
            raise ValueError("incomplete MATLAB matrix")
        rows, cols = struct.unpack_from("<ii", data, pos + 32)
        tag, length = struct.unpack_from("<II", data, pos + 40)
        if tag >> 16:  # small data element
            length = tag >> 16
            name_start = pos + 44
            values = pos + 48
        else:
            name_start = pos + 48
            values = name_start + (length + 7) // 8 * 8
        name = data[name_start:name_start + length].decode("ascii")
        if struct.unpack_from("<II", data, values) != (9, rows * cols * 8) or end != values + 8 + rows * cols * 8:
            raise ValueError(f"{name}: wrong MAT5 double payload length")
        matrices[name] = (rows, cols, struct.unpack_from(f"<{rows * cols}d", data, values + 8))
        pos = end
    return matrices


def check_scientific_result(name: str, result: Dict[str, Any], work: Path) -> Optional[str]:
    """Cross-check reported quantities against MNE-Python and analytic fixtures."""
    forward = Path(__file__).resolve().parents[1] / "src/tests/test_tool_forward_surface/data"
    lead_field = {"channels": 18, "sources": 8, "lead_field_columns": 24, "fiff_coord_frame": 4,
                  "fixed_orientation": False, "gradients": False}
    expected = {
        "mne_add_to_meas_info": {"file": "add-raw.fif", "tags_added": 6},
        "mne_add_triggers": {"file": "trigger-raw.fif", "channel": "STI 014", "first_sample": 50, "last_sample": 1649,
                             "triggers_added": 2},
        "mne_copy_processing_history": {"file": "history-raw.fif"},
        "mne_create_comp_data": {"file": "ctf-comp.fif", "kind": 101, "calibrated": True, "rows": 2, "columns": 3},
        "mne_dacq_annotator": {"file": "events.eve", "written": True},
        "mne_convert_ctf_markers": {"file": "ctf-events.txt", "sfreq_hz": 600, "samples_per_trial": 8,
                                    "pretrigger_samples": 2, "event_samples": [5, 8, 10], "event_ids": [1, 2, 1]},
        "mne_convert_lspcov": {"files": ["converted.txt", "converted-cov.fif"], "channels": 3,
                               "channel_names": ["EEG 001", "EEG 002", "EEG 003"]},
        "mne_ctf2fiff": {"file": "ctf-raw.fif", "channels": 7, "samples": 16, "sfreq_hz": 600,
                         "trials": 2, "samples_per_trial": 8, "device_to_head_available": False},
        # mne.Epochs uses even rounding at +/-2.5 samples, excludes the incomplete first epoch.
        "mne_epochs2mat": {"directory": "epochs", "event_samples": [110], "skipped_samples": [50],
                           "channels": 5, "samples_per_epoch": 5, "sfreq_hz": 200, "event_id": 1,
                           "first_offset": -2, "last_offset": 2},
        "mne_eximia2fiff": {"file": "eximia-raw.fif", "channels": 64, "samples": 100, "sfreq_hz": 1450,
                            "digitization_points": 0, "trailing_bytes": 0},
        "mne_raw2mat": {"file": "raw.mat", "channels": 5, "samples": 5, "sfreq_hz": 200,
                        "first_sample": 108, "last_sample": 112},
        "mne_fix_mag_coil_types": {"files": [{"file": "coil-raw.fif", "magnetometers": 0, "magnes": 0, "cleared": 0}]},
        "mne_fix_stim14": {"files": [{"file": "fix-raw.fif", "bits_kept": 8, "ranges_fixed": 1, "samples_fixed": 20}]},
        "mne_change_baselines": {"file": "baseline-ave.fif", "start_s": -0.05, "end_s": 0, "samples_per_set": [11, 11]},
        "mne_compensate_data": {"file": "ctf-raw.fif", "input_grade": 3, "output_grade": 0, "channels": 36,
                                "first_sample": 0, "last_sample": 20},
        "mne_cov2proj": {"file": "cov-proj.fif", "channels": 4, "projectors": 2, "fiff_kind": 1},
        "mne_make_derivations": {"file": "derivations.fif", "inputs": ["EEG 001", "EEG 002", "EEG 003", "EEG 004"],
                                 "outputs": ["bipolar 12", "weighted", "mean 34"]},
        "mne_toggle_skips": {"file": "skip-raw.fif", "disabled": 1, "enabled": 0},
        "mne_average_forward_solutions": {"file": "weighted-fwd.fif", "weights": [0.25, 0.75], **lead_field},
        "mne_forward_solution": {"file": "sphere-fwd.fif", **lead_field},
        "mne_make_source_space": {"file": "tiny-oct-2-src.fif", "subject": "tiny", "surface": "white",
                                  "selection": "oct-2", "fiff_coord_frame": 5, "left_sources": 18, "right_sources": 18,
                                  "left_triangles": 32, "right_triangles": 32},
        "mne_make_sphere_bem": {"file": "shells-bem.fif", "vertices_per_shell": 12,
                                "triangles_per_shell": 20, "fiff_coord_frame": 4},
        "mne_fit_sphere_to_surf": {"file": "fit.txt", "vertices": 642},
        "mne_morph_labels": {"file": "mapped-lh.label", "from": "from", "to": "to", "hemisphere": "lh",
                             "input_vertices": 40, "output_vertices": 40},
        "mne_prepare_bem_model": {"file": "inner-sol.fif", "surfaces": 1, "method": "constant", "unknowns": 320},
        "mne_volume_source_space": {"file": "volume-src.fif", "grid_mm": 20, "mindist_mm": 5, "exclude_mm": 11,
                                    "boundary_id": 1, "fiff_coord_frame": 5, "points": 810, "active_points": 169},
    }
    if name not in expected:
        return None
    for key, value in expected[name].items():
        if result[key] != value:
            return f"{key}: expected {value!r}, got {result[key]!r}"
    if name == "mne_dacq_annotator":
        oracle_path = forward.parents[1] / "test_tool_preproc_helpers/data/preproc_oracle.json"
        oracle = json.loads(oracle_path.read_text(encoding="utf-8"))["run1_events"]
        if [[event["sample"], event["before"], event["after"]] for event in result["events"]] != oracle:
            return "trigger positions or codes differ from MNE-Python find_events"
    if name == "mne_epochs2mat" and [Path(f) for f in result["files"]] != [Path("epochs/epoch_001.mat")]:
        return "expected exactly one MAT file for the selected, complete epoch"
    for item in result["files"] if "files" in result else [result["file"]]:
        output = work / (item["file"] if isinstance(item, dict) else item)
        if not output.is_file() or not output.stat().st_size:
            return f"missing or empty output: {output.name}"
    if name in ("mne_raw2mat", "mne_epochs2mat"):
        matrices = mat5_doubles(output)
        first = result["first_sample"] if name == "mne_raw2mat" else result["first_offset"]
        times = tuple((first + i) / 200 for i in range(5))
        if matrices["times"] != (1, 5, times) or matrices["sfreq"] != (1, 1, (200.0,)):
            return "incorrect MAT time origin, sample spacing or sampling frequency"
        rows, cols, data = matrices["data"]
        # mne.io.read_raw_fif("run1_raw.fif").get_data(start=58, stop=63), first_samp=50.
        eeg = [-1.4974978057580302e-6, 3.7220104331936454e-7, 1.1082045148214092e-6,
               1.5455826769539271e-6, -9.643762268751743e-7]
        if (rows, cols) != (5, 5) or data[4::5] != (0, 0, 1, 1, 1) or any(
                not math.isclose(x, y, rel_tol=1e-10) for x, y in zip(data[::5], eeg)):
            return "MAT channel order, calibrated EEG samples or trigger timing differ from MNE-Python"
    if name in ("mne_convert_ctf_markers", "mne_convert_lspcov"):
        oracle_path = forward.parents[1] / "test_tool_conversion_extended/data/conversion_oracle.json"
        oracle = json.loads(oracle_path.read_text(encoding="utf-8"))
        if name == "mne_convert_ctf_markers":
            events = [[sample, 0, code] for sample, code in oracle["ctf_markers"]["events"]]
            if [list(map(int, row.split())) for row in output.read_text().splitlines()] != events:
                return "CTF event samples or codes differ from MNE-Python"
        else:
            matrix = [list(map(float, row.split())) for row in (work / result["files"][0]).read_text().splitlines()
                      if not row.startswith("#")]
            cov = oracle["lspcov"]["cov"]
            if len(matrix) != len(cov) or any(
                    len(row) != len(ref) or any(not math.isclose(x, y, rel_tol=1e-8) for x, y in zip(row, ref))
                    for row, ref in zip(matrix, cov)):
                return "LISP covariance differs from MNE-Python"
    if name == "mne_cov2proj":
        # Descending numpy.linalg.eigvalsh on the MNE-Python noise covariance.
        oracle = [4.384476741062258e-12, 4.189084052994179e-12]
        if len(result["eigenvalues"]) != len(oracle) or any(
                abs(x - y) > 1e-10 * y for x, y in zip(result["eigenvalues"], oracle)):
            return "projectors do not correspond to the leading covariance eigenvalues"
    if name == "mne_fit_sphere_to_surf":
        fit = [*result["center_m"], result["radius_m"]]
        for line in (forward / "sphere_fit_reference.txt").read_text(encoding="utf-8").splitlines()[1:]:
            if any(abs(x - float(y)) >= 2e-4 for x, y in zip(fit, line.split())):
                return "sphere center or radius differs from the reference by at least 0.2 mm"
    if name == "mne_make_sphere_bem":
        if any(abs(x - y) >= 1e-7 for x, y in zip(result["origin_m"], (0.01, 0.02, 0.03))):
            return "incorrect sphere origin in head coordinates (m)"
        shells = result["shells"]
        if [shell["id"] for shell in shells] != [1, 3, 4]:
            return "expected inner skull, outer skull and scalp in radius order"
        for shell, radius, sigma in zip(shells, (0.060, 0.075, 0.090), (0.3, 0.005, 0.4)):
            if abs(shell["radius_m"] - radius) >= 1e-7 or abs(shell["conductivity_s_per_m"] - sigma) >= 1e-7:
                return "incorrect shell radius or conductivity pairing"
    if name == "mne_morph_labels":
        reference = (forward / "morphed-lh.label").read_text(encoding="utf-8").splitlines()[2:]
        mapped = output.read_text(encoding="utf-8").splitlines()[2:]
        if len(mapped) != result["output_vertices"] or len(reference) != len(mapped):
            return "incorrect label size"
        for actual, oracle in zip(mapped, reference):
            a, b = actual.split(), oracle.split()
            if a[0] != b[0] or any(abs(float(a[i]) - float(b[i])) >= 1e-4 for i in range(1, 4)):
                return "wrong destination vertex or white-surface location in mm"
    return None


def reject_nonfinite(value: str) -> NoReturn:
    """Python accepts NaN and Infinity by default, but neither is a JSON number."""
    raise ValueError(f"{value} is not valid JSON")


def check_results(tools: StructuredTools, meta: Any) -> Dict[str, List[str]]:
    """Check both directions so losing --json and adding it without a case both fail."""
    failures: Dict[str, List[str]] = {}
    with tempfile.TemporaryDirectory(prefix="mne-cli-") as directory:
        work = Path(directory)
        cases = result_cases(work)
        for name in sorted(cases.keys() - tools.keys()):
            failures[name] = ["expected a tool with a structured result"]
        for name, (path, schema) in sorted(tools.items()):
            if name not in cases:
                failures[name] = ["add a --json invocation to result_cases()"]
                continue
            try:
                run = subprocess.run([str(path.resolve()), "--json", *cases[name]], cwd=work, capture_output=True,
                                     encoding="utf-8", timeout=TIMEOUT_S, check=False)
                if run.returncode:
                    failures[name] = [f"--json exited with {run.returncode}: {run.stderr.strip()[-300:]}"]
                    continue
                result = json.loads(run.stdout, parse_constant=reject_nonfinite)
            except (OSError, ValueError, subprocess.TimeoutExpired) as error:
                failures[name] = [f"--json failed: {error}"]
                continue
            error = next(meta(schema).iter_errors(result), None)
            if error is not None:
                failures[name] = [f"result_schema mismatch at {error.json_path}: {error.message[:300]}"]
                continue
            try:
                issue = check_scientific_result(name, result, work)
                if issue:
                    failures[name] = [issue]
            except (OSError, ValueError, IndexError, KeyError, struct.error) as error:
                failures[name] = [f"cannot check result: {error}"]
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path, help="Folder of the tools, e.g. out/Release/bin.")
    parser.add_argument("--version", help="The version every tool must report.")
    parser.add_argument("--list-json", action="store_true", help="List the tools that write a --json result.")
    parser.add_argument("--check-results", action="store_true", help="Run all structured tools and validate their results (requires jsonschema).")
    args = parser.parse_args()

    tools = tool_files(args.folder) if args.folder.is_dir() else []
    if not tools:
        print(f"error: {args.folder} holds no command-line tools", file=sys.stderr)
        return 2
    try:
        from jsonschema import Draft202012Validator as meta  # type: ignore[import-not-found]
    except ImportError:
        if args.check_results:
            parser.error("--check-results requires the jsonschema package")
        meta = None
        print("note: the jsonschema package is not installed; the meta-schema check is skipped", file=sys.stderr)

    failures: Dict[str, List[str]] = {}
    structured: StructuredTools = {}
    for path in tools:
        executable = path.stem if os.name == "nt" else path.name
        try:
            run = subprocess.run([str(path), "--describe-json"], capture_output=True, text=True, timeout=TIMEOUT_S, check=False)
        except subprocess.TimeoutExpired:
            failures[executable] = [f"--describe-json did not finish within {TIMEOUT_S} s"]
            continue
        if run.returncode != 0:
            failures[executable] = [f"--describe-json exited with {run.returncode}: {run.stderr.strip()[:300]}"]
            continue
        try:
            description = json.loads(run.stdout)
        except json.JSONDecodeError as error:
            failures[executable] = [f"--describe-json printed no JSON: {error}"]
            continue
        problems = check_description(description, executable, args.version, meta)
        if problems:
            failures[executable] = problems
        elif description.get("json_result"):
            structured[executable] = (path, description["result_schema"])

    valid = len(tools) - len(failures)
    if args.check_results and not failures:
        failures.update(check_results(structured, meta))
        if not failures:
            print(f"Validated {len(structured)} --json results against their schemas")
    for executable, problems in sorted(failures.items()):
        print(f"{executable}:")
        for problem in problems:
            print(f"  {problem}")
    print(f"{valid} of {len(tools)} tools describe themselves validly; {len(structured)} write a --json result")
    if args.list_json:
        for executable in sorted(structured):
            print(f"  --json: {executable}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
