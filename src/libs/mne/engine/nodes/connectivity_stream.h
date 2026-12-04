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
 * the sums instead of recomputing the rest. It is synchronous: call it from whichever thread receives the
 * trials.
 */

#ifndef ENGINE_CONNECTIVITY_STREAM_H
#define ENGINE_CONNECTIVITY_STREAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine_global.h>
#include <mne/engine/node.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/network/connectivity_network.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Connectivity networks of the newest trials of a stream, updated trial by trial.
 *
 * The networks equal those @ref mne::compute_connectivity computes from the trials in the window.
 *
 * @snippet ex_engine_streams/main.cpp rt_connectivity_usage
 */
class ENGINESHARED_EXPORT ConnectivityStream : public Node
{
public:
    //=========================================================================================================
    /**
     * @param[in] settings   Methods, sampling rate, FFT size, window type, frequency bins and node positions;
     *                       trials it already holds start the window.
     * @param[in] trials     Number of newest trials the networks are estimated from; 0 keeps every trial.
     */
    explicit ConnectivityStream(ConnectivityData settings, int trials = 0);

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
     * Forgets every trial.
     */
    void reset() noexcept override;

    /**
     * @return Type "connectivity_stream", input "in", no output; not allocation-free: the metrics keep running
     *         sums over the window, so each trial is transformed, with allocations, when it arrives.
     * @since 3.0.0
     */
    [[nodiscard]] NodeSpec spec() const override;

    //=========================================================================================================
    /**
     * Checks the input; the trials keep their shape from the first block on.
     *
     * @param[in] inputs        One signal.
     * @param[in] max_samples   Most samples per block.
     *
     * @return No outputs, or ShapeMismatch (not one input).
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Eigen::Index max_samples) override;

    //=========================================================================================================
    /**
     * Adds the block as one trial with update(); the networks are read with networks().
     *
     * @param[in] inputs    One block.
     * @param[in] outputs   None.
     *
     * @return Nothing, or NotPrepared / ShapeMismatch / Failed.
     *
     * @since 3.0.0
     */
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING override;

private:
    void trim();

    //=========================================================================================================
    /**
     * Adds the block as one trial with update(), in a RealtimeExemption: it allocates.
     *
     * @param[in] trial   Channels by samples.
     *
     * @return Nothing, or Failed.
     */
    BlockResult add_trial(const BlockView& trial) noexcept MNE_NONBLOCKING;

    ConnectivityData m_settings; /**< Settings and the trials of the window. */
    int m_trials = 0;            /**< Window length in trials; 0 for every trial. */
};

} // namespace mne

#endif // ENGINE_CONNECTIVITY_STREAM_H
