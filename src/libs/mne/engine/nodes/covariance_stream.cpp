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
#include <mne/core/constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <variant>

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
    m_publishSamples = static_cast<std::uint64_t>(std::llround(std::max(0.0, m_publishInterval) * m_info.sfreq));
    m_sinceLast = 0;
    const auto used = std::ssize(m_picks);
    m_published = std::make_unique<LatestValue<Published>>(Published{.lower = MatrixXd::Zero(used, used), .weight = 0.0, .weight_sq = 0.0});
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
    const auto samples = static_cast<std::uint64_t>(inputs.front().samples());
    m_sinceLast += samples;
    if (m_sinceLast >= m_publishSamples && m_estimate.degrees_of_freedom() > 0.0) {
        m_sinceLast = 0;
        publish_latest(inputs.front().first_sample() + samples);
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
    return make_covariance(m_estimate.covariance(), m_estimate.weight(), m_estimate.weight_squared());
}

//=============================================================================================================

Covariance CovarianceStream::make_covariance(MatrixXd data, double weight, double weightSq) const
{
    // As mne.compute_raw_covariance(method="empirical") gives it: neither regularized nor projected, the projectors
    // of the measurement info carried for the inverse
    Covariance cov;
    cov.data = std::move(data);
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.diag = false;
    cov.dim = static_cast<int>(cov.data.rows());
    cov.names.reserve(m_picks.size());
    for (const int pick : m_picks) {
        cov.names.push_back(m_info.ch_names[static_cast<std::size_t>(pick)]);
    }
    cov.projs = m_info.projs;
    cov.bads = m_info.bads;
    cov.nfree = degrees_of_freedom(weight, weightSq);
    return cov;
}

//=============================================================================================================

int CovarianceStream::degrees_of_freedom(double weight, double weightSq)
{
    // The effective number of samples less one: numpy.cov's N - 1 when every sample counts the same
    return weightSq > 0.0 ? static_cast<int>(std::lround(weight * weight / weightSq)) - 1 : 0;
}

//=============================================================================================================

void CovarianceStream::reset() noexcept
{
    m_estimate.reset();
    m_sinceLast = 0;
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void CovarianceStream::publish_latest(std::uint64_t sample) noexcept MNE_NONBLOCKING
{
    // Column segments of the lower triangle into the matrix prepare() allocated
    Published& back = m_published->back();
    const double dof = m_estimate.degrees_of_freedom();
    const MatrixXd& scatter = m_estimate.scatter();
    const Index n = std::min(scatter.rows(), back.lower.rows());
    for (Index j = 0; j < n; ++j) {
        back.lower.col(j).tail(n - j) = scatter.col(j).segment(j, n - j) / dof;
    }
    back.weight = m_estimate.weight();
    back.weight_sq = m_estimate.weight_squared();
    m_published->publish(sample);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::vector<NodeParameterInfo> CovarianceStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(2);
    infos.push_back({.id = "publish_interval",
                     .label = "Publish interval",
                     .group = "Covariance",
                     .description = "Seconds between publications of the running covariance; 0 after every block.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = 0.0,
                     .step = 0.1,
                     .default_value = 1.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "half_life",
                     .label = "Half-life",
                     .group = "Covariance",
                     .description = "Age at which a sample counts half as much as the newest one; 0 weighs every sample the same.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = 0.0,
                     .apply = ParameterApply::Restart});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> CovarianceStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> CovarianceStream::parameter(std::string_view id) const
{
    if (id == "publish_interval") {
        return NodeParameterValue(m_publishInterval);
    }
    if (id == "half_life") {
        return NodeParameterValue(std::isfinite(m_halfLife) ? m_halfLife : 0.0);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a covariance has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> CovarianceStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    if (id != "publish_interval") {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a covariance has no parameter '{}' that changes at a block boundary", id));
    }
    m_publishInterval = std::get<double>(value);
    if (!m_prepared) {
        return std::unique_ptr<ParameterChange>();
    }
    const auto samples = static_cast<std::uint64_t>(std::llround(m_publishInterval * m_info.sfreq));
    return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::uint64_t>>(m_publishSamples, samples));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> CovarianceStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    if (id != "half_life") {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a covariance has no parameter '{}' that needs a restart", id));
    }
    const double halfLife = std::get<double>(value);
    auto node = m_info.chs.empty() ? std::make_shared<CovarianceStream>(halfLife > 0.0 ? halfLife : std::numeric_limits<double>::infinity())
                                   : std::make_shared<CovarianceStream>(m_info, halfLife > 0.0 ? halfLife : std::numeric_limits<double>::infinity());
    node->m_publishInterval = m_publishInterval;
    return std::shared_ptr<Node>(std::move(node));
}

//=============================================================================================================

std::vector<PublishedResultInfo> CovarianceStream::published_results() const
{
    return {{.name = "covariance", .kind = ResultKind::Covariance, .description = "Running covariance of the MEG and EEG channels."}};
}

//=============================================================================================================

EngineExpected<JSONObject> CovarianceStream::result_summary(std::string_view name) const
{
    if (name != "covariance") {
        return engine_error(EngineErrorCode::UnknownData, std::format("a covariance publishes no result '{}'", name));
    }
    JSONObject summary{{"name", "covariance"}, {"kind", std::string(to_string(ResultKind::Covariance))}, {"version", 0}, {"sample", 0}};
    if (!m_published) {
        return summary;
    }
    m_published->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        summary.insert("channels", static_cast<std::int64_t>(published.lower.rows()));
        summary.insert("nfree", static_cast<std::int64_t>(degrees_of_freedom(published.weight, published.weight_sq)));
    });
    return summary;
}

//=============================================================================================================

std::uint64_t CovarianceStream::latest(Covariance& cov) const
{
    if (!m_published) {
        return 0;
    }
    Published published;
    const std::uint64_t version = m_published->read(published);
    if (version == 0) {
        return 0;
    }
    cov = make_covariance(published.lower.selfadjointView<Lower>(), published.weight, published.weight_sq);
    return version;
}
