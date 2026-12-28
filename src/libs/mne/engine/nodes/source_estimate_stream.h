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
 * is never assembled. update() and apply() are synchronous: call them from whichever thread suits the application.
 * As an engine node (since 3.0.0) it replaces the MNE Scan 2.x rtclustmne plugin: the operator is rebuilt on a thread
 * of the node whenever an observed covariance, forward solution or a setting changes, and swapped in at a block
 * boundary.
 */

#ifndef ENGINE_SOURCE_ESTIMATE_STREAM_H
#define ENGINE_SOURCE_ESTIMATE_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/inv/inv_types.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Forward;

//=============================================================================================================
/**
 * The estimates equal @ref mne::MinimumNorm::calculateInverse of an operator built by
 * @ref mne::InverseOperator with the same covariance: one row per source, for a free-orientation forward
 * solution either the component normal to the cortex or the magnitude of the current.
 *
 * As an engine node (since 3.0.0), created from Settings, it takes the measurement info from its input, the forward
 * solution from a file (set_forward()) or an observed ForwardStream (observe("forward", ...), the attribute
 * forward_from), and the noise covariance from a file (set_covariance()) or an observed CovarianceStream
 * (covariance_from). A side thread of the node builds the operator whenever one of them or a setting changes and hands
 * it to process() at a block boundary; until the first operator the output is zero. The forward solution is reduced
 * to channel_types (2.x always used MEG). Every block is estimated into the output when anything reads it
 * (set_outputs_read()); the estimate at time_point seconds
 * after the block start is published as "estimate", unless an EOG channel's peak-to-peak exceeds reject_eog (2.x
 * dropped those blocks). Observing an EvokedStream (evoked_from), each new average of event_code is estimated on the
 * side thread with its number of averages and published as "evoked_estimate": the values time_point seconds after the
 * stimulus, the time base of MNE-Python's evoked.times and stc.times (negative in the baseline; before 3.0.0 counted
 * from the start of the epoch), the time course of the source largest then and the largest value of every time. The
 * newest average is estimated again when the operator (a new covariance) or the time point changes. The method is
 * chosen explicitly (2.x showed MNE but computed dSPM); its default, dSPM, is what 2.x computed.
 *
 * An operator of EEG channels needs the EEG average reference projector in the measurement info, as MNE-Python's
 * apply_inverse() (needs_eeg_average_ref_proj()); without it prepare() and a change of channel_types are refused with
 * what to do (NoiseReductionStream's eeg_reference adds it). A volume source space has no cortical normal: as
 * MNE-Python's make_inverse_operator() it needs free orientations (loose 1) and the magnitude (pick_normal off), and
 * is refused otherwise.
 *
 * @brief Minimum-norm source estimates of streaming data with an operator that follows the noise covariance.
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
        double time_point = 0.0;                    /**< Time of the published estimate in s: of an average after the stimulus (evoked.times), of a block after its start. @since 3.0.0 */
        double reject_eog = 150e-6;                 /**< EOG peak-to-peak in V above which a block is not published; 0 for none. @since 3.0.0 */
        std::string channel_types = "meg";          /**< Channels of the forward solution used: meg, eeg or meeg. @since 3.0.0 */
        int event_code = 1;                         /**< Event code whose averages an observed EvokedStream gives. @since 3.0.0 */
    };

    /** @brief An estimate as the node publishes it ("estimate", "evoked_estimate"). @since 3.0.0 */
    struct Published
    {
        Eigen::VectorXd values;   /**< One value per source, the forward solution's vertices, left then right. */
        std::uint64_t sample = 0; /**< Sample of the estimate, counted from the node's first sample; of the epoch start for an average. */
        int nave = 1;             /**< Averages of the data. */
        double time = 0.0;        /**< Time of values in s: of an average after the stimulus (stc.times), of a block since the node's first sample. */
        Eigen::Index source = 0;  /**< The source of the largest magnitude of values. */
        double tmin = 0.0;        /**< Average: time of the first sample of the epoch after the stimulus in s (stc.tmin). */
        double sfreq = 0.0;       /**< Sampling rate of the time courses in Hz. */
        Eigen::VectorXd course;   /**< Average: the time course of source over the epoch; empty for a block. */
        Eigen::VectorXd largest;  /**< Average: the largest magnitude over the sources at every time of the epoch; empty for a block. */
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
     * A source estimate node that takes the measurement info from its input in prepare(), the forward solution
     * from set_forward() or an observed ForwardStream and the covariance from set_covariance() or an observed
     * CovarianceStream, as NodeRegistry creates it.
     *
     * @param[in] settings   Inverse method, regularization and what is published.
     *
     * @since 3.0.0
     */
    explicit SourceEstimateStream(Settings settings);

    /** Stops and joins the side thread. */
    ~SourceEstimateStream() override;
    SourceEstimateStream(const SourceEstimateStream&) = delete;
    SourceEstimateStream& operator=(const SourceEstimateStream&) = delete;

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

    //=========================================================================================================
    /**
     * Sets the forward solution of a node created from Settings, before prepare(); reduced to channel_types.
     *
     * @param[in] forward   The forward solution, shared, not copied.
     *
     * @since 3.0.0
     */
    void set_forward(std::shared_ptr<const Forward> forward);

    //=========================================================================================================
    /**
     * Sets the noise covariance; before prepare() the operator is built with it in prepare(), afterwards by the
     * side thread.
     *
     * @param[in] noiseCov   Noise covariance of the data.
     *
     * @since 3.0.0
     */
    void set_covariance(const Covariance& noiseCov);

    //=========================================================================================================
    /**
     * Waits until the side thread has built the operator of every change it was given and estimated every average.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Whether the side thread is idle and process() took the newest operator.
     *
     * @since 3.0.0
     */
    bool wait_until_idle(std::chrono::nanoseconds timeout) const;

    /** Keeps the operator; the estimate has no state between blocks. @since 3.0.0 */
    void reset() noexcept override;

    /** @return Type "source_estimate_stream", input "in", output "out"; process() allocates nothing. @since 3.0.0 */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Takes the measurement info from the input (node created from Settings), builds the operator if a covariance is
     * known, allocates the intermediate products of a block and starts the side thread. Input metadata must
     * match the channel order of explicit constructor info. With Settings alone, each preparation refreshes
     * the channel picks and projectors from the input. A replacement forward invalidates the cached gain.
     * An already published covariance or forward solution is incorporated before processing the first block.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return The source signal (one row per source), or NotReady (no forward solution) or ShapeMismatch.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Takes a new operator from the side thread, applies the operator to the block like apply() in the memory
     * prepare() allocated (zero before the first operator) and publishes the estimate at the time point.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   One block of the estimated sources.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    //=========================================================================================================
    /**
     * @param[in] data        "covariance" (a CovarianceStream), "forward" (a ForwardStream) or "evoked" (an EvokedStream).
     * @param[in] publisher   The node that publishes it.
     *
     * @return Nothing, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<void> observe(std::string_view data, const std::shared_ptr<Node>& publisher) override;

    //=========================================================================================================
    /**
     * Whether anyone reads the output. Unread, process() estimates only the sample it publishes as "estimate", not
     * every sample of the block: the published results are the same, at a hundredth of the cost of a block of 100.
     *
     * @param[in] read   Whether the output is read.
     *
     * @since 3.0.0
     */
    void set_outputs_read(const std::vector<bool>& read) noexcept override;

    //=========================================================================================================
    /**
     * @return The live parameters: method, lambda2, loose, depth, pick_normal and channel_types rebuild the operator on
     *         the side thread; time_point and reject_eog apply at a block boundary; event_code with the next average.
     *         The descriptions NodeRegistry gives for "source_estimate_stream".
     *
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). @since 3.0.0 */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   A parameter of parameter_infos().
     *
     * @return The value set last, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Stages time_point or reject_eog for a block boundary; the others are handed to the side thread.
     *
     * @param[in] id      A parameter of parameter_infos().
     * @param[in] value   The new value.
     *
     * @return The change, nullptr for one the side thread applies, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return Two results, "estimate" and "evoked_estimate" (ResultKind::SourceEstimate). @since 3.0.0 */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "estimate" or "evoked_estimate".
     *
     * @return name, kind, version, sample, sources, nave, the largest magnitude and its source, the time of the estimate
     *         (after the stimulus for an average; with tmin and samples of its time courses), the blocks rejected and
     *         the method; or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the estimate the node published last, on any thread.
     *
     * @param[out] estimate   Receives the estimate.
     * @param[in] name        "estimate" or "evoked_estimate".
     *
     * @return The version of the publication (1 for the first), or 0 before the first.
     *
     * @since 3.0.0
     */
    std::uint64_t latest(Published& estimate, std::string_view name = "estimate") const;

    /** @return Blocks not published because of their EOG. @since 3.0.0 */
    [[nodiscard]] std::uint64_t rejected_blocks() const noexcept;

private:
    struct Leads;
    struct Operator;
    struct Shared;

    /** @brief The intermediate products of a block. */
    struct Workspace
    {
        Eigen::MatrixXd picked;     /**< The operator's channels of the block. */
        Eigen::MatrixXd whitened;   /**< The channels-by-channels part of the kernel applied to them. */
        Eigen::MatrixXd components; /**< Every component of a free-orientation source; empty otherwise. */
    };

    /** Prepares the selected forward solution: the channel types if @p pick, surface orientation, orientation prior. */
    void adopt_forward(bool pick);

    /** @return The operator for @p noiseCov and the selected forward solution; null if none can be built. */
    [[nodiscard]] std::shared_ptr<const Operator> build(const Covariance& noiseCov, const Operator* previous) const;

    /** @return Rows of an estimate: one per source. */
    [[nodiscard]] Eigen::Index source_count() const;

    /** Sizes @p workspace for @p op and blocks of up to @p samples. */
    static void allocate_workspace(const Operator& op, Workspace& workspace, Eigen::Index samples);

    /** @return Why an operator for the common channels cannot be built: the EEG average reference is missing; empty if it can. */
    [[nodiscard]] std::string missing_eeg_reference() const;

    /** @return Why the orientation settings do not fit the source spaces of m_given (a volume needs loose 1 and no normal); empty if they do. */
    [[nodiscard]] std::string unfit_orientation() const;

    /** @return missing_eeg_reference() or unfit_orientation(); empty if an operator can be built. */
    [[nodiscard]] std::string refusal() const;

    /** Estimates the newest average with @p op and publishes it as "evoked_estimate"; on the side thread. */
    void publish_average(const Operator& op);

    /** Applies @p op; allocates nothing. */
    static void estimate(const Operator& op, const Eigen::Ref<const Eigen::MatrixXd>& data, int nave, Workspace& workspace,
                         Eigen::Ref<Eigen::MatrixXd> sources) noexcept MNE_NONBLOCKING;

    /** estimate() of an engine block with the operator process() holds, and the publication; allocates nothing. */
    void estimate_block(const BlockView& block, const BlockWriteView& sources) noexcept MNE_NONBLOCKING;

    /** The side thread: follows the observed results and the settings. */
    void run();

    /** Makes @p op the operator of a node that does not run; on the control side. */
    void install(std::shared_ptr<const Operator> op);

    Info m_info;                              /**< Measurement info of the data. */
    bool m_infoFromInput = false;             /**< Whether prepare() takes m_info from the input (a node created from Settings). */
    std::shared_ptr<const Forward> m_given;   /**< Forward solution as given or observed, shared with its publisher. */
    Settings m_settings;                      /**< Inverse method and regularization; control side. */
    std::array<double, 3> m_regularization{}; /**< lambda2, loose and depth as the parameters were set. */
    bool m_fixed = false;                     /**< Whether the forward solution has fixed orientations. */
    Eigen::VectorXd m_orient;                 /**< Orientation prior of each source component. */
    std::unique_ptr<Shared> m_shared;         /**< Control side and side thread: observed results, the operators, the lock. */

    // Real-time side
    const Operator* m_operator = nullptr;                /**< The operator process() applies. */
    Eigen::Index m_maxSamples = 0;                       /**< Most samples per block; 0 before prepare(). */
    Eigen::Index m_outputRows = 0;                       /**< Rows of the output: one per source. */
    Workspace m_workspace;                               /**< Intermediate products of process(), for the largest operator. */
    double m_timePoint = 0.0;                            /**< Real-time side: Settings::time_point. */
    double m_rejectEog = 150e-6;                         /**< Real-time side: Settings::reject_eog. */
    std::vector<Eigen::Index> m_eogRows;                 /**< EOG channels that are not bad. */
    std::uint64_t m_received = 0;                        /**< Samples received since prepare() or reset(). */
    std::atomic<std::uint64_t> m_rejected{0};            /**< Blocks rejected by their EOG. */
    std::atomic<bool> m_outputRead{true};                /**< Whether anyone reads the output (set_outputs_read()). */
    std::unique_ptr<LatestValue<Published>> m_published; /**< "estimate"; allocated by prepare(). */
};

} // namespace mne

#endif // ENGINE_SOURCE_ESTIMATE_STREAM_H
