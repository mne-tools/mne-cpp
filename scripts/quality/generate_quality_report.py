#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    2.4.0
# @date     September, 2026
#
#
# @brief    Regenerate every baseline report of the project version and the combined quality dashboard.
"""One command for the quality baseline of the version under development.

Regenerates, from the working tree plus the pinned CI evidence in
``doc/release/v<version>`` (the version of ``src/CMakeLists.txt``, T0.2):

* ``test-inventory.{json,md}``          (``audit_tests.py``)
* ``api-evidence-baseline.{json,md}``   (``audit_api_evidence.py``)
* ``visual-baseline.{json,md}``         (``audit_visual_assets.py``)
* ``maintainability-baseline.{json,md}`` (``audit_maintainability.py``)
* ``parity-baseline.{json,md}``         (``audit_parity_baseline.py``)
* ``qt-usage-baseline.{json,md}``       (``audit_qt_usage.py``; libraries, tools and applications, G13)
* ``quality-baseline.{json,md}``        gate-by-gate dashboard

``coverage-baseline.json`` and ``ci-test-results.json`` are inputs, not
outputs: both are imported from a named CI run because neither can be measured
from a checkout without building.  ``mne-python-gap.json`` is likewise
an input produced by ``scripts/parity/gap_analysis.py`` against the pinned
MNE-Python install, and ``parity-matrix.json`` one of
``scripts/parity/parity_matrix.py`` with the ratchet of
``parity_matrix_policy.json`` (T24.1).

Usage
-----
    python3 scripts/quality/generate_quality_report.py            # regenerate
    python3 scripts/quality/generate_quality_report.py --check    # CI: fail if any report is stale
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any, Callable
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parent))
import audit_api_evidence  # noqa: E402
import audit_example_figures  # noqa: E402
import audit_maintainability  # noqa: E402
import audit_parity_baseline  # noqa: E402
import audit_qt_usage  # noqa: E402
import audit_tests  # noqa: E402
import audit_visual_assets  # noqa: E402
import check_coverage_gate  # noqa: E402
import release_paths  # noqa: E402
import render_quality_pages  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "compliance"))
import generate_soup  # noqa: E402
import traceability  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
VERSION = release_paths.project_version(REPO_ROOT)
RELEASE_DIR = release_paths.release_dir(REPO_ROOT)
# The Qt usage report tracks a v3.0.0 gate (G13); it lives with the release evidence.
QT_RELEASE_DIR = RELEASE_DIR

# Coverage thresholds from the G2 table of doc/dev-notes/v<version>-requirements.md; G3 asks every eligible API
# for an example.
THRESHOLDS = {
    **release_paths.coverage_thresholds(release_paths.requirements_doc(REPO_ROOT).read_text(encoding="utf-8")),
    "example_eligible_backed": 100.0,
}


# Coverage summaries before 3.0 name the scopes after src/libraries and src/applications
_SCOPE_NAMES = {"libraries": ("libs", "libraries"), "libs": ("libs", "libraries"),
                "applications": ("apps", "applications"), "apps": ("apps", "applications"), "tools": ("tools",)}


def _scope(scopes: dict, name: str) -> dict:
    """The totals of scope *name* under its current or pre-3.0 key."""
    return next(scopes[key] for key in _SCOPE_NAMES[name] if key in scopes)


def _json(data: dict[str, Any]) -> str:
    return json.dumps(data, indent=2) + "\n"


def _load(name: str) -> dict[str, Any]:
    return json.loads((RELEASE_DIR / name).read_text(encoding="utf-8"))


def _pct(part: int, whole: int) -> float | None:
    return round(100.0 * part / whole, 2) if whole else None


def section_reports() -> dict[str, tuple[dict[str, Any], Callable[[dict[str, Any]], str]]]:
    return {
        "test-inventory": (
            audit_tests.build_inventory(REPO_ROOT, audit_tests.load_ci_evidence(audit_tests.CI_EVIDENCE)),
            audit_tests.render_markdown,
        ),
        "api-evidence-baseline": (audit_api_evidence.build_report(), audit_api_evidence.render_markdown),
        "visual-baseline": (audit_visual_assets.build_report(), audit_visual_assets.render_markdown),
        "maintainability-baseline": (audit_maintainability.build_report(), audit_maintainability.render_markdown),
        "parity-baseline": (audit_parity_baseline.build_report(), audit_parity_baseline.render_markdown),
    }


def _parity_matrix() -> dict[str, Any]:
    """The summary of the parity matrix (T24.1) and the floor of its ratchet."""
    summary = _load("parity-matrix.json")["summary"]
    policy = json.loads((Path(__file__).resolve().parent / "parity_matrix_policy.json").read_text(encoding="utf-8"))
    return {
        "apis": summary["total"],
        "in_scope": summary["in_scope"],
        "by_status": summary["by_status"],
        "parity_share": summary["parity_share"],
        "parity_share_floor": policy["parity_share_floor"],
    }


UBM_WORKFLOWS = {
    "mne_analyze": "MNE Analyze: offline decoding and probe export",
    "mne_scan": "MNE Scan: replay accuracy, event timing and latency",
    "mne_browse": "MNE Browse: embedding search and annotation parity",
}


DECODING_WORKFLOWS = {
    "speech_envelope": "Reconstruct the speech envelope",
    "attended_speaker": "Identify the attended speaker",
    "speech_retrieval": "Retrieve heard speech segments",
    "phonemes": "Decode phonemes",
    "words": "Decode words",
    "speech_reconstruction": "Reconstruct intelligible speech",
    "visual_field": "Decode left versus right visual stimulation",
    "image_retrieval": "Retrieve held-out THINGS-EEG images",
    "ssvep": "Decode SSVEP frequency",
    "image_reconstruction": "Reconstruct viewed images",
}


def decoding_verified(workflow: str, record: Any) -> bool:
    """Require an independent review of this task on held-out human recordings, not a demo."""
    if not isinstance(record, dict) or record.get("workflow") != workflow or record.get("modality") not in ("EEG", "MEG"):
        return False
    if any(record.get(key) is not True for key in ("passed", "reviewed", "real_recordings", "held_out")):
        return False
    for key in ("dataset", "protocol", "split", "baseline", "metrics", "uncertainty", "timing", "limitations", "evidence"):
        if not isinstance(record.get(key), str) or not record[key].strip():
            return False
    try:
        url = urlsplit(record["evidence"])
        return url.scheme == "https" and bool(url.hostname) and bool(url.path.strip("/"))
    except ValueError:
        return False


def ubm_verified(record: Any) -> bool:
    """A reviewed application result, not an encoder-only run with deterministic random weights."""
    if not isinstance(record, dict) or record.get("passed") is not True or record.get("weights") != "pretrained":
        return False
    model = record.get("model_id")
    reference = record.get("evidence")
    if not isinstance(model, str) or not model.strip() or not isinstance(reference, str):
        return False
    try:
        url = urlsplit(reference)
        return url.scheme == "https" and bool(url.hostname) and bool(url.path.strip("/"))
    except ValueError:
        return False


def unit_coverage_gaps(files: list[dict[str, Any]], policy: dict) -> dict[str, str]:
    """Check G2 release minima, not the interim per-unit CI ratchets. Group files exactly as CI does."""
    scopes = check_coverage_gate.scope_minimums(policy)
    lines = check_coverage_gate.unit_coverage({f["path"]: (f["lines_hit"], f["lines_found"]) for f in files}, scopes)
    branches = check_coverage_gate.unit_coverage(
        {f["path"]: (f["branches_hit"], f["branches_found"]) for f in files}, scopes)
    gaps = {unit: "no evidence" for unit in sorted(check_coverage_gate.unit_floors(policy).keys() - lines.keys())}
    for unit, (scope, hit, found) in lines.items():
        missing = []
        _, taken, total = branches[unit]
        for metric, count, size in (("line", hit, found), ("branch", taken, total)):
            minimum = scopes[scope].get(f"unit_{metric}_percent")
            if minimum is not None and (not size or 100 * count < minimum * size):
                missing.append(f"{metric} {count}/{size} (requires {minimum:g}%)")
        if missing:
            gaps[unit] = ", ".join(missing)
    return gaps


def build_dashboard(sections: dict[str, dict[str, Any]]) -> dict[str, Any]:
    coverage = _load("coverage-baseline.json")
    gap = _load("mne-python-gap.json")
    tests = sections["test-inventory"]["summary"]
    api = sections["api-evidence-baseline"]["summary"]
    visual = sections["visual-baseline"]["summary"]
    maintain = sections["maintainability-baseline"]["metrics"]
    parity = sections["parity-baseline"]
    scopes = coverage["scopes"]

    gates: dict[str, dict[str, Any]] = {
        "G1_test_integrity": {
            "registered": tests["registration"]["unconditional"] + tests["registration"]["conditional"],
            "conditional": tests["registration"]["conditional"],
            "unregistered": tests["registration"]["unregistered"],
            "without_labels": tests["without_labels"],
            "without_timeout": tests["without_timeout"],
            "ci_executed": {p: d["executed"] for p, d in tests["ci"].items()},
            "ci_skipped": {p: d["skipped"] for p, d in tests["ci"].items()},
            "ci_not_executed": {p: d["registered_not_executed"] for p, d in tests["ci"].items()
                                if d["registered_not_executed"]},
            "ci_failures": sum(d["failures"] for d in tests["ci"].values()),
            "ci_platform_exclusions": tests["ci_excluded"],
            "retry_paths": len(tests["retry_paths"]),
        },
        "G2_coverage": {
            "commit": coverage["source"]["commit"],
            "source": coverage["source"]["coverage_url"],
            "line_combined": coverage["totals"]["line_percent"],
            "line_libraries": _scope(scopes, "libs")["line_percent"],
            "line_applications": _scope(scopes, "apps")["line_percent"],
            "line_tools": scopes["tools"]["line_percent"],
            "branch_reported": coverage["totals"]["branches_found"] > 0,
            "branch_libraries": _scope(scopes, "libs")["branch_percent"],
            "branch_counts": {
                name: {"hit": totals["branches_hit"], "found": totals["branches_found"]}
                for name, totals in {"combined": coverage["totals"], "libraries": _scope(scopes, "libs"),
                                     "applications": _scope(scopes, "apps"), "tools": scopes["tools"]}.items()
            },
            "unit_gaps": unit_coverage_gaps(coverage["files"], json.loads(
                check_coverage_gate.POLICY_FILE.read_text(encoding="utf-8"))),
            "lines_to_combined_target": max(
                0, round(THRESHOLDS["coverage_line_combined"] / 100 * coverage["totals"]["lines_found"]
                         - coverage["totals"]["lines_hit"])),
            "lines_to_scope_targets": {
                scope: max(0, round(THRESHOLDS[f"coverage_line_{scope}"] / 100 * _scope(scopes, scope)["lines_found"]
                                    - _scope(scopes, scope)["lines_hit"]))
                for scope in ("libraries", "applications", "tools")
            },
        },
        "G3_api_documentation": {
            "public_api_units": api["public_api_units"],
            "exported_not_registered": api["exported_not_registered"],
            "example_eligible": api["example_eligible"],
            "eligible_backed_percent": _pct(api["eligible_backed_by_registry_example"], api["example_eligible"]),
            "snippets": api["with_snippet"],
            "registered_test_percent": _pct(api["registered_with_test"], api["registered_classes"]),
        },
        "G4_screenshots": {
            "referenced_images": visual["referenced_images"],
            "referenced_without_producer": visual["referenced_without_producer"],
            "doc_shots_run_in_ci": visual["doc_shots_run_in_ci"],
            "placeholder_workflows": len(visual["placeholder_workflows"]),
            "golden_comparisons": visual["golden_references"],
        },
        "G5_maintainability": {
            "compiler_warnings": 0,
            **{name: metric["total"] for name, metric in maintain.items()},
        },
        "G6_parity": {
            "reference": parity["reference_environment"]["registry_mne_python_ref"],
            "unpinned_ci_packages": parity["reference_environment"]["ci_unpinned_packages"],
            "lock_file": parity["reference_environment"]["lock_file"],
            "lock_mismatch": parity["reference_environment"]["lock_mismatch"],
            "inventoried_apis": gap["summary"]["total"],
            "by_status": gap["summary"]["by_status"],
            "claims": parity["summary"]["claims"],
            "claims_by_evidence": parity["summary"]["by_evidence"],
            "claims_by_status": parity["summary"]["by_claim"],
            "equivalence_without_static_evidence": parity["summary"]["equivalence_without_static_evidence"],
            "parity_matrix": _parity_matrix(),
        },
    }
    qt_usage = sections.get("qt-usage-baseline") or audit_qt_usage.build_report()
    gates["G13_less_qt"] = audit_qt_usage.g13_summary(qt_usage)
    figures = audit_example_figures.build_report()
    gates["G11_example_gallery"] = {
        "examples": figures["examples"],
        "without_figure": len(figures["without_figure"]),
        "ratchet_ceiling": len(audit_example_figures.load_policy().get("without_figure", [])),
    }
    if VERSION == "3.0.0":
        gates["G20_ubm_integration"] = _load("ubm-integration.json")
        gates["G21_speech_vision"] = _load("speech-vision.json")
    onboarding = RELEASE_DIR / "onboarding-results.json"
    if onboarding.is_file():
        pinned = json.loads(onboarding.read_text(encoding="utf-8"))
        gates["G8_onboarding"] = {
            "run": pinned["run"],
            "results": pinned["results"],
            "trend": {os_name: [round(entry[os_name] / 60) for entry in pinned["history"] if os_name in entry]
                      for os_name in pinned["results"]},
        }
    return {
        "schema_version": 1,
        "generated_by": "scripts/quality/generate_quality_report.py",
        "thresholds": THRESHOLDS,
        "gates": gates,
    }


def dashboard_rows(report: dict[str, Any]) -> list[tuple[str, str, str, str]]:
    """One (gate, criterion, current value, status) row per release criterion."""
    g = report["gates"]
    t = report["thresholds"]
    g1, g2, g3, g4, g5, g6 = (g[k] for k in (
        "G1_test_integrity", "G2_coverage", "G3_api_documentation", "G4_screenshots",
        "G5_maintainability", "G6_parity"))

    def status(ok: bool) -> str:
        return "met" if ok else "**open**"

    rows = [
        ("G1", "Every registered test runs in CI", f"{g1['registered']} registered; CI ran "
         + ", ".join(f"{n} on {p}" + (f" ({g1['ci_skipped'][p]} declared skips)" if g1["ci_skipped"].get(p) else "")
                     for p, n in g1["ci_executed"].items())
         + "".join(f"; not run on {p}: {', '.join(names)}" for p, names in g1["ci_not_executed"].items()),
         status(not g1["ci_not_executed"]
                and all(n >= g1["registered"] - len(g1["ci_platform_exclusions"]) for n in g1["ci_executed"].values()))),
        ("G1", "Tests carry labels and timeouts", f"{g1['without_labels']} unlabelled, {g1['without_timeout']} untimed",
         status(g1["without_labels"] == 0 and g1["without_timeout"] == 0)),
        ("G1", "No retry-to-pass path", f"{g1['retry_paths']} retry lines in local scripts", status(g1["retry_paths"] == 0)),
        ("G2", f"Combined line coverage >= {t['coverage_line_combined']}%", f"{g2['line_combined']}% "
         f"({g2['lines_to_combined_target']:,} lines short)", status(g2["line_combined"] >= t["coverage_line_combined"])),
        ("G2", f"Libraries >= {t['coverage_line_libraries']}% line", f"{g2['line_libraries']}%",
         status(g2["line_libraries"] >= t["coverage_line_libraries"])),
        ("G2", f"Applications >= {t['coverage_line_applications']}% line", f"{g2['line_applications']}%",
         status(g2["line_applications"] >= t["coverage_line_applications"])),
        ("G2", f"Tools >= {t['coverage_line_tools']}% line", f"{g2['line_tools']}%",
         status(g2["line_tools"] >= t["coverage_line_tools"])),
    ]
    for scope in ("combined", "libraries", "applications", "tools"):
        minimum = t[f"coverage_branch_{scope}"]
        counts = g2["branch_counts"][scope]
        hit, found = counts["hit"], counts["found"]
        rows.append(("G2", f"{scope.title()} >= {minimum}% branch",
                     f"{_pct(hit, found)}%" if found else "branch counters not collected",
                     status(found > 0 and hit * 100 >= found * minimum)))
    gaps = g2["unit_gaps"]
    rows.append(("G2", "Per-unit line and branch minimums",
                 "; ".join(f"{unit}: {reason}" for unit, reason in gaps.items()) or "No units below target",
                 status(not gaps)))
    rows += [
        ("G3", "Eligible APIs have an executable example", f"{g3['eligible_backed_percent']}% of "
         f"{g3['example_eligible']}; {g3['snippets']} snippets", status(g3["eligible_backed_percent"] == 100.0)),
        ("G3", "Exported API is registered", f"{g3['exported_not_registered']} exported classes unregistered",
         status(g3["exported_not_registered"] == 0)),
        ("G4", "Documentation images generated in CI", f"{g4['referenced_images']} referenced, "
         f"{g4['referenced_without_producer']} without producer, placeholders in {g4['placeholder_workflows']} workflows",
         status(g4["doc_shots_run_in_ci"] and g4["placeholder_workflows"] == 0)),
        ("G4", "Visual regression compares to goldens", f"{g4['golden_comparisons']} golden comparisons",
         status(g4["golden_comparisons"] > 0)),
        ("G5", "Zero compiler warnings", "enforced by -Werror on every matrix entry", status(True)),
        ("G5", "Debt metrics ratcheted", ", ".join(f"{k} {v:,}" for k, v in g5.items() if k != "compiler_warnings"),
         "baseline recorded"),
        ("G6", "Pinned reference environment", f"MNE-Python {g6['reference']}; lock `{g6['lock_file']}`; "
         + ("; ".join(g6["lock_mismatch"] + g6["unpinned_ci_packages"]) or "CI installs exactly the lock"),
         status(bool(g6["lock_file"]) and not g6["lock_mismatch"] and not g6["unpinned_ci_packages"])),
        ("G6", "Equivalent/exceeds claims are cross-validated",
         ", ".join(f"{k} {v}" for k, v in g6["claims_by_status"].items())
         + f"; {len(g6['equivalence_without_static_evidence'])} without embedded MNE-Python values",
         status(not g6["equivalence_without_static_evidence"])),
        ("G6", "Every claim has evidence, none compares live",
         ", ".join(f"{k} {v}" for k, v in g6["claims_by_evidence"].items()),
         status(g6["claims_by_evidence"]["unverified"] == 0 and g6["claims_by_evidence"]["cross-validated-live"] == 0)),
    ]
    matrix = g6.get("parity_matrix")
    if matrix:
        rows.append(("G6", "Parity matrix: share at parity does not fall (T24.1)",
                     f"{matrix['parity_share']}% of {matrix['in_scope']} in-scope APIs at parity (ratchet floor "
                     f"{matrix['parity_share_floor']}%, may only rise); "
                     + ", ".join(f"{k} {v}" for k, v in matrix["by_status"].items()),
                     status(matrix["parity_share"] >= matrix["parity_share_floor"])))
    g11 = g.get("G11_example_gallery")
    if g11:
        rows.append(("G11", "Every example publishes a figure",
                     f"{g11['without_figure']} of {g11['examples']} examples without a figure "
                     f"(ratchet ceiling {g11['ratchet_ceiling']}, may only fall)", status(g11["without_figure"] == 0)))
    for os_name, run in g.get("G8_onboarding", {}).get("results", {}).items():
        trend = " -> ".join(f"{m}" for m in g["G8_onboarding"]["trend"].get(os_name, []))
        rows.append(("G8", f"Documented setup works on {os_name}",
                     f"{'passed' if run['ok'] else 'failed at `' + str(run['failed_step']) + '`'} in "
                     f"{run['total_seconds'] / 60:.0f} min, checkout {run['checkout_bytes'] / 2**30:.1f} GiB; "
                     f"setup minutes over pinned runs: {trend}", status(run["ok"])))
    if "G13_less_qt" in g:
        rows += [("G13", criterion, current, status(ok))
                 for criterion, current, ok in audit_qt_usage.g13_rows(g["G13_less_qt"])]
    if VERSION == "3.0.0":
        evidence = g.get("G20_ubm_integration", {})
        for app, criterion in UBM_WORKFLOWS.items():
            verified = ubm_verified(evidence.get(app))
            rows.append(("G20", criterion, "Pretrained UBM verified" if verified else "Pretrained UBM evidence pending",
                         status(verified)))
        decoding = g.get("G21_speech_vision", {})
        for workflow, criterion in DECODING_WORKFLOWS.items():
            verified = isinstance(decoding, dict) and decoding_verified(workflow, decoding.get(workflow))
            rows.append(("G21", criterion, "Reviewed held-out result" if verified else "Independent qualification pending",
                         status(verified)))
    return rows


def render_dashboard(report: dict[str, Any]) -> str:
    g2 = report["gates"]["G2_coverage"]
    lines = [
        f"# MNE-CPP v{VERSION} quality baseline",
        "",
        "Generated by `scripts/quality/generate_quality_report.py`. Do not edit by hand.",
        f"Coverage from `{g2['commit'][:9] if g2['commit'] else 'n/a'}` ({g2['source']}).",
        "",
        "| Gate | Criterion | Current | Status |",
        "|---|---|---|---|",
    ]
    lines += [f"| {gate} | {criterion} | {current} | {state} |" for gate, criterion, current, state in dashboard_rows(report)]
    lines += [
        "",
        "Detailed reports: [test inventory](test-inventory.md), [coverage](coverage-baseline.md), "
        "[API evidence](api-evidence-baseline.md), [visual](visual-baseline.md), "
        "[maintainability](maintainability-baseline.md), [parity evidence](parity-baseline.md), "
        "[MNE-Python gap](mne-python-gap.md), [parity matrix](parity-matrix.md), [Qt usage](qt-usage-baseline.md).",
        "",
        "G7 (signed artifacts) is verified on the tagged release; see `release-evidence.json` on the release page.",
    ]
    return "\n".join(lines) + "\n"


def expected_outputs(out_dir: Path = RELEASE_DIR, qt_dir: Path = QT_RELEASE_DIR) -> dict[Path, str]:
    qt_report = audit_qt_usage.build_report()
    outputs: dict[Path, str] = {
        qt_dir / "qt-usage-baseline.json": _json(qt_report),
        qt_dir / "qt-usage-baseline.md": audit_qt_usage.render_markdown(qt_report),
    }
    data: dict[str, dict[str, Any]] = {"qt-usage-baseline": qt_report}
    for name, (report, render) in section_reports().items():
        data[name] = report
        outputs[out_dir / f"{name}.json"] = _json(report)
        outputs[out_dir / f"{name}.md"] = render(report)
    dashboard = build_dashboard(data)
    outputs[out_dir / "quality-baseline.json"] = _json(dashboard)
    outputs[out_dir / "quality-baseline.md"] = render_dashboard(dashboard)
    return outputs


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail if a committed report differs from a fresh one")
    parser.add_argument("--gates", action="store_true", help="fail if a release criterion of the dashboard is open")
    parser.add_argument("--out-dir", type=Path, default=RELEASE_DIR,
                        help="write reports here instead of the committed baseline (e.g. for a CI artifact)")
    args = parser.parse_args(argv)

    if args.gates:
        report = json.loads((RELEASE_DIR / "quality-baseline.json").read_text(encoding="utf-8"))
        open_rows = [row for row in dashboard_rows(report) if row[3] == "**open**"]
        for gate, criterion, current, _ in open_rows:
            print(f"OPEN {gate}: {criterion} ({current})")
        print("NO-GO" if open_rows else "GO: every measured release criterion is met.")
        return 1 if open_rows else 0

    out_dir = args.out_dir.resolve()
    outputs = expected_outputs(out_dir, QT_RELEASE_DIR if out_dir == RELEASE_DIR else out_dir)
    if args.check:
        stale = [p for p, text in outputs.items() if not p.is_file() or p.read_text(encoding="utf-8") != text]
        for path in stale:
            print(f"STALE {path}")
        if stale:
            print("Regenerate with: python3 scripts/quality/generate_quality_report.py")
            return 1
        print(f"OK: {len(outputs)} reports are current.")
        return 0

    for directory in {path.parent for path in outputs}:
        directory.mkdir(parents=True, exist_ok=True)
    if out_dir != RELEASE_DIR:
        # Inputs travel with the artifact so its report links resolve.
        for name in ("coverage-baseline.md", "mne-python-gap.md"):
            (out_dir / name).write_text((RELEASE_DIR / name).read_text(encoding="utf-8"), encoding="utf-8")
    for path, text in outputs.items():
        path.write_text(text, encoding="utf-8")
        print(f"wrote {path}")
    if out_dir == RELEASE_DIR:
        render_quality_pages.main([])
        # The compliance pages derive from the same registry and pins, so they are refreshed together.
        generate_soup.main([])
        traceability.main([])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
