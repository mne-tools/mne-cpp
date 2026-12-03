//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     align_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The processing of an MNE Align session in standard C++: transforms, ICP and FIFF I/O.
 */

#ifndef MNEALIGN_ALIGN_SESSION_H
#define MNEALIGN_ALIGN_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/devices/polhemus/digitized_point_set.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <expected>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class BEMSurface;
}

//=============================================================================================================
// DEFINE NAMESPACE MNEALIGN
//=============================================================================================================

namespace MNEALIGN
{

//=============================================================================================================
/**
 * The transforms of a session: tracker (device) to head from the captured fiducials, head to MRI from the
 * captured fiducials matched with the ones clicked on the BEM (twin fiducials).
 *
 * @since 3.0.0
 */
struct AlignTransforms
{
    Eigen::Matrix4f deviceToHead = Eigen::Matrix4f::Identity(); /**< Runtime, not stored in a -trans.fif. */
    Eigen::Matrix4f headToMri = Eigen::Matrix4f::Identity();    /**< The coregistration, stored in a -trans.fif. */
};

//=============================================================================================================
/**
 * The ICP refinement of a coregistration.
 *
 * @since 3.0.0
 */
struct IcpResult
{
    Eigen::Matrix4f headToMri = Eigen::Matrix4f::Identity(); /**< Refined head to MRI transform. */
    float rmse = 0.0f;                                       /**< RMS distance of the points from the surface (m). */
    std::vector<std::pair<std::string, float>> residuals;    /**< Fiducial label and its distance from its twin (m). */
};

//=============================================================================================================
/**
 * Device to head from the three captured fiducials (identity with fewer) and head to MRI from the fiducials
 * captured and clicked on the BEM: a translation for one pair, a rigid fit for two or three.
 *
 * @param[in] points   The digitised points with their twin fiducials.
 *
 * @return The transforms.
 *
 * @since 3.0.0
 */
AlignTransforms computeAlignment(const mne::DigitizedPointSet& points);

//=============================================================================================================
/**
 * Refines the device to MRI transform by ICP of all points onto the head surface and splits off @p deviceToHead.
 *
 * @param[in] head            The head surface.
 * @param[in] points          The digitised points (tracker frame) with their twin fiducials.
 * @param[in] trackerToMri    Initial device to MRI transform.
 * @param[in] deviceToHead    Device to head transform of the captured fiducials.
 * @param[in] maxIterations   Maximum ICP iterations.
 *
 * @return The refined head to MRI transform with RMSE and fiducial residuals, or why ICP failed.
 *
 * @since 3.0.0
 */
std::expected<IcpResult, std::string> refineByIcp(const mne::BEMSurface& head,
                                                  const mne::DigitizedPointSet& points,
                                                  const Eigen::Matrix4f& trackerToMri,
                                                  const Eigen::Matrix4f& deviceToHead,
                                                  int maxIterations);

//=============================================================================================================
/**
 * Writes the points to a FIFF digitisation file in head coordinates; EEG and head-shape points are numbered
 * from 1 in their order.
 *
 * @param[in] path     The file.
 * @param[in] points   The digitised points.
 *
 * @return Nothing, or why the file could not be written.
 *
 * @since 3.0.0
 */
std::expected<void, std::string> saveDigitisation(const std::filesystem::path& path, const std::vector<mne::DigitizedPoint>& points);

//=============================================================================================================
/**
 * Reads the cardinal, EEG and extra points of a FIFF digitisation file; HPI and other points are skipped.
 *
 * @param[in] path   The file.
 *
 * @return The points, or why there are none.
 *
 * @since 3.0.0
 */
std::expected<std::vector<mne::DigitizedPoint>, std::string> loadDigitisation(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes a head to MRI transform with its inverse to a -trans.fif file.
 *
 * @param[in] path        The file.
 * @param[in] headToMri   The transform.
 *
 * @return Nothing, or why the file could not be written.
 *
 * @since 3.0.0
 */
std::expected<void, std::string> saveTrans(const std::filesystem::path& path, const Eigen::Matrix4f& headToMri);

} // namespace MNEALIGN

#endif // MNEALIGN_ALIGN_SESSION_H
