#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2010-2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>
#
# Load external dependency versions from src/3rdparty/external_deps.env and
# export them to the GitHub Actions environment ($GITHUB_ENV) so downstream
# steps can reference the shared dependency versions. When run outside Actions
# it just prints the values.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# shellcheck disable=SC1091
source "${SCRIPT_DIR}/../../src/3rdparty/external_deps.env"

emit()
{
    local name="$1"
    local value="$2"
    echo "${name}=${value}"
    if [[ -n "${GITHUB_ENV:-}" ]]; then
        printf '%s=%s\n' "${name}" "${value}" >> "${GITHUB_ENV}"
    fi
    if [[ -n "${GITHUB_OUTPUT:-}" ]]; then
        printf '%s=%s\n' "${name}" "${value}" >> "${GITHUB_OUTPUT}"
    fi
}

emit QT_VERSION           "${QT_VERSION}"
emit QT_VERSION_TOKEN     "${QT_VERSION//./}"
emit EMSCRIPTEN_VERSION        "${EMSCRIPTEN_VERSION}"
emit EIGEN_VERSION        "${EIGEN_VERSION}"
emit ONNXRUNTIME_VERSION  "${ONNXRUNTIME_VERSION}"
emit ONNXRUNTIME_VERSION_TOKEN "${ONNXRUNTIME_VERSION//./}"
emit EIGEN_VERSION_TOKEN  "${EIGEN_VERSION//./}"
emit SDL_VERSION          "${SDL_VERSION}"
emit SDL_VERSION_TOKEN    "${SDL_VERSION//./}"
# The project version, from its single source in src/CMakeLists.txt
emit MNE_CPP_VERSION      "$(sed -nE 's/^set\(MNE_CPP_VERSION_(MAJOR|MINOR|PATCH) ([0-9]+)\)/\2/p' \
                             "${SCRIPT_DIR}/../../src/CMakeLists.txt" | paste -sd. -)"
