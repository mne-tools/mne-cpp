//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_gpu_renderer.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SDLGPURenderer executes a GPUFrame with the SDL3 GPU API (Metal, Direct3D 12, Vulkan), drawing only its damage;
 *           internal to mne_viz_sdl.
 *
 * The GPUFrame renderer of the SDL backend, as each backend of mne_viz has one: buffers, textures and pipelines of a
 * GPUResources store become SDL GPU objects that are uploaded again when their revision changes; figure textures
 * are rasterized by mne_viz on the CPU (the text atlases of the views), meshes are drawn with depth. The shaders are
 * the GLSL of mne_viz (viz/gpu/shaders), precompiled to SPIR-V (Vulkan), MSL (Metal) and DXIL (Direct3D 12)
 * by scripts/viz/generate_sdl_shaders.py with glslang and SDL_shadercross.
 */

#ifndef VIZ_SDL_SDL_GPU_RENDERER_H
#define VIZ_SDL_SDL_GPU_RENDERER_H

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

struct SDL_GPUDevice;
struct SDL_GPUCommandBuffer;
struct SDL_GPUTexture;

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
 * @brief Renders GPUFrames with the SDL3 GPU API into a target it keeps, so a frame draws only its damage.
 *
 * The renderer owns an RGBA color target and a depth target of the frame's size. A frame with damage
 * (GPUFrame::damage) is drawn only inside the damaged rectangles: they are filled with the clear colour of each
 * pass that clears and every draw is scissored to them; the rest keeps the last frame. present() copies the target
 * into a window's swapchain texture, download() reads it back, e.g. for tests.
 *
 * Internal to mne_viz_sdl (the header is not installed): it records into SDL command buffers of SDLHost's windows
 * and of SDLOffscreenRenderer, which consumers use instead.
 *
 * @since 3.0.0
 */
class SDLGPURenderer
{
public:
    //=========================================================================================================
    /**
     * @return The shader formats the precompiled shaders come in (SPIR-V, MSL and DXIL), for SDL_CreateGPUDevice().
     *
     * @since 3.0.0
     */
    static unsigned int shader_formats();

    //=========================================================================================================
    /**
     * Prepares rendering on a device.
     *
     * @param[in] device    An SDL GPU device created with shader_formats(); it outlives the renderer.
     *
     * @since 3.0.0
     */
    explicit SDLGPURenderer(SDL_GPUDevice* device);

    //=========================================================================================================
    /**
     * Releases the GPU objects; the device must be idle or its last command buffer submitted.
     *
     * @since 3.0.0
     */
    ~SDLGPURenderer();

    SDLGPURenderer(const SDLGPURenderer&) = delete;
    SDLGPURenderer& operator=(const SDLGPURenderer&) = delete;

    //=========================================================================================================
    /**
     * @param[in] pixel_width           Width of the target in pixels.
     * @param[in] pixel_height          Height of the target in pixels.
     * @param[in] device_pixel_ratio    Pixels per logical unit.
     *
     * @return The target a producer builds its frame for, with the clip-space correction of the SDL GPU API
     *         (depth from 0 to 1).
     *
     * @since 3.0.0
     */
    static GPUFrameTarget frame_target(int pixel_width, int pixel_height, double device_pixel_ratio);

    //=========================================================================================================
    /**
     * Sets the fonts figure textures draw their text with.
     *
     * @param[in] fonts     Fonts, e.g. FontLibrary::shared(); nullptr for the bitmap font.
     *
     * @since 3.0.0
     */
    void set_fonts(std::shared_ptr<const FontSource> fonts);

    //=========================================================================================================
    /**
     * Records the uploads and draws of a frame into a command buffer: only the damage of the frame when the target
     * holds the last frame of the same size, else everything.
     *
     * @param[in] command_buffer    Command buffer of the renderer's device, outside of any pass.
     * @param[in] frame             Passes and draws.
     * @param[in] resources         Buffers, textures and pipelines the frame refers to.
     *
     * @return Whether the frame could be recorded; false if a target could not be made.
     *
     * @since 3.0.0
     */
    bool render(SDL_GPUCommandBuffer* command_buffer, const GPUFrame& frame, const GPUResources& resources);

    //=========================================================================================================
    /**
     * @return The rectangles the last render() drew; empty when nothing changed.
     *
     * @since 3.0.0
     */
    const std::vector<GPURect>& redrawn() const;

    //=========================================================================================================
    /**
     * Copies the target into a texture, e.g. a window's swapchain texture, scaled to its size.
     *
     * @param[in] command_buffer    Command buffer of the renderer's device, outside of any pass.
     * @param[in] texture           The destination; nullptr does nothing.
     * @param[in] width             Its width in pixels.
     * @param[in] height            Its height in pixels.
     *
     * @since 3.0.0
     */
    void present(SDL_GPUCommandBuffer* command_buffer, SDL_GPUTexture* texture, int width, int height);

    //=========================================================================================================
    /**
     * Reads the target back, e.g. for tests: submits a copy of it and waits for the device.
     *
     * @return The target as RGBA pixels, not premultiplied; empty before the first render().
     *
     * @since 3.0.0
     */
    Image download();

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
     * @return Names of the driver and shader format in use, e.g. "metal/msl", "direct3d12/dxil" or "vulkan/spirv".
     *
     * @since 3.0.0
     */
    std::string backend_name() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace mne::viz::sdl

#endif // VIZ_SDL_SDL_GPU_RENDERER_H
