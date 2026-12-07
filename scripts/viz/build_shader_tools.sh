#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# @since    3.0.0
# @date     December, 2026
#
# @brief    Build the pinned shader tools of scripts/viz/generate_sdl_shaders.py from source.
#
# Builds glslang (GLSL -> SPIR-V) and SDL_shadercross with its vendored SPIRV-Cross, SPIRV-Tools and
# DirectXShaderCompiler (SPIR-V -> MSL and DXIL) at the commits of scripts/viz/shader_tools.json, and SDL3 at its
# pinned tag unless --sdl3-dir names an installed one (SDL_shadercross only needs SDL's core library). The tools are
# installed into a prefix of their own; generate_sdl_shaders.py finds them there (--tools or MNE_SHADER_TOOLS) and
# refuses tools built from other pins. Nothing of this is linked into MNE-CPP.
#
#   scripts/viz/build_shader_tools.sh [--prefix DIR] [--jobs N] [--sdl3-dir DIR]
#
# Needs git, CMake >= 3.22, Ninja, clang (or CC and CXX) and Python 3. Building DirectXShaderCompiler (an LLVM fork) takes
# 20-40 minutes on four cores; a second run reuses the sources and the build directories.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LOCK="${ROOT}/scripts/viz/shader_tools.json"
PREFIX="${MNE_SHADER_TOOLS:-${HOME}/.cache/mne-cpp/shader-tools}"
JOBS=4
SDL3_DIR=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix) PREFIX="$2"; shift 2 ;;
        --jobs) JOBS="$2"; shift 2 ;;
        --sdl3-dir) SDL3_DIR="$2"; shift 2 ;;
        -h|--help) sed -n '9,22p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

for tool in git cmake ninja python3; do
    command -v "${tool}" > /dev/null || { echo "build_shader_tools.sh: ${tool} not found" >&2; exit 1; }
done

pin()
{
    python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))[sys.argv[2]][sys.argv[3]])' "${LOCK}" "$1" "$2"
}

# Clone (once) and check out a pinned commit, with its submodules when asked
fetch()
{
    local name="$1" url="$2" commit="$3" recursive="${4:-}"
    local dir="${PREFIX}/src/${name}"
    if [[ ! -d "${dir}/.git" ]]; then
        git clone --quiet --filter=blob:none --no-checkout "${url}" "${dir}"
    fi
    if ! git -C "${dir}" cat-file -e "${commit}^{commit}" 2> /dev/null; then
        git -C "${dir}" fetch --quiet --filter=blob:none origin "${commit}"
    fi
    git -C "${dir}" -c advice.detachedHead=false checkout --quiet --force "${commit}"
    if [[ -n "${recursive}" ]]; then
        git -C "${dir}" submodule --quiet update --init --recursive --force --filter=blob:none
    fi
}

case "$(uname -s)" in
    Darwin) RPATH='@loader_path/../lib' ;;
    *) RPATH='$ORIGIN/../lib' ;;
esac

# Clang everywhere, as on macOS where the committed shaders were made: DirectXShaderCompiler built with GCC fails on
# some of the shaders ("cast<X>() argument of incompatible type" for dipole.vert)
if [[ -z "${CC:-}" && -z "${CXX:-}" ]]; then
    if ! command -v clang > /dev/null || ! command -v clang++ > /dev/null; then
        echo "build_shader_tools.sh: clang not found (or set CC and CXX)" >&2
        exit 1
    fi
    export CC=clang CXX=clang++
fi
echo "compilers: $(${CC} --version | head -n 1) / $(${CXX} --version | head -n 1)"

mkdir -p "${PREFIX}/src" "${PREFIX}/build"

echo "== glslang $(pin glslang tag)"
fetch glslang "$(pin glslang repository)" "$(pin glslang commit)"
cmake -S "${PREFIX}/src/glslang" -B "${PREFIX}/build/glslang" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF \
    -DGLSLANG_ENABLE_INSTALL=ON -DENABLE_GLSLANG_BINARIES=ON > /dev/null
cmake --build "${PREFIX}/build/glslang" --target install -j "${JOBS}"

if [[ -z "${SDL3_DIR}" ]]; then
    echo "== SDL $(pin SDL tag)"
    fetch SDL "$(pin SDL repository)" "$(pin SDL commit)"
    cmake -S "${PREFIX}/src/SDL" -B "${PREFIX}/build/SDL" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="${PREFIX}" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF \
        -DSDL_EXAMPLES=OFF -DSDL_UNIX_CONSOLE_BUILD=ON > /dev/null
    cmake --build "${PREFIX}/build/SDL" --target install -j "${JOBS}"
    SDL3_DIR="$(dirname "$(find "${PREFIX}/lib" "${PREFIX}/lib64" -name SDL3Config.cmake 2> /dev/null | head -n 1)")"
fi

echo "== SDL_shadercross $(pin SDL_shadercross commit)"
fetch SDL_shadercross "$(pin SDL_shadercross repository)" "$(pin SDL_shadercross commit)" recursive
cmake -S "${PREFIX}/src/SDL_shadercross" -B "${PREFIX}/build/SDL_shadercross" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" -DCMAKE_INSTALL_RPATH="${RPATH}" -DCMAKE_BUILD_WITH_INSTALL_RPATH=OFF \
    -DSDL3_DIR="${SDL3_DIR}" -DSDLSHADERCROSS_VENDORED=ON -DSDLSHADERCROSS_DXC=ON -DSDLSHADERCROSS_SHARED=ON \
    -DSDLSHADERCROSS_STATIC=OFF -DSDLSHADERCROSS_CLI=ON -DSDLSHADERCROSS_INSTALL=ON -DSDLSHADERCROSS_TESTS=OFF > /dev/null
cmake --build "${PREFIX}/build/SDL_shadercross" --target install -j "${JOBS}"

# The pins the tools were built from; generate_sdl_shaders.py compares them with scripts/viz/shader_tools.json
cp "${LOCK}" "${PREFIX}/shader_tools.json"
echo "shader tools in ${PREFIX}/bin: glslang, shadercross"
