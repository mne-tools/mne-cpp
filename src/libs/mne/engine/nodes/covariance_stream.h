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

#include <mne/base/latest_value.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/dsp/recursive_covariance.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Accumulates the weighted covariance of the MEG and EEG channels block by block. As a node it publishes the running
 * covariance ("covariance") into a latest-value slot every publish_interval seconds, so latest() reads it on any
 * thread while the graph runs. Live parameters: publish_interval (immediate) and half_life (by restart: the estimate
 * starts anew). Without forgetting it is MNE-Python's mne.compute_raw_covariance(method="empirical") of the samples
 * seen: numpy.cov, neither regularized nor projected (since 3.0.0; 2.x regularized it as
 * Covariance::regularize(info, 0.05, 0.05, 0.1) with the projectors applied), with the projectors of the measurement
 * info carried for the inverse.
 *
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
     *         aweights, neither regularized nor projected; nfree is the effective number of samples less one
     *         (numpy.cov's N - 1 without forgetting). No value before two samples have arrived.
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

    //=========================================================================================================
    /**
     * @return The live parameters: publish_interval (immediate) and half_life (restart; 0 weighs every sample the
     *         same); the descriptions NodeRegistry gives for "covariance_stream".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   "half_life" or "publish_interval".
     *
     * @return The value set last, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * @param[in] id      "publish_interval".
     * @param[in] value   Seconds between publications; 0 publishes after every block.
     *
     * @return The change, nullptr before prepare(), or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    //=========================================================================================================
    /**
     * @param[in] id      "half_life".
     * @param[in] value   The half-life in seconds; 0 weighs every sample the same.
     *
     * @return A new node with the same measurement info, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

    /** @return One result, "covariance" (ResultKind::Covariance). @since 3.0.0 */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "covariance".
     *
     * @return name, kind, version, sample, channels and nfree of the newest publication, or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the covariance the node published last, on any thread while the graph runs, as covariance() gives it.
     *
     * @param[out] cov   Receives the covariance.
     *
     * @return The version of the publication, or 0 before the first.
     *
     * @since 3.0.0
     */
    std::uint64_t latest(Covariance& cov) const;

    /** @brief The covariance as published on the real-time thread. */
    struct Published
    {
        Eigen::MatrixXd lower;  /**< Covariance of the used channels; its lower triangle holds the values. */
        double weight = 0.0;    /**< Sum of the sample weights. */
        double weight_sq = 0.0; /**< Sum of the squared sample weights. */
    };

private:
    void publish_latest(std::uint64_t sample) noexcept MNE_NONBLOCKING;
    void select_channels();

    /** @return The covariance @p data of the used channels with their names, the projectors and the bad channels. */
    [[nodiscard]] Covariance make_covariance(Eigen::MatrixXd data, double weight, double weightSq) const;

    /** @return The effective number of samples of the weights less one, numpy.cov's N - 1 without forgetting. */
    [[nodiscard]] static int degrees_of_freedom(double weight, double weightSq);

    //=========================================================================================================
    /**
     * Adds a block to the estimate whose buffers prepare() or update() allocated; allocates nothing.
     *
     * @param[in] data   All channels of the measurement info, or only the used ones, by samples.
     *
     * @return Whether the block had a size the estimate takes.
     */
    bool accumulate(const Eigen::Ref<const Eigen::MatrixXd>& data) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * accumulate() of an engine block.
     *
     * @param[in] block   All channels of the measurement info by samples.
     *
     * @return Whether the block had a size the estimate takes.
     */
    bool accumulate(const BlockView& block) noexcept MNE_NONBLOCKING;

    Info m_info;                                                 /**< Measurement info of the data. */
    double m_halfLife = std::numeric_limits<double>::infinity(); /**< Half-life in seconds. */
    bool m_prepared = false;                                     /**< prepare() allocated the block statistics. */
    std::vector<int> m_picks;                                    /**< Used channels. */
    double m_decay = 1.0;                                        /**< Weight factor per sample of age. */
    RecursiveCovariance m_estimate;                              /**< Weighted mean and scatter of the used channels (mne_dsp). */
    double m_publishInterval = 1.0;                              /**< Control side: seconds between publications. */
    std::uint64_t m_publishSamples = 0;                          /**< Real-time side: samples between publications. */
    std::uint64_t m_sinceLast = 0;                               /**< Samples since the last publication. */
    std::unique_ptr<LatestValue<Published>> m_published;         /**< The latest-value slot; allocated by prepare(). */
};

} // namespace mne

#endif // ENGINE_COVARIANCE_STREAM_H
