//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_deface.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of deface_mri().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_deface.h"

#include "mri_volume.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::vector<float>> mne::deface_mri(const MRIVolume& image, const Eigen::Matrix3d& landmarks, int offset, double theta)
{
    if (!(theta >= 0.0 && theta < 90.0)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("deface_mri: theta should be between 0 and 90 degrees, not {}", theta)));
    }
    std::vector<float> voxels = image.voxelDataAsFloat();
    if (voxels.empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "deface_mri: the image has no voxels"));
    }
    // The axes of the voxels in RAS (mm); where the image lies in space does not matter, only its axes
    Eigen::Matrix3d axes;
    axes.col(0) = image.x_ras.cast<double>() * static_cast<double>(image.xsize);
    axes.col(1) = image.y_ras.cast<double>() * static_cast<double>(image.ysize);
    axes.col(2) = image.z_ras.cast<double>() * static_cast<double>(image.zsize);
    const Eigen::Vector3d nasion = landmarks.row(1).transpose();
    // Centred on the nasion moved by the offset, rotated about x by theta - 90 degrees: in front of the plane is z < 0
    const double angle = -std::numbers::pi / 2.0 + theta * std::numbers::pi / 180.0;
    const Eigen::RowVector3d tilted = Eigen::RowVector3d(0.0, std::sin(angle), std::cos(angle));
    const Eigen::RowVector3d normal = tilted * axes;
    const double shift = tilted.dot(Eigen::Vector3d(axes * nasion + Eigen::Vector3d(0.0, offset, 0.0)));
    const int nx = image.dimX();
    const int ny = image.dimY();
    const int nz = image.dimZ();
    std::size_t index = 0;
    for (int k = 0; k < nz; ++k) {
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i, ++index) {
                if (normal(0) * i + normal(1) * j + normal(2) * k - shift < 0.0) {
                    voxels[index] = 0.0f;
                }
            }
        }
    }
    return voxels;
}
