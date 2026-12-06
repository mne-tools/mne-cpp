//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     connectivity_stream.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2018
 * @brief    Streaming functional connectivity over a sliding window of trials.
 *
 * ConnectivityStream estimates the connectivity networks of @ref mne::compute_connectivity (coherence,
 * imaginary coherence, PLI, wPLI, dwPLI, USPLI, PLV, correlation, ...) over the newest trials of a stream.
 * It keeps the tapered spectra and cross-spectra of every trial in the window together with their sums, so
 * a new trial costs its own spectra plus the final normalization, and the oldest trial is subtracted from
 * the sums instead of recomputing the rest. update() is synchronous: call it from whichever thread receives the
 * trials. As an engine node (since 3.0.0) it replaces the MNE Scan 2.x neuronalconnectivity plugin: process() cuts
 * the stream into trials and hands each to a worker thread of the node, which estimates and publishes the network.
 */

#ifndef ENGINE_CONNECTIVITY_STREAM_H
#define ENGINE_CONNECTIVITY_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/latest_value.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/network/connectivity_network.h>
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
 * The networks equal those @ref mne::compute_connectivity computes from the trials in the window.
 *
 * As an engine node (since 3.0.0), created from Settings, it takes its nodes from the measurement info of its input
 * (by default the first gradiometer of each pair that is not bad, as 2.x) and cuts the stream into trials of
 * trial_length seconds, whatever the block size. process() only copies the block into the trial being filled and,
 * when it is full, swaps it into a ring of trials that a worker thread of the node drains in order: the worker
 * estimates the network of the newest trials, restricts a spectral metric to the frequency band, normalizes it to its
 * largest weight and publishes it as "network" into a latest-value slot. A trial that finds the ring full is dropped
 * and counted (dropped_trials()). Live parameters: metric, trials, l_freq and h_freq with the next network (a new
 * metric republishes the window at once); window, trial_length and channels by restart.
 *
 * @brief Connectivity networks of the newest trials of a stream, updated trial by trial.
 *
 * @snippet ex_engine_streams/main.cpp rt_connectivity_usage
 */
class ENGINESHARED_EXPORT ConnectivityStream : public Node
{
public:
    /** @brief The node's settings, those of the 2.x plugin. @since 3.0.0 */
    struct Settings
    {
        std::string metric = "COR";     /**< One metric of compute_connectivity(), e.g. COR, COH, IMAGCOH, PLI, WPLI, PLV. */
        std::string window = "Hanning"; /**< Taper of the spectral metrics: Hanning or Ones. */
        int trials = 10;                /**< Newest trials a network is estimated from. */
        double trial_length = 1.0;      /**< Seconds per trial; trial_length * sfreq samples, rounded down. */
        double l_freq = 7.0;            /**< Lower edge in Hz of the band a spectral metric is averaged over. */
        double h_freq = 13.0;           /**< Upper edge in Hz of that band. */
        std::string channels = "grad";  /**< Nodes: grad (first gradiometer of each pair), mag, eeg or meeg; bad channels left out. */
    };

    /** @brief A network as the worker publishes it ("network"). @since 3.0.0 */
    struct Published
    {
        Eigen::MatrixXd matrix;  /**< Normalized connectivity of every pair of nodes, symmetric. */
        int used_freq_bins = 0;  /**< Frequency bins of the band; 0 for a time-domain metric. */
        std::uint64_t trial = 0; /**< Trials estimated so far, the newest included. */
    };

    //=========================================================================================================
    /**
     * @param[in] settings   Methods, sampling rate, FFT size, window type, frequency bins and node positions;
     *                       trials it already holds start the window.
     * @param[in] trials     Number of newest trials the networks are estimated from; 0 keeps every trial.
     */
    explicit ConnectivityStream(ConnectivityData settings, int trials = 0);

    //=========================================================================================================
    /**
     * A connectivity node that takes its nodes and sampling rate from its input in prepare(), as NodeRegistry
     * creates it.
     *
     * @param[in] settings   Metric, window, trials, trial length, band and channels.
     *
     * @since 3.0.0
     */
    explicit ConnectivityStream(Settings settings);

    /** Stops and joins the worker thread. */
    ~ConnectivityStream() override;
    ConnectivityStream(const ConnectivityStream&) = delete;
    ConnectivityStream& operator=(const ConnectivityStream&) = delete;

    //=========================================================================================================
    /**
     * Adds a trial, drops the oldest ones beyond the window, and estimates the networks. A trial of another
     * size than those in the window starts the window over.
     *
     * @param[in] trial   Channels by samples.
     *
     * @return One network per method of the settings.
     */
    [[nodiscard]] std::vector<ConnectivityNetwork> update(const Eigen::MatrixXd& trial);

    //=========================================================================================================
    /**
     * @return The networks of the trials in the window, e.g. after the methods changed; none for an empty
     *         window.
     */
    [[nodiscard]] std::vector<ConnectivityNetwork> networks();

    //=========================================================================================================
    /**
     * @param[in] trials   Number of newest trials the networks are estimated from; 0 keeps every trial.
     */
    void set_trial_count(int trials);

    //=========================================================================================================
    /**
     * @return The settings with the trials of the window, to change the methods, frequency bins or window
     *         type; the kept spectra stay valid for a change of methods.
     */
    [[nodiscard]] ConnectivityData& settings();

    //=========================================================================================================
    /**
     * Forgets every trial; in a graph, the trial being filled too.
     */
    void reset() noexcept override;

    /**
     * @return Type "connectivity_stream", input "in", no output; allocation-free (since 3.0.0): the networks are
     *         estimated on the node's worker thread.
     * @since 3.0.0
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * For a node created from Settings: picks the nodes and sets up the estimate from the input's measurement info.
     * Allocates the trial being filled and the ring of trials, and starts the worker thread.
     *
     * @param[in] inputs        One signal (with measurement info for a node created from Settings).
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input, no measurement info, no node).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Copies the block's node channels into the trial being filled and hands every completed trial to the worker;
     * allocates nothing.
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

    //=========================================================================================================
    /**
     * Waits until the worker has estimated every trial handed to it.
     *
     * @param[in] timeout   Longest wait.
     *
     * @return Whether the worker is idle.
     *
     * @since 3.0.0
     */
    bool wait_for_trials(std::chrono::nanoseconds timeout) const;

    /** @return Trials dropped because the worker's ring was full. @since 3.0.0 */
    [[nodiscard]] std::uint64_t dropped_trials() const noexcept;

    /** @return The rows of the input that are the network's nodes, after prepare(). @since 3.0.0 */
    [[nodiscard]] const std::vector<int>& picks() const noexcept;

    //=========================================================================================================
    /**
     * @return The live parameters: metric, trials, l_freq and h_freq with the next network; window, trial_length and
     *         channels by restart. The descriptions NodeRegistry gives for "connectivity_stream".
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
     * Applies metric, trials, l_freq or h_freq for the worker's next network, under its lock.
     *
     * @param[in] id      metric, trials, l_freq or h_freq.
     * @param[in] value   The new value.
     *
     * @return nullptr (applied), or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::unique_ptr<ParameterChange>> stage_parameter(std::string_view id, const NodeParameterValue& value) override;

    //=========================================================================================================
    /**
     * @param[in] id      window, trial_length or channels.
     * @param[in] value   The new value.
     *
     * @return A new node with the other settings of this one, or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<Node>> replacement(std::string_view id, const NodeParameterValue& value) const override;

    /** @return One result, "network" (ResultKind::Connectivity). @since 3.0.0 */
    [[nodiscard]] std::vector<PublishedResultInfo> published_results() const override;

    //=========================================================================================================
    /**
     * @param[in] name   "network".
     *
     * @return name, kind, version, sample, metric, nodes, used_freq_bins and trial of the newest network, or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> result_summary(std::string_view name) const override;

    //=========================================================================================================
    /**
     * Reads the network the worker published last, on any thread while the graph runs.
     *
     * @param[out] network   Receives the network.
     *
     * @return The version of the publication (1 for the first), or 0 before the first network or prepare().
     *
     * @since 3.0.0
     */
    std::uint64_t latest(Published& network) const;

private:
    struct Worker;

    void trim();

    /** Publishes the network of the metric, band-limited and normalized; on the worker, its lock held. */
    void publish_network(std::vector<ConnectivityNetwork> estimated, std::uint64_t sample);

    /** Copies a block into the trial being filled, handing full trials to the worker; allocates nothing. */
    void add_block(const BlockView& block) noexcept MNE_NONBLOCKING;

    ConnectivityData m_settings;                         /**< Settings and the trials of the window. */
    int m_trials = 0;                                    /**< Window length in trials; 0 for every trial. */
    Settings m_node;                                     /**< The settings of a node created from Settings. */
    bool m_fromSettings = false;                         /**< Created from Settings: prepare() picks the nodes. */
    std::vector<int> m_picks;                            /**< Rows of the input that are the nodes. */
    Eigen::MatrixXd m_filling;                           /**< The trial being filled, nodes by trial samples. */
    Eigen::Index m_filled = 0;                           /**< Samples in it. */
    std::uint64_t m_received = 0;                        /**< Samples received since prepare() or reset(). */
    std::unique_ptr<Worker> m_worker;                    /**< Thread, ring of trials and the lock of the estimate. */
    std::unique_ptr<LatestValue<Published>> m_published; /**< The latest-value slot of "network"; allocated by prepare(). */
};

} // namespace mne

#endif // ENGINE_CONNECTIVITY_STREAM_H
