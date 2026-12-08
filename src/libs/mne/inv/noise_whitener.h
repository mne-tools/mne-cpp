//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     noise_whitener.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    NoiseWhitener: whitens a forward solution and the data of its channels with a noise covariance.
 *
 * Methods that compare the data with the lead fields channel by channel, such as RAP-MUSIC, need magnetometers
 * (T), gradiometers (T/m) and EEG (V) on one scale: unwhitened, the channels with the largest numbers decide.
 * @ref mne::NoiseWhitener picks the good channels the forward solution, the measurement and the noise covariance
 * share and whitens the gain matrix and the data of these channels with the same matrix, as
 * mne.beamformer.rap_music does before its scan.
 */

#ifndef INV_NOISE_WHITENER_H
#define INV_NOISE_WHITENER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"
#include <mne/base/error.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Covariance;
class Evoked;
class Forward;
class Info;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The whitener of the good channels a forward solution, a measurement and a noise covariance share; it whitens
 * the gain matrix and the data of these channels alike.
 *
 * @brief Whitens a forward solution and its data with a noise covariance.
 *
 * @snippet ex_inverse_rap_music/main.cpp noise_whitener_usage
 *
 * @since 3.0.0
 */
class INVSHARED_EXPORT NoiseWhitener
{
public:
    //=========================================================================================================
    /**
     * Computes the whitener (mne.cov.compute_whitener) of the channels of @p fwd that @p info lists and does not
     * mark bad and that @p noiseCov holds and does not mark bad, in the order and with the names of the forward
     * solution, from the noise covariance prepared for these channels (projections and per-type rank as
     * mne.cov.prepare_noise_cov). Names match as same_channel() matches them ("MEG 0113" is "MEG0113").
     *
     * @param[in] fwd        The forward solution.
     * @param[in] noiseCov   The noise covariance, regularised as the method needs.
     * @param[in] info       The measurement info of the data.
     *
     * @return The whitener; ErrorCode::InvalidArgument if no channel is shared or the whitener has another size.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static mne::Expected<NoiseWhitener> compute(const Forward& fwd, const Covariance& noiseCov, const Info& info);

    //=========================================================================================================
    /**
     * @return The whitened channels, in the order of the rows of the whitened gain matrix and data.
     *
     * @since 3.0.0
     */
    const StringList& channels() const
    {
        return m_channels;
    }

    //=========================================================================================================
    /**
     * @return The whitening matrix, channels() by channels().
     *
     * @since 3.0.0
     */
    const Eigen::MatrixXd& matrix() const
    {
        return m_matrix;
    }

    //=========================================================================================================
    /**
     * @param[in] fwd   The forward solution the whitener was computed for, or one with the same channels.
     *
     * @return @p fwd with the channels() only and its gain matrix whitened; ErrorCode::InvalidArgument if it lacks
     *         one of them.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<Forward> apply(const Forward& fwd) const;

    //=========================================================================================================
    /**
     * @param[in] evoked   Evoked data with the channels().
     *
     * @return @p evoked with the channels() only, whitened; ErrorCode::InvalidArgument if it lacks one of them.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<Evoked> apply(const Evoked& evoked) const;

    //=========================================================================================================
    /**
     * @param[in] data       Data, one row per channel of @p rowNames.
     * @param[in] rowNames   The channel of each row of @p data, matched by channel_index().
     *
     * @return The rows of the channels(), whitened; ErrorCode::InvalidArgument if one of them is missing.
     *
     * @since 3.0.0
     */
    [[nodiscard]] mne::Expected<Eigen::MatrixXd> apply(const Eigen::MatrixXd& data, const StringList& rowNames) const;

private:
    StringList m_channels;    /**< The whitened channels. */
    Eigen::MatrixXd m_matrix; /**< The whitening matrix. */
};

} // namespace mne

#endif // INV_NOISE_WHITENER_H
