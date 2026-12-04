//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_estimate_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Streaming minimum-norm inverse that follows each new noise covariance at little cost.
 *
 * SourceEstimateStream maps streaming MEG / EEG data to source estimates with the MNE, dSPM or sLORETA inverse of
 * @ref mne::InverseOperator and @ref mne::MinimumNorm, and follows each new noise covariance, e.g.
 * from @ref mne::CovarianceStream. Everything that depends only on the forward solution (channel selection, depth
 * and orientation priors, the source-weighted gain covariance G·R·Gᵀ) is computed once per channel set.
 * A new covariance then costs the whitener and one eigendecomposition of a channels × channels matrix
 * instead of the SVD of the whitened gain, plus, for dSPM and sLORETA, one channels × channels by
 * channels × sources product for the noise normalization. The kernel is applied in factored form, so it
 * is never assembled. It is synchronous: call it from whichever thread suits the application.
 */

#ifndef ENGINE_SOURCE_ESTIMATE_STREAM_H
#define ENGINE_SOURCE_ESTIMATE_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/inv/inv_types.h>
#include <mne/fwd/forward.h>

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
 * @brief Minimum-norm source estimates of streaming data with an operator that follows the noise covariance.
 *
 * The estimates equal @ref mne::MinimumNorm::calculateInverse of an operator built by
 * @ref mne::InverseOperator with the same covariance: one row per source, for a free-orientation forward
 * solution either the component normal to the cortex or the magnitude of the current.
 *
 * @snippet ex_engine_streams/main.cpp rt_inv_op_usage
 */
class ENGINESHARED_EXPORT SourceEstimateStream : public Node
{
public:
    /** @brief Inverse method and regularization. */
    struct Settings
    {
        InverseMethod method = InverseMethod::dSPM; /**< MNE, dSPM or sLORETA. */
        float lambda2 = 1.0f / 9.0f;                /**< Regularization, 1 / SNR². */
        float loose = 0.2f;                         /**< Weight of the tangential source components. */
        float depth = 0.8f;                         /**< Depth weighting exponent; 0 disables it. */
        bool pick_normal = true;                    /**< Normal component instead of the magnitude. */
    };

    //=========================================================================================================
    /**
     * Uses dSPM with the default regularization.
     *
     * @param[in] info       Measurement info of the data; its bad channels are left out.
     * @param[in] forward    Forward solution, e.g. MEG only via pick_types.
     */
    SourceEstimateStream(const Info& info, Forward forward);

    //=========================================================================================================
    /**
     * @param[in] info       Measurement info of the data; its bad channels are left out.
     * @param[in] forward    Forward solution, e.g. MEG only via pick_types.
     * @param[in] settings   Inverse method and regularization.
     */
    SourceEstimateStream(const Info& info, Forward forward, Settings settings);

    //=========================================================================================================
    /**
     * Rebuilds the operator for a new noise covariance.
     *
     * @param[in] noiseCov   Noise covariance of the data.
     *
     * @return False, with the previous operator kept, if the method is not supported or no channel is in
     *         the measurement info, the covariance and the forward solution.
     */
    [[nodiscard]] bool update(const Covariance& noiseCov);

    //=========================================================================================================
    /**
     * @return Whether an operator was built, so that apply() gives estimates.
     */
    [[nodiscard]] bool ready() const;

    //=========================================================================================================
    /**
     * @param[in] data   All channels of the measurement info by samples.
     * @param[in] nave   Number of averages in the data; scales the dSPM and sLORETA noise normalization.
     *
     * @return The source estimates, sources by samples; empty before an operator was built or if the
     *         data has another channel count.
     */
    [[nodiscard]] Eigen::MatrixXd apply(const Eigen::MatrixXd& data, int nave = 1) const;

    //=========================================================================================================
    /**
     * @return The noise covariance of the operator's channels, projected and decomposed by
     *         @ref mne::Covariance::prepare_noise_cov; empty before an operator was built.
     */
    [[nodiscard]] const Covariance& noise_covariance() const;

    //=========================================================================================================
    /**
     * @return The gain of the operator's channels, channels by source components, in the orientation of the
     *         source covariance.
     */
    [[nodiscard]] const Eigen::MatrixXd& gain() const;

    //=========================================================================================================
    /**
     * @return The diagonal of the source covariance, depth and orientation priors scaled like
     *         @ref mne::InverseOperator::source_cov; empty before an operator was built.
     */
    [[nodiscard]] Eigen::VectorXd source_covariance() const;

    /** Keeps the operator; the estimate has no state between blocks. @since 3.0.0 */
    void reset() noexcept override;

    /** @return Type "source_estimate_stream", input "in", output "out"; process() allocates nothing. @since 3.0.0 */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Checks that the operator is ready (update() had a noise covariance) and that the input has the channels of the measurement info;
     * allocates the intermediate products of a block.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return The source signal (one row per estimated source), or NotReady (no noise covariance yet) or ShapeMismatch.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Applies the operator to the block like apply(), in the memory prepare() allocated.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   One block of the estimated sources.
     *
     * @return Nothing, or NotReady / NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

private:
    /** @brief The intermediate products of a block. */
    struct Workspace
    {
        Eigen::MatrixXd picked;     /**< The operator's channels of the block. */
        Eigen::MatrixXd whitened;   /**< The channels-by-channels part of the kernel applied to them. */
        Eigen::MatrixXd components; /**< Every component of a free-orientation source; empty otherwise. */
    };

    void prepare_channels(const StringList& names);

    /** @return Rows of an estimate: one per source. */
    [[nodiscard]] Eigen::Index source_count() const;

    //=========================================================================================================
    /**
     * Sizes @p workspace for blocks of up to @p samples.
     *
     * @param[out] workspace   The intermediate products.
     * @param[in] samples      Most samples per block.
     */
    void allocate_workspace(Workspace& workspace, Eigen::Index samples) const;

    //=========================================================================================================
    /**
     * Applies the operator; allocates nothing.
     *
     * @param[in] data             All channels of the measurement info by samples.
     * @param[in] nave             Number of averages in the data.
     * @param[in, out] workspace   Intermediate products for at least data.cols() samples.
     * @param[out] sources         source_count() by data.cols().
     */
    void estimate(const Eigen::Ref<const Eigen::MatrixXd>& data, int nave, Workspace& workspace, Eigen::Ref<Eigen::MatrixXd> sources) const noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * estimate() of an engine block into the workspace prepare() allocated.
     *
     * @param[in] block     All channels of the measurement info.
     * @param[in] sources   The estimates, source_count() by the samples of @p block.
     */
    void estimate(const BlockView& block, const BlockWriteView& sources) noexcept MNE_NONBLOCKING;

    Info m_info;              /**< Measurement info of the data. */
    Forward m_forward;        /**< Forward solution, surface-oriented for a loose constraint. */
    Settings m_settings;      /**< Inverse method and regularization. */
    bool m_fixed = false;     /**< Whether the forward solution has fixed orientations. */
    Eigen::VectorXd m_orient; /**< Orientation prior of each source component. */

    // Depend on the channel set only
    StringList m_names;            /**< Channels of the operator. */
    std::vector<int> m_picks;      /**< Their rows in the data. */
    Eigen::MatrixXd m_gain;        /**< Gain G of these channels, channels by source components. */
    Eigen::VectorXd m_sourcePrior; /**< Depth times orientation prior R₀ of each source component. */
    Eigen::MatrixXd m_gainCov;     /**< G·R₀·Gᵀ. */
    Eigen::MatrixXd m_outputLeads; /**< R₀·Gᵀ of the estimated components, transposed: channels by components. */

    // Depend on the noise covariance too
    Covariance m_noiseCov;       /**< Prepared noise covariance. */
    double m_scale = 0.0;        /**< Scale s of the source prior. */
    Eigen::MatrixXd m_kernel;    /**< Channels by channels part of the factored kernel. */
    Eigen::VectorXd m_noiseNorm; /**< Inverse noise normalization of each source; empty for MNE. */

    // Allocated by prepare()
    Eigen::Index m_maxSamples = 0; /**< Most samples per block; 0 before prepare(). */
    Workspace m_workspace;         /**< Intermediate products of process(). */
};

} // namespace mne

#endif // ENGINE_SOURCE_ESTIMATE_STREAM_H
