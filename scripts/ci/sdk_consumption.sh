#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# One entry of the SDK consumption matrix (T5.4): builds the Qt-free libraries in one configuration (Release or
# Debug) and linkage (shared or static), installs the SDK profile full and builds and runs scripts/ci/sdk_consumer
# against it in each consumer configuration given. The SDK guide (doc/website/docs/sdk.mdx) lists which
# combinations are supported; .github/workflows/_reusable-sdk-packages.yml runs them on Linux, macOS and Windows.
#
# Usage: scripts/ci/sdk_consumption.sh <work dir> <Release|Debug> <shared|static> <consumer config>... [-- cmake args]
#   e.g. scripts/ci/sdk_consumption.sh build/consumption-static Release static Release
#   Eigen is looked up in src/3rdparty/eigen, as for every other build.

set -euo pipefail

if [[ $# -lt 4 ]]; then
    echo "usage: $0 <work dir> <Release|Debug> <shared|static> <consumer config>... [-- cmake args]" >&2
    exit 2
fi
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK_DIR="$1"
SDK_CONFIG="$2"
LINKAGE="$3"
shift 3
CONSUMER_CONFIGS=()
while [[ $# -gt 0 && "$1" != "--" ]]; do
    CONSUMER_CONFIGS+=("$1")
    shift
done
[[ $# -gt 0 ]] && shift
mkdir -p "$WORK_DIR"
WORK_DIR="$(cd "$WORK_DIR" && pwd)"
if command -v cygpath >/dev/null; then
    REPO_ROOT="$(cygpath -m "$REPO_ROOT")"
    WORK_DIR="$(cygpath -m "$WORK_DIR")"
fi
case "$LINKAGE" in
    shared) SHARED=ON ;;
    static) SHARED=OFF ;;
    *) echo "error: linkage must be shared or static, not '$LINKAGE'" >&2; exit 2 ;;
esac
JOBS="${MNE_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
PYTHON="$(command -v python3 || command -v python)"
BUILD_DIR="$WORK_DIR/build"
SDK_DIR="$WORK_DIR/sdk"

rm -rf "$BUILD_DIR" "$SDK_DIR" "$WORK_DIR"/consumer-*

unset CMAKE_PREFIX_PATH Qt6_DIR QT_DIR
cmake -S "$REPO_ROOT" -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE="$SDK_CONFIG" \
    -DBUILD_SHARED_LIBS="$SHARED" \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON \
    -DBUILD_APPLICATIONS=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_TESTS=OFF \
    -DUSE_ONNXRUNTIME=OFF \
    -DBINARY_OUTPUT_DIRECTORY="$BUILD_DIR/out" \
    "$@"
cmake --build "$BUILD_DIR" --config "$SDK_CONFIG" --parallel "$JOBS"
cmake -DBUILD_DIR="$BUILD_DIR" -DPREFIX="$SDK_DIR" -DPROFILE=full -DCONFIG="$SDK_CONFIG" \
    -P "$REPO_ROOT/scripts/packaging/install_sdk_profile.cmake"
"$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py" --installed "$SDK_DIR" --profile full

components="$("$PYTHON" "$REPO_ROOT/scripts/quality/check_sdk_profiles.py" --consumer full)"
for config in "${CONSUMER_CONFIGS[@]}"; do
    consumer="$WORK_DIR/consumer-$config"
    cmake -S "$REPO_ROOT/scripts/ci/sdk_consumer" -B "$consumer" \
        -DCMAKE_BUILD_TYPE="$config" \
        -DCMAKE_PREFIX_PATH="$SDK_DIR" \
        -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON \
        "-DMNE_CONSUMER_COMPONENTS=$components"
    cmake --build "$consumer" --config "$config"
    ctest --test-dir "$consumer" -C "$config" --output-on-failure --no-tests=error
    echo "SDK consumption: $SDK_CONFIG $LINKAGE SDK consumed by a $config build"
done
