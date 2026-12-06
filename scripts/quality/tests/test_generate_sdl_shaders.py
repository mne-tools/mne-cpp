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

The committed ``sdl_gpu_shaders.inc`` records a digest of the GLSL sources it was compiled from; a changed shader
source without a regenerated include file fails here. The rewriting of the resource bindings to SDL's layout is
checked on a source of its own, without qsb.

Run with::

    python3 -m unittest discover -s scripts/quality/tests -v
"""

from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

_SCRIPT = Path(__file__).resolve().parents[2] / "viz" / "generate_sdl_shaders.py"
_spec = importlib.util.spec_from_file_location("generate_sdl_shaders", _SCRIPT)
generate_sdl_shaders = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(generate_sdl_shaders)


class GenerateSDLShadersTest(unittest.TestCase):
    def test_committed_shaders_are_current(self):
        self.assertEqual(generate_sdl_shaders.committed_digest(), generate_sdl_shaders.digest(),
                         "run scripts/viz/generate_sdl_shaders.py --qsb <Qt>/bin/qsb after changing a shader")

    def test_every_shader_has_both_stages(self):
        for shader_id, directory in generate_sdl_shaders.SHADERS.items():
            for stage in ("vert", "frag"):
                self.assertTrue((directory / f"{shader_id}.{stage}").is_file(), f"{shader_id}.{stage}")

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
