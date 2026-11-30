//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_proj_compute.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SSP projectors computed from raw and evoked data (mne.compute_proj_raw, mne.compute_proj_evoked).
 */

#ifndef FIFF_PROJ_COMPUTE_H
#define FIFF_PROJ_COMPUTE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_global.h"
#include <mne/core/projection.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class FiffEvoked;
class FiffRawData;

//=============================================================================================================
/**
 * Create SSP (Signal-Space Projection) operators from raw data via SVD.
 * Ported from make_ssp.c (MNE-C).
 *
 * @param[in] raw           The raw data.
 * @param[in] events        Event matrix (nEvents x 3).
 * @param[in] eventCode     Which event code to select epochs for.
 * @param[in] tmin          Start of epoch relative to event (seconds).
 * @param[in] tmax          End of epoch relative to event (seconds).
 * @param[in] nGrad         Number of gradiometer projection vectors.
 * @param[in] nMag          Number of magnetometer projection vectors.
 * @param[in] nEeg          Number of EEG projection vectors.
 * @param[in] mapReject     Rejection thresholds (key = channel type string, value = threshold).
 *
 * @return List of Projection items, or empty list on failure.
 *
 * @since 3.0.0
 */
FIFFSHARED_EXPORT std::vector<Projection> compute_proj_raw(const FiffRawData& raw,
                                                           const Eigen::MatrixXi& events,
                                                           int eventCode,
                                                           float tmin,
                                                           float tmax,
                                                           int nGrad,
                                                           int nMag,
                                                           int nEeg,
                                                           const std::map<std::string, double>& mapReject = {});


//=============================================================================================================
/**
 * Create SSP operators from averaged artifact data (mne.compute_proj_evoked).
 *
 * For each of gradiometers, magnetometers and EEG (bad channels excluded) the leading
 * left singular vectors of the evoked data become inactive projectors named like
 * "planar-<tmin>-<tmax>-PCA-01", "axial-..." and "eeg-...".
 *
 * @param[in] evoked    The averaged artifact.
 * @param[in] nGrad     Number of gradiometer projection vectors.
 * @param[in] nMag      Number of magnetometer projection vectors.
 * @param[in] nEeg      Number of EEG projection vectors.
 *
 * @return List of Projection items (all channels as columns), or empty list for empty data.
 *
 * @since 3.0.0
 */
FIFFSHARED_EXPORT std::vector<Projection> compute_proj_evoked(const FiffEvoked& evoked, int nGrad = 2, int nMag = 2, int nEeg = 2);


} // namespace mne

#endif // FIFF_PROJ_COMPUTE_H
