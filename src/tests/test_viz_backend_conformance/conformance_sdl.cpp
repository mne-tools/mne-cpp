//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     conformance_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The SDL GPU renderers of the conformance test: SDLOffscreenRenderer on every usable SDL GPU driver
 *           (Metal, Direct3D 12, Vulkan).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "conformance_renderers.h"
#include <mne/viz/backends/sdl/renderer/sdl_offscreen_renderer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================

std::vector<ConformanceRenderer> sdl_renderers(std::vector<std::string>& skipped)
{
    using mne::viz::sdl::SDLOffscreenRenderer;
    std::vector<ConformanceRenderer> renderers;
    const std::vector<std::string> drivers = SDLOffscreenRenderer::gpu_drivers();
    if (drivers.empty()) {
        skipped.emplace_back("sdl: no SDL GPU driver usable here");
    }
    for (const std::string& driver : drivers) {
        // A renderer keeps its GPU objects by the handles of one producer: each scene gets a new one
        auto renderer = std::make_shared<std::unique_ptr<SDLOffscreenRenderer>>(std::make_unique<SDLOffscreenRenderer>(driver));
        if (!(*renderer)->is_available()) {
            skipped.push_back("sdl " + driver + ": " + (*renderer)->error());
            continue;
        }
        auto fonts = std::make_shared<std::shared_ptr<const mne::viz::FontSource>>();
        ConformanceRenderer entry;
        entry.name = "sdl " + (*renderer)->backend_name();
        entry.backend = "sdl";
        entry.target = [](int width, int height, double ratio) {
            return SDLOffscreenRenderer::frame_target(width, height, ratio);
        };
        entry.render = [renderer](const mne::viz::GPUFrame& frame, const mne::viz::GPUResources& resources) {
            return (*renderer)->render(frame, resources) ? (*renderer)->download() : mne::viz::Image{};
        };
        // render() submits and waits for the fence of the frame
        entry.draw = [renderer](const mne::viz::GPUFrame& frame, const mne::viz::GPUResources& resources) {
            return (*renderer)->render(frame, resources);
        };
        entry.set_fonts = [renderer, fonts](std::shared_ptr<const mne::viz::FontSource> source) {
            *fonts = source;
            (*renderer)->set_fonts(std::move(source));
        };
        entry.missing_shaders = [](const mne::viz::GPUFrame& frame, const mne::viz::GPUResources& resources) {
            return SDLOffscreenRenderer::missing_shaders(frame, resources);
        };
        entry.reset = [renderer, driver, fonts]() {
            renderer->reset();
            *renderer = std::make_unique<SDLOffscreenRenderer>(driver);
            (*renderer)->set_fonts(*fonts);
        };
        renderers.push_back(std::move(entry));
    }
    return renderers;
}
