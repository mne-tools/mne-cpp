//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_slice_object.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRISliceObject definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_slice_object.h"

#include <mne/mri/mri_volume.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

/** Revisions unique across all slices, so a view that swaps the slice of a slot uploads the new pixels. */
std::uint64_t next_revision()
{
    static std::atomic<std::uint64_t> revision{0};
    return ++revision;
}

Image grey_image(const mne::MRISliceImage& slice)
{
    // pixels(x, y): x runs along the width, y along the height
    Image image = Image::transparent(slice.width, slice.height);
    for (int y = 0; y < slice.height; ++y) {
        for (int x = 0; x < slice.width; ++x) {
            const float v = std::clamp(slice.pixels(x, y), 0.0f, 1.0f);
            const auto grey = static_cast<std::uint8_t>(std::lround(v * 255.0f));
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(slice.width) + static_cast<std::size_t>(x)) * 4;
            image.rgba[i] = grey;
            image.rgba[i + 1] = grey;
            image.rgba[i + 2] = grey;
            image.rgba[i + 3] = 255;
        }
    }
    return image;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MRISliceObject::MRISliceObject() = default;

//=============================================================================================================

std::vector<MRISliceObject> MRISliceObject::orthogonal(const mne::MRIVolume& volume, const Eigen::Vector3f& crosshair)
{
    std::vector<MRISliceObject> slices;
    if (!volume.isValid()) {
        return slices;
    }
    const std::vector<mne::MRISliceImage> ortho = mne::MRISlicer::extractOrthogonal(volume, crosshair);
    const Eigen::Matrix4f voxelToWorld = volume.computeVox2RasTkr();
    slices.reserve(ortho.size());
    for (const mne::MRISliceImage& image : ortho) {
        MRISliceObject slice;
        slice.setSliceImage(image);
        slice.setVoxelToWorld(voxelToWorld);
        slices.push_back(std::move(slice));
    }
    return slices;
}

//=============================================================================================================

void MRISliceObject::setSliceImage(const mne::MRISliceImage& slice)
{
    setSliceToWorld(grey_image(slice), slice.orientation, slice.sliceIndex, slice.sliceToRas.cast<double>());
}

//=============================================================================================================

void MRISliceObject::setSlice(Image image, mne::SliceOrientation orientation, int sliceIndex, const Eigen::Matrix4d& voxelToWorld)
{
    m_image = std::move(image);
    m_revision = next_revision();
    m_orientation = orientation;
    m_sliceIndex = sliceIndex;

    // u runs along the image columns, v along its rows
    const double w = m_image.width;
    const double h = m_image.height;
    const double s = sliceIndex;
    Eigen::Vector4d c00(0.0, 0.0, s, 1.0);
    Eigen::Vector4d c10(w, 0.0, s, 1.0);
    Eigen::Vector4d c01(0.0, h, s, 1.0);
    Eigen::Vector4d c11(w, h, s, 1.0);
    switch (orientation) {
        case mne::SliceOrientation::Axial:
            break;
        case mne::SliceOrientation::Coronal:
            // u along x, v along z, slice along y
            c00 = Eigen::Vector4d(0.0, s, 0.0, 1.0);
            c10 = Eigen::Vector4d(w, s, 0.0, 1.0);
            c01 = Eigen::Vector4d(0.0, s, h, 1.0);
            c11 = Eigen::Vector4d(w, s, h, 1.0);
            break;
        case mne::SliceOrientation::Sagittal:
            // u along y, v along z, slice along x
            c00 = Eigen::Vector4d(s, 0.0, 0.0, 1.0);
            c10 = Eigen::Vector4d(s, w, 0.0, 1.0);
            c01 = Eigen::Vector4d(s, 0.0, h, 1.0);
            c11 = Eigen::Vector4d(s, w, h, 1.0);
            break;
    }
    setCorners((voxelToWorld * c00).head<3>(), (voxelToWorld * c10).head<3>(), (voxelToWorld * c01).head<3>(), (voxelToWorld * c11).head<3>());
    setVoxelToWorld(voxelToWorld.cast<float>());
}

//=============================================================================================================

void MRISliceObject::setSliceToWorld(Image image, mne::SliceOrientation orientation, int sliceIndex, const Eigen::Matrix4d& imageToWorld)
{
    m_image = std::move(image);
    m_revision = next_revision();
    m_orientation = orientation;
    m_sliceIndex = sliceIndex;

    const double w = m_image.width;
    const double h = m_image.height;
    setCorners((imageToWorld * Eigen::Vector4d(0.0, 0.0, 0.0, 1.0)).head<3>(), (imageToWorld * Eigen::Vector4d(w, 0.0, 0.0, 1.0)).head<3>(),
               (imageToWorld * Eigen::Vector4d(0.0, h, 0.0, 1.0)).head<3>(), (imageToWorld * Eigen::Vector4d(w, h, 0.0, 1.0)).head<3>());
}

//=============================================================================================================

void MRISliceObject::setCorners(const Eigen::Vector3d& c00, const Eigen::Vector3d& c10, const Eigen::Vector3d& c01, const Eigen::Vector3d& c11)
{
    m_corner00 = c00.cast<float>();
    m_corner10 = c10.cast<float>();
    m_corner01 = c01.cast<float>();
    m_corner11 = c11.cast<float>();
}

//=============================================================================================================

void MRISliceObject::setVoxelToWorld(const Eigen::Matrix4f& voxelToWorld)
{
    const Eigen::FullPivLU<Eigen::Matrix4f> lu(voxelToWorld);
    m_worldToVoxel = lu.isInvertible() ? Eigen::Matrix4f(lu.inverse()) : Eigen::Matrix4f::Identity();
}

//=============================================================================================================

Eigen::Matrix4f MRISliceObject::sliceToWorld() const
{
    const Eigen::Vector3f u = m_corner10 - m_corner00;
    const Eigen::Vector3f v = m_corner01 - m_corner00;
    const Eigen::Vector3f n = u.cross(v).normalized();
    Eigen::Matrix4f matrix = Eigen::Matrix4f::Identity();
    matrix.block<3, 1>(0, 0) = u;
    matrix.block<3, 1>(0, 1) = v;
    matrix.block<3, 1>(0, 2) = n;
    matrix.block<3, 1>(0, 3) = m_corner00;
    return matrix;
}

//=============================================================================================================

std::array<float, 20> MRISliceObject::quad() const
{
    return {m_corner00.x(), m_corner00.y(), m_corner00.z(), 0.f, 0.f, m_corner10.x(), m_corner10.y(), m_corner10.z(), 1.f, 0.f,
            m_corner01.x(), m_corner01.y(), m_corner01.z(), 0.f, 1.f, m_corner11.x(), m_corner11.y(), m_corner11.z(), 1.f, 1.f};
}

//=============================================================================================================

void MRISliceObject::setWindowLevel(float center, float width)
{
    m_windowCenter = center;
    m_windowWidth = width;
}

//=============================================================================================================

void MRISliceObject::setOpacity(float opacity)
{
    m_opacity = std::clamp(opacity, 0.0f, 1.0f);
}

//=============================================================================================================

std::optional<float> MRISliceObject::intersect(const Eigen::Vector3f& origin, const Eigen::Vector3f& direction) const
{
    const Eigen::Vector3f u = m_corner10 - m_corner00;
    const Eigen::Vector3f v = m_corner01 - m_corner00;
    const Eigen::Vector3f normal = u.cross(v);
    const float denominator = normal.dot(direction);
    if (std::abs(denominator) <= std::numeric_limits<float>::epsilon() * normal.norm()) {
        return std::nullopt;
    }
    const float distance = normal.dot(m_corner00 - origin) / denominator;
    if (distance < 0.0f) {
        return std::nullopt;
    }
    const Eigen::Vector2f uv = textureCoordinates(origin + distance * direction);
    if (uv.x() < 0.0f || uv.x() > 1.0f || uv.y() < 0.0f || uv.y() > 1.0f) {
        return std::nullopt;
    }
    return distance;
}

//=============================================================================================================

Eigen::Vector2f MRISliceObject::textureCoordinates(const Eigen::Vector3f& world) const
{
    // Least squares in the plane, so the quad may be sheared
    const Eigen::Vector3f u = m_corner10 - m_corner00;
    const Eigen::Vector3f v = m_corner01 - m_corner00;
    const Eigen::Vector3f d = world - m_corner00;
    const float uu = u.dot(u);
    const float uv = u.dot(v);
    const float vv = v.dot(v);
    const float determinant = uu * vv - uv * uv;
    if (std::abs(determinant) <= std::numeric_limits<float>::min()) {
        return {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
    }
    const float du = d.dot(u);
    const float dv = d.dot(v);
    return {(vv * du - uv * dv) / determinant, (uu * dv - uv * du) / determinant};
}

//=============================================================================================================

float MRISliceObject::intensityAt(const Eigen::Vector3f& world) const
{
    const Eigen::Vector2f uv = textureCoordinates(world);
    if (!hasImage() || !(uv.x() >= 0.0f && uv.x() <= 1.0f && uv.y() >= 0.0f && uv.y() <= 1.0f)) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    const int x = std::clamp(static_cast<int>(uv.x() * static_cast<float>(m_image.width)), 0, m_image.width - 1);
    const int y = std::clamp(static_cast<int>(uv.y() * static_cast<float>(m_image.height)), 0, m_image.height - 1);
    return static_cast<float>(m_image.pixel(x, y).r) / 255.0f;
}

//=============================================================================================================

Eigen::Vector3f MRISliceObject::voxelAt(const Eigen::Vector3f& world) const
{
    return (m_worldToVoxel * world.homogeneous()).head<3>();
}
