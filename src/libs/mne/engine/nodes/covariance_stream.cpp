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
    const auto used = std::ssize(m_picks);
    m_block.resize(used, max_samples);
    m_weights.resize(max_samples);
    m_blockMean.resize(used);
    m_delta.resize(used);
    m_mean.resize(used);
    m_scatter.resize(used, used);
    m_scatter.setZero();
    m_prepared = true;
    reset();
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult CovarianceStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != std::ssize(m_info.chs) || inputs.front().samples() > m_block.cols()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (inputs.front().samples() > 0) {
        accumulate(inputs.front());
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
    if (m_block.rows() != used || m_block.cols() < n) {
        m_block.resize(used, n);
        m_weights.resize(n);
        m_blockMean.resize(used);
        m_delta.resize(used);
    }
    if (m_mean.size() != used || m_scatter.rows() != used) {
        m_mean.resize(used);
        m_scatter = MatrixXd::Zero(used, used);
    }
    accumulate(data);
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void CovarianceStream::add_outer_products(Ref<MatrixXd> scatter, const Ref<const MatrixXd>& columns) noexcept MNE_NONBLOCKING
{
    // The lower triangle of scatter += columns·columnsᵀ, one column at a time: a general matrix product (and
    // Eigen's rank update, which is one) allocates its blocking buffers on the heap for large blocks
    const Index rows = scatter.rows();
    for (Index t = 0; t < columns.cols(); ++t) {
        for (Index j = 0; j < rows; ++j) {
            scatter.col(j).tail(rows - j) += columns(j, t) * columns.col(t).tail(rows - j);
        }
    }
}

//=============================================================================================================

void CovarianceStream::accumulate(const BlockView& block) noexcept MNE_NONBLOCKING
{
    accumulate(block.data());
}

//=============================================================================================================

void CovarianceStream::accumulate(const Ref<const MatrixXd>& data) noexcept MNE_NONBLOCKING
{
    // Every buffer is allocated before: by prepare() for the engine, by update() otherwise
    const Index n = data.cols();
    const auto used = std::ssize(m_picks);
    auto block = m_block.leftCols(n);
    if (data.rows() == used) {
        block = data;
    } else {
        for (Index k = 0; k < used; ++k) {
            block.row(k) = data.row(m_picks[static_cast<std::size_t>(k)]);
        }
    }

    // The newest sample has weight 1, each older one m_decay times the next
    auto weights = m_weights.head(n);
    weights.setOnes();
    for (Index t = n - 2; t >= 0 && m_decay != 1.0; --t) {
        weights(t) = weights(t + 1) * m_decay;
    }
    const double blockWeight = weights.sum();
    m_blockMean.noalias() = block * weights;
    m_blockMean /= blockWeight;
    block.colwise() -= m_blockMean;
    if (m_decay != 1.0) {
        for (Index t = 0; t < n; ++t) {
            block.col(t) *= std::sqrt(weights(t));
        }
    }

    if (m_weight == 0.0) {
        m_mean = m_blockMean;
        m_scatter.setZero();
        add_outer_products(m_scatter, block);
        m_weight = blockWeight;
        m_weightSq = weights.squaredNorm();
        return;
    }
    // Age the running statistics by the block, then merge the block's centred statistics into them
    const double aging = std::pow(m_decay, static_cast<double>(n));
    m_weight *= aging;
    m_weightSq *= aging * aging;
    m_scatter *= aging;
    m_delta = m_blockMean - m_mean;
    const double total = m_weight + blockWeight;
    add_outer_products(m_scatter, block);
    // The rank-one update of the means' difference, as SelfAdjointView::rankUpdate computes it
    const double alpha = m_weight * blockWeight / total;
    for (Index j = 0; j < used; ++j) {
        m_scatter.col(j).tail(used - j) += (alpha * m_delta(j)) * m_delta.tail(used - j);
    }
    m_mean += m_delta * (blockWeight / total);
    m_weight = total;
    m_weightSq += weights.squaredNorm();
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::optional<Covariance> CovarianceStream::covariance() const
{
    // The reliability-weights correction of numpy.cov; zero for a single sample
    const double dof = m_weight > 0.0 ? m_weight - m_weightSq / m_weight : 0.0;
    if (dof <= 0.0) {
        return std::nullopt;
    }
    Covariance cov;
    cov.data = MatrixXd(m_scatter.selfadjointView<Lower>()) / dof;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.diag = false;
    cov.dim = static_cast<int>(cov.data.rows());
    cov.names.reserve(m_picks.size());
    for (const int pick : m_picks) {
        cov.names.push_back(m_info.ch_names[static_cast<std::size_t>(pick)]);
    }
    cov.projs = m_info.projs;
    cov.bads = m_info.bads;
    cov.nfree = static_cast<int>(std::lround(m_weight * m_weight / m_weightSq));
    return cov.regularize(m_info, 0.05, 0.05, 0.1, true, {});
}

//=============================================================================================================

void CovarianceStream::reset() noexcept
{
    m_weight = 0.0;
    m_weightSq = 0.0;
}
