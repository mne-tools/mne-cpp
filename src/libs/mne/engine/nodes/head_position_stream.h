//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     head_position_stream.h
 * @author   Chiran Doshi <chiran.doshi@childrens.harvard.edu>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March, 2015
 * @brief    Continuous head position tracking from the HPI coil signals of streaming MEG data.
 *
 * HeadPositionStream fits the HPI coils of @ref mne::HPIFit over a window of the newest samples each time a hop of
 * new samples has arrived, so the head position is current to within one hop rather than one window. Each
 * fit starts from the last accepted head position; a fit whose mean coil error exceeds the limit is
 * reported but neither moves the head position nor seeds the next fit. update() is synchronous: call it from
 * whichever thread receives the data. In an engine graph the node fits asynchronously by default (since 3.0.0):
 * process() only writes the block into the window and hands a due window to a fit thread of the node, so the
 * real-time thread neither waits for nor allocates in the iterative fit.
 */

#ifndef ENGINE_HEAD_POSITION_STREAM_H
#define ENGINE_HEAD_POSITION_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/core/dig_point_set.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/inv/hpi/hpi_data_updater.h>
#include <mne/inv/hpi/hpi_fit.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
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
 * @brief A fit of the head position made on the fit thread of HeadPositionStream: the fit and its window.
 *
 * @snippet ex_engine_streams/main.cpp rt_hpi_usage
 *
 * @since 3.0.0
 */
struct HeadPositionFit
{
    std::uint64_t end_sample = 0; /**< First sample after the window, as counted from the first sample the node received. */
    HPIFit fit;                   /**< The fit of the window, accepted or not. */
    bool accepted = false;        /**< Whether the fit moved the head position. */
};

//=============================================================================================================
/**
 * Head position of a streaming MEG recording, fitted from its HPI coils over a sliding window.
 *
 * Asynchronous fitting (Settings::asynchronous, the default in a graph): process() writes the block into the
 * window, a ring prepare() allocated, and when a fit is due and the node's fit thread is idle, copies the window
 * into a buffer of that thread and posts it, all without allocating or waiting; the fit thread polls for posted
 * windows, fits them like update() and queues the results, which take_fits() returns. The first window ends at the
 * window length, then one window is due per hop, independently of block size. Each window missed because the fit
 * thread is busy increments skipped_fits() without delaying the block or shifting the next hop.
 * Each fit starts from the last accepted one, as in update(); asynchronous results depend on which
 * windows were fitted, so offline runs that must be reproducible set Settings::asynchronous to false, which fits
 * on the engine's thread like update() (and, the fit allocating, makes the node not allocation-free). The engine's
 * event ring (CompiledGraph::take_events()) is the graph's; results come from the node.
 *
 * As a node (since 3.0.0) it replaces the MNE Scan 2.x hpi plugin: every accepted fit is published as "head_position"
 * into a latest-value slot (latest(), result_summary()), with movement and rotation relative to the initial device-to-head
 * transform of the measurement info. A large movement flags the fit without changing that reference. The live parameters are
 * the 2.x settings: coil_frequencies, window, hop, continuous, max_error, movement_threshold, rotation_threshold, ssp
 * and compensator. Unlike 2.x, the movement threshold is compared in the unit it is given in (mm): 2.x compared the
 * movement in m with the threshold in mm, so only rotations could flag a large head movement.
 *
 * @brief Head position of a streaming MEG recording, fitted from its HPI coils over a sliding window.
 *
 * @snippet ex_engine_streams/main.cpp rt_hpi_usage
 */
class ENGINESHARED_EXPORT HeadPositionStream : public Node
{
public:
    /** @brief Coil frequencies and the sliding window. */
    struct Settings
    {
        std::vector<int> coil_frequencies; /**< Hz in digitized coil order; empty uses measured tones, or VectorView defaults when absent. */
        int window = 1000;                 /**< Samples per fit. */
        int hop = 200;                     /**< New samples between fits; at most the window. */
        double max_error = 0.01;           /**< Mean coil error in m up to which a fit is accepted. */
        bool asynchronous = true;          /**< In a graph, fit on the node's fit thread; false fits in process(). @since 3.0.0 */
        double movement_threshold = 0.003; /**< Movement in m since the reference above which a fit is a large movement. @since 3.0.0 */
        double rotation_threshold = 5.0;   /**< Rotation in degrees since the reference above which a fit is a large movement. @since 3.0.0 */
        bool continuous = true;            /**< Fit every hop; false fits one window and keeps that head position. @since 3.0.0 */
    };

    /** @brief An accepted fit as the node publishes it ("head_position"). @since 3.0.0 */
    struct Published
    {
        Eigen::Matrix4d dev_head_t = Eigen::Matrix4d::Identity(); /**< Device to head transformation of the fit. */
        std::vector<double> errors;                               /**< Distance in m between each fitted and digitized coil. */
        Eigen::VectorXd gof;                                      /**< Goodness of fit per coil. */
        std::vector<int> coil_frequencies;                        /**< Effective Hz per digitized coil. @since 3.0.0 */
        double movement = 0.0;                                    /**< Movement in m since the reference position. */
        double rotation = 0.0;                                    /**< Rotation in degrees since the reference position. */
        double movement_threshold_mm = 0.0;                       /**< Translation limit of this fit in mm. @since 3.0.0 */
        double rotation_threshold_deg = 0.0;                      /**< Rotation limit of this fit in degrees. @since 3.0.0 */
        bool large_movement = false;                              /**< Movement or rotation from the initial pose above its threshold. */
        std::uint64_t end_sample = 0;                             /**< First sample after the fitted window, counted from the node's first sample. */
    };

    //=========================================================================================================
    /**
     * @param[in] info       Measurement info with the MEG channels, the digitized HPI coils and the initial
     *                       device to head transformation.
     * @param[in] settings   Coil frequencies and the sliding window.
     */
    HeadPositionStream(std::shared_ptr<Info> info, Settings settings);

    //=========================================================================================================
    /**
     * A head position node that takes the measurement info from its input in prepare(), as NodeRegistry creates it.
     *
     * @param[in] settings   Coil frequencies, the sliding window and the thresholds.
     *
     * @since 3.0.0
     */
    explicit HeadPositionStream(Settings settings);

    /** Stops and joins the fit thread. */
    ~HeadPositionStream() override;
    HeadPositionStream(const HeadPositionStream&) = delete;
    HeadPositionStream& operator=(const HeadPositionStream&) = delete;

    //=========================================================================================================
    /**
     * Adds a block of data and fits the newest window once a hop of new samples has arrived.
     *
     * @param[in] data   All channels of the measurement info by samples.
     *
     * @return The fit of the newest window, accepted or not, if one was due; none if fewer than three coil
     *         frequencies are set or the data has another channel count.
     */
    [[nodiscard]] std::optional<HPIFit> update(const Eigen::MatrixXd& data);

    //=========================================================================================================
    /**
     * @param[in] fit   A fit returned by update().
     *
     * @return Whether the fit was accepted as the new head position.
     */
    [[nodiscard]] bool accepted(const HPIFit& fit) const;

    //=========================================================================================================
    /**
     * @param[in] maxError   Mean coil error in m up to which a fit is accepted.
     */
    void set_max_error(double maxError);

    //=========================================================================================================
    /**
     * @return The device to head transformation of the last accepted fit, or the initial one; a copy, since the
     *         fit thread may replace it (by value since 3.0.0).
     */
    [[nodiscard]] Transform head_transform() const;

    //=========================================================================================================
    /**
     * @param[in] projectors   SSP and compensation projectors, all channels by all channels; identity by default.
     */
    void set_projectors(Eigen::MatrixXd projectors);

    //=========================================================================================================
    /**
     * @param[in] frequencies   HPI coil frequencies in Hz.
     */
    void set_coil_frequencies(std::vector<int> frequencies);

    //=========================================================================================================
    /**
     * @return The coil frequencies, reordered to the digitized coils after order_coil_frequencies().
     */
    [[nodiscard]] const std::vector<int>& coil_frequencies() const;

    //=========================================================================================================
    /**
     * Assigns the coil frequencies to the digitized coils on the next fit.
     */
    void order_coil_frequencies();

    //=========================================================================================================
    /**
     * Takes over changed bad channels of the measurement info.
     *
     * @param[in] info   Measurement info of the data.
     */
    void set_info(std::shared_ptr<Info> info);

    //=========================================================================================================
    /**
     * @param[in] window   Samples per fit.
     * @param[in] hop      New samples between fits; at most the window.
     */
    void set_window(int window, int hop);

    //=========================================================================================================
    /**
     * Forgets the buffered samples and starts the next fit without a head position.
     */
    void reset() noexcept override;

    /**
     * @return Type "head_position_stream", input "in", no output; allocation-free when it fits asynchronously,
     *         otherwise not: the iterative coil fit allocates.
     * @since 3.0.0
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Checks that the input has the channels of the measurement info; when fitting asynchronously, allocates the
     * window of the fit thread and starts the thread.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input, another channel count).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Adds the block to the window and hands a due fit to the fit thread (asynchronous; allocates nothing) or fits
     * it with update() (synchronous); the head position is read with head_transform().
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch / Failed.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    //=========================================================================================================
    /**
     * @return The fits made since the last call, oldest first, by the fit thread or, fitting synchronously, by
     *         process(); at most the newest 256 are kept. Thread-safe; allocates.
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<HeadPositionFit> take_fits();

    //=========================================================================================================
    /**
     * Waits until the fit thread has no posted or running fit.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Whether the fit thread is idle.
     * @since 3.0.0
     */
    bool wait_for_fits(std::chrono::nanoseconds timeout) const;

    /** @return Fits the fit thread made. @since 3.0.0 */
    [[nodiscard]] std::uint64_t completed_fits() const noexcept;

    /** @return Scheduled windows missed because the fit thread was busy, over the node's lifetime. @since 3.0.0 */
    [[nodiscard]] std::uint64_t skipped_fits() const noexcept;

    //=========================================================================================================
    /**
     * Replaces the digitized points (HPI coils, fiducials) of the measurement info, e.g. from a digitizer file; before
     * prepare() they are applied to the info the node takes from its input.
     *
     * @param[in] points   The digitized points.
     *
     * @since 3.0.0
     */
    void set_digitizers(DigPointSet points);

    //=========================================================================================================
    /**
     * @return The live parameters: coil_frequencies, max_error (mm), movement_threshold (mm), rotation_threshold
     *         (degrees), ssp and compensator take effect with the next fit; hop and continuous at a block boundary;
     *         window by restart. The descriptions NodeRegistry gives for "head_position_stream".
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
     * @return The value set last, in the parameter's unit, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<NodeParameterValue> parameter(std::string_view id) const override;

    //=========================================================================================================
    /**
     * Applies a parameter of the next fit at once (on the fit thread's side, under its lock) or stages hop or
     * continuous for a block boundary.
     *
     * @param[in] id      A parameter of parameter_infos() other than window.
     * @param[in] value   The new value.
     *
     * @return The change, nullptr for one already applied, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    //=========================================================================================================
    /**
     * @param[in] id      "window".
     * @param[in] value   Samples per fit.
     *
     * @return A new node with the other settings of this one and a new window, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

    /** @return One result, "head_position" (ResultKind::HeadPosition). @since 3.0.0 */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "head_position".
     *
     * @return name, kind, version, sample, dev_head_t (16 numbers, row major), mean_error (mm), movement (mm), rotation
     *         (degrees), large_movement and coil_frequencies (Hz in digitized order) of the newest accepted fit, plus
     *         completed_fits and skipped_fits even before an accepted fit, or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the accepted fit the node published last, on any thread while the graph runs.
     *
     * @param[out] position   Receives the fit.
     *
     * @return The version of the publication (1 for the first), or 0 before the first accepted fit or prepare().
     *
     * @since 3.0.0
     */
    std::uint64_t latest(Published& position) const;

private:
    struct FitThread;

    /** @brief Whether the node fits every hop or one window: the real-time side's state, swapped at a block boundary. */
    struct FitMode
    {
        bool continuous = true; /**< Fit every hop. */
        bool fitted = false;    /**< Without continuous: the one window was fitted. */
    };

    /** Takes over m_info: the channel selection, the projectors, the window and the start of the first fit. */
    void initialize();

    /** Resolves an empty frequency override against the current input. Fit lock held. */
    void resolve_frequencies();

    /** @return The SSP and compensation projectors of m_info as the ssp and compensator settings ask; identity else. */
    [[nodiscard]] Eigen::MatrixXd make_projectors() const;

    /** Measures an accepted fit against the initial device-to-head transform. Fit lock held. */
    void track_movement(HPIFit& fit) const;

    /** Publishes an accepted fit into the slot of prepare(); on the thread that fitted. */
    void publish_fit(const HPIFit& fit, std::uint64_t end);

    //=========================================================================================================
    /**
     * Writes @p data into the window and counts the samples since the last fit; allocates nothing.
     *
     * @param[in] data   All channels of the measurement info by samples.
     *
     * @return Whether a fit is due.
     */
    bool add_samples(const Eigen::Ref<const Eigen::MatrixXd>& data) noexcept MNE_NONBLOCKING;

    /** add_samples() of an engine block; allocates nothing. */
    bool add_samples(const BlockView& block) noexcept MNE_NONBLOCKING;

    /** Copies the window into @p window, oldest sample first; allocates nothing. */
    void copy_window(Eigen::Ref<Eigen::MatrixXd> window) const noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Fits a window, starting from the last accepted fit, and takes the fit over and publishes it if it is accepted;
     * allocates. The caller holds the fit lock.
     *
     * @param[in] window   All channels by the samples of one window, oldest first.
     * @param[in] end      First sample after the window, counted from the node's first sample.
     *
     * @return The fit, or none if fewer than three coil frequencies are set.
     */
    std::optional<HPIFit> fit_window(const Eigen::MatrixXd& window, std::uint64_t end);

    /** Hands the window to the fit thread if it is idle; allocates nothing. */
    void post_fit() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Fits the current window in a RealtimeExemption: a due fit allocates.
     *
     * @return Nothing, or Failed.
     */
    BlockResult fit_synchronously() noexcept MNE_NONBLOCKING;

    std::shared_ptr<Info> m_info;                        /**< Measurement info of the data; null until prepare() for a node created without it. */
    Settings m_settings;                                 /**< Coil frequencies and the sliding window. */
    std::optional<HPIDataUpdater> m_updater;             /**< Channel selection, projectors and digitized coils. */
    Eigen::MatrixXd m_projectors;                        /**< SSP and compensation projectors. */
    Eigen::MatrixXd m_ring;                              /**< The newest samples, written cyclically. */
    Eigen::Index m_next = 0;                             /**< Column of the ring the next sample goes to. */
    Eigen::Index m_filled = 0;                           /**< Samples in the ring. */
    Eigen::Index m_sinceFit = 0;                         /**< Samples since the last fit. */
    bool m_order = false;                                /**< Whether the next fit orders the coil frequencies. */
    HPIFit m_last;                                       /**< Last accepted fit, the start of the next one. */
    Transform m_initial;                                 /**< Device to head transformation of the measurement info. */
    std::atomic<bool> m_fitReset{false};                 /**< reset() ran: the next fit starts from the sensors alone. */
    std::uint64_t m_received = 0;                        /**< Samples received since the start or reset(). */
    std::unique_ptr<FitThread> m_fitThread;              /**< Asynchronous fitting: thread, window, results, lock. */
    std::optional<DigPointSet> m_digitizers;             /**< Digitized points replacing those of the info. */
    bool m_ssp = false;                                  /**< Apply the SSP projectors of the info (all of them on) in the fit. */
    int m_compensator = 0;                               /**< CTF/BabyMEG compensation grade applied in the fit; 0 for none. */
    FitMode m_mode;                                      /**< Real-time side: every hop or one window. */
    int m_hop = 0;                                       /**< Control side: the hop set last. */
    bool m_continuous = true;                            /**< Control side: continuous as set last. */
    std::unique_ptr<LatestValue<Published>> m_published; /**< The latest-value slot of "head_position"; allocated by prepare(). */
};

} // namespace mne

#endif // ENGINE_HEAD_POSITION_STREAM_H
