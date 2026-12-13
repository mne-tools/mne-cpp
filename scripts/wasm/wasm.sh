#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2010-2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Builds MNE-CPP for the browser (D51): plain Emscripten, without Qt. The libraries, the examples that run in the
# browser and the applications with the SDL backend of mne_viz, each application and ex_viz_sdl a page of its own
# (cmake/MneBrowserPage.cmake). Output: out/wasm (bin/ the applications, examples/ the examples).

set -e

SCRIPT_PATH="$(cd "$(dirname "$0")" && pwd -P)"
PROJECT_BASE_PATH="$(cd "${SCRIPT_PATH}/../.." && pwd -P)"
EMSCRIPTEN_VERSION="$(sed -n 's/^EMSCRIPTEN_VERSION=//p' "${PROJECT_BASE_PATH}/src/3rdparty/external_deps.env")"
SAVE_LOG="true"
WARNINGS_AS_ERRORS="OFF"
LINKER_FLAGS=""
EMSDK_DIR="${EMSDK:-}"

if [ "$(uname)" == "Darwin" ]; then
    NUM_PARALLEL_PROC=$(sysctl -n hw.logicalcpu)
else
    NUM_PARALLEL_PROC=$(nproc --all)
fi

usage() {
    cat <<USAGE
MNE-CPP WebAssembly build script (without Qt, D51)

Usage:
    scripts/wasm/wasm.sh [--emsdk <VERSION>] [--emsdk-dir <DIR>] [--jobs <N>] [--function-names] [--werror] [--no-log]

Uses the Emscripten SDK of the environment (EMSDK, as emsdk_env.sh sets it) or of --emsdk-dir; without either it
clones the SDK into build/emsdk and activates the version of src/3rdparty/external_deps.env (${EMSCRIPTEN_VERSION}).

Options:
    --emsdk, -e     The Emscripten version to install and activate (default: ${EMSCRIPTEN_VERSION}).
    --emsdk-dir     An emsdk checkout to use.
    --jobs, -j      Parallel jobs (default: ${NUM_PARALLEL_PROC}).
    --function-names  Keep the names of the functions, for stack traces in the browser's console.
    --werror        Treat compiler warnings in MNE-CPP sources as errors (as CI does).
    --no-log        No out/wasm/build_info.txt.
    --help, -h      Prints this help text.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --emsdk|-e) EMSCRIPTEN_VERSION="$2"; shift ;;
        --emsdk-dir) EMSDK_DIR="$2"; shift ;;
        --jobs|-j) NUM_PARALLEL_PROC="$2"; shift ;;
        --function-names) LINKER_FLAGS="--profiling-funcs" ;;
        --werror) WARNINGS_AS_ERRORS="ON" ;;
        --no-log) SAVE_LOG="false" ;;
        --help|-h) usage; exit 0 ;;
        *) echo "Unknown option: $1" >&2; usage >&2; exit 1 ;;
    esac
    shift
done

cd "${PROJECT_BASE_PATH}"

## Emscripten
if [ -z "${EMSDK_DIR}" ]; then
    EMSDK_DIR="${PROJECT_BASE_PATH}/build/emsdk"
    if [ ! -d "${EMSDK_DIR}" ]; then
        echo "Cloning the Emscripten SDK into ${EMSDK_DIR}..."
        git clone --depth 1 https://github.com/emscripten-core/emsdk.git "${EMSDK_DIR}"
    fi
fi
if ! "${EMSDK_DIR}/emsdk" list 2>/dev/null | grep -q "${EMSCRIPTEN_VERSION}.*INSTALLED"; then
    "${EMSDK_DIR}/emsdk" install "${EMSCRIPTEN_VERSION}"
fi
"${EMSDK_DIR}/emsdk" activate "${EMSCRIPTEN_VERSION}" > /dev/null
# shellcheck disable=SC1091
source "${EMSDK_DIR}/emsdk_env.sh" > /dev/null 2>&1
echo "Emscripten: $(emcc --version | head -n 1)"

# SDL3 of Emscripten's ports, threaded, once into Emscripten's cache rather than by the first parallel compiles
embuilder build sdl3-mt

## Build
BUILD_DIRECTORY="${PROJECT_BASE_PATH}/build/wasm"
OUTPUT_DIRECTORY="${PROJECT_BASE_PATH}/out/wasm"
GENERATOR=()
if command -v ninja > /dev/null; then
    GENERATOR=(-G Ninja)
fi

# ONNX Runtime stays off: the published WebAssembly archive is single-threaded, so it cannot link into the threaded
# build, and the browser runs no model yet (T20.10). Eigen's package lies outside Emscripten's sysroot, where the
# toolchain looks for packages, so its folder is given.
emcmake cmake "${GENERATOR[@]}" \
    -S "${PROJECT_BASE_PATH}/src" \
    -B "${BUILD_DIRECTORY}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_EXE_LINKER_FLAGS="${LINKER_FLAGS}" \
    -DBINARY_OUTPUT_DIRECTORY="${OUTPUT_DIRECTORY}" \
    -DWASM=ON \
    -DMNE_BUILD_QT=OFF \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON \
    -DUSE_ONNXRUNTIME=OFF \
    -DBUILD_EXAMPLES=ON \
    -DMNE_WARNINGS_AS_ERRORS="${WARNINGS_AS_ERRORS}" \
    -DEigen3_DIR="${PROJECT_BASE_PATH}/src/3rdparty/eigen/share/eigen3/cmake"

cmake --build "${BUILD_DIRECTORY}" --parallel "${NUM_PARALLEL_PROC}"

# The start page of the applications
cp "${SCRIPT_PATH}/index.html" "${OUTPUT_DIRECTORY}/bin/index.html"

## Log
if [ "${SAVE_LOG}" == "true" ]; then
    {
        echo "System: $(uname -rvop 2>/dev/null || uname -a)"
        echo "Emscripten: ${EMSCRIPTEN_VERSION}"
        echo "Build time: $(date)"
        echo "Git hash: $(git rev-parse HEAD 2>/dev/null || echo unknown)"
    } > "${OUTPUT_DIRECTORY}/build_info.txt"
fi
