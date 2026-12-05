//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_estimate_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Definition of the SourceEstimateStream Class.
 *
 * With the whitener W, the scaled source prior R = s·R₀ and the whitened weighted gain G̃ = W·G·R^½ = U·S·Vᵀ,
 * the batch kernel R^½·V·S(S² + λ²)⁻¹·Uᵀ·W·P equals s·R₀·Gᵀ·Wᵀ·C⁻¹·W·P with C = s·W·(G·R₀·Gᵀ)·Wᵀ + λ²·I, so
 * only C, channels by channels, has to be decomposed per covariance. The row norms of R^½·V·f(S)·Uᵀ that
 * normalize dSPM and sLORETA are those of s·R₀·Gᵀ·Wᵀ·E·f(D) with C = E·D·Eᵀ.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_estimate_stream.h"

#include <mne/base/log.h>
#include <mne/base/realtime.h>
#include <mne/core/channel_name.h>
#include <mne/core/projection.h>
#include <mne/math/linalg.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

// Side of the tiles add_product() multiplies; Eigen packs a tile's two operands on the stack (32 kB each)
constexpr Index kProductTile = 64;

MNE_NONBLOCKING_UNCHECKED_BEGIN
// result += lhs·rhs without allocating: a general matrix product allocates its packing buffers on the heap once
// they exceed EIGEN_STACK_ALLOCATION_LIMIT, so the product is formed tile by tile, each small enough for the stack
template<typename Result, typename Lhs, typename Rhs>
void add_product(Result& result, const Lhs& lhs, const Rhs& rhs) noexcept MNE_NONBLOCKING
{
    for (Index i = 0; i < lhs.rows(); i += kProductTile) {
        const Index rows = std::min(kProductTile, lhs.rows() - i);
        for (Index j = 0; j < rhs.cols(); j += kProductTile) {
            const Index cols = std::min(kProductTile, rhs.cols() - j);
            for (Index k = 0; k < lhs.cols(); k += kProductTile) {
                const Index depth = std::min(kProductTile, lhs.cols() - k);
                result.block(i, j, rows, cols).noalias() += lhs.block(i, k, rows, depth) * rhs.block(k, j, depth, cols);
            }
        }
    }
}
MNE_NONBLOCKING_UNCHECKED_END

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SourceEstimateStream::SourceEstimateStream(const Info& info, Forward forward)
: SourceEstimateStream(info, std::move(forward), Settings{})
{
}

//=============================================================================================================

SourceEstimateStream::SourceEstimateStream(const Info& info, Forward forward, Settings settings)
: m_info(info)
, m_forward(std::move(forward))
, m_settings(settings)
, m_fixed(m_forward.isFixedOrient())
{
    // Loose constraints are relative to the cortical normal, as in InverseOperator::make_inverse_operator
    if (!m_fixed && m_settings.loose < 1.0f) {
        m_forward.convert_to_surf_ori();
    }
    if (!m_fixed) {
        m_orient = m_forward.compute_orient_prior(m_settings.loose).data.col(0);
    }
}

//=============================================================================================================

bool SourceEstimateStream::update(const Covariance& noiseCov)
{
    const InverseMethod method = m_settings.method;
    if (method != InverseMethod::MNE && method != InverseMethod::dSPM && method != InverseMethod::sLORETA) {
        Log::warning("[SourceEstimateStream::update] Only MNE, dSPM and sLORETA are supported.");
        return false;
    }

    // The channels Forward::prepare_forward selects
    StringList names;
    for (const ChannelInfo& ch : m_info.chs) {
        if (!has_channel(m_info.bads, ch.ch_name) && !has_channel(noiseCov.bads, ch.ch_name) && has_channel(noiseCov.names, ch.ch_name) && has_channel(m_forward.info.ch_names, ch.ch_name)) {
            names.push_back(ch.ch_name);
        }
    }
    if (names.empty()) {
        Log::warning("[SourceEstimateStream::update] No channel is in the measurement info, the covariance and the forward solution.");
        return false;
    }
    if (names != m_names) {
        prepare_channels(names);
    }

    Covariance cov = noiseCov.prepare_noise_cov(m_info, m_names);
    VectorXd scale = VectorXd::Zero(cov.eig.size());
    int rank = 0;
    for (Index i = 0; i < scale.size(); ++i) {
        if (cov.eig[i] > 0) {
            scale[i] = 1.0 / std::sqrt(cov.eig[i]);
            ++rank;
        }
    }
    if (rank == 0) {
        Log::warning("[SourceEstimateStream::update] The noise covariance has no positive eigenvalue.");
        return false;
    }
    // Rows of eigvec are the eigenvectors
    const MatrixXd whitener = scale.asDiagonal() * cov.eigvec;
    MatrixXd proj;
    Projection::make_projector(m_info.projs, cov.names, proj);
    if (proj.rows() != whitener.cols()) {
        proj = MatrixXd::Identity(whitener.cols(), whitener.cols());
    }

    // Source prior scaled so that the trace of the whitened G·R·Gᵀ is the rank
    const MatrixXd whitenedGainCov = whitener * m_gainCov * whitener.transpose();
    const double s = rank / whitenedGainCov.trace();
    MatrixXd c = s * whitenedGainCov;
    c.diagonal().array() += m_settings.lambda2;
    const SelfAdjointEigenSolver<MatrixXd> eig(c);
    const MatrixXd& e = eig.eigenvectors();
    const VectorXd& d = eig.eigenvalues();

    const MatrixXd ew = e.transpose() * whitener;
    m_kernel = s * ew.transpose() * d.cwiseInverse().asDiagonal() * ew * proj;

    m_noiseNorm.resize(0);
    if (method != InverseMethod::MNE) {
        const VectorXd f = method == InverseMethod::dSPM ? VectorXd(d.cwiseInverse()) : VectorXd(d.cwiseSqrt().cwiseInverse() / std::sqrt(m_settings.lambda2));
        VectorXd norms = ((f.asDiagonal() * ew) * m_gain).colwise().norm().transpose();
        norms = s * norms.cwiseProduct(m_sourcePrior);
        if (!m_fixed) {
            norms = Linalg::combine_xyz(norms.transpose()).cwiseSqrt();
        }
        m_noiseNorm = norms.cwiseInverse();
    }
    m_scale = s;
    m_noiseCov = std::move(cov);
    if (m_maxSamples > 0) {
        allocate_workspace(m_workspace, m_maxSamples);
    }
    return true;
}

//=============================================================================================================

bool SourceEstimateStream::ready() const
{
    return m_kernel.size() > 0;
}

//=============================================================================================================

MatrixXd SourceEstimateStream::apply(const MatrixXd& data, int nave) const
{
    if (!ready() || data.rows() != std::ssize(m_info.chs)) {
        return {};
    }
    Workspace workspace;
    allocate_workspace(workspace, data.cols());
    MatrixXd sources(source_count(), data.cols());
    estimate(data, nave, workspace, sources);
    return sources;
}

//=============================================================================================================

Index SourceEstimateStream::source_count() const
{
    // The magnitude of a free-orientation source combines its three components
    return !m_fixed && !m_settings.pick_normal ? m_outputLeads.cols() / 3 : m_outputLeads.cols();
}

//=============================================================================================================

void SourceEstimateStream::allocate_workspace(Workspace& workspace, Index samples) const
{
    workspace.picked.resize(std::ssize(m_picks), samples);
    workspace.whitened.resize(m_kernel.rows(), samples);
    workspace.components.resize(!m_fixed && !m_settings.pick_normal ? m_outputLeads.cols() : 0, samples);
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void SourceEstimateStream::estimate(const Ref<const MatrixXd>& data, int nave, Workspace& workspace, Ref<MatrixXd> sources) const noexcept MNE_NONBLOCKING
{
    const Index samples = data.cols();
    auto picked = workspace.picked.leftCols(samples);
    for (Index row = 0; row < picked.rows(); ++row) {
        picked.row(row) = data.row(m_picks[static_cast<std::size_t>(row)]);
    }
    auto whitened = workspace.whitened.leftCols(samples);
    whitened.setZero();
    add_product(whitened, m_kernel, picked);
    if (!m_fixed && !m_settings.pick_normal) {
        // Magnitude of the three components of each source
        auto components = workspace.components.leftCols(samples);
        components.setZero();
        add_product(components, m_outputLeads.transpose(), whitened);
        for (Index t = 0; t < samples; ++t) {
            for (Index source = 0; source < sources.rows(); ++source) {
                sources(source, t) = components.col(t).segment(3 * source, 3).norm();
            }
        }
    } else {
        sources.setZero();
        add_product(sources, m_outputLeads.transpose(), whitened);
    }
    if (m_noiseNorm.size() > 0) {
        // Averaging divides the noise variance by nave
        const double scale = std::sqrt(static_cast<double>(nave));
        for (Index t = 0; t < samples; ++t) {
            sources.col(t).array() *= scale * m_noiseNorm.array();
        }
    }
}

//=============================================================================================================

void SourceEstimateStream::estimate(const BlockView& block, const BlockWriteView& sources) noexcept MNE_NONBLOCKING
{
    auto estimates = sources.data();
    estimate(block.data(), 1, m_workspace, estimates);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void SourceEstimateStream::prepare_channels(const StringList& names)
{
    m_names = names;
    const auto n = std::ssize(names);
    m_picks.resize(static_cast<std::size_t>(n));
    VectorXi infoIdx(n);
    std::vector<int> fwdIdx(static_cast<std::size_t>(n));
    for (Index i = 0; i < n; ++i) {
        const std::string& name = names[static_cast<std::size_t>(i)];
        m_picks[static_cast<std::size_t>(i)] = infoIdx[i] = channel_index(m_info.ch_names, name);
        fwdIdx[static_cast<std::size_t>(i)] = channel_index(m_forward.info.ch_names, name);
    }
    m_gain = m_forward.sol.data(fwdIdx, placeholders::all);

    if (m_settings.depth > 0) {
        m_sourcePrior = Forward::compute_depth_prior(m_gain, m_info.pick_info(infoIdx.transpose()), m_fixed, m_settings.depth, 10.0, MatrixXd(), true).data.col(0);
    } else {
        m_sourcePrior = VectorXd::Ones(m_gain.cols());
    }
    if (!m_fixed) {
        m_sourcePrior = m_sourcePrior.cwiseProduct(m_orient);
    }

    const MatrixXd weighted = m_gain * m_sourcePrior.cwiseSqrt().asDiagonal();
    m_gainCov = MatrixXd::Zero(n, n);
    m_gainCov.selfadjointView<Lower>().rankUpdate(weighted);
    m_gainCov = m_gainCov.selfadjointView<Lower>();

    // Only the normal component of each free-orientation source if that is all that is estimated
    const Index step = !m_fixed && m_settings.pick_normal ? 3 : 1;
    const Index components = m_gain.cols() / step;
    m_outputLeads.resize(n, components);
    for (Index k = 0; k < components; ++k) {
        const Index component = k * step + step - 1;
        m_outputLeads.col(k) = m_gain.col(component) * m_sourcePrior[component];
    }
}

//=============================================================================================================

const Covariance& SourceEstimateStream::noise_covariance() const
{
    return m_noiseCov;
}

//=============================================================================================================

const MatrixXd& SourceEstimateStream::gain() const
{
    return m_gain;
}

//=============================================================================================================

VectorXd SourceEstimateStream::source_covariance() const
{
    return m_scale * m_sourcePrior;
}

//=============================================================================================================

void SourceEstimateStream::reset() noexcept
{
}

//=============================================================================================================

NodeSpec SourceEstimateStream::spec() const
{
    return {.type = "source_estimate_stream", .inputs = {"in"}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> SourceEstimateStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1 || inputs.front().channels != std::ssize(m_info.chs)) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a source estimate needs one input of {} channels", m_info.chs.size()));
    }
    if (!ready()) {
        return engine_error(EngineErrorCode::NotReady, "the inverse operator has no noise covariance yet");
    }
    m_maxSamples = max_samples;
    allocate_workspace(m_workspace, max_samples);
    return std::vector<SignalInfo>{{.channels = source_count(), .sfreq = inputs.front().sfreq, .info = nullptr, .geometry = {}}};
}

//=============================================================================================================

BlockResult SourceEstimateStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    if (inputs.size() != 1 || outputs.size() != 1 || inputs.front().channels() != std::ssize(m_info.chs)) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (!ready() || m_maxSamples == 0) {
        return std::unexpected(ready() ? EngineErrorCode::NotPrepared : EngineErrorCode::NotReady);
    }
    if (outputs.front().channels() != source_count() || outputs.front().samples() != inputs.front().samples() || inputs.front().samples() > m_maxSamples) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    estimate(inputs.front(), outputs.front());
    return {};
}
