//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recursive_covariance.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RecursiveCovariance, the weighted covariance of a stream with exponential forgetting, and its reference.
 *
 * Each sample's weight decays by a constant factor per sample of age, so the estimate follows a slowly changing
 * covariance; a factor of one weighs every sample the same. Block by block, the running mean and scatter are aged
 * by the block and merged with the block's own centred statistics (Chan, Golub and LeVeque's pairwise update with
 * weights), so the result does not depend on how the stream is cut into blocks and equals the covariance of the
 * whole recording with the same weights within rounding.
 */

#ifndef DSP_RECURSIVE_COVARIANCE_H
#define DSP_RECURSIVE_COVARIANCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include "dsp_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The weighted covariance of every row of @p data over the whole recording, the newest sample with weight 1 and
 * each older one @p decay times the next: numpy.cov(data, aweights=decay ** (N - 1 - t)). The block-free
 * reference of RecursiveCovariance.
 *
 * @param[in] data    Channels by samples, at least two samples.
 * @param[in] decay   Weight factor per sample of age, in (0, 1].
 *
 * @return Channels by channels; empty for fewer than two samples.
 *
 * @snippet ex_dsp_streaming/main.cpp recursive_covariance_usage
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Eigen::MatrixXd exponentially_weighted_covariance(const Eigen::MatrixXd& data, double decay = 1.0);

//=============================================================================================================
/**
 * Streaming weighted covariance with exponential forgetting: update() adds a block in O(channels² samples)
 * without allocating, on the buffers the constructor (the prepare step) or reserve() allocated. Filtering a stream
 * block by block gives exponentially_weighted_covariance() of the whole recording within about 1e-12, relative,
 * for any split into blocks. The kernel of the engine's CovarianceStream.
 *
 * @brief Weighted mean and scatter of a stream, aged per sample, updated block by block without allocating.
 *
 * @snippet ex_dsp_streaming/main.cpp recursive_covariance_usage
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT RecursiveCovariance
{
public:
    /** An estimator of no channels. */
    RecursiveCovariance() = default;

    //=========================================================================================================
    /**
     * Allocates the statistics and the buffers of one block.
     *
     * @param[in] channels      Channels estimated.
     * @param[in] max_samples   Most samples of a block.
     * @param[in] decay         Weight factor per sample of age, in (0, 1]; 1 weighs every sample the same.
     */
    RecursiveCovariance(Eigen::Index channels, Eigen::Index max_samples, double decay = 1.0);

    //=========================================================================================================
    /**
     * Grows the buffers of one block to @p max_samples samples, keeping the statistics; allocates.
     *
     * @param[in] max_samples   Most samples of a block.
     */
    void reserve(Eigen::Index max_samples);

    //=========================================================================================================
    /**
     * Adds a block; allocates nothing.
     *
     * @param[in] data   Samples, at most max_samples() columns: channels() rows, or any rows when @p rows picks them.
     * @param[in] rows   The rows of @p data to use, channels() of them; empty uses every row.
     *
     * @return false, with the statistics unchanged, for another number of rows or too many samples.
     */
    bool update(const Eigen::Ref<const Eigen::MatrixXd>& data, std::span<const int> rows = {}) noexcept MNE_NONBLOCKING;

    /** Forgets every sample; allocates nothing. */
    void reset() noexcept MNE_NONBLOCKING;

    /** @return Channels estimated. */
    [[nodiscard]] Eigen::Index channels() const noexcept MNE_NONBLOCKING;

    /** @return Most samples of a block. */
    [[nodiscard]] Eigen::Index max_samples() const noexcept MNE_NONBLOCKING;

    /** @return Weight factor per sample of age. */
    [[nodiscard]] double decay() const noexcept MNE_NONBLOCKING;

    /** @return Sum of the sample weights. */
    [[nodiscard]] double weight() const noexcept MNE_NONBLOCKING;

    /** @return Sum of the squared sample weights. */
    [[nodiscard]] double weight_squared() const noexcept MNE_NONBLOCKING;

    /** @return weight() - weight_squared() / weight(), the normalisation of numpy.cov with aweights; 0 before two samples. */
    [[nodiscard]] double degrees_of_freedom() const noexcept MNE_NONBLOCKING;

    /** @return Weighted mean of each channel. */
    [[nodiscard]] const Eigen::VectorXd& mean() const noexcept MNE_NONBLOCKING;

    /** @return Weighted sum of the centred outer products; only the lower triangle is valid. */
    [[nodiscard]] const Eigen::MatrixXd& scatter() const noexcept MNE_NONBLOCKING;

    /** @return The covariance, scatter() / degrees_of_freedom() with both triangles; empty before two samples. Allocates. */
    [[nodiscard]] Eigen::MatrixXd covariance() const;

private:
    double m_decay = 1.0;        /**< Weight factor per sample of age. */
    double m_weight = 0.0;       /**< Sum of the sample weights. */
    double m_weightSq = 0.0;     /**< Sum of the squared sample weights. */
    Eigen::VectorXd m_mean;      /**< Weighted mean. */
    Eigen::MatrixXd m_scatter;   /**< Weighted sum of the centred outer products, lower triangle. */
    Eigen::MatrixXd m_block;     /**< The used rows of a block, centred and weighted. */
    Eigen::VectorXd m_weights;   /**< Weight of each sample of a block. */
    Eigen::VectorXd m_blockMean; /**< Weighted mean of a block. */
    Eigen::VectorXd m_delta;     /**< Block mean minus running mean. */
};

} // namespace mne

#endif // DSP_RECURSIVE_COVARIANCE_H
