#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Proves that MNE-CPP's libraries build, test, install and are consumed without Qt:
#   1. configures a clean build with Qt hidden from CMake (MNE_BUILD_QT switches itself off),
#   2. builds the Qt-free libraries, command-line tools, examples and tests and runs the tests (test_tool_smoke
#      runs every tool with --help and --version), runs MNE Scan 3.0's acquisition service headless and observes it
#      through the MCP gateway mne_mcp (with the MCP Inspector CLI where Node.js is installed),
#   3. installs the SDK and checks that neither its CMake package nor its libraries refer to Qt,
#   4. builds and runs scripts/ci/sdk_consumer against the install tree alone.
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

# The MCP gateway reaches the service through its instance file and generates its tools from the service's registry
# (T15.2, D39); where Node.js is installed, the MCP Inspector CLI (the reference client) observes the service through it
MCP="$BUILD_DIR/out/bin/mne_mcp"
[[ -x "$MCP" ]] || MCP="$BUILD_DIR/out/bin/mne_mcp.exe"
if [[ "$OSTYPE" != msys* && "$OSTYPE" != cygwin* ]]; then
    export MNE_CPP_SETTINGS_DIR="$WORK_DIR/settings"
    "$SCAN" --headless --control --output "$WORK_DIR/service" > "$WORK_DIR/service.log" 2>&1 &
    SERVICE=$!
    for _ in $(seq 150); do
        compgen -G "$MNE_CPP_SETTINGS_DIR/instances/mne_scan-*.json" > /dev/null && break
        sleep 0.2
    done
    mcp_status=0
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

for component in runtime sdk; do
    cmake --install "$BUILD_DIR" --config Release --prefix "$SDK_DIR" --component "$component"
done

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

cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$CONSUMER_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$SDK_DIR" \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON
cmake --build "$CONSUMER_DIR" --config Release
ctest --test-dir "$CONSUMER_DIR" -C Release --output-on-failure --no-tests=error

echo "Qt-free SDK: built, tested, installed to $SDK_DIR and consumed."
