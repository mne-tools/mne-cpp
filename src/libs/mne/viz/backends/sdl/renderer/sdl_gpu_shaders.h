//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_gpu_shaders.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The precompiled shaders of SDLGPURenderer (SPIR-V, MSL, DXIL) by shader id; internal to mne_viz_sdl.
 *
 * The data come from sdl_gpu_shaders.inc, generated without Qt by scripts/viz/generate_sdl_shaders.py from the GLSL
 * of mne_viz (viz/gpu/shaders) with glslang and SDL_shadercross. Not installed; the white-box tests compare the
 * resources of these shaders with those of the QRhi backend.
 */

#ifndef VIZ_SDL_SDL_GPU_SHADERS_H
#define VIZ_SDL_SDL_GPU_SHADERS_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl::detail
//=============================================================================================================

namespace mne::viz::sdl::detail
{

/**
 * @brief One stage of a precompiled shader: SPIR-V words, MSL source, DXIL words and the binding of each slot.
 *
 * SDL numbers the uniform blocks and samplers of a stage from 0; uniforms[slot] and samplers[slot] are the binding
 * numbers the GLSL source (and GPUDraw) gives them.
 *
 * @since 3.0.0
 */
struct SDLShaderStage
{
    const std::uint32_t* spirv = nullptr; /**< SPIR-V 1.0 for Vulkan. */
    std::size_t spirv_words = 0;          /**< Words of spirv. */
    const char* msl = nullptr;            /**< Metal Shading Language 1.2 source; entry point main0. */
    const std::uint32_t* dxil = nullptr;  /**< DXIL container for Direct3D 12. */
    std::size_t dxil_words = 0;           /**< Words of dxil. */
    std::array<int, 4> uniforms{};        /**< Source binding of each uniform slot. */
    int uniform_count = 0;                /**< Uniform blocks of the stage. */
    std::array<int, 4> samplers{};        /**< Source binding of each sampler slot. */
    int sampler_count = 0;                /**< Samplers of the stage. */
};

/**
 * @brief A precompiled shader pair by its id.
 *
 * @since 3.0.0
 */
struct SDLShaderPair
{
    const char* id = nullptr; /**< Shader id of GPUPipeline::shader. */
    SDLShaderStage vertex;    /**< Vertex stage. */
    SDLShaderStage fragment;  /**< Fragment stage. */
};

#include "sdl_gpu_shaders.inc"

/**
 * @param[in] id    A shader id.
 *
 * @return The precompiled shader pair, or nullptr if there is none.
 *
 * @since 3.0.0
 */
inline const SDLShaderPair* find_shader(std::string_view id)
{
    const auto* found = std::ranges::find_if(kSDLShaders, [id](const SDLShaderPair& pair) {
        return id == pair.id;
    });
    return found != kSDLShaders.end() ? found : nullptr;
}

} // namespace mne::viz::sdl::detail

#endif // VIZ_SDL_SDL_GPU_SHADERS_H
