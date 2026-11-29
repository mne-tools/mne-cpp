//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_snapshot.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    BrainSnapshot class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_snapshot.h"
#include "brainsurface.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void BrainSnapshot::set_surface(const std::string& key, std::shared_ptr<BrainSurface> surface)
{
    if (surface) {
        m_surfaces[key] = std::move(surface);
    } else {
        m_surfaces.erase(key);
    }
}

//=============================================================================================================

void BrainSnapshot::set_camera(const Eigen::Vector3f& center, float size)
{
    m_center = center;
    m_size = size;
}

//=============================================================================================================

void BrainSnapshot::fit_camera()
{
    m_center.reset();
}

//=============================================================================================================

OrbitCamera BrainSnapshot::camera() const
{
    OrbitCamera camera;
    if (m_center) {
        camera.set_scene_center(*m_center);
        camera.set_scene_size(m_size);
        return camera;
    }
    // The surfaces the view draws: brain surfaces of its surface type and the other surfaces it shows
    Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
    Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
    bool found = false;
    for (const auto& [key, surface] : m_surfaces) {
        const bool shown = surface && surface->isVisible() && surface->vertexCount() > 0 && m_view.shouldRenderSurface(key) &&
            (!SubView::isBrainSurfaceKey(key) || m_view.matchesSurfaceType(key));
        if (shown) {
            Eigen::Vector3f surfaceLow;
            Eigen::Vector3f surfaceHigh;
            surface->boundingBox(surfaceLow, surfaceHigh);
            low = low.cwiseMin(surfaceLow);
            high = high.cwiseMax(surfaceHigh);
            found = true;
        }
    }
    camera.set_scene_center(found ? Eigen::Vector3f((low + high) * 0.5f) : Eigen::Vector3f::Zero());
    camera.set_scene_size(found ? (high - low).maxCoeff() : 0.3f);
    return camera;
}

//=============================================================================================================

Image BrainSnapshot::render(int width, int height, double scale)
{
    const double pixelRatio = scale > 0.0 ? scale : 1.0;
    GpuFrameTarget target;
    target.pixel_width = std::max(1, static_cast<int>(std::lround(std::max(width, 1) * pixelRatio)));
    target.pixel_height = std::max(1, static_cast<int>(std::lround(std::max(height, 1) * pixelRatio)));
    target.device_pixel_ratio = pixelRatio;

    BrainScene scene = m_scene;
    scene.surfaces = &m_surfaces;
    const float aspect = static_cast<float>(target.pixel_width) / static_cast<float>(target.pixel_height);
    const std::array<BrainScenePane, 1> panes = {
        BrainScenePane{GpuRect{0, 0, target.pixel_width, target.pixel_height}, camera().pane_view(m_view, aspect), &m_view}};

    m_composer.begin(target, m_background);
    m_composer.draw(scene, panes);
    const GpuFrame frame = m_composer.finish();
    return m_renderer.render(frame, m_composer.resources());
}
