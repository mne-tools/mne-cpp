//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     connectivity_stream.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2018
 * @brief    Definition of the ConnectivityStream Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "connectivity_stream.h"

#include <mne/base/realtime.h>
#include <mne/connectivity/compute_connectivity.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <exception>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ConnectivityStream::ConnectivityStream(ConnectivityData settings, int trials)
: m_settings(std::move(settings))
, m_trials(trials)
{
    m_settings.set_keep_trial_data(true);
    trim();
}

//=============================================================================================================

std::vector<ConnectivityNetwork> ConnectivityStream::update(const MatrixXd& trial)
{
    if (!m_settings.empty() && (trial.rows() != m_settings.at(0).matData.rows() || trial.cols() != m_settings.at(0).matData.cols())) {
        m_settings.clearAllData();
    }
    m_settings.append(trial);
    trim();
    return compute_connectivity(m_settings);
}

//=============================================================================================================

std::vector<ConnectivityNetwork> ConnectivityStream::networks()
{
    if (m_settings.empty()) {
        return {};
    }
    return compute_connectivity(m_settings);
}

//=============================================================================================================

void ConnectivityStream::set_trial_count(int trials)
{
    m_trials = trials;
    trim();
}

//=============================================================================================================

ConnectivityData& ConnectivityStream::settings()
{
    return m_settings;
}

//=============================================================================================================

void ConnectivityStream::reset() noexcept
{
    m_settings.clearAllData();
}

//=============================================================================================================

void ConnectivityStream::trim()
{
    if (m_trials > 0 && m_settings.size() > m_trials) {
        m_settings.removeFirst(m_settings.size() - m_trials);
    }
}

//=============================================================================================================

NodeSpec ConnectivityStream::spec() const
{
    // The metrics allocate per trial; see add_trial()
    return {.type = "connectivity_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = false};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> ConnectivityStream::prepare(std::span<const SignalInfo> inputs, Eigen::Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("connectivity has one input, not {}", inputs.size()));
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult ConnectivityStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (inputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    return add_trial(inputs.front());
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult ConnectivityStream::add_trial(const BlockView& trial) noexcept MNE_NONBLOCKING
{
    // Known to allocate (NodeSpec::allocation_free is false): the metrics keep running sums over the trials of
    // the window in ConnectivityData, so every trial is transformed when it arrives, and their spectra and
    // cross-spectra are allocated per trial. Without allocations, and with the same sums, needs preallocated
    // streaming spectra and cross-spectra for every metric of mne_connectivity, a rewrite of the metrics that would
    // have to be validated against MNE-Python again; until then the node stays flagged. A side path as in
    // HeadPositionStream does not fit here: the sums need every trial in order, so a busy fit thread could only
    // queue trials, not skip them.
    const RealtimeExemption exemption;
    try {
        static_cast<void>(update(trial.data()));
    } catch (const std::exception&) {
        return std::unexpected(EngineErrorCode::Failed);
    }
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END
