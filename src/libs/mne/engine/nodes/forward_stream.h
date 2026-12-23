//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     forward_stream.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <ruben.doerfel@tu-ilmenau.de>;
 *           Johannes Vorwerk <j.vorw01@gmail.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ForwardStream: a forward solution that follows the head position, recomputed on a side thread.
 *
 * The engine node that replaces the MNE Scan 2.x rtfwd plugin (T4.2, D39). It computes the forward solution of the
 * measurement's sensors with mne_fwd's ForwardSolver and, observing the head position a HeadPositionStream publishes,
 * computes it again for the new head position when the head moved more than a threshold. The computation runs on a
 * thread of the node, never on the real-time thread; the newest solution is published as "forward" for the nodes
 * that observe it (SourceEstimateStream).
 */

#ifndef ENGINE_FORWARD_STREAM_H
#define ENGINE_FORWARD_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/core/info.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/fwd/forward.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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

//=============================================================================================================
/**
 * The forward solution of a streaming measurement, kept current with the head position.
 *
 * The first solution is computed by compute(): by NodeRegistry when the setup names the measurement file ("meas"),
 * otherwise in prepare() from the input's measurement info. A node that observes a HeadPositionStream
 * (observe("head_position", ...), the attribute head_position_from) follows its accepted fits on a thread of its own:
 * when the head moved more than movement_threshold (mm) or rotated more than rotation_threshold (degrees) since the
 * head position of the current solution, and recompute is on, the MEG part is computed again for the new head
 * position (ForwardSolver::updateHeadPos()) into a new solution, which is published; consumers keep the one they
 * hold (2.x changed the emitted solution in place). With clustering on, every solution is clustered by the cortical
 * parcellation of atlas (aparc.a2009s) into clusters of at most cluster_size sources, with the k-means seeded by seed
 * (2.x seeded randomly and crashed on computed solutions). process() does nothing on the real-time thread.
 *
 * @brief A forward solution that follows the head position, recomputed on a side thread and published.
 *
 * @snippet ex_engine_scan/main.cpp forward_stream_usage
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT ForwardStream : public Node
{
public:
    /** @brief The model files and the settings of the 2.x plugin. @since 3.0.0 */
    struct Settings
    {
        std::string bem{};                 /**< BEM solution file (-bem-sol.fif or -bem.fif). */
        std::string src{};                 /**< Source space file. */
        std::string mri_head{};            /**< MRI <-> head transformation file (-trans.fif). */
        std::string meas{};                /**< Measurement file of the sensors; empty: the input's measurement info. */
        std::string atlas{};               /**< Directory with ?h.aparc.a2009s.annot, for clustering. */
        bool include_meg = true;           /**< Compute the MEG part. */
        bool include_eeg = true;           /**< Compute the EEG part. */
        bool accurate = true;              /**< Accurate coil definitions. */
        double mindist = 5.0;              /**< Minimum distance in mm of the sources from the inner skull. */
        std::string eeg_model = "Default"; /**< EEG sphere model name. */
        bool recompute = true;             /**< Compute again when the head moved. */
        double movement_threshold = 3.0;   /**< Movement in mm since the solution's head position that recomputes it. */
        double rotation_threshold = 5.0;   /**< Rotation in degrees since the solution's head position that recomputes it. */
        bool clustering = false;           /**< Publish the solution clustered. */
        int cluster_size = 200;            /**< Most sources per cluster (2.x called it ncluster). */
        std::int64_t seed = 0;             /**< Seed of the clustering's k-means. */
    };

    /** @brief A solution as the node publishes it ("forward"). @since 3.0.0 */
    struct Published
    {
        std::shared_ptr<const Forward> forward{};                 /**< The full solution unless clustering succeeded. */
        Eigen::Matrix4d dev_head_t = Eigen::Matrix4d::Identity(); /**< Device to head transformation it was computed for. */
        bool clustered = false;                                   /**< Whether it is clustered. */
        std::uint64_t computation = 0;                            /**< Solutions computed so far, this one included. */
    };

    //=========================================================================================================
    /**
     * @param[in] settings   Model files and settings.
     */
    explicit ForwardStream(Settings settings);

    /** Stops and joins the side thread. */
    ~ForwardStream() override;
    ForwardStream(const ForwardStream&) = delete;
    ForwardStream& operator=(const ForwardStream&) = delete;

    //=========================================================================================================
    /**
     * Computes the first solution, on the calling thread, and publishes it; does nothing if there is one.
     *
     * @param[in] info   Measurement info of the sensors; null to read it from Settings::meas.
     *
     * @return Nothing, or InvalidParameter (no measurement, a model file that cannot be read) / Failed.
     */
    [[nodiscard]] EngineExpected<void> compute(std::shared_ptr<const Info> info = nullptr);

    //=========================================================================================================
    /**
     * @return The newest solution, clustered if clustering succeeded; null before compute().
     */
    [[nodiscard]] std::shared_ptr<const Forward> forward() const;

    //=========================================================================================================
    /**
     * Hands a head position to the side thread, as an observed HeadPositionStream does; the solution is computed
     * again if it moved more than the thresholds.
     *
     * @param[in] dev_head_t   Device to head transformation.
     */
    void set_head_position(const Eigen::Matrix4d& dev_head_t);

    //=========================================================================================================
    /**
     * Waits until the side thread has handled every head position and setting it was given.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Whether the side thread is idle.
     */
    bool wait_until_idle(std::chrono::nanoseconds timeout) const;

    /** @return Type "forward_stream", input "in", no output, allocation-free (it computes on its side thread). */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Computes the first solution from the input's measurement info if there is none, and starts the side thread.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch / InvalidParameter / Failed.
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Does nothing: the solution follows the head position on the side thread.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared.
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    /** Keeps the solution. */
    void reset() noexcept override;

    //=========================================================================================================
    /**
     * @param[in] data        "head_position".
     * @param[in] publisher   A HeadPositionStream.
     *
     * @return Nothing, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<void> observe(std::string_view data, const std::shared_ptr<Node>& publisher) override;

    //=========================================================================================================
    /**
     * @return The live parameters, all applied by the side thread: recompute, movement_threshold (mm),
     *         rotation_threshold (degrees), clustering, cluster_size and seed republish or recompute when they matter;
     *         include_meg, include_eeg, accurate and mindist (mm) compute the solution anew. The descriptions
     *         NodeRegistry gives for "forward_stream".
     */
    [[nodiscard]] static std::vector<NodeParameterInfo> parameter_infos();

    /** @return parameter_infos(). */
    [[nodiscard]] std::vector<NodeParameterInfo> parameters() const override;

    //=========================================================================================================
    /**
     * @param[in] id   A parameter of parameter_infos().
     *
     * @return The value set last, or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Applies a parameter for the side thread: clustering, cluster_size and seed republish the solution; include_meg,
     * include_eeg, accurate and mindist compute it anew.
     *
     * @param[in] id      A parameter of parameter_infos().
     * @param[in] value   The new value.
     *
     * @return nullptr (applied), or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    /** @return One result, "forward" (ResultKind::Other). */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "forward".
     *
     * @return name, kind, version, sample, nchan, nsource, clustered, computation and dev_head_t (16 numbers, row major)
     *         of the newest solution, or UnknownData.
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the solution the node published last, on any thread.
     *
     * @param[out] published   Receives the solution.
     *
     * @return The version of the publication (1 for the first), or 0 before the first.
     */
    std::uint64_t latest(Published& published) const;

private:
    struct State;

    /** The side thread's loop: follows the head position and the settings. */
    void run();

    /** Clusters @p full if clustering is on and publishes it; the state lock held. */
    void publish(const std::shared_ptr<const Forward>& full, const Eigen::Matrix4d& dev_head_t);

    std::unique_ptr<State> m_state; /**< Settings, solver, solutions, observed head position, side thread, lock. */
};

} // namespace mne

#endif // ENGINE_FORWARD_STREAM_H
