//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_offscreen_renderer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SDLOffscreenRenderer draws GPUFrames with the SDL3 GPU API without a window, on a device it owns.
 */

#ifndef VIZ_SDL_SDL_OFFSCREEN_RENDERER_H
#define VIZ_SDL_SDL_OFFSCREEN_RENDERER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/sdl/viz_sdl_global.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/gpu/gpu_frame.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::viz
{
class FontSource;
}

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::sdl
//=============================================================================================================

namespace mne::viz::sdl
{

//=============================================================================================================
/**
 * @brief Renders GPUFrames with the SDL3 GPU API (Metal, Direct3D 12, Vulkan) into an image, without a window.
 *
 * It creates its own GPU device and keeps the target of the last frame, so a frame with damage draws only its damage,
 * like in an SDLHost window. render() submits the frame and waits for the device; download() reads the target back.
 * Benchmarks and tests use it to compare the GPU with the software renderer; SDL stays inside mne_viz_sdl.
 *
 * @snippet ex_viz_workbench/main.cpp sdl_offscreen_renderer_usage
 *
 * @since 3.0.0
 */
class VIZSDLSHARED_EXPORT SDLOffscreenRenderer
{
public:
    //=========================================================================================================
    /**
     * Initialises SDL's video subsystem and creates a GPU device for the precompiled shaders. Check is_available().
     *
     * @param[in] driver    The SDL GPU driver, one of gpu_drivers(), e.g. "metal", "direct3d12" or "vulkan"; empty
     *                      for SDL's choice (Metal on macOS, Direct3D 12 before Vulkan on Windows).
     *
     * @since 3.0.0
     */
    explicit SDLOffscreenRenderer(const std::string& driver = {});

    //=========================================================================================================
    /**
     * Releases the device and the targets.
     *
     * @since 3.0.0
     */
    ~SDLOffscreenRenderer();

    SDLOffscreenRenderer(const SDLOffscreenRenderer&) = delete;
    SDLOffscreenRenderer& operator=(const SDLOffscreenRenderer&) = delete;

    //=========================================================================================================
    /**
     * @return The SDL GPU drivers of this build that take one of the precompiled shader formats (SPIR-V, MSL, DXIL)
     *         and are usable on this machine, in SDL's order of preference, e.g. {"metal"} or {"direct3d12", "vulkan"}.
     *
     * @since 3.0.0
     */
    static std::vector<std::string> gpu_drivers();

    //=========================================================================================================
    /**
     * @return Whether a GPU device could be created.
     *
     * @since 3.0.0
     */
    bool is_available() const;

    //=========================================================================================================
    /**
     * @return SDL's message when no device could be created, else empty.
     *
     * @since 3.0.0
     */
    const std::string& error() const;

    //=========================================================================================================
    /**
     * @return Names of the driver and shader format in use, e.g. "metal/msl", "direct3d12/dxil" or "vulkan/spirv";
     *         empty without a device.
     *
     * @since 3.0.0
     */
    std::string backend_name() const;

    //=========================================================================================================
    /**
     * @param[in] pixel_width           Width of the target in pixels.
     * @param[in] pixel_height          Height of the target in pixels.
     * @param[in] device_pixel_ratio    Pixels per logical unit.
     *
     * @return The target a producer builds its frame for, with the clip-space correction of the SDL GPU API.
     *
     * @since 3.0.0
     */
    static GPUFrameTarget frame_target(int pixel_width, int pixel_height, double device_pixel_ratio);

    //=========================================================================================================
    /**
     * @param[in] frame         A frame.
     * @param[in] resources     The resources it refers to.
     *
     * @return The shader ids of its pipelines that have no precompiled shader; their draws are skipped.
     *
     * @since 3.0.0
     */
    static std::vector<std::string> missing_shaders(const GPUFrame& frame, const GPUResources& resources);

    //=========================================================================================================
    /**
     * Sets the fonts the text of figure textures is rasterized with.
     *
     * @param[in] fonts     The fonts; nullptr for the bitmap font.
     *
     * @since 3.0.0
     */
    void set_fonts(std::shared_ptr<const FontSource> fonts);

    //=========================================================================================================
    /**
     * Draws a frame, submits it and waits until the device finished: only its damage when the target holds the last
     * frame of the same size, else everything.
     *
     * @param[in] frame         Passes and draws.
     * @param[in] resources     Buffers, textures and pipelines the frame refers to.
     *
     * @return Whether the frame was drawn; false without a device or when a target could not be made.
     *
     * @since 3.0.0
     */
    bool render(const GPUFrame& frame, const GPUResources& resources);

    //=========================================================================================================
    /**
     * @return The rectangles the last render() drew; empty when nothing changed.
     *
     * @since 3.0.0
     */
    const std::vector<GPURect>& redrawn() const;

    //=========================================================================================================
    /**
     * Reads the target back.
     *
     * @return The target as RGBA pixels, not premultiplied; empty before the first render().
     *
     * @since 3.0.0
     */
    Image download();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne::viz::sdl

#endif // VIZ_SDL_SDL_OFFSCREEN_RENDERER_H
