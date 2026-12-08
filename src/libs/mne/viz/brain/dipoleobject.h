//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dipoleobject.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Instanced-arrow renderable for fitted equivalent current dipoles.
 *
 * DipoleObject converts an @ref mne::Dipole into a single
 * arrow mesh (cone + shaft) plus a per-dipole @c DipoleObject::InstanceData
 * stream that carries the 4x4 model matrix (translation + dipole
 * orientation), the RGBA colour (given per dipole, else the fixed palette of
 * @ref mne::viz::DipoleObject::paletteColor "paletteColor" by dipole index, so
 * that a figure is the same on every run) and a selected flag.
 *
 * All dipoles draw with one @c drawIndexed call regardless of how
 * many were fitted; selection toggles only flip the @c isSelected
 * float in the instance buffer, so the renderer never rebuilds
 * geometry on interaction. Ray-picking is supported directly on the
 * instance data for tooltip / click selection.
 */

#ifndef VIZ_DIPOLEOBJECT_H
#define VIZ_DIPOLEOBJECT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "rendertypes.h"
#include <mne/viz/figures/style.h>
#include <mne/inv/dipole_fit/dipole.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <memory>
#include <vector>

namespace mne::viz
{

//=============================================================================================================
/**
 * Renderable dipole object that builds instanced arrow geometry from an Dipole
 * and provides its CPU streams for instanced rendering.
 *
 * @brief Renderable dipole arrow set with instanced GPU rendering.
 *
 * @snippet ex_brain_scene/main.cpp dipole_object_usage
 */
class VIZSHARED_EXPORT DipoleObject
{
public:
    DipoleObject();
    ~DipoleObject();

    //=========================================================================================================
    /**
     * Builds one arrow per dipole: at its position, along its moment, sized by its moment relative to the
     * largest one.
     *
     * @param[in] ecdSet   The dipoles.
     * @param[in] colors   The colour of each dipole; empty, or not one per dipole, for paletteColor() by index.
     */
    void load(const mne::Dipole& ecdSet, const std::vector<Color>& colors = {});

    //=========================================================================================================
    /**
     * The colour of a dipole without a colour of its own: a fixed palette (the ten colours of matplotlib's
     * "tab10"), repeated, so that the same dipoles look the same on every run.
     *
     * @param[in] index   Index of the dipole.
     *
     * @return Its colour.
     *
     * @since 3.0.0
     */
    static Color paletteColor(std::size_t index);

    //=========================================================================================================
    /**
     * @param[in] index   Index of a loaded dipole.
     *
     * @return Its colour as drawn; black for an index out of range.
     *
     * @since 3.0.0
     */
    Color color(int index) const;

    // Place all loaded dipoles with this transform (replaces any previous one)
    void applyTransform(const Eigen::Matrix4f& trans);

    /** @return CPU streams of the arrow shape and of one instance per dipole. */
    InstancedStreams streams() const;

    /** @return Identity of this object in the renderer's GPU cache. */
    const RenderKey& renderKey() const
    {
        return m_renderKey;
    }

    int indexCount() const
    {
        return m_indexCount;
    }
    int instanceCount() const
    {
        return m_instanceCount;
    }

    bool isVisible() const
    {
        return m_visible;
    }
    void setVisible(bool visible)
    {
        m_visible = visible;
    }

    //=========================================================================================================
    /**
     * Axis-aligned bounds of the (transformed) dipole positions.
     *
     * @param[out] min   Minimum corner.
     * @param[out] max   Maximum corner.
     * @return False if no dipoles are loaded.
     */
    bool boundingBox(Eigen::Vector3f& min, Eigen::Vector3f& max) const;

    void setSelected(int index, bool selected);

    //=========================================================================================================
    /**
     * Test ray intersection with dipoles.
     * 
     * @param[in] rayOrigin  Ray origin in world space.
     * @param[in] rayDir     Ray direction (normalized).
     * @param[out] dist      Distance to intersection.
     * @return Index of intersected dipole, or -1 if none.
     */
    int intersect(const Eigen::Vector3f& rayOrigin, const Eigen::Vector3f& rayDir, float& dist) const;

private:
    void createGeometry();

    RenderKey m_renderKey;

    int m_indexCount = 0;
    int m_instanceCount = 0;
    bool m_visible = true;

    /**
     * @brief Interleaved vertex attributes for a single dipole arrow mesh.
     */
    struct VertexData
    {
        float x, y, z;
        float nx, ny, nz;
    };

    /**
     * @brief Per-instance transform and color for GPU-instanced dipole rendering.
     */
    // Instance data: Model Matrix (4x4) + Color (vec4)
    struct InstanceData
    {
        float model[16];
        float color[4];
        float isSelected; // 1.0 = selected, 0.0 = not
    };

    std::vector<std::byte> m_vertexData;
    std::vector<std::byte> m_indexData;
    std::vector<std::byte> m_instanceData;
    std::vector<Eigen::Matrix4f> m_loadedModels; /**< Instance model matrices as loaded, before applyTransform(). */

    std::uint64_t m_geometryGeneration = 0;
    std::uint64_t m_instanceGeneration = 0;
};

} // namespace mne::viz

#endif // VIZ_DIPOLEOBJECT_H
