//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ApplicationWindow defaults, offscreen screenshots of a window and their PNG files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application_window.h"

#include <mne/base/raster_image.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/workbench/tile_workspace.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ApplicationWindow::~ApplicationWindow() = default;

//=============================================================================================================

Point ApplicationWindow::shell_origin() const
{
    return Point{};
}

//=============================================================================================================

bool ApplicationWindow::last_frame_unchanged() const
{
    return false;
}

//=============================================================================================================

std::optional<std::uint32_t> ApplicationWindow::command_effects(const std::string& /*command*/) const
{
    return std::nullopt;
}

//=============================================================================================================

bool ApplicationWindow::accepts_drops() const
{
    return false;
}

//=============================================================================================================

bool ApplicationWindow::drop_files(const std::vector<std::filesystem::path>& /*files*/)
{
    return false;
}

//=============================================================================================================

std::vector<std::string> ApplicationWindow::frame_kinds() const
{
    return {"unchanged", "other"};
}

//=============================================================================================================

std::string ApplicationWindow::frame_kind() const
{
    return last_frame_unchanged() ? "unchanged" : "other";
}

//=============================================================================================================

std::vector<std::string> ApplicationWindow::take_started_jobs()
{
    return {};
}

//=============================================================================================================

JSONArray ApplicationWindow::wait_for_jobs(const std::vector<std::string>& /*jobs*/, std::chrono::milliseconds /*timeout*/)
{
    return {};
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::optional<Image> mne::viz::render_window_image(RenderSurfaceClient& root, TileWorkspace& workspace, const TextMetrics& metrics, const RenderSurfaceSize& host,
                                                   const std::string& tile, int width, int height, double ratio)
{
    RenderSurfaceClient* client = &root;
    std::optional<Rect> restore;
    if (RenderSurfaceClient* undocked = tile.empty() ? nullptr : workspace.detached_view(tile)) {
        // An undocked tile as its window shows it, with its title bar; the window's next frame sizes it back
        client = undocked;
        if (width <= 0 || height <= 0) {
            width = 900;
            height = 600;
        }
    } else if (!tile.empty()) {
        const WorkbenchTile* t = workspace.tile(tile);
        if (t == nullptr || t->client == nullptr) {
            return std::nullopt;
        }
        client = t->client;
        restore = workspace.content_rect(tile);
        if (restore && (restore->width < 1.0 || restore->height < 1.0)) {
            restore.reset();
        }
        if (width <= 0 || height <= 0) {
            width = restore ? static_cast<int>(restore->width) : 800;
            height = restore ? static_cast<int>(restore->height) : 600;
        }
    } else if (width <= 0 || height <= 0) {
        width = host.width > 0 ? host.width : 1600;
        height = host.height > 0 ? host.height : 1000;
    }
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = static_cast<int>(std::lround(width * ratio));
    size.pixel_height = static_cast<int>(std::lround(height * ratio));
    size.device_pixel_ratio = ratio;
    client->set_text_metrics(&metrics);
    client->resize(size);
    GPUFrameTarget target;
    target.pixel_width = size.pixel_width;
    target.pixel_height = size.pixel_height;
    target.device_pixel_ratio = ratio;
    // A renderer per screenshot: its texture cache is keyed by the client's resource handles
    SoftwareRenderer renderer;
    renderer.set_fonts(FontLibrary::shared());
    // The frame first: a client may only know its resources once it built a frame (the order of arguments is unspecified).
    // The window twice: its first frame gives the tiles their sizes, which what the window shows of them (the readouts
    // of the context bar) follows in the second
    if (client == &root) {
        static_cast<void>(client->frame(target));
    }
    const GPUFrame frame = client->frame(target);
    Image image = renderer.render(frame, client->resources());
    // The client goes back to the size its host gave it
    const double hostRatio = host.device_pixel_ratio > 0.0 ? host.device_pixel_ratio : 1.0;
    if (restore) {
        RenderSurfaceSize back;
        back.width = static_cast<int>(restore->width);
        back.height = static_cast<int>(restore->height);
        back.pixel_width = static_cast<int>(std::lround(restore->width * hostRatio));
        back.pixel_height = static_cast<int>(std::lround(restore->height * hostRatio));
        back.device_pixel_ratio = hostRatio;
        client->resize(back);
    } else if (host.width > 0) {
        client->resize(host);
    }
    return image;
}

//=============================================================================================================

std::vector<std::uint8_t> mne::viz::png_of(const Image& image, std::string_view software)
{
    RasterImage rgb(image.width, image.height);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.set_pixel(x, y, {c.r, c.g, c.b});
        }
    }
    return rgb.encode_png({{"Software", std::string(software)}});
}
