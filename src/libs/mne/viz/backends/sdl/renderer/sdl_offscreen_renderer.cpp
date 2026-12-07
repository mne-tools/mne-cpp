//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sdl_offscreen_renderer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of SDLOffscreenRenderer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sdl_offscreen_renderer.h"

#include "sdl_gpu_renderer.h"

#include <SDL3/SDL.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::sdl;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The SDL objects: the video subsystem, the device and the renderer that draws on it. */
struct SDLOffscreenRenderer::Impl
{
    bool video = false;
    SDL_GPUDevice* device = nullptr;
    std::unique_ptr<SDLGPURenderer> renderer;
    std::string error;
    std::vector<GPURect> none;
};

//=============================================================================================================

SDLOffscreenRenderer::SDLOffscreenRenderer(const std::string& driver)
: m_impl(std::make_unique<Impl>())
{
    Impl& d = *m_impl;
    d.video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    if (!d.video) {
        d.error = SDL_GetError();
        return;
    }
    d.device = SDL_CreateGPUDevice(SDLGPURenderer::shader_formats(), false, driver.empty() ? nullptr : driver.c_str());
    if (!d.device) {
        d.error = SDL_GetError();
        return;
    }
    d.renderer = std::make_unique<SDLGPURenderer>(d.device);
}

//=============================================================================================================

SDLOffscreenRenderer::~SDLOffscreenRenderer()
{
    Impl& d = *m_impl;
    d.renderer.reset();
    if (d.device) {
        SDL_DestroyGPUDevice(d.device);
    }
    if (d.video) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

//=============================================================================================================

std::vector<std::string> SDLOffscreenRenderer::gpu_drivers()
{
    std::vector<std::string> drivers;
    // Whether a driver is usable is asked of its library, which needs the video subsystem
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return drivers;
    }
    const int count = SDL_GetNumGPUDrivers();
    drivers.reserve(static_cast<std::size_t>(std::max(count, 0)));
    for (int i = 0; i < count; ++i) {
        const char* name = SDL_GetGPUDriver(i);
        if (name && SDL_GPUSupportsShaderFormats(SDLGPURenderer::shader_formats(), name)) {
            drivers.emplace_back(name);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return drivers;
}

//=============================================================================================================

bool SDLOffscreenRenderer::is_available() const
{
    return m_impl->renderer != nullptr;
}

//=============================================================================================================

const std::string& SDLOffscreenRenderer::error() const
{
    return m_impl->error;
}

//=============================================================================================================

std::string SDLOffscreenRenderer::backend_name() const
{
    return m_impl->renderer ? m_impl->renderer->backend_name() : std::string();
}

//=============================================================================================================

GPUFrameTarget SDLOffscreenRenderer::frame_target(int pixel_width, int pixel_height, double device_pixel_ratio)
{
    return SDLGPURenderer::frame_target(pixel_width, pixel_height, device_pixel_ratio);
}

//=============================================================================================================

std::vector<std::string> SDLOffscreenRenderer::missing_shaders(const GPUFrame& frame, const GPUResources& resources)
{
    return SDLGPURenderer::missing_shaders(frame, resources);
}

//=============================================================================================================

void SDLOffscreenRenderer::set_fonts(std::shared_ptr<const FontSource> fonts)
{
    if (m_impl->renderer) {
        m_impl->renderer->set_fonts(std::move(fonts));
    }
}

//=============================================================================================================

bool SDLOffscreenRenderer::render(const GPUFrame& frame, const GPUResources& resources)
{
    Impl& d = *m_impl;
    if (!d.renderer) {
        return false;
    }
    SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(d.device);
    if (!commands) {
        d.error = SDL_GetError();
        return false;
    }
    const bool recorded = d.renderer->render(commands, frame, resources);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    const bool done = fence != nullptr && SDL_WaitForGPUFences(d.device, true, &fence, 1);
    if (fence) {
        SDL_ReleaseGPUFence(d.device, fence);
    }
    return recorded && done;
}

//=============================================================================================================

const std::vector<GPURect>& SDLOffscreenRenderer::redrawn() const
{
    return m_impl->renderer ? m_impl->renderer->redrawn() : m_impl->none;
}

//=============================================================================================================

Image SDLOffscreenRenderer::download()
{
    return m_impl->renderer ? m_impl->renderer->download() : Image{};
}
