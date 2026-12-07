#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Checks that the precompiled SDL GPU shaders come from the current GLSL sources.
"""Tests for ``scripts/viz/generate_sdl_shaders.py``.

The committed ``sdl_gpu_shaders.inc`` records a digest of the GLSL sources and the tool pins it was compiled from; a
changed shader source or pin without a regenerated include file fails here. The rewriting of the resource bindings to
SDL's layout, the pins and the clear failure without the tools are checked without glslang or SDL_shadercross.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

_SCRIPT = Path(__file__).resolve().parents[2] / "viz" / "generate_sdl_shaders.py"
_spec = importlib.util.spec_from_file_location("generate_sdl_shaders", _SCRIPT)
generate_sdl_shaders = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(generate_sdl_shaders)


class GenerateSDLShadersTest(unittest.TestCase):
    def test_committed_shaders_are_current(self):
        self.assertEqual(generate_sdl_shaders.committed_digest(), generate_sdl_shaders.digest(),
                         "run scripts/viz/generate_sdl_shaders.py after changing a shader or a tool pin")

    def test_every_shader_has_both_stages(self):
        for shader_id in generate_sdl_shaders.SHADERS:
            for stage in ("vert", "frag"):
                self.assertTrue((generate_sdl_shaders.SHADER_DIR / f"{shader_id}.{stage}").is_file(), f"{shader_id}.{stage}")

    def test_every_shader_source_is_generated(self):
        sources = {path.stem for path in generate_sdl_shaders.SHADER_DIR.glob("*.vert")}
        self.assertEqual(sources, set(generate_sdl_shaders.SHADERS))

    def test_tools_are_pinned_to_commits(self):
        pins = generate_sdl_shaders.pins()
        self.assertEqual(set(pins), {"glslang", "SDL_shadercross", "SDL"})
        for name, pin in pins.items():
            self.assertRegex(pin["commit"], r"^[0-9a-f]{40}$", name)

    def test_missing_or_unpinned_tools_fail_clearly(self):
        generate_sdl_shaders.WORK_ROOT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=generate_sdl_shaders.WORK_ROOT) as prefix:
            with self.assertRaisesRegex(generate_sdl_shaders.ToolError, "build_shader_tools.sh"):
                generate_sdl_shaders.Tools(prefix)
            bin_dir = Path(prefix) / "bin"
            bin_dir.mkdir()
            for tool in ("glslang", "shadercross"):
                (bin_dir / tool).write_text("")
            with self.assertRaisesRegex(generate_sdl_shaders.ToolError, "not found: build the pinned tools"):
                generate_sdl_shaders.Tools(prefix)
            other = json.loads(generate_sdl_shaders.LOCK.read_text())
            other["glslang"]["commit"] = "0" * 40
            (Path(prefix) / "shader_tools.json").write_text(json.dumps(other))
            with self.assertRaisesRegex(generate_sdl_shaders.ToolError, "other pins"):
                generate_sdl_shaders.Tools(prefix)
            (Path(prefix) / "shader_tools.json").write_text(generate_sdl_shaders.LOCK.read_text())
            self.assertTrue(generate_sdl_shaders.Tools(prefix).glslang.endswith("glslang"))

    def test_bindings_get_sdl_sets_and_slots(self):
        source = ("layout(binding = 2) uniform sampler2D depthTex;\n"
                  "layout(std140, binding = 0) uniform UniformBlock { mat4 mvp; };\n"
                  "layout(binding = 1) uniform sampler2D videoTex;\n")
        vertex, uniforms, samplers = generate_sdl_shaders.rewrite(source, "vert")
        self.assertEqual(uniforms, [0])
        self.assertEqual(samplers, [1, 2])
        self.assertIn("layout(set = 0, binding = 1) uniform sampler2D depthTex", vertex)
        self.assertIn("layout(set = 0, binding = 0) uniform sampler2D videoTex", vertex)
        self.assertIn("layout(std140, set = 1, binding = 0) uniform UniformBlock", vertex)
        fragment, _, _ = generate_sdl_shaders.rewrite(source, "frag")
        self.assertIn("layout(set = 2, binding = 1) uniform sampler2D depthTex", fragment)
        self.assertIn("layout(std140, set = 3, binding = 0) uniform UniformBlock", fragment)


if __name__ == "__main__":
    unittest.main()
