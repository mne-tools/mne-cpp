//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_render_software.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Renders FreeSurfer surfaces on the CPU with mne::viz::BrainSnapshot, without Qt, window system or GPU.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_render.h"

#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/brain/rendertypes.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string renderBrainSoftware(const std::vector<HemisphereSurface>& surfaces, const std::filesystem::path& out, int width, int height)
{
    BrainSnapshot snapshot;
    snapshot.view().surfaceType = "white";
    bool annotated = false;
    for (const HemisphereSurface& hemisphere : surfaces) {
        if (!hemisphere.surface) {
            continue;
        }
        // As the brain view builds the surfaces of its tree model
        auto surface = std::make_shared<BrainSurface>();
        surface->fromSurface(*hemisphere.surface);
        surface->setHemi(hemisphere.hemi == "lh" ? 0 : 1);
        surface->setTissueType(BrainSurface::TissueBrain);
        if (hemisphere.annotation) {
            surface->addAnnotation(*hemisphere.annotation);
            annotated = true;
        }
        snapshot.set_surface(hemisphere.hemi + "_white", std::move(surface));
    }
    if (annotated) {
        snapshot.view().overlayMode = ModeAnnotation;
    }

    const Image image = snapshot.render(width, height);
    RasterImage rgb(image.width, image.height, RGB{0, 0, 0});
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const Color c = image.pixel(x, y);
            rgb.blend_pixel(x, y, RGB{c.r, c.g, c.b}, c.a);
        }
    }
    if (const auto saved = rgb.save_png(out); !saved) {
        return "cannot write " + utf8_from_path(out) + ".";
    }
    return {};
}
