//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channels_maxwell.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     December 2026
 * @brief    Noisy and flat MEG channels found by Maxwell filtering, as mne.preprocessing.find_bad_channels_maxwell.
 *
 * The recording is low-passed (40 Hz) and cut into chunks (5 s). In each chunk a channel is flat when the standard
 * deviation of one of its short segments falls below 1e-15 T/m (gradiometers) or 1e-17 T (magnetometers); the
 * other channels are Maxwell-filtered, and the channel whose peak-to-peak difference to its reconstruction has the
 * largest z-score among them is noisy when that z-score reaches the limit (7); the noisy channel is dropped from the
 * decomposition and the search repeated. A channel noisy or flat in at least min_count chunks (5) is bad. This is
 * MNE-Python's algorithm (after MaxFilter's autobad), on MaxwellFilter.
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

#include "maxwell_filter.h"

#include <mne/base/error.h>
#include <mne/core/info.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The parameters of mne.preprocessing.find_bad_channels_maxwell, with its defaults.
 *
 * @snippet ex_dsp_maxwell/main.cpp bad_channels_maxwell_usage
 */
struct DSPSHARED_EXPORT BadChannelsMaxwellParams
{
    MaxwellFilterParams maxwell{};       /**< The Maxwell filter: origin, orders, regularisation, calibration, cross-talk. @since 3.0.0 */
    double limit = 7.0;                  /**< The z-score from which a channel is noisy in a chunk. @since 3.0.0 */
    double duration = 5.0;               /**< The chunk length in s. @since 3.0.0 */
    int min_count = 5;                   /**< The chunks a channel must be noisy or flat in to be bad. @since 3.0.0 */
    std::optional<double> h_freq = 40.0; /**< Low-pass before the search in Hz (FIR defaults), unless the data are low-passed already; none for no filter. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief The noisy and flat MEG channels of a recording and their scores, as find_bad_channels_maxwell(...,
 * return_scores=True).
 *
 * @snippet ex_dsp_maxwell/main.cpp bad_channels_maxwell_usage
 */
struct DSPSHARED_EXPORT BadChannelsMaxwell
{
    //=========================================================================================================
    /**
     * Finds the noisy and flat MEG channels.
     *
     * @param[in] matData   The recording, one row per channel of @p info.
     * @param[in] info      The measurement info; its bads are left out of the search.
     * @param[in] params    The parameters.
     *
     * @return The channels found with their scores, or why the recording cannot be Maxwell-filtered.
     *
     * @since 3.0.0
     */
    static Expected<BadChannelsMaxwell> find(const Eigen::MatrixXd& matData, const mne::Info& info, const BadChannelsMaxwellParams& params = BadChannelsMaxwellParams());

    mne::StringList noisy;        /**< The noisy channels (noisy_chs), in channel order. @since 3.0.0 */
    mne::StringList flat;         /**< The flat channels (flat_chs), in channel order. @since 3.0.0 */
    mne::StringList ch_names;     /**< The MEG channels the scores are of. @since 3.0.0 */
    Eigen::MatrixXd bins;         /**< Start and end of every chunk in s (chunks x 2). @since 3.0.0 */
    Eigen::MatrixXd scores_noisy; /**< The z-score of every MEG channel in every chunk (MEG channels x chunks); NaN where not scored. @since 3.0.0 */
    Eigen::MatrixXd scores_flat;  /**< The smallest segment standard deviation of every MEG channel in every chunk; NaN where not scored. @since 3.0.0 */
};

} // namespace mne

#endif // BAD_CHANNELS_MAXWELL_H
