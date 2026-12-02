//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channels_maxwell.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Bad channel detection via SSS reconstruction residuals.
 *
 * Channels whose SSS reconstruction error is anomalously high are flagged
 * as bad. This mirrors MNE-Python's mne.preprocessing.find_bad_channels_maxwell().
 *
 * Reference:
 *   Taulu, S., Kajola, M. (2005). J. Appl. Phys. 97, 124905.
 *
 * @snippet ex_dsp_maxwell/main.cpp bad_channels_maxwell_usage
 */

#ifndef BAD_CHANNELS_MAXWELL_H
#define BAD_CHANNELS_MAXWELL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Parameters for SSS-based bad channel detection.
 *
 * @snippet ex_dsp_maxwell/main.cpp bad_channels_maxwell_usage
 */
struct DSPSHARED_EXPORT BadChannelsMaxwellParams
{
    int iOrderIn = 8;                       /**< Internal SSS order. */
    int iOrderOut = 3;                      /**< External SSS order. */
    Eigen::Vector3d origin{0.0, 0.0, 0.04}; /**< Expansion origin (metres, head frame). */
    double dZThreshold = 4.0;               /**< Z-score threshold for flagging bad channels. */
    int iBlockSize = 0;                     /**< Block size for averaging (0 = use all data). */
    double dMinRatio = 1e-4;                /**< Minimum relative residual to consider (skip near-zero). */
};

//=============================================================================================================
/**
 * @brief Bad MEG channels detected from SSS reconstruction residuals, as mne.preprocessing.find_bad_channels_maxwell:
 * found by find() with BadChannelsMaxwellParams, then holding the bad channels and the residuals and z-scores of all.
 *
 * find() computes the SSS reconstruction of the data, then flags channels whose
 * residual (difference between original and reconstructed) is anomalously
 * large relative to the population of channels.
 *
 * @snippet ex_dsp_maxwell/main.cpp bad_channels_maxwell_usage
 */
struct DSPSHARED_EXPORT BadChannelsMaxwell
{
    //=========================================================================================================
    /**
     * Detect bad MEG channels.
     *
     * @param[in] matData   MEG data (n_channels x n_times). Should include all
     *                      channels (MEG and non-MEG).
     * @param[in] info      Measurement info with channel positions.
     * @param[in] params    Detection parameters.
     *
     * @return The detection with bad channel names, indices, residuals and z-scores.
     */
    static BadChannelsMaxwell find(const Eigen::MatrixXd& matData,
                                   const mne::Info& info,
                                   const BadChannelsMaxwellParams& params = BadChannelsMaxwellParams());

    mne::StringList badChannels; /**< Names of detected bad channels. */
    std::vector<int> badIndices; /**< Indices in the MEG channel list. */
    Eigen::VectorXd residuals;   /**< Per-channel reconstruction residuals. */
    Eigen::VectorXd zScores;     /**< Per-channel z-scores of residuals. */
};

} // namespace mne

#endif // BAD_CHANNELS_MAXWELL_H
