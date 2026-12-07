//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_slice_object.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRISliceObject: one slice of an MRI volume as a textured quad in the brain scene, with the mapping of
 *           world points to voxels for picking. Replaces the Qt-only SliceObject of mne_viz_qt.
 */

#ifndef VIZ_MRI_SLICE_OBJECT_H
#define VIZ_MRI_SLICE_OBJECT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/viz/figures/display_list.h>
#include <mne/mri/mri_slicer.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class MRIVolume;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief One slice of an MRI volume in the brain scene: its grey values as an image, the four world corners of the
 * quad it is drawn on, its intensity window and opacity, and where a world point lies in the volume's voxels.
 *
 * A view draws it with the slice shader (BrainSliceLayer of BrainFrameComposer); orthogonal() cuts the three slices
 * through a point of a volume, as MNE Inspect shows them.
 *
 * @code
 * mne::MRIVolume volume;
 * volume.read("T1.mgz");
 * std::vector<MRISliceObject> slices = MRISliceObject::orthogonal(volume, Eigen::Vector3f::Zero());
 * view.setSlice(0, &slices[0]); // a BrainSceneView
 * @endcode
 *
 * @snippet ex_brain_scene/main.cpp slice_object_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT MRISliceObject
{
public:
    //=========================================================================================================
    /**
     * An empty slice: a unit quad in the x-y plane without an image.
     *
     * @since 3.0.0
     */
    MRISliceObject();

    //=========================================================================================================
    /**
     * Cuts the axial, coronal and sagittal slices of @p volume through @p crosshair.
     *
     * @param[in] volume      The volume; an invalid volume gives no slices.
     * @param[in] crosshair   The point the slices go through, in the volume's surface RAS (metres or the volume's
     *                        unit, as its vox2ras-tkr transform).
     *
     * @return The slices in the order axial, coronal, sagittal, each mapping world points to the volume's voxels.
     *
     * @since 3.0.0
     */
    static std::vector<MRISliceObject> orthogonal(const mne::MRIVolume& volume, const Eigen::Vector3f& crosshair);

    //=========================================================================================================
    /**
     * Takes a slice cut by MRISlicer: its normalised grey values become the image, its slice-to-RAS transform places
     * the quad.
     *
     * @param[in] slice   The slice image.
     *
     * @since 3.0.0
     */
    void setSliceImage(const mne::MRISliceImage& slice);

    //=========================================================================================================
    /**
     * Sets the image and places the quad by a voxel-to-world transform: the image spans the in-plane voxel axes of
     * @p orientation at voxel @p sliceIndex along the third.
     *
     * @param[in] image         Pixels; the red channel is the intensity.
     * @param[in] orientation   Plane of the slice.
     * @param[in] sliceIndex    Voxel index along the slicing axis.
     * @param[in] voxelToWorld  Voxel to world transform.
     *
     * @since 3.0.0
     */
    void setSlice(Image image, mne::SliceOrientation orientation, int sliceIndex, const Eigen::Matrix4d& voxelToWorld);

    //=========================================================================================================
    /**
     * Sets the image and places the quad by an image-to-world transform: pixel (x, y) maps to world
     * @p imageToWorld * (x, y, 0, 1).
     *
     * @param[in] image         Pixels; the red channel is the intensity.
     * @param[in] orientation   Plane of the slice.
     * @param[in] sliceIndex    Voxel index along the slicing axis.
     * @param[in] imageToWorld  Image to world transform.
     *
     * @since 3.0.0
     */
    void setSliceToWorld(Image image, mne::SliceOrientation orientation, int sliceIndex, const Eigen::Matrix4d& imageToWorld);

    //=========================================================================================================
    /**
     * Sets the transform from the volume's voxels to world, used by voxelAt(); orthogonal() sets it.
     *
     * @param[in] voxelToWorld   Voxel to world transform.
     *
     * @since 3.0.0
     */
    void setVoxelToWorld(const Eigen::Matrix4f& voxelToWorld);

    /** @return Plane of the slice. @since 3.0.0 */
    mne::SliceOrientation orientation() const
    {
        return m_orientation;
    }

    /** @return Voxel index along the slicing axis. @since 3.0.0 */
    int sliceIndex() const
    {
        return m_sliceIndex;
    }

    /** @return The pixels, RGBA. @since 3.0.0 */
    const Image& image() const
    {
        return m_image;
    }

    /** @return A number that changes with the pixels, never 0 once an image is set. @since 3.0.0 */
    std::uint64_t revision() const
    {
        return m_revision;
    }

    /** @return Whether an image is set. @since 3.0.0 */
    bool hasImage() const
    {
        return m_image.width > 0 && m_image.height > 0;
    }

    //=========================================================================================================
    /**
     * @return The transform of the unit square onto the quad: columns u edge, v edge, normal and the corner at the
     * texture origin.
     *
     * @since 3.0.0
     */
    Eigen::Matrix4f sliceToWorld() const;

    //=========================================================================================================
    /**
     * @return The four corners as a triangle strip, each position (3 floats) and texture coordinates (2 floats):
     * (0,0), (1,0), (0,1), (1,1).
     *
     * @since 3.0.0
     */
    std::array<float, 20> quad() const;

    //=========================================================================================================
    /**
     * @param[in] center   Centre of the intensity window, 0 to 1.
     * @param[in] width    Width of the intensity window, 0 to 1.
     *
     * @since 3.0.0
     */
    void setWindowLevel(float center, float width);

    /** @return Centre of the intensity window. @since 3.0.0 */
    float windowCenter() const
    {
        return m_windowCenter;
    }

    /** @return Width of the intensity window. @since 3.0.0 */
    float windowWidth() const
    {
        return m_windowWidth;
    }

    /** @param[in] opacity   Opacity, clamped to 0 to 1. @since 3.0.0 */
    void setOpacity(float opacity);

    /** @return Opacity. @since 3.0.0 */
    float opacity() const
    {
        return m_opacity;
    }

    //=========================================================================================================
    /**
     * Intersects a ray with the quad.
     *
     * @param[in] origin      Ray origin.
     * @param[in] direction   Ray direction, normalised.
     *
     * @return The distance along the ray to the hit, or nothing if the ray misses the quad or runs along it.
     *
     * @since 3.0.0
     */
    std::optional<float> intersect(const Eigen::Vector3f& origin, const Eigen::Vector3f& direction) const;

    //=========================================================================================================
    /**
     * @param[in] world   A point on (or near) the quad.
     *
     * @return Its texture coordinates, (0,0) at the first corner and (1,1) at the opposite one.
     *
     * @since 3.0.0
     */
    Eigen::Vector2f textureCoordinates(const Eigen::Vector3f& world) const;

    //=========================================================================================================
    /**
     * @param[in] world   A point on the quad.
     *
     * @return The grey value of the image pixel at it, 0 to 1, or NaN outside the image.
     *
     * @since 3.0.0
     */
    float intensityAt(const Eigen::Vector3f& world) const;

    //=========================================================================================================
    /**
     * @param[in] world   A point in world coordinates.
     *
     * @return Its continuous voxel coordinates in the volume, by the transform of setVoxelToWorld().
     *
     * @since 3.0.0
     */
    Eigen::Vector3f voxelAt(const Eigen::Vector3f& world) const;

private:
    void setCorners(const Eigen::Vector3d& c00, const Eigen::Vector3d& c10, const Eigen::Vector3d& c01, const Eigen::Vector3d& c11);

    Image m_image;
    std::uint64_t m_revision = 0;
    mne::SliceOrientation m_orientation = mne::SliceOrientation::Axial;
    int m_sliceIndex = 0;
    float m_windowCenter = 0.5f;
    float m_windowWidth = 1.0f;
    float m_opacity = 0.7f;
    Eigen::Vector3f m_corner00 = Eigen::Vector3f::Zero();  /**< At texture coordinates (0,0). */
    Eigen::Vector3f m_corner10 = Eigen::Vector3f::UnitX(); /**< At (1,0). */
    Eigen::Vector3f m_corner01 = Eigen::Vector3f::UnitY(); /**< At (0,1). */
    Eigen::Vector3f m_corner11 = Eigen::Vector3f(1.f, 1.f, 0.f);
    Eigen::Matrix4f m_worldToVoxel = Eigen::Matrix4f::Identity();
};

} // namespace mne::viz

#endif // VIZ_MRI_SLICE_OBJECT_H
