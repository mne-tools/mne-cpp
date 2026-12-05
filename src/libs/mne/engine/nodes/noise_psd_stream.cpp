//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     noise_psd_stream.cpp
 * @author   Limin Sun <limin.sun@childrens.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     August, 2014
 * @brief    Definition of the NoisePSDStream class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "noise_psd_stream.h"

#include <mne/base/log.h>
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <format>
#include <numbers>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

NoisePSDStream::NoisePSDStream(int fftLength, double sfreq, int blocks)
: m_fftLength(std::max(fftLength, 1))
, m_sfreq(sfreq)
, m_blocks(std::max(blocks, 1))
, m_window(static_cast<std::size_t>(m_fftLength))
{
    for (int i = 0; i < m_fftLength; ++i) {
        m_window[static_cast<std::size_t>(i)] = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * (i + 1) / (m_fftLength + 1)));
    }
    m_fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
}

//=============================================================================================================

std::optional<MatrixXd> NoisePSDStream::estimate_spectrum(const MatrixXd& data)
{
    if (m_received > 0 && data.rows() != m_data.rows()) {
        Log::warning("[NoisePSDStream::estimate_spectrum] The number of channels changed; starting a new estimate.");
        m_received = 0;
    }
    if (m_received == 0) {
        m_filled = 0;
    }
    const Index needed = m_filled + data.cols();
    if (m_data.rows() != data.rows()) {
        m_data.resize(data.rows(), needed);
    } else if (m_data.cols() < needed) {
        m_data.conservativeResize(NoChange, needed);
    }
    m_data.middleCols(m_filled, data.cols()) = data;
    m_filled = needed;
    if (++m_received < m_blocks) {
        return std::nullopt;
    }
    m_received = 0;
    allocate_workspace(data.rows());
    MatrixXd spectrum(data.rows(), m_fftLength / 2 + 1);
    estimate(spectrum);
    return spectrum;
}

//=============================================================================================================

void NoisePSDStream::allocate_workspace(Index channels)
{
    m_segment.resize(m_fftLength);
    m_bins.resize(m_fftLength / 2 + 1);
    m_density.resize(channels, m_fftLength / 2 + 1);
    // The first transform of a length makes its plan; later ones of the same length allocate nothing
    m_segment.setZero();
    m_fft.fwd(m_bins.data(), m_segment.data(), m_fftLength);
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void NoisePSDStream::estimate(Ref<MatrixXd> spectrum) noexcept MNE_NONBLOCKING
{
    const Index rows = m_density.rows();
    const Index halfSpec = m_fftLength / 2 + 1;
    const Index segments = std::max<Index>(1, m_filled / m_fftLength); // complete segments only
    double windowPower = 0.0;
    for (const double w : m_window) {
        windowPower += w * w;
    }
    m_density.setZero();
    for (Index n = 0; n < segments; ++n) {
        const Index offset = n * m_fftLength;
        const Index length = std::min<Index>(m_fftLength, m_filled - offset);
        for (Index ch = 0; ch < rows; ++ch) {
            m_segment.setZero();
            for (Index k = 0; k < length; ++k) {
                m_segment(k) = m_data(ch, offset + k) * m_window[static_cast<std::size_t>(k)];
            }
            m_fft.fwd(m_bins.data(), m_segment.data(), m_fftLength);
            // One-sided density |X|^2 / (fs * sum w^2), as scipy.signal.welch(scaling="density")
            for (Index j = 0; j < halfSpec; ++j) {
                const bool unpaired = j == 0 || (m_fftLength % 2 == 0 && j == m_fftLength / 2);
                m_density(ch, j) += std::norm(m_bins(j)) / (m_sfreq * windowPower) * (unpaired ? 1.0 : 2.0);
            }
        }
    }
    spectrum.array() = 10.0 * (m_density / static_cast<double>(segments)).array().log10();
}

//=============================================================================================================

void NoisePSDStream::add_block(const BlockView& block) noexcept MNE_NONBLOCKING
{
    if (m_received == 0) {
        m_filled = 0;
    }
    m_data.middleCols(m_filled, block.samples()) = block.data();
    m_filled += block.samples();
    if (++m_received < m_blocks) {
        return;
    }
    m_received = 0;
    if (!m_spectrum) {
        // Moving the storage prepare() allocated into the optional allocates nothing
        m_spectrum.emplace(std::move(m_spectrumStorage));
    }
    estimate(*m_spectrum);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

const std::optional<MatrixXd>& NoisePSDStream::spectrum() const
{
    return m_spectrum;
}

//=============================================================================================================

NodeSpec NoisePSDStream::spec() const
{
    return {.type = "noise_psd_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> NoisePSDStream::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a spectrum has one input, not {}", inputs.size()));
    }
    if (m_sfreq <= 0.0) {
        m_sfreq = inputs.front().sfreq;
    }
    if (m_sfreq <= 0.0) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a spectrum needs a sampling rate");
    }
    const Index channels = inputs.front().channels;
    m_data.resize(channels, static_cast<Index>(m_blocks) * max_samples);
    allocate_workspace(channels);
    if (m_spectrum && m_spectrum->rows() != channels) {
        m_spectrum.reset();
    }
    if (!m_spectrum) {
        m_spectrumStorage.resize(channels, m_fftLength / 2 + 1);
    }
    m_prepared = true;
    reset();
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult NoisePSDStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != m_density.rows()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    const Index filled = m_received == 0 ? 0 : m_filled;
    if (filled + inputs.front().samples() > m_data.cols()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    add_block(inputs.front());
    return {};
}

//=============================================================================================================

void NoisePSDStream::reset() noexcept
{
    m_received = 0;
    m_filled = 0;
}

//=============================================================================================================

std::vector<NodeParameterInfo> NoisePSDStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(2);
    infos.push_back({.id = "fft_length",
                     .label = "FFT length",
                     .group = "Spectrum",
                     .description = "Samples per FFT segment.",
                     .type = NodeParameterType::Int,
                     .unit = "samples",
                     .minimum = 2.0,
                     .maximum = 65536.0,
                     .step = 1.0,
                     .default_value = std::int64_t{256},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "blocks",
                     .label = "Blocks",
                     .group = "Spectrum",
                     .description = "Blocks accumulated per spectrum.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 10000.0,
                     .step = 1.0,
                     .default_value = std::int64_t{10},
                     .apply = ParameterApply::Restart});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> NoisePSDStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> NoisePSDStream::parameter(std::string_view id) const
{
    if (id == "fft_length") {
        return NodeParameterValue(std::int64_t{m_fftLength});
    }
    if (id == "blocks") {
        return NodeParameterValue(std::int64_t{m_blocks});
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a noise spectrum has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> NoisePSDStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    const auto number = static_cast<int>(std::get<std::int64_t>(value));
    if (id == "fft_length") {
        return std::shared_ptr<Node>(std::make_shared<NoisePSDStream>(number, m_sfreq, m_blocks));
    }
    if (id == "blocks") {
        return std::shared_ptr<Node>(std::make_shared<NoisePSDStream>(m_fftLength, m_sfreq, number));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a noise spectrum has no parameter '{}'", id));
}
