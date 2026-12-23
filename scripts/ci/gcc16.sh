#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

# Source on Ubuntu 24.04. Keep the host sysroot for Qt, XKB and system libraries.
set -euo pipefail

if ! command -v g++-16 >/dev/null || ! dpkg --compare-versions "$(g++-16 -dumpfullversion)" ge 16.1; then
    prefix="${RUNNER_TEMP:-$HOME/.cache}/mne-cpp-gcc-16.1.0"
    triplet=x86_64-conda-linux-gnu
    if [[ ! -x "$prefix/bin/$triplet-g++" ]]; then
        conda_bin="${CONDA:-/usr/share/miniconda}/bin/conda"
        if [[ ! -x "$conda_bin" ]]; then
            conda_bin=conda
        fi
        "$conda_bin" create --yes --prefix "$prefix" --override-channels --channel conda-forge \
            'gxx_impl_linux-64=16.1.0' 'gcc_impl_linux-64=16.1.0'
    fi
    # Conda's compiler does not search Debian's multiarch dirs for libc headers, startup objects or libm.
    multiarch=$(dpkg-architecture -qDEB_HOST_MULTIARCH)
    test -r "/usr/include/$multiarch/bits/wordsize.h"
    test -r "/usr/lib/$multiarch/Scrt1.o"
    mkdir -p "$prefix/host-bin"
    for tool in gcc g++; do
        printf '#!/bin/sh\nexec "%s/bin/%s-%s" --sysroot=/ -idirafter "/usr/include/%s" -B"/usr/lib/%s/" "$@"\n' \
            "$prefix" "$triplet" "$tool" "$multiarch" "$multiarch" > "$prefix/host-bin/$tool-16"
        chmod +x "$prefix/host-bin/$tool-16"
    done
    ln -sfn "$prefix/bin/$triplet-gcov" "$prefix/host-bin/gcov-16"
    export PATH="$prefix/host-bin:$PATH"
    export LD_LIBRARY_PATH="$prefix/lib:$prefix/$triplet/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    if [[ -n "${GITHUB_PATH:-}" ]]; then
        echo "$prefix/host-bin" >> "$GITHUB_PATH"
        echo "LD_LIBRARY_PATH=$LD_LIBRARY_PATH" >> "$GITHUB_ENV"
    fi
fi
export CC=gcc-16 CXX=g++-16
if [[ -n "${GITHUB_ENV:-}" ]]; then
    printf 'CC=%s\nCXX=%s\n' "$CC" "$CXX" >> "$GITHUB_ENV"
fi
"$CXX" --version
gcov-16 --version
# Exercise the host linker and runtime, not just the C++ headers, before starting the build.
(
    probe=$(mktemp -d)
    trap 'rm -rf "$probe"' EXIT
    "$CXX" -std=c++23 -x c++ - -o "$probe/mdspan" <<'CPP'
#include <mdspan>
#include <print>
int main() {
    int data[4]{};
    std::mdspan matrix(data, 2, 2);
    matrix[1, 0] = 42;
    std::println("C++23 mdspan: {}", data[2]);
    return data[2] != 42;
}
CPP
    "$probe/mdspan"
)
