# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
"""CI source-of-truth contracts.

Tool versions, thresholds and gate commands are declared once and every
workflow must agree with that declaration.
"""

import json
import math
import re
import subprocess
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
WORKFLOWS = REPO_ROOT / ".github" / "workflows"
sys.path.insert(0, str(REPO_ROOT / "scripts" / "quality"))

import check_format  # noqa: E402
import check_tidy  # noqa: E402
import generate_quality_report  # noqa: E402

# Gate commands the Quality job of the CI pipeline runs on every pull request and push to staging (G1-G6 static checks)
GATE_COMMANDS = [
    "validate_api_registry.py", "check_format.py --all", "unittest discover -s scripts/quality/tests",
    "validate_test_inventory.py", "extract_setup_commands.py --check", "gap_analysis.py --check",
    "audit_dependencies.py --check", "audit_maintainability.py --ceilings", "scripts.license_headers.validate",
    "check_fixtures.py --check", "generate_quality_report.py --check", "actionlint",
    "check_duplicate_symbols.py --classes", "check_free_functions.py", "audit_reachability.py --check",
    "audit_qt_usage.py --ceilings", "audit_qt_modules.py --check", "generate_sdl_shaders.py --check",
]

# The top-level workflows (D64); everything else is a _reusable-*.yml called by them
TOP_LEVEL_WORKFLOWS = {
    "staging.yml": "Staging", "pull-request.yml": "Pull Request", "main.yml": "Release",
    "release-candidate.yml": "Release Candidate", "static-analysis.yml": "Static Analysis",
    "dependency-guard.yml": "Dependency Guard", "toolchain.yml": "Toolchain", "signing-check.yml": "Signing Check",
}


def _job(text: str, name: str) -> str:
    """The body of the top-level job ``name`` of a workflow."""
    start = text.index(f"\n  {name}:\n")
    following = re.search(r"\n  [A-Za-z][\w-]*:\n", text[start + 1:])
    return text[start:start + 1 + following.start()] if following else text[start:]


def _workflow_texts() -> dict[str, str]:
    files = sorted(WORKFLOWS.glob("*.yml")) + sorted((REPO_ROOT / ".github" / "actions").glob("*/action.yml"))
    return {p.relative_to(REPO_ROOT).as_posix(): p.read_text(encoding="utf-8") for p in files}


_KEY_VALUE = re.compile(r"^(\s*)(- )?[\w.-]+:\s+(\S.*)$")


def _plain_scalars_with_colon(text: str) -> list[int]:
    """Lines whose unquoted value contains ': ', which YAML rejects ("mapping values are not allowed").

    A workflow that does not parse fails without running a single job, so this keeps the check that actionlint
    does in CI available to the bare interpreter of the lint jobs (no PyYAML).
    """
    bad: list[int] = []
    block_indent: int | None = None
    for number, line in enumerate(text.splitlines(), start=1):
        indent = len(line) - len(line.lstrip())
        if block_indent is not None:
            if not line.strip() or indent > block_indent:
                continue
            block_indent = None
        match = _KEY_VALUE.match(line)
        if match is None:
            continue
        value = match.group(3).split(" #", 1)[0].rstrip()
        if value[0] in "|>":
            block_indent = len(match.group(1)) + (2 if match.group(2) else 0)
        elif value[0] not in "'\"[{" and ": " in value:
            bad.append(number)
    return bad


class WorkflowContracts(unittest.TestCase):
    def test_workflows_have_no_unquoted_colon_values(self) -> None:
        for name, text in _workflow_texts().items():
            with self.subTest(workflow=name):
                self.assertEqual(_plain_scalars_with_colon(text), [])

    def test_tool_pins_match_the_scripts(self) -> None:
        texts = "\n".join(_workflow_texts().values())
        self.assertEqual(set(re.findall(r"clang-format==([\d.]+)", texts)), {check_format.CLANG_FORMAT_VERSION})
        self.assertEqual(set(re.findall(r"clang-tidy==([\d.]+)", texts)), {check_tidy.CLANG_TIDY_VERSION})
        self.assertEqual(len(set(re.findall(r"actionlint_([\d.]+)_linux", texts))), 1)

    def test_each_action_is_used_at_one_major_version(self) -> None:
        majors: dict[str, set[str]] = {}
        for text in _workflow_texts().values():
            for action, version in re.findall(r"uses: ([\w./-]+?)@v(\d+)", text):
                majors.setdefault(action, set()).add(version)
        self.assertEqual({a: v for a, v in majors.items() if len(v) > 1}, {})

    def test_cross_os_caches_hold_workspace_paths_only(self) -> None:
        # actions/cache stores a path outside the workspace by where it was on the saving runner
        # (/home/runner/...), so another OS restores it to the wrong place; a cross-OS cache must
        # name paths inside the workspace.
        offending = []
        for name, text in _workflow_texts().items():
            for step in re.split(r"\n\s*- (?=name:|uses:)", text):
                if "actions/cache@" not in step or not re.search(r"enableCrossOsArchive:\s*true", step):
                    continue
                block = re.search(r"\bpath:\s*(\|[^\n]*\n(?:\s+\S[^\n]*\n)*|[^\n]+)", step + "\n")
                paths = [p.strip() for p in (block.group(1) if block else "").lstrip("|").splitlines() if p.strip()]
                offending += [f"{name}: {p}" for p in paths
                              if p.startswith(("~", "/", "$HOME", "${{ runner")) or re.match(r"[A-Za-z]:", p) or ".." in p]
        self.assertEqual([], offending)

    def test_windows_links_are_not_made_with_mklink_from_bash(self) -> None:
        # Git Bash rewrites cmd's /J and /D switches into paths ("Invalid switch - C:\\Users\\...")
        offending = [f"{name}:{number}" for name, text in _workflow_texts().items()
                     for number, line in enumerate(text.splitlines(), 1)
                     if "mklink" in line and "cmd //c" in line]
        self.assertEqual([], offending)

    def test_qt_builds_and_packages_leave_out_qt_svg(self) -> None:
        # MNE-CPP writes SVG with its own writer and uses no SVG icons; Qt Svg is neither built nor shipped. The
        # configure lines that list -submodules leave it out already; the Installer Framework builds are not ours.
        configures = [f"{name}:{number}" for name, text in _workflow_texts().items()
                      for number, line in enumerate(text.splitlines(), 1)
                      if re.search(r"qt5[/\\]configure", line) and "-skip webengine" in line
                      and "-submodules" not in line and "-skip qtsvg" not in line]
        self.assertEqual([], configures)
        deploy = REPO_ROOT / "scripts" / "deploy"
        self.assertIn("--exclude-plugins qsvg", (deploy / "deploy.bat").read_text(encoding="utf-8"))
        shell = (deploy / "deploy.sh").read_text(encoding="utf-8")
        for removed in ("QtSvg.framework", "libqsvg.dylib", "libqsvg.so", '! -name "libQt6Svg*"'):
            self.assertIn(removed, shell)

    def test_toolchain_builds_only_the_qt_mne_cpp_uses(self) -> None:
        # qtbase (Core, Gui, GuiPrivate, Widgets, Test, the platform plugins, macdeployqt and windeployqt) and
        # qtshadertools (qsb for qt_add_shaders); audit_qt_modules.py --check keeps the requested modules to that set
        text = (WORKFLOWS / "toolchain.yml").read_text(encoding="utf-8")
        self.assertEqual(text.count("--module-subset=qtbase,qtshadertools"), 2)  # Linux and macOS
        self.assertIn("'-submodules', 'qtbase,qtshadertools'", text)  # Windows
        for dropped in ("qttools", "qtmultimedia", "qtserialport", "qt5compat", "qtdeclarative", "qttranslations",
                        "installer-framework", "QIF_"):
            self.assertNotIn(dropped, text)
        triggers = text[text.index("\non:\n"):text.index("\nconcurrency:")]
        self.assertEqual(re.findall(r"^  ([a-z_]+):", triggers, re.MULTILINE), ["workflow_dispatch"])

    def test_macos_ui_backends_share_one_runner_slot_per_run(self) -> None:
        for workflow, backend in (("_reusable-tests.yml", "qt"), ("_reusable-ui-sdl.yml", "sdl")):
            with self.subTest(workflow=workflow):
                text = (WORKFLOWS / workflow).read_text(encoding="utf-8")
                group = ("group: ui-${{ github.run_id }}-${{ matrix.os }}-"
                         "${{ matrix.platform == 'macos' && 'shared' || '" + backend + "' }}")
                self.assertIn(group + "\n      cancel-in-progress: false", text)
                self.assertIn("platform: macos", text)
                self.assertIn("fail-fast: false", text)

    def test_coverage_floor_is_the_release_minimum(self) -> None:
        policy = json.loads((REPO_ROOT / "scripts" / "quality" / "coverage_policy.json").read_text(encoding="utf-8"))
        # The floor is the release minimum, or until the release reaches it the pinned combined coverage
        # rounded down to 0.1 point, so the ratchet follows every re-pin (T0.2).
        pinned = json.loads((generate_quality_report.RELEASE_DIR / "coverage-baseline.json").read_text(
            encoding="utf-8"))["totals"]["line_percent"]
        target = min(generate_quality_report.THRESHOLDS["coverage_line_combined"], math.floor(pinned * 10) / 10)
        self.assertGreaterEqual(policy["line_floor_percent"], target)

    def test_the_eight_top_level_workflows(self) -> None:
        top_level = {p.name for p in WORKFLOWS.glob("*.yml") if not p.name.startswith("_reusable-")}
        self.assertEqual(top_level, set(TOP_LEVEL_WORKFLOWS))
        for name, title in TOP_LEVEL_WORKFLOWS.items():
            with self.subTest(workflow=name):
                self.assertIn(f"\nname: {title}\n", (WORKFLOWS / name).read_text(encoding="utf-8"))
        # A reusable workflow is only called: nothing triggers it on its own, so it stays out of the Actions sidebar
        for path in WORKFLOWS.glob("_reusable-*.yml"):
            with self.subTest(workflow=path.name):
                text = path.read_text(encoding="utf-8")
                triggers = text[text.index("\non:\n"):]
                triggers = triggers[:re.search(r"\n[a-z]", triggers[1:]).start() + 1]
                self.assertEqual(re.findall(r"^  ([a-z_]+):", triggers, re.MULTILINE), ["workflow_call"])

    def test_pull_requests_and_staging_run_the_ci_pipeline(self) -> None:
        # D64: one pipeline, the same for every pull request and every push to staging
        pipeline = (WORKFLOWS / "_reusable-ci.yml").read_text(encoding="utf-8")
        for group in ("_reusable-tests.yml", "_reusable-ui-sdl.yml", "_reusable-qt-free.yml", "_reusable-sanitizers.yml",
                      "_reusable-browser-docs.yml"):
            self.assertIn(f"uses: ./.github/workflows/{group}", pipeline)
        self.assertIn("\n  Quality:\n", pipeline)
        self.assertNotIn("continue-on-error", pipeline)
        for name in ("pull-request.yml", "staging.yml"):
            with self.subTest(workflow=name):
                text = (WORKFLOWS / name).read_text(encoding="utf-8")
                self.assertIn("uses: ./.github/workflows/_reusable-ci.yml", text)
        # Pushes to staging always run it; nightly and manual runs only when staging moved
        ci = _job((WORKFLOWS / "staging.yml").read_text(encoding="utf-8"), "CI")
        self.assertIn("github.event_name == 'push' || needs.Nightly.outputs.run == 'true'", ci)

    def test_every_gate_runs_in_the_quality_job(self) -> None:
        quality = _job((WORKFLOWS / "_reusable-ci.yml").read_text(encoding="utf-8"), "Quality")
        self.assertEqual([c for c in GATE_COMMANDS if c not in quality], [])

    def test_sanitizers_run_in_the_ci_pipeline(self) -> None:
        sanitizers = (WORKFLOWS / "_reusable-sanitizers.yml").read_text(encoding="utf-8")
        for flag in ("thread", "address,undefined"):
            self.assertIn(flag, sanitizers)
        self.assertIn("scripts/ci/sanitizers", sanitizers)
        self.assertNotIn("continue-on-error", sanitizers)

    def test_qt_free_linux_runs_every_qt_free_check(self) -> None:
        job = (WORKFLOWS / "_reusable-qt-free.yml").read_text(encoding="utf-8")
        # The Qt-free SDK, the embedded build (D21), the static build (G15) and AcqBench, without Qt
        for check in ("scripts/ci/qt_free_sdk.sh", "scripts/ci/embedded", "-DBUILD_SHARED_LIBS=OFF",
                      "check_static_size.py --binary", "scripts/ci/acq_bench/compare.py"):
            self.assertIn(check, job)
        self.assertNotIn("--kind qt", job)
        self.assertNotIn("continue-on-error", job)
        # T14.2: the function effect analysis fails the build and RealtimeSanitizer the real-time tests
        for flag in ("-fsanitize=realtime", "-Werror=function-effects", "halt_on_error=true", "test_engine_executor",
                     "-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON"):
            self.assertIn(flag, job)
        # Each check reports even when an earlier one failed
        steps = re.split(r"\n    - name: ", job)[1:]
        checks = [s for s in steps if s.startswith(("Build, test, install", "Static build", "Real-time", "AcqBench"))]
        self.assertEqual(len(checks), 4)
        for step in checks:
            self.assertIn("if: ${{ !cancelled() }}", step)

    def test_headless_builds_have_independent_runner_budgets(self) -> None:
        workflow = (WORKFLOWS / "_reusable-qt-free.yml").read_text(encoding="utf-8")
        # The shared and static builds alone exhausted one runner's three-hour budget.
        groups = {
            "NoUI": ("scripts/ci/embedded", "scripts/ci/qt_free_sdk.sh"),
            "Static": ("-DBUILD_SHARED_LIBS=OFF", "check_static_size.py --binary", "path: static-size.json"),
            "Realtime": ("-fsanitize=realtime", "fetch-depth: 0", "scripts/ci/acq_bench/compare.py", "path: acq-bench.json"),
        }
        for name, checks in groups.items():
            with self.subTest(job=name):
                job = _job(workflow, name)
                self.assertNotRegex(job, r"(?m)^    needs:")
                for check in checks:
                    self.assertIn(check, job)

    def test_configurations_are_named_by_what_they_build(self) -> None:
        # D65: the jobs of the CI pipeline say what they build, with readable OS names
        names = {
            "_reusable-tests.yml": "name: UI build (Qt backend) (${{ matrix.platform }})",
            "_reusable-ui-sdl.yml": "name: UI build (SDL backend) (${{ matrix.platform }})",
            "_reusable-qt-free.yml": "name: No UI (linux)",
            "_reusable-browser-docs.yml": "name: WebAssembly (SDL backend)",
        }
        for workflow, name in names.items():
            with self.subTest(workflow=workflow):
                self.assertIn(f"    {name}\n", (WORKFLOWS / workflow).read_text(encoding="utf-8"))
        docs = (WORKFLOWS / "_reusable-browser-docs.yml").read_text(encoding="utf-8")
        self.assertIn("\n  DocsBuild:\n    name: Docs build\n", docs)
        self.assertIn("\n  Site:\n", docs)
        for workflow in ("_reusable-tests.yml", "_reusable-ui-sdl.yml"):
            text = (WORKFLOWS / workflow).read_text(encoding="utf-8")
            for os_name, platform in (("ubuntu-24.04", "linux"), ("macos-26", "macos"), ("windows-2025-vs2026", "windows")):
                self.assertIn(f"- os: {os_name}\n            platform: {platform}", text)
        everything = "".join(p.read_text(encoding="utf-8") for p in WORKFLOWS.glob("*.yml"))
        for old in ("Build & Test", "Qt-free Linux", "NativeBuild"):
            self.assertNotIn(old, everything)

    def test_ui_build_with_the_sdl_backend_has_no_qt_and_the_pinned_sdl(self) -> None:
        text = (WORKFLOWS / "_reusable-ui-sdl.yml").read_text(encoding="utf-8")
        self.assertIn('os: ["ubuntu-24.04", "macos-26", "windows-2025-vs2026"]', text)
        self.assertNotIn("--kind qt", text)
        self.assertEqual(text.count("-DMNE_BUILD_QT=OFF -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON"), 2)
        self.assertIn('--kind sdl --version "$SDL_VERSION" --linkage dynamic', text)
        self.assertIn('--kind sdl --version "%SDL_VERSION%" --linkage dynamic', text)
        self.assertEqual(text.count("sdl_build.py configure-check configure.log --without-qt"), 2)
        # The backend's tests, not the library suite again; GPU frames on Metal and WARP or the job fails
        self.assertIn('-R "$SDL_TESTS" -E "$SDL_TESTS_EXCLUDED"', text)
        self.assertIn("gpu_renderer_matches_software on ${driver}/", text)
        selection = re.compile(re.search(r"SDL_TESTS: >-\n    (\S+)", text).group(1))
        excluded = re.compile(re.search(r"SDL_TESTS_EXCLUDED: '(\S+)'", text).group(1))
        for name in ("test_viz_sdl", "test_viz_sdl_gpu", "test_viz_backend_conformance", "test_viz_backend_conformance_bench",
                     "test_analyze_window", "mne_analyze_sdl", "test_launcher_window", "ex_viz_sdl", "ex_brain_scene_sdl"):
            self.assertTrue(selection.search(name) and not excluded.search(name), name)
        for name in ("test_dsp_ica", "test_fiff_rwr", "test_viz_colormap_python", "mne_analyze_qt", "ex_brain_scene_qt"):
            self.assertFalse(selection.search(name) and not excluded.search(name), name)

    def test_toolchain_builds_the_pinned_sdl(self) -> None:
        text = (WORKFLOWS / "toolchain.yml").read_text(encoding="utf-8")
        self.assertIn("          - sdl\n", text)
        sdl = _job(text, "SDL")
        for step in ("sdl_build.py pin-check --upstream", "sdl_build.py checkout", "sdl_build.py build", "sdl_build.py package",
                     "test_viz_sdl"):
            self.assertIn(step, sdl)
        self.assertIn("platform: [linux, macos_arm64, windows]", sdl)
        self.assertIn("linkage: [dynamic, static]", sdl)
        publish = _job(text, "SDLPublish")
        self.assertIn("if: github.repository == 'mne-tools/mne-cpp'", publish)
        self.assertIn("gh release upload sdl_artifacts", publish)

    def test_ui_build_with_the_qt_backend_uses_one_qt_and_no_sdl(self) -> None:
        text = (WORKFLOWS / "_reusable-tests.yml").read_text(encoding="utf-8")
        self.assertIn('os: ["ubuntu-24.04", "macos-26", "windows-2025-vs2026"]', text)
        self.assertNotRegex(text, r"QT_MIN_VERSION|qt_version|QT_BUILD_VERSION")
        self.assertEqual(text.count("-DMNE_BUILD_QT=ON -DBUILD_VIZ_SDL=OFF"), 3)  # linux, macos and windows
        self.assertNotIn("--kind sdl", text)
        # The header check and the access header cost moved here with the minimum-Qt job
        self.assertIn("-DMNE_HEADER_CHECK=ON", text)
        self.assertIn("measure_access_headers.py -p build --check", text)
        env = (REPO_ROOT / "src" / "3rdparty" / "external_deps.env").read_text(encoding="utf-8")
        self.assertNotIn("QT_MIN_VERSION", env)

    def test_releases_start_only_once_everything_compiled(self) -> None:
        text = (WORKFLOWS / "staging.yml").read_text(encoding="utf-8")
        release = _job(text, "CreateDevRelease")
        self.assertIn("needs: [Nightly, CI]", release)
        self.assertLess(release.index('contains("/ UI build (Qt backend) (")'), release.index("gh release create dev_build"))
        self.assertIn('"$(wc -l < compiled.tsv)" -ne 3', release)
        # No push hands a release to another run any more
        self.assertNotIn("release_only", text)
        self.assertNotIn("gh workflow run", text)

    def test_pull_requests_run_on_pull_request_events_and_dispatch_only(self) -> None:
        text = (WORKFLOWS / "pull-request.yml").read_text(encoding="utf-8")
        triggers = text[text.index("\non:\n"):text.index("\nconcurrency:")]
        self.assertNotIn("push:", triggers)
        self.assertIn("\n  workflow_dispatch:\n", triggers)
        self.assertIn("group: pr-${{ github.event.pull_request.head.repo.full_name || github.repository }}"
                      "-${{ github.head_ref || github.ref_name }}", text)

    def test_release_runs_on_tags_only(self) -> None:
        text = (WORKFLOWS / "main.yml").read_text(encoding="utf-8")
        triggers = text[text.index("\non:\n"):text.index("\nconcurrency:")]
        self.assertRegex(triggers, r"\n  push:\n    tags:\n      - 'v\*'\n  workflow_dispatch:\n")
        self.assertNotIn("branches:", triggers)
        self.assertNotIn("_reusable-tests.yml", text)

    def test_release_requires_the_release_candidate(self) -> None:
        candidate = (WORKFLOWS / "release-candidate.yml").read_text(encoding="utf-8")
        for step in ("staging.yml --commit", "preflight.py", "--gates", "evidence_bundle.py verify"):
            self.assertIn(step, candidate)
        # A nightly that found staging unchanged skips every job and ends green: it is no evidence
        self.assertIn('select(.event != "schedule")', candidate)
        # The SDK packages are a gate of the approval
        self.assertIn("needs: [Gates, SDKPackages]", candidate)
        self.assertIn("uses: ./.github/workflows/_reusable-sdk-packages.yml", candidate)
        self.assertNotRegex(candidate, r"continue-on-error|inputs:\s*\n\s+skip")
        self.assertIn("release-candidate.yml --commit", (WORKFLOWS / "main.yml").read_text(encoding="utf-8"))

    def test_no_branch_shares_the_release_tag_name(self) -> None:
        # SignPath (and plain git) cannot resolve a ref that is both branch and tag; v2.4.0 failed on it
        text = (WORKFLOWS / "main.yml").read_text(encoding="utf-8")
        self.assertNotRegex(text, r'refs/heads/"?\$\{?TAG\}?"?')
        self.assertNotRegex(text, r'git checkout -b "?\$\{?TAG\}?"?')

    def test_release_notes_are_the_changelog_section(self) -> None:
        text = (WORKFLOWS / "main.yml").read_text(encoding="utf-8")
        self.assertNotIn("--generate-notes", text)
        extract = re.search(r"awk (-v v=\"## \[\$\{TAG#v\}\]\" '[^']+') CHANGELOG\.md", text)
        self.assertIsNotNone(extract)
        self.assertIn("--notes-file", text)
        changelog = "# Changelog\n\n## [2.4.0] - 2026-10-22\n\nNew.\n\n## [2.3.0] - 2026-04-28\n\nOld.\n"
        script = extract.group(1).replace("${TAG#v}", "2.4.0")
        notes = subprocess.run(["sh", "-c", f"awk {script}"], input=changelog, capture_output=True,
                               text=True, check=True).stdout
        self.assertEqual(notes.strip(), "New.")

    def test_linux_verification_installs_the_documented_system_libraries(self) -> None:
        # Qt links libEGL/libOpenGL from the system; the clean runner must have exactly what users are told to install
        verify = (WORKFLOWS / "_reusable-release-verify.yml").read_text(encoding="utf-8")
        download = (REPO_ROOT / "doc" / "website" / "src" / "pages" / "download.tsx").read_text(encoding="utf-8")
        packages = re.search(r"apt-get install -y --no-install-recommends ([a-z0-9. -]+)", verify)
        self.assertIsNotNone(packages)
        self.assertIn("libegl1", packages.group(1))
        self.assertIn(f"sudo apt install {packages.group(1).strip()}", download)
        # A published release is verified again with the dispatch of the Release workflow (task verify)
        self.assertIn("inputs.task == 'verify'", (WORKFLOWS / "main.yml").read_text(encoding="utf-8"))

    def test_unsigned_platform_is_one_explicit_switch(self) -> None:
        # G7: a platform ships unsigned only when the owner sets <OS>_SIGNING=unavailable, never on a missing secret
        for os_name, step, files in (
                ("MACOS", "Import Apple Developer ID certificate",
                 ("_reusable-release-macos.yml", "_reusable-release-installer.yml")),
                ("WINDOWS", "Authenticode-sign the [a-z]+",
                 ("_reusable-release-windows.yml", "_reusable-release-installer.yml"))):
            switch = f"vars.{os_name}_SIGNING"
            for name in files:
                text = (WORKFLOWS / name).read_text(encoding="utf-8")
                steps = re.findall(rf"- name: {step}\n\s+if: ([^\n]+)", text)
                self.assertTrue(steps, name)
                for condition in steps:
                    self.assertIn(f"{switch} != 'unavailable'", condition, name)
            self.assertIn(f"{switch} == 'unavailable'",
                          (WORKFLOWS / "release-candidate.yml").read_text(encoding="utf-8"))
            self.assertIn(f"unsigned_{os_name.lower()}: ${{{{ {switch} == 'unavailable' }}}}",
                          (WORKFLOWS / "main.yml").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
