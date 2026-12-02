//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_view_sdl.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq view in an SDL3 window (viz_sdl), without Qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_view.h"

#include <mne/viz/backends/sdl/sdl_host.h>
#include <mne/viz/figures/font_text_metrics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdio>
#include <print>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int runAcqView(int& /*argc*/, char** /*argv*/, AcquisitionDevice& device, double window, double duration, const std::string& screenshot)
{
    AcqView view(device, window);
    if (const std::string error = view.open(); !error.empty()) {
        std::print(stderr, "mne_acq: {}\n", error);
        return 2;
    }
    sdl::SDLHost::Options options;
    options.title = view.title();
    options.width = 1200;
    options.height = 700;
    sdl::SDLHost host(options);
    if (!host.is_open()) {
        std::print(stderr, "mne_acq: cannot open the window: {}\n", host.error());
        return 2;
    }
    // The layouts measure the text with the fonts the host draws it with
    const FontTextMetrics metrics(options.fonts);
    view.browser().set_text_metrics(&metrics);

    if (const std::string error = view.start(); !error.empty()) {
        std::print(stderr, "mne_acq: {}\n", error);
        return 2;
    }
    const auto startTime = std::chrono::steady_clock::now();
    host.run(view.browser(), [&](std::int64_t /*now*/) {
        view.poll();
        const bool timeUp = duration > 0.0 && std::chrono::steady_clock::now() - startTime >= std::chrono::duration<double>(duration);
        if (view.ended() || timeUp) {
            host.close();
        }
    });
    // A run that ends before its first frame has not sized the window yet
    const RenderSurfaceSize& size = host.size();
    const int width = size.width > 0 ? size.width : options.width;
    const int height = size.height > 0 ? size.height : options.height;
    const bool shotSaved = screenshot.empty() || view.save_screenshot(screenshot, width, height);
    device.close();

    if (!shotSaved) {
        std::print(stderr, "mne_acq: cannot write {}\n", screenshot);
        return 2;
    }
    std::print("Showed {} samples\n", view.samples());
    return 0;
}
