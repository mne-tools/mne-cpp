//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mri_deface.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Removal of the face from an MRI before it is shared, as mne_bids.deface_mri.
 */

#ifndef MRI_MRI_DEFACE_H
#define MRI_MRI_DEFACE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

template<class T>
class Expected;
class MRIVolume;

//=============================================================================================================
/**
 * Blacks out the voxels in front of a nearly vertical plane through the nasion, as mne_bids.deface_mri(image,
 * landmarks, offset, theta): in the RAS axes of the image (mm), centred on the nasion moved by @p offset mm along the
 * anterior axis, the voxels in front of the plane tilted by @p theta degrees from the vertical are set to zero, so that
 * a surface made of the MRI has no face.
 *
 * @param[in] image       The MRI.
 * @param[in] landmarks   The left pre-auricular point, the nasion and the right pre-auricular point in voxel
 *                        coordinates of the image (one per row).
 * @param[in] offset      Distance of the plane from the nasion in mm: anterior if positive, posterior if negative.
 * @param[in] theta       Tilt of the plane from the vertical in degrees, from 0 to below 90.
 *
 * @return The voxels of the image with the face set to zero, in the order of MRIVolume::voxelDataAsFloat() (x fastest),
 *         or why there are none (no voxels, theta outside [0, 90)).
 *
 * @since 3.0.0
 */
[[nodiscard]] MRISHARED_EXPORT Expected<std::vector<float>> deface_mri(const MRIVolume& image, const Eigen::Matrix3d& landmarks, int offset = -5, double theta = 15.0);

} // namespace mne

#endif // MRI_MRI_DEFACE_H
