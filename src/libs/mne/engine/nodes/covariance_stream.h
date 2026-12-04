//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     covariance_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Felix Arndt <Felix.Arndt@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Streaming noise covariance estimation from streaming MEG / EEG data blocks.
 *
 * CovarianceStream estimates the channel–channel noise covariance used by linear inverse operators (MNE, dSPM,
 * sLORETA, beamformers) from data that arrives block by block. With a half-life, older samples count
 * exponentially less, so the estimate follows the current noise; without one, every sample counts the
 * same. Each block costs one rank update of the running statistics, and the memory does not grow with
 * the number of samples. It is synchronous: call it from whichever thread receives the data.
 */

#ifndef ENGINE_COVARIANCE_STREAM_H
#define ENGINE_COVARIANCE_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <limits>
#include <optional>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Estimates the noise covariance of the MEG and EEG channels from streaming data.
 *
 * @snippet ex_engine_streams/main.cpp rt_cov_usage
 */
class ENGINESHARED_EXPORT CovarianceStream : public Node
{
public:
    //=========================================================================================================
    /**
     * @param[in] info       Measurement info of the data; its MEG and EEG channels are used, or all channels
     *                       if it has neither.
     * @param[in] halfLife   Age in seconds at which a sample counts half as much as the newest one; infinite
     *                       weighs every sample the same.
     */
    explicit CovarianceStream(const Info& info, double halfLife = std::numeric_limits<double>::infinity());

    //=========================================================================================================
    /**
     * A covariance node that takes the measurement info from its input in prepare().
     *
     * @param[in] halfLife   Age in seconds at which a sample counts half as much as the newest one; infinite
     *                       weighs every sample the same.
     *
     * @since 3.0.0
     */
    explicit CovarianceStream(double halfLife);

    //=========================================================================================================
    /**
     * Adds a block of data. A block with a channel count other than the measurement info's or the used
     * channels' is ignored with a warning.
     *
     * @param[in] data   All channels of the measurement info, or only the used ones, by samples.
     */
    void update(const Eigen::Ref<const Eigen::MatrixXd>& data);

    //=========================================================================================================
    /**
     * @return The noise covariance of the used channels, the weighted equivalent of numpy.cov with
     *         aweights, regularized like @ref mne::Covariance::regularize; nfree is the effective number of
     *         samples. No value before two samples have arrived.
     */
    [[nodiscard]] std::optional<Covariance> covariance() const;

    //=========================================================================================================
    /**
     * Forgets every sample.
     */
    void reset() noexcept override;

    /** @return Type "covariance_stream", input "in", no output; process() allocates nothing. @since 3.0.0 */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the measurement info from the input if the node has none and allocates the block statistics;
     * forgets every sample.
     *
     * @param[in] inputs        One signal with measurement info.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (no measurement info, another channel count).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Adds a block, like update(), into the statistics prepare() allocated.
     *
     * @param[in] inputs    One block of all channels.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

private:
    void select_channels();

    //=========================================================================================================
    /**
     * Adds a block to the statistics in the buffers that prepare() or update() allocated; allocates nothing.
     *
     * @param[in] data   All channels of the measurement info, or only the used ones, by samples.
     */
    void accumulate(const Eigen::Ref<const Eigen::MatrixXd>& data) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * accumulate() of an engine block.
     *
     * @param[in] block   All channels of the measurement info by samples.
     */
    void accumulate(const BlockView& block) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Adds columns·columnsᵀ to the lower triangle of @p scatter without allocating.
     *
     * @param[in, out] scatter   Square, as many rows as @p columns.
     * @param[in] columns        The centred and weighted samples, rows by samples.
     */
    static void add_outer_products(Eigen::Ref<Eigen::MatrixXd> scatter, const Eigen::Ref<const Eigen::MatrixXd>& columns) noexcept MNE_NONBLOCKING;

    Info m_info;                                                 /**< Measurement info of the data. */
    double m_halfLife = std::numeric_limits<double>::infinity(); /**< Half-life in seconds. */
    Eigen::MatrixXd m_block;                                     /**< The used channels of a block, centred and weighted. */
    Eigen::VectorXd m_weights;                                   /**< Weight of each sample of a block. */
    Eigen::VectorXd m_blockMean;                                 /**< Weighted mean of a block. */
    Eigen::VectorXd m_delta;                                     /**< Block mean minus running mean. */
    bool m_prepared = false;                                     /**< prepare() allocated the block statistics. */
    std::vector<int> m_picks;                                    /**< Used channels. */
    double m_decay = 1.0;                                        /**< Weight factor per sample of age. */
    double m_weight = 0.0;                                       /**< Sum of the sample weights. */
    double m_weightSq = 0.0;                                     /**< Sum of the squared sample weights. */
    Eigen::VectorXd m_mean;                                      /**< Weighted mean of the used channels. */
    Eigen::MatrixXd m_scatter;                                   /**< Weighted sum of the centred outer products, lower triangle. */
};

} // namespace mne

#endif // ENGINE_COVARIANCE_STREAM_H
