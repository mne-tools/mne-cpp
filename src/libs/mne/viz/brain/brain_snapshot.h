//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_snapshot.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    BrainSnapshot class declaration: renders a 3-D brain scene into an image on the CPU, without a
 *           toolkit, window system or GPU.
 */

#ifndef VIZ_BRAIN_SNAPSHOT_H
#define VIZ_BRAIN_SNAPSHOT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainframecomposer.h"
#include "viewstate.h"
#include <mne/viz/viz_global.h>
#include <mne/viz/gpu/software_renderer.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <optional>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class BrainSurface;

//=============================================================================================================
/**
 * @brief Renders a 3-D brain scene into an image on the CPU: the headless counterpart of the brain view.
 *
 * The scene is what the brain view draws: surfaces under the keys of the brain view ("lh_pial", "rh_inflated",
 * "bem_head", "sens_meg_...", "sens_eeg_...", "dig_...", "srcsp_..."), source estimate colours on them, dipoles,
 * intracranial electrodes, a connectivity network and MRI slices. A SubView chooses, as for a pane of the brain
 * view, the brain surface type, the shaders, the overlay mode, what is visible and the camera preset, rotation
 * and zoom. Frames are composed by BrainFrameComposer and executed by SoftwareRenderer, so the image is the same
 * on every platform and needs neither Qt, a window system nor a GPU, e.g. for the figures of examples
 * (FigureWriter), documentation and tests.
 *
 * By default the camera looks at the centre of the bounding box of the surfaces the view shows, from a distance
 * set by its largest extent, as the brain view does; set_camera() fixes centre and extent instead.
 *
 * @snippet ex_viz_figures/main.cpp brain_snapshot_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT BrainSnapshot
{
public:
    /** Surfaces by key, as in the brain view. @since 3.0.0 */
    using SurfaceMap = std::map<std::string, std::shared_ptr<BrainSurface>>;

    //=========================================================================================================
    /**
     * Adds, replaces or (with nullptr) removes a surface.
     *
     * @param[in] key       Key as in the brain view, e.g. "lh_pial", "bem_head" or "sens_meg_grad_0"; its prefix
     *                      decides how the surface is drawn and which visibility flag of view() applies.
     * @param[in] surface   The surface, e.g. one of MeshFactory or read with BrainSurface::fromSurface().
     *
     * @since 3.0.0
     */
    void set_surface(const std::string& key, std::shared_ptr<BrainSurface> surface);

    /** @return The surfaces by key, to add, change or remove surfaces. @since 3.0.0 */
    SurfaceMap& surfaces()
    {
        return m_surfaces;
    }

    /** @return The surfaces by key. @since 3.0.0 */
    const SurfaceMap& surfaces() const
    {
        return m_surfaces;
    }

    //=========================================================================================================
    /**
     * The other content of the scene: dipoles, electrodes, the network, the head path, MRI slices, the video
     * layer, field map keys and whether surfaces are lit. Its @c surfaces member is ignored; render() uses
     * surfaces(). The objects and images it points to must outlive render().
     *
     * @return The scene, to change.
     *
     * @since 3.0.0
     */
    BrainScene& scene()
    {
        return m_scene;
    }

    /** @return The other content of the scene, see scene(). @since 3.0.0 */
    const BrainScene& scene() const
    {
        return m_scene;
    }

    //=========================================================================================================
    /**
     * What the image shows and from where, as a pane of the brain view: surface type (e.g. "pial" or
     * "inflated"), brain and BEM shaders, overlay mode (ModeSourceEstimate shows source estimate colours),
     * visibility profile, camera preset, rotation, zoom and pan.
     *
     * @return The view, to change.
     *
     * @since 3.0.0
     */
    SubView& view()
    {
        return m_view;
    }

    /** @return The view, see view(). @since 3.0.0 */
    const SubView& view() const
    {
        return m_view;
    }

    //=========================================================================================================
    /**
     * Sets the colour around the scene.
     *
     * @param[in] color   Background; black by default, as in the brain view.
     *
     * @since 3.0.0
     */
    void set_background(Color color)
    {
        m_background = color;
    }

    /** @return The colour around the scene. @since 3.0.0 */
    Color background() const
    {
        return m_background;
    }

    //=========================================================================================================
    /**
     * Fixes the point the camera looks at and the extent of the scene, which sets the camera distance.
     *
     * @param[in] center   Point looked at, in scene coordinates (metres).
     * @param[in] size     Extent of the scene; sizes of 0.01 and below count as 0.3, as in OrbitCamera.
     *
     * @since 3.0.0
     */
    void set_camera(const Eigen::Vector3f& center, float size);

    //=========================================================================================================
    /**
     * Returns to the default camera, which fits the bounding box of the shown surfaces.
     *
     * @since 3.0.0
     */
    void fit_camera();

    //=========================================================================================================
    /**
     * @return The camera of render(): centre and extent as set by set_camera(), or else of the bounding box of
     *         the visible surfaces the view shows (the origin and 0.3 without any).
     *
     * @since 3.0.0
     */
    OrbitCamera camera() const;

    //=========================================================================================================
    /**
     * Renders the scene.
     *
     * @param[in] width    Width in logical pixels, at least 1.
     * @param[in] height   Height in logical pixels, at least 1.
     * @param[in] scale    Image pixels per logical pixel, e.g. 2 for a high-resolution image.
     *
     * @return The RGBA image of width * scale x height * scale pixels, not premultiplied.
     *
     * @since 3.0.0
     */
    Image render(int width, int height, double scale = 1.0);

private:
    SurfaceMap m_surfaces;
    BrainScene m_scene;
    SubView m_view;
    Color m_background = Color::black();
    std::optional<Eigen::Vector3f> m_center;
    float m_size = 0.3f;
    BrainFrameComposer m_composer;
    SoftwareRenderer m_renderer;
};

} // namespace mne::viz

#endif // VIZ_BRAIN_SNAPSHOT_H
