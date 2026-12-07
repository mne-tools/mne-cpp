#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Generate the precompiled shaders of SDLGPURenderer from the GLSL of mne_viz with glslang and SDL_shadercross.
"""Generate ``src/libs/mne/viz/backends/sdl/renderer/sdl_gpu_shaders.inc``.

The shaders of mne_viz are GLSL in the Vulkan dialect, one source per shader id, in ``src/libs/mne/viz/gpu/shaders``.
The SDL3 GPU backend (SDLGPURenderer) gets them precompiled, with SDL's resource layout: per stage, uniform blocks and samplers are numbered from 0 in a descriptor set of their own (vertex
samplers set 0, vertex uniforms set 1, fragment samplers set 2, fragment uniforms set 3). This script rewrites the
``layout(... binding = N)`` of each source to that layout and compiles it

- with glslang to SPIR-V 1.0 (Vulkan),
- with SDL_shadercross (SPIRV-Cross) from that SPIR-V to Metal Shading Language 1.2 (Metal), and
- with SDL_shadercross (SPIRV-Cross to HLSL, DirectXShaderCompiler) from that SPIR-V to DXIL (Direct3D 12),

checks the resource counts of each stage against SDL_shadercross' reflection and writes the SPIR-V, MSL and DXIL with
the binding maps into a C++ include file that is committed, so building the SDL backend needs no shader compiler.

The tools are pinned in ``scripts/viz/shader_tools.json`` and built from source by ``scripts/viz/build_shader_tools.sh``
into a prefix (default ``~/.cache/mne-cpp/shader-tools``, or ``MNE_SHADER_TOOLS``) that records the pins it was built
from; the output is the same bytes on every platform for the same pins. Run after changing a shader source::

    scripts/viz/build_shader_tools.sh                # once, or after changing a pin
    python3 scripts/viz/generate_sdl_shaders.py      # writes sdl_gpu_shaders.inc

``--check`` fails when the committed file was generated from other sources or pins (a digest; needs no tool);
``--verify`` regenerates in memory and fails unless the committed file has the same bytes (the CI step).
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADER_DIR = ROOT / "src/libs/mne/viz/gpu/shaders"
OUTPUT = ROOT / "src/libs/mne/viz/backends/sdl/renderer/sdl_gpu_shaders.inc"
LOCK = ROOT / "scripts/viz/shader_tools.json"
DEFAULT_TOOLS = Path.home() / ".cache/mne-cpp/shader-tools"
WORK_ROOT = ROOT / "build"  # the intermediate files of a run, removed after it

# The shader ids of GPUFrame, each with a .vert and a .frag in SHADER_DIR
SHADERS = (
    "anatomical",
    "channeldata",
    "dipole",
    "electrode",
    "holographic",
    "overlay",
    "screen_overlay",
    "shownormals",
    "slice",
    "standard",
    "video_decal",
    "video_decal_depth",
    "video_overlay",
)

STAGES = {"vert": "vertex", "frag": "fragment"}

# Changes whenever the rewriting or the output format changes, so --check notices
TRANSFORM_VERSION = "3"

UNIFORM = re.compile(r"layout\s*\(\s*std140\s*,\s*binding\s*=\s*(\d+)\s*\)\s*uniform")
SAMPLER = re.compile(r"layout\s*\(\s*binding\s*=\s*(\d+)\s*\)\s*uniform\s+sampler2D")


class ToolError(Exception):
    """A shader tool is missing, from other pins or failed."""


def pins(path=LOCK):
    """The pinned tool versions of a lock file, without its comments."""
    data = json.loads(Path(path).read_text())
    return {name: {key: value for key, value in pin.items() if not key.startswith("_")}
            for name, pin in data.items() if not name.startswith("_")}


def digest():
    """SHA-256 of the sources, the tool pins and the transform."""
    h = hashlib.sha256(TRANSFORM_VERSION.encode())
    h.update(json.dumps(pins(), sort_keys=True).encode())
    for shader_id in SHADERS:
        for stage in STAGES:
            h.update(f"{shader_id}.{stage}".encode())
            h.update((SHADER_DIR / f"{shader_id}.{stage}").read_bytes().replace(b"\r\n", b"\n"))
    return h.hexdigest()


def rewrite(source, stage):
    """The source with SDL's sets and slots, and the original binding numbers of its uniform blocks and samplers."""
    uniforms = sorted({int(b) for b in UNIFORM.findall(source)})
    samplers = sorted({int(b) for b in SAMPLER.findall(source)})
    uniform_set, sampler_set = (1, 0) if stage == "vert" else (3, 2)
    source = UNIFORM.sub(lambda m: f"layout(std140, set = {uniform_set}, binding = {uniforms.index(int(m.group(1)))}) uniform", source)
    source = SAMPLER.sub(lambda m: f"layout(set = {sampler_set}, binding = {samplers.index(int(m.group(1)))}) uniform sampler2D", source)
    return source, uniforms, samplers


class Tools:
    """glslang and shadercross of a tools prefix, checked against the pins."""

    def __init__(self, prefix, glslang=None, shadercross=None, unpinned=False):
        prefix = Path(prefix)
        self.glslang = self._find(glslang, prefix, ("glslang", "glslangValidator"))
        self.shadercross = self._find(shadercross, prefix, ("shadercross",))
        stamp = prefix / "shader_tools.json"
        if unpinned:
            return
        if not stamp.is_file():
            raise ToolError(f"{stamp} not found: build the pinned tools with scripts/viz/build_shader_tools.sh "
                            f"--prefix {prefix} (or pass --unpinned to use other tools; the bytes may then differ)")
        if pins(stamp) != pins():
            raise ToolError(f"the tools in {prefix} were built from other pins than scripts/viz/shader_tools.json: "
                            f"rerun scripts/viz/build_shader_tools.sh --prefix {prefix}")

    @staticmethod
    def _find(explicit, prefix, names):
        if explicit:
            if not Path(explicit).is_file():
                raise ToolError(f"{explicit} not found")
            return str(explicit)
        for name in names:
            for candidate in (prefix / "bin" / name, prefix / "bin" / f"{name}.exe"):
                if candidate.is_file():
                    return str(candidate)
        raise ToolError(f"{names[0]} not found in {prefix / 'bin'}: build the pinned tools with "
                        f"scripts/viz/build_shader_tools.sh --prefix {prefix}, or pass --tools")

    @staticmethod
    def run(command):
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        if result.returncode != 0:
            raise ToolError(f"{' '.join(command)} failed:\n{result.stdout}{result.stderr}")

    def compile_stage(self, work, name, source, stage):
        """SPIR-V bytes, MSL source, DXIL bytes and reflection of one stage."""
        rewritten = work / name
        rewritten.write_text(source)
        spirv, msl, dxil, reflection = (work / f"{name}.{ext}" for ext in ("spv", "msl", "dxil", "json"))
        self.run([self.glslang, "-V", "--target-env", "vulkan1.0", "-o", str(spirv), str(rewritten)])
        for destination, path in (("MSL", msl), ("DXIL", dxil), ("JSON", reflection)):
            self.run([self.shadercross, str(spirv), "-s", "SPIRV", "-d", destination, "-t", STAGES[stage], "-e", "main",
                      "-o", str(path)])
        return spirv.read_bytes(), msl.read_text(), dxil.read_bytes(), json.loads(reflection.read_text())


def check_msl_slots(shader_id, stage, msl, uniforms, samplers):
    """The MSL must number uniform buffers, textures and samplers from 0 as SDL binds them."""
    buffers = sorted(int(i) for i in re.findall(r"\[\[buffer\((\d+)\)\]\]", msl))
    textures = sorted(int(i) for i in re.findall(r"\[\[texture\((\d+)\)\]\]", msl))
    if buffers != list(range(len(uniforms))) or textures != list(range(len(samplers))):
        raise ToolError(f"{shader_id}.{stage}: MSL slots {buffers}/{textures} differ from SDL's layout")


def check_reflection(shader_id, stage, reflection, uniforms, samplers):
    """SDL_shadercross must find the uniform blocks and samplers that the binding maps name, and nothing else."""
    expected = {"samplers": len(samplers), "uniform_buffers": len(uniforms), "storage_textures": 0, "storage_buffers": 0}
    found = {key: reflection.get(key, 0) for key in expected}
    if found != expected:
        raise ToolError(f"{shader_id}.{stage}: SDL_shadercross reflects {found}, expected {expected}")


def identifier(shader_id, stage):
    return "k" + "".join(part.capitalize() for part in shader_id.split("_")) + stage.capitalize()


def word_array(code, width=8):
    """Code as 32-bit words (little-endian, as on every target)."""
    words = [int.from_bytes(code[i:i + 4], "little") for i in range(0, len(code), 4)]
    rows = [", ".join(f"0x{w:08x}" for w in words[i:i + width]) for i in range(0, len(words), width)]
    return len(words), "{\n    " + ",\n    ".join(rows) + "}"


def stage_entry(shader_id, stage, uniforms, samplers):
    name = identifier(shader_id, stage)

    def slots(values):
        return ", ".join(str(v) for v in (values + [-1] * 4)[:4])

    return (f"SDLShaderStage{{{name}Spirv.data(), {name}Spirv.size(), {name}Msl, {name}Dxil.data(), {name}Dxil.size(), "
            f"{{{slots(uniforms)}}}, {len(uniforms)}, {{{slots(samplers)}}}, {len(samplers)}}}")


def generate(tools):
    """The include file."""
    lines = [
        "// SPDX-License-Identifier: BSD-3-Clause",
        "// Copyright (c) 2026 MNE-CPP Authors",
        "//",
        "// Generated by scripts/viz/generate_sdl_shaders.py from the GLSL of src/libs/mne/viz/gpu/shaders with glslang",
        "// (SPIR-V) and SDL_shadercross (MSL, DXIL) at the pins of scripts/viz/shader_tools.json; do not edit.",
        f"// source-digest: {digest()}",
        "// clang-format off",
        "",
    ]
    entries = []
    WORK_ROOT.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="generate_sdl_shaders_", dir=WORK_ROOT) as work_dir:
        work = Path(work_dir)
        for shader_id in SHADERS:
            stages = []
            for stage in STAGES:
                path = SHADER_DIR / f"{shader_id}.{stage}"
                source, uniforms, samplers = rewrite(path.read_text(), stage)
                if len(uniforms) > 4 or len(samplers) > 4:
                    raise ToolError(f"{path}: more than 4 uniform blocks or samplers")
                spirv, msl, dxil, reflection = tools.compile_stage(work, path.name, source, stage)
                check_msl_slots(shader_id, stage, msl, uniforms, samplers)
                check_reflection(shader_id, stage, reflection, uniforms, samplers)
                for kind, code in (("SPIR-V", spirv), ("DXIL", dxil)):
                    if len(code) % 4 != 0:
                        raise ToolError(f"{path}: {kind} of {len(code)} bytes is not made of words")
                name = identifier(shader_id, stage)
                count, words = word_array(spirv)
                lines.append(f"constexpr std::array<std::uint32_t, {count}> {name}Spirv = {words};")
                lines.append(f'constexpr const char* {name}Msl = R"msl({msl})msl";')
                count, words = word_array(dxil)
                lines.append(f"constexpr std::array<std::uint32_t, {count}> {name}Dxil = {words};")
                lines.append("")
                stages.append(stage_entry(shader_id, stage, uniforms, samplers))
            entries.append(f'SDLShaderPair{{"{shader_id}", {stages[0]}, {stages[1]}}}')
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


def first_difference(committed, generated):
    """The first line where two generations differ, for the log of a failed --verify."""
    for number, (old, new) in enumerate(zip(committed.splitlines(), generated.splitlines()), start=1):
        if old != new:
            return f"line {number}:\n  committed: {old[:160]}\n  generated: {new[:160]}"
    return f"lengths differ: {len(committed)} and {len(generated)} characters"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tools", default=os.environ.get("MNE_SHADER_TOOLS", str(DEFAULT_TOOLS)),
                        help="prefix of the tools built by build_shader_tools.sh (default: $MNE_SHADER_TOOLS or %(default)s)")
    parser.add_argument("--glslang", help="glslang executable (default: <tools>/bin/glslang)")
    parser.add_argument("--shadercross", help="SDL_shadercross executable (default: <tools>/bin/shadercross)")
    parser.add_argument("--unpinned", action="store_true", help="accept tools not built from the pins (bytes may differ)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="fail when the committed file is not generated from the current sources")
    mode.add_argument("--verify", action="store_true", help="regenerate and fail unless the committed file has the same bytes")
    args = parser.parse_args()
    relative = OUTPUT.relative_to(ROOT)
    if args.check:
        if committed_digest() != digest():
            print(f"{relative} is out of date: run scripts/viz/generate_sdl_shaders.py")
            return 1
        print(f"{relative} is up to date")
        return 0
    try:
        generated = generate(Tools(args.tools, args.glslang, args.shadercross, args.unpinned))
    except ToolError as error:
        print(f"generate_sdl_shaders.py: {error}", file=sys.stderr)
        return 1
    if args.verify:
        committed = OUTPUT.read_text() if OUTPUT.exists() else ""
        if committed != generated:
            print(f"{relative} differs from a regeneration with the pinned tools at {first_difference(committed, generated)}")
            return 1
        print(f"{relative} is reproduced bit for bit")
        return 0
    with OUTPUT.open("w", newline="\n") as output:
        output.write(generated)
    print(f"wrote {relative}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
