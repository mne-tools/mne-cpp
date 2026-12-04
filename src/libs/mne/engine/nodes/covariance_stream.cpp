//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     covariance_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Felix Arndt <Felix.Arndt@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Definition of the CovarianceStream Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "covariance_stream.h"

#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

CovarianceStream::CovarianceStream(const Info& info, double halfLife)
: m_info(info)
, m_halfLife(halfLife)
{
    select_channels();
}

//=============================================================================================================

CovarianceStream::CovarianceStream(double halfLife)
: m_halfLife(halfLife)
{
}

//=============================================================================================================

void CovarianceStream::select_channels()
{
    m_picks.clear();
    for (int i = 0; i < std::ssize(m_info.chs); ++i) {
        if (m_info.chs[i].kind == FIFFV_MEG_CH || m_info.chs[i].kind == FIFFV_EEG_CH) {
            m_picks.push_back(i);
        }
    }
    if (m_picks.empty()) {
        m_picks.resize(m_info.chs.size());
        std::iota(m_picks.begin(), m_picks.end(), 0);
    }
    m_decay = 1.0;
    if (std::isfinite(m_halfLife)) {
        if (m_halfLife > 0.0 && m_info.sfreq > 0.0) {
            m_decay = std::exp2(-1.0 / (m_halfLife * m_info.sfreq));
        } else {
            Log::warning("[CovarianceStream] A half-life needs a positive half-life and sampling rate; every sample counts the same.");
        }
    }
}

//=============================================================================================================

NodeSpec CovarianceStream::spec() const
{
    return {.type = "covariance_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> CovarianceStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a covariance has one input, not {}", inputs.size()));
    }
    if (m_info.chs.empty()) {
        if (!inputs.front().info) {
            return engine_error(EngineErrorCode::ShapeMismatch, "a covariance needs the measurement info of its input");
        }
        m_info = *inputs.front().info;
        select_channels();
    }
    if (inputs.front().channels != std::ssize(m_info.chs)) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("the input has {} channels, the measurement info {}", inputs.front().channels, m_info.chs.size()));
    }
    m_estimate = RecursiveCovariance(std::ssize(m_picks), max_samples, m_decay);
    m_prepared = true;
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult CovarianceStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != std::ssize(m_info.chs) || inputs.front().samples() > m_estimate.max_samples()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (!accumulate(inputs.front())) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    return {};
}

//=============================================================================================================

void CovarianceStream::update(const Ref<const MatrixXd>& data)
{
    const Index n = data.cols();
    const auto nchan = std::ssize(m_info.chs);
    const auto used = std::ssize(m_picks);
    if (n == 0) {
        return;
    }
    if (used == 0 || (data.rows() != nchan && data.rows() != used)) {
        Log::warning("[CovarianceStream::update] Ignoring a block of {} channels; expected {} or {}.", data.rows(), nchan, used);
        return;
    }
    if (m_estimate.channels() != used || m_estimate.decay() != m_decay) {
        m_estimate = RecursiveCovariance(used, n, m_decay);
    }
    m_estimate.reserve(n);
    static_cast<void>(accumulate(data));
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
bool CovarianceStream::accumulate(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // The view becomes an Eigen::Ref, whose constructor the effect analysis cannot see through; it allocates nothing
    return accumulate(block.data());
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

bool CovarianceStream::accumulate(const Ref<const MatrixXd>& data) noexcept MNE_NONBLOCKING
{
    // Every buffer is allocated before: by prepare() for the engine, by update() otherwise
    if (data.rows() == m_estimate.channels()) {
        return m_estimate.update(data);
    }
    return m_estimate.update(data, m_picks);
}

//=============================================================================================================

std::optional<Covariance> CovarianceStream::covariance() const
{
    // The reliability-weights correction of numpy.cov; zero for a single sample
    const double dof = m_estimate.degrees_of_freedom();
    if (dof <= 0.0) {
        return std::nullopt;
    }
    Covariance cov;
    cov.data = m_estimate.covariance();
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.diag = false;
    cov.dim = static_cast<int>(cov.data.rows());
    cov.names.reserve(m_picks.size());
    for (const int pick : m_picks) {
        cov.names.push_back(m_info.ch_names[static_cast<std::size_t>(pick)]);
    }
    cov.projs = m_info.projs;
    cov.bads = m_info.bads;
    cov.nfree = static_cast<int>(std::lround(m_estimate.weight() * m_estimate.weight() / m_estimate.weight_squared()));
    return cov.regularize(m_info, 0.05, 0.05, 0.1, true, {});
}

//=============================================================================================================

void CovarianceStream::reset() noexcept
{
    m_estimate.reset();
}
