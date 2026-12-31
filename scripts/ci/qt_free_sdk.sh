#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Proves that MNE-CPP's libraries build, test, install and are consumed without Qt:
#   1. configures a clean build with Qt hidden from CMake (MNE_BUILD_QT switches itself off),
#   2. builds the Qt-free libraries, command-line tools, examples and tests and runs the tests (test_tool_smoke
#      runs every tool with --help, --version and --describe-json), validates every tool's description, runs MNE
#      Scan 3.0's acquisition service headless and observes it through the MCP gateway mne_mcp (with the MCP
#      Inspector CLI where Node.js is installed, which also lists the tools mne_mcp generates from the registry export
#      of MNE Scan and from the tools' descriptions before anything runs),
#   3. installs the SDK and checks that neither its CMake package nor its libraries refer to Qt,
#   4. builds and runs scripts/ci/sdk_consumer against the install tree alone,
#   5. installs each SDK profile (scripts/packaging/sdk_profiles.json) on its own, checks that it holds its libraries
#      only and builds and runs scripts/ci/sdk_consumer with the profile's components against it.
#
# Usage: scripts/ci/qt_free_sdk.sh [work dir] [extra CMake arguments...]
#   The work dir (default: build/qt-free) receives build/, sdk/ and consumer/.
#   Eigen is looked up in src/3rdparty/eigen, as for every other build.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK_DIR="${1:-$REPO_ROOT/build/qt-free}"
if command -v cygpath >/dev/null; then
    # Git Bash on Windows: hand CMake native paths.
    REPO_ROOT="$(cygpath -m "$REPO_ROOT")"
    WORK_DIR="$(cygpath -m "$WORK_DIR")"
fi
shift || true
BUILD_DIR="$WORK_DIR/build"
SDK_DIR="$WORK_DIR/sdk"
CONSUMER_DIR="$WORK_DIR/consumer"
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

rm -rf "$BUILD_DIR" "$SDK_DIR" "$CONSUMER_DIR"
mkdir -p "$WORK_DIR"

# No prefix path from the environment, and find_package(Qt6) disabled even where Qt is installed system-wide.
unset CMAKE_PREFIX_PATH Qt6_DIR QT_DIR
cmake -S "$REPO_ROOT" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTS=ON \
    -DBUILD_EXAMPLES=ON \
    -DBINARY_OUTPUT_DIRECTORY="$BUILD_DIR/out" \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON \
    "$@" 2>&1 | tee "$WORK_DIR/configure.log"

grep -q "MNE_BUILD_QT is OFF" "$WORK_DIR/configure.log" ||
    { echo "error: the configure step did not report a Qt-free build" >&2; exit 1; }

cmake --build "$BUILD_DIR" --config Release --parallel "$JOBS"
# Tests that need recordings run where the data is (the Tests jobs); without MNE-sample-data they would report "Not Run"
data_args=()
[[ -d "$REPO_ROOT/resources/data/MNE-sample-data/MEG" ]] || data_args=(-LE requires-data)
ctest --test-dir "$BUILD_DIR" -C Release --output-on-failure --no-tests=error --parallel "$JOBS" ${data_args[@]+"${data_args[@]}"}

# MNE Scan 3.0's acquisition service builds and runs without Qt (D37): the default setup on a synthetic source,
# headless for two seconds with a recording, and its command registry valid (T15.1)
SCAN="$BUILD_DIR/out/bin/mne_scan"
[[ -x "$SCAN" ]] || SCAN="$BUILD_DIR/out/bin/mne_scan.exe"
PYTHON="$(command -v python3 || command -v python)"
"$SCAN" --headless "$REPO_ROOT/resources/mne_scan/setups/scan_default.mna" --duration 2 --json \
    --record default_raw.fif --output "$WORK_DIR/scan" --registry-json "$WORK_DIR/scan-registry.json" > "$WORK_DIR/scan.jsonl"
grep -q '"type":"result"' "$WORK_DIR/scan.jsonl" || { echo "error: mne_scan --headless reported no result" >&2; exit 1; }
[[ -s "$WORK_DIR/scan/default_raw.fif" ]] || { echo "error: mne_scan --headless recorded nothing" >&2; exit 1; }
"$PYTHON" "$REPO_ROOT/scripts/validate_command_registry.py" "$WORK_DIR/scan-registry.json"
# MNE Anonymize builds without Qt too (TASK 22): its registry, which the command-line tool mne_anonymize runs, is valid
ANONYMIZE="$BUILD_DIR/out/bin/mne_anonymize_gui"
[[ -x "$ANONYMIZE" ]] || ANONYMIZE="$BUILD_DIR/out/bin/mne_anonymize_gui.exe"
"$ANONYMIZE" --registry-json > "$WORK_DIR/anonymize-registry.json"
"$PYTHON" "$REPO_ROOT/scripts/validate_command_registry.py" "$WORK_DIR/anonymize-registry.json"
# MNE Digitize builds without Qt too (TASK 25): its registry, which agents and MNE Scan's Digitize step run, is valid
DIGITIZE="$BUILD_DIR/out/bin/mne_digitize"
[[ -x "$DIGITIZE" ]] || DIGITIZE="$BUILD_DIR/out/bin/mne_digitize.exe"
"$DIGITIZE" --registry-json > "$WORK_DIR/digitize-registry.json"
"$PYTHON" "$REPO_ROOT/scripts/validate_command_registry.py" "$WORK_DIR/digitize-registry.json"
# Check actual results against the MCP schemas in CI. Local SDK builds still work without jsonschema.
validation=(--list-json)
if [[ "${GITHUB_ACTIONS:-}" == true ]]; then
    validation+=(--check-results)
fi
"$PYTHON" "$REPO_ROOT/scripts/validate_tool_descriptions.py" "$BUILD_DIR/out/bin" "${validation[@]}"

# The MCP gateway reaches the service through its instance file and generates its tools from the service's registry
# (T15.2, D39); where Node.js is installed, the MCP Inspector CLI (the reference client) observes the service through it
MCP="$BUILD_DIR/out/bin/mne_mcp"
[[ -x "$MCP" ]] || MCP="$BUILD_DIR/out/bin/mne_mcp.exe"
if [[ "$OSTYPE" != msys* && "$OSTYPE" != cygwin* ]]; then
    export MNE_CPP_SETTINGS_DIR="$WORK_DIR/settings"
    mcp_status=0
    if [[ "${MNE_CI_MCP_INSPECTOR:-1}" != 0 ]] && command -v npx > /dev/null; then
        # Before anything runs: the commands of MNE Scan come from its registry export (mne_scan --registry-json) and
        # the command-line tools from their --describe-json (D50)
        npx -y @modelcontextprotocol/inspector@2.18.0 --cli -e "MNE_CPP_SETTINGS_DIR=$MNE_CPP_SETTINGS_DIR" "$MCP" \
            --method tools/list > "$WORK_DIR/mcp-tools-before.json" &&
            grep -q 'recording\.start' "$WORK_DIR/mcp-tools-before.json" &&
            grep -q '"mne_tool_show_fiff"' "$WORK_DIR/mcp-tools-before.json" ||
            { echo "error: the MCP Inspector did not list the tools of the registry export and the tool descriptions" >&2; mcp_status=1; }
    fi
    "$SCAN" --headless --control --output "$WORK_DIR/service" > "$WORK_DIR/service.log" 2>&1 &
    SERVICE=$!
    for _ in $(seq 150); do
        compgen -G "$MNE_CPP_SETTINGS_DIR/instances/mne_scan-*.json" > /dev/null && break
        sleep 0.2
    done
    "$MCP" --list-tools > "$WORK_DIR/mcp-tools.json" && grep -q '\[recording\.start;' "$WORK_DIR/mcp-tools.json" ||
        { echo "error: mne_mcp did not generate its tools from the service's registry" >&2; mcp_status=1; }
    if [[ $mcp_status -eq 0 && "${MNE_CI_MCP_INSPECTOR:-1}" != 0 ]] && command -v npx > /dev/null; then
        # The client passes only a few variables to the server it starts: the settings folder is passed explicitly
        npx -y @modelcontextprotocol/inspector@2.18.0 --cli -e "MNE_CPP_SETTINGS_DIR=$MNE_CPP_SETTINGS_DIR" "$MCP" \
            --method tools/call --tool-name mne_observe \
            --tool-arg action=status > "$WORK_DIR/mcp-status.json" && grep -q '"state": "idle"' "$WORK_DIR/mcp-status.json" ||
            { echo "error: the MCP Inspector could not observe the service through mne_mcp" >&2; mcp_status=1; }
    fi
    kill "$SERVICE"
    wait "$SERVICE" || true
    unset MNE_CPP_SETTINGS_DIR
    [[ $mcp_status -eq 0 ]] || exit 1
fi

cmake -DBUILD_DIR="$BUILD_DIR" -DPREFIX="$SDK_DIR" -DPROFILE=full -DCONFIG=Release \
    -P "$REPO_ROOT/scripts/packaging/install_sdk_profile.cmake"

# The installed package must neither look for Qt nor hand it to its users.
if grep -rIlE "Qt[56]?::|find_dependency\(Qt" "$SDK_DIR/lib/cmake/MNE-CPP"; then
    echo "error: the installed MNE-CPP package refers to Qt (files above)" >&2
    exit 1
fi

# ... and no installed library or program may load a Qt library (the loader names it in every format).
status=0
while IFS= read -r -d '' binary; do
    if LC_ALL=C grep -a -q -E "libQt[56]Core|Qt[56]Core\.dll|QtCore\.framework" "$binary"; then
        echo "error: $binary links Qt" >&2
        status=1
    fi
done < <(find "$SDK_DIR" -type f \( -name "*.so*" -o -name "*.dylib" -o -name "*.dll" -o -name "*.exe" \
                                  -o -path "*/bin/*" \) -print0)
[[ $status -eq 0 ]] || exit 1

# Separate projects prevent any other component from discovering Eigen on the consumer's behalf.
for component in math acq; do
    native_dir="$WORK_DIR/$component-consumer"
    cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$native_dir" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$SDK_DIR" -DMNE_CONSUMER_COMPONENTS="$component"
    cmake --build "$native_dir" --config Release --parallel 2
    ctest --test-dir "$native_dir" -C Release -j1 --output-on-failure --no-tests=error
done

cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$CONSUMER_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$SDK_DIR" \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON
cmake --build "$CONSUMER_DIR" --config Release
ctest --test-dir "$CONSUMER_DIR" -C Release --output-on-failure --no-tests=error

# Each SDK profile (T5.3) installed on its own holds its libraries only and serves the consumer its components
"$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py"
for profile in $("$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py" --names); do
    components="$("$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py" --consumer "$profile")"
    rm -rf "$WORK_DIR/profiles/$profile"
    cmake -DBUILD_DIR="$BUILD_DIR" -DPREFIX="$WORK_DIR/profiles/$profile/sdk" -DPROFILE="$profile" -DCONFIG=Release \
        -P "$REPO_ROOT/scripts/packaging/install_sdk_profile.cmake"
    "$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py" --installed "$WORK_DIR/profiles/$profile/sdk" --profile "$profile"
    cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$WORK_DIR/profiles/$profile/consumer" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="$WORK_DIR/profiles/$profile/sdk" \
        -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON \
        "-DMNE_CONSUMER_COMPONENTS=$components"
    cmake --build "$WORK_DIR/profiles/$profile/consumer" --config Release
    ctest --test-dir "$WORK_DIR/profiles/$profile/consumer" -C Release --output-on-failure --no-tests=error
done

# A component outside a profile is reported by name, not silently missing
if cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$WORK_DIR/profiles/core/consumer-dsp" \
       -DCMAKE_PREFIX_PATH="$WORK_DIR/profiles/core/sdk" "-DMNE_CONSUMER_COMPONENTS=core;io;dsp" \
       > "$WORK_DIR/profiles/core/consumer-dsp.log" 2>&1 ||
   ! grep -q "MNE-CPP component dsp is not part of this SDK" "$WORK_DIR/profiles/core/consumer-dsp.log"; then
    cat "$WORK_DIR/profiles/core/consumer-dsp.log"
    echo "error: find_package(MNE-CPP COMPONENTS dsp) against the core profile did not report dsp as missing" >&2
    exit 1
fi

echo "Qt-free SDK: built, tested, installed to $SDK_DIR and consumed, and each SDK profile installed and consumed."
