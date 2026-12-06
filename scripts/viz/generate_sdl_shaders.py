#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Generate the precompiled shaders of SDLGPURenderer from the Vulkan GLSL of the views.
"""Generate ``src/libs/mne/viz/backends/sdl/sdl_gpu_shaders.inc``.

The views of mne_viz name their shaders by an id; the QRhi backend compiles the Vulkan GLSL sources with
``qt_add_shaders`` at build time. The SDL3 GPU backend (SDLGPURenderer) needs the same shaders as SPIR-V (Vulkan on
Linux and Windows) and Metal Shading Language (macOS), with SDL's resource layout: per stage, uniform blocks and
samplers are numbered from 0 in a descriptor set of their own (SPIR-V: vertex samplers set 0, vertex uniforms set 1,
fragment samplers set 2, fragment uniforms set 3). This script rewrites the ``layout(... binding = N)`` of each source
to that layout, compiles it with Qt's shader baker ``qsb`` (glslang and SPIRV-Cross, part of every Qt build of
MNE-CPP) and writes the SPIR-V, the MSL source and the binding maps into a C++ include file that is committed, so
building the SDL backend needs no shader compiler.

D3D12 would need DXIL compiled by dxc on Windows; SDL picks Vulkan there instead, and a machine with neither Vulkan
nor Metal uses the software renderer.

Run after changing a shader source::

    python3 scripts/viz/generate_sdl_shaders.py --qsb <Qt>/bin/qsb

``--check`` fails when the committed file was generated from other sources (it compares a digest and needs no qsb).
"""

import argparse
import hashlib
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QT_BACKEND = ROOT / "src/libs/mne/viz/backends/qt"
OUTPUT = ROOT / "src/libs/mne/viz/backends/sdl/sdl_gpu_shaders.inc"
WORK = ROOT / "build" / "generate_sdl_shaders"

# Shader id -> directory of its .vert and .frag
SHADERS = {
    "channeldata": QT_BACKEND / "viewers/helpers/shaders",
    "overlay": QT_BACKEND / "viewers/helpers/shaders",
    "anatomical": QT_BACKEND / "3d/shaders",
    "dipole": QT_BACKEND / "3d/shaders",
    "electrode": QT_BACKEND / "3d/shaders",
    "holographic": QT_BACKEND / "3d/shaders",
    "screen_overlay": QT_BACKEND / "3d/shaders",
    "shownormals": QT_BACKEND / "3d/shaders",
    "slice": QT_BACKEND / "3d/shaders",
    "standard": QT_BACKEND / "3d/shaders",
    "video_decal": QT_BACKEND / "3d/shaders",
    "video_decal_depth": QT_BACKEND / "3d/shaders",
    "video_overlay": QT_BACKEND / "3d/shaders",
}

# Changes whenever the rewriting or the output format changes, so --check notices
TRANSFORM_VERSION = "2"

UNIFORM = re.compile(r"layout\s*\(\s*std140\s*,\s*binding\s*=\s*(\d+)\s*\)\s*uniform")
SAMPLER = re.compile(r"layout\s*\(\s*binding\s*=\s*(\d+)\s*\)\s*uniform\s+sampler2D")


def digest():
    """SHA-256 of the sources and the transform."""
    h = hashlib.sha256(TRANSFORM_VERSION.encode())
    for shader_id, directory in sorted(SHADERS.items()):
        for stage in ("vert", "frag"):
            h.update(f"{shader_id}.{stage}".encode())
            h.update((directory / f"{shader_id}.{stage}").read_bytes().replace(b"\r\n", b"\n"))
    return h.hexdigest()


def rewrite(source, stage):
    """The source with SDL's sets and slots, and the original binding numbers of its uniform blocks and samplers."""
    uniforms = sorted({int(b) for b in UNIFORM.findall(source)})
    samplers = sorted({int(b) for b in SAMPLER.findall(source)})
    uniform_set, sampler_set = (1, 0) if stage == "vert" else (3, 2)
    source = UNIFORM.sub(lambda m: f"layout(std140, set = {uniform_set}, binding = {uniforms.index(int(m.group(1)))}) uniform", source)
    source = SAMPLER.sub(lambda m: f"layout(set = {sampler_set}, binding = {samplers.index(int(m.group(1)))}) uniform sampler2D", source)
    return source, uniforms, samplers


def compile_stage(qsb, path, source):
    """SPIR-V bytes and MSL source of one stage."""
    rewritten = WORK / path.name
    rewritten.write_text(source)
    pack = WORK / f"{path.name}.qsb"
    spirv = WORK / f"{path.name}.spv"
    msl = WORK / f"{path.name}.metal"
    subprocess.run([qsb, "--msl", "12", "-o", str(pack), str(rewritten)], check=True, capture_output=True)
    subprocess.run([qsb, "-x", "spirv,100", "-o", str(spirv), str(pack)], check=True, capture_output=True)
    subprocess.run([qsb, "-x", "msl,12", "-o", str(msl), str(pack)], check=True, capture_output=True)
    return spirv.read_bytes(), msl.read_text()


def check_msl_slots(shader_id, stage, msl, uniforms, samplers):
    """The MSL must number uniform buffers, textures and samplers from 0 as SDL binds them."""
    buffers = sorted(int(i) for i in re.findall(r"\[\[buffer\((\d+)\)\]\]", msl))
    textures = sorted(int(i) for i in re.findall(r"\[\[texture\((\d+)\)\]\]", msl))
    if buffers != list(range(len(uniforms))) or textures != list(range(len(samplers))):
        sys.exit(f"{shader_id}.{stage}: MSL slots {buffers}/{textures} differ from SDL's layout")


def identifier(shader_id, stage):
    return "k" + "".join(part.capitalize() for part in shader_id.split("_")) + stage.capitalize()


def word_array(spirv, width=8):
    """SPIR-V as 32-bit words (little-endian, as on every target)."""
    words = [int.from_bytes(spirv[i:i + 4], "little") for i in range(0, len(spirv), 4)]
    rows = [", ".join(f"0x{w:08x}" for w in words[i:i + width]) for i in range(0, len(words), width)]
    return len(words), "{\n    " + ",\n    ".join(rows) + "}"


def stage_entry(shader_id, stage, uniforms, samplers):
    name = identifier(shader_id, stage)

    def slots(values):
        return ", ".join(str(v) for v in (values + [-1] * 4)[:4])

    return (f"SDLShaderStage{{{name}Spirv.data(), {name}Spirv.size(), {name}Msl, {{{slots(uniforms)}}}, {len(uniforms)}, "
            f"{{{slots(samplers)}}}, {len(samplers)}}}")


def generate(qsb):
    lines = [
        "// SPDX-License-Identifier: BSD-3-Clause",
        "// Copyright (c) 2026 MNE-CPP Authors",
        "//",
        "// Generated by scripts/viz/generate_sdl_shaders.py from the Vulkan GLSL of the views; do not edit.",
        f"// source-digest: {digest()}",
        "// clang-format off",
        "",
    ]
    entries = []
    WORK.mkdir(parents=True, exist_ok=True)
    for shader_id, directory in sorted(SHADERS.items()):
        stages = []
        for stage in ("vert", "frag"):
            path = directory / f"{shader_id}.{stage}"
            source, uniforms, samplers = rewrite(path.read_text(), stage)
            if len(uniforms) > 4 or len(samplers) > 4:
                sys.exit(f"{path}: more than 4 uniform blocks or samplers")
            spirv, msl = compile_stage(qsb, path, source)
            check_msl_slots(shader_id, stage, msl, uniforms, samplers)
            name = identifier(shader_id, stage)
            if len(spirv) % 4 != 0:
                sys.exit(f"{path}: SPIR-V of {len(spirv)} bytes is not made of words")
            count, words = word_array(spirv)
            lines.append(f"constexpr std::array<std::uint32_t, {count}> {name}Spirv = {words};")
            lines.append(f'constexpr const char* {name}Msl = R"msl({msl})msl";')
            lines.append("")
            stages.append(stage_entry(shader_id, stage, uniforms, samplers))
        entries.append(f'SDLShaderPair{{"{shader_id}", {stages[0]}, {stages[1]}}}')
    shutil.rmtree(WORK, ignore_errors=True)
    lines.append(f"constexpr std::array<SDLShaderPair, {len(entries)}> kSDLShaders = {{")
    lines.extend(f"    {entry}," for entry in entries)
    lines.append("};")
    lines.append("// clang-format on")
    return "\n".join(lines) + "\n"


def committed_digest():
    if not OUTPUT.exists():
        return None
    match = re.search(r"source-digest: ([0-9a-f]{64})", OUTPUT.read_text())
    return match.group(1) if match else None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--qsb", default=shutil.which("qsb"), help="Qt's shader baker (default: qsb on PATH)")
    parser.add_argument("--check", action="store_true", help="fail when the committed file is not generated from the current sources")
    args = parser.parse_args()
    if args.check:
        if committed_digest() != digest():
            print(f"{OUTPUT.relative_to(ROOT)} is out of date: run scripts/viz/generate_sdl_shaders.py --qsb <Qt>/bin/qsb")
            return 1
        print(f"{OUTPUT.relative_to(ROOT)} is up to date")
        return 0
    if not args.qsb:
        print("qsb not found: pass --qsb <Qt>/bin/qsb", file=sys.stderr)
        return 1
    OUTPUT.write_text(generate(args.qsb))
    print(f"wrote {OUTPUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
