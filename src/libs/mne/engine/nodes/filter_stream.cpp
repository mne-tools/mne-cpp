//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FilterStream definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_stream.h"

#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FilterStream::FilterStream(Settings settings)
: m_settings(std::move(settings))
{
}

//=============================================================================================================

NodeSpec FilterStream::spec() const
{
    return {.type = "filter_stream", .inputs = {"in"}, .outputs = {"out"}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> FilterStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a filter has one input, not {}", inputs.size()));
    }
    const SignalInfo& in = inputs.front();
    const double nyquist = in.sfreq / 2.0;
    const bool lower = m_settings.type != IIRFilter::LowPass;
    const bool upper = m_settings.type != IIRFilter::HighPass;
    if ((lower && (m_settings.l_freq <= 0.0 || m_settings.l_freq >= nyquist)) || (upper && (m_settings.h_freq <= 0.0 || m_settings.h_freq >= nyquist)) ||
        (lower && upper && m_settings.l_freq >= m_settings.h_freq)) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("cut-offs {} and {} Hz do not fit a sampling rate of {} Hz", m_settings.l_freq, m_settings.h_freq, in.sfreq));
    }
    if (m_settings.order < 1) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("filter order {} is below one", m_settings.order));
    }
    m_sections = m_settings.type == IIRFilter::LowPass
        ? IIRFilter::designButterworth(m_settings.order, m_settings.type, m_settings.h_freq, 0.0, in.sfreq)
        : IIRFilter::designButterworth(m_settings.order, m_settings.type, m_settings.l_freq, m_settings.h_freq, in.sfreq);

    m_rows.clear();
    if (!m_settings.picks.empty()) {
        for (const int pick : m_settings.picks) {
            if (pick < 0 || pick >= in.channels) {
                return engine_error(EngineErrorCode::InvalidParameter, std::format("pick {} is not one of {} channels", pick, in.channels));
            }
            m_rows.push_back(pick);
        }
    } else {
        for (Index row = 0; row < in.channels; ++row) {
            const bool stim = in.info && row < std::ssize(in.info->chs) && in.info->chs[static_cast<std::size_t>(row)].kind == FIFFV_STIM_CH;
            if (!stim) {
                m_rows.push_back(static_cast<int>(row));
            }
        }
    }
    m_channels = in.channels;
    m_state = MatrixXd::Zero(std::ssize(m_rows), 2 * std::ssize(m_sections));
    return std::vector<SignalInfo>{in};
}

//=============================================================================================================

BlockResult FilterStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs) noexcept MNE_NONBLOCKING
{
    return process_partition(inputs, outputs, 0, m_channels);
}

//=============================================================================================================

Index FilterStream::partition_units() const noexcept
{
    return m_channels;
}

//=============================================================================================================

BlockResult FilterStream::process_partition(std::span<const BlockView> inputs, std::span<const BlockWriteView> outputs, Index first, Index end) noexcept MNE_NONBLOCKING
{
    if (inputs.size() != 1 || outputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    if (inputs[0].channels() != m_channels || outputs[0].channels() != m_channels || first < 0 || end < first || end > m_channels) {
        return std::unexpected(m_channels == 0 ? EngineErrorCode::NotPrepared : EngineErrorCode::ShapeMismatch);
    }
    auto out = outputs[0].data();
    out.middleRows(first, end - first) = inputs[0].data().middleRows(first, end - first);
    const Index samples = out.cols();
    if (samples == 0) {
        return {};
    }
    for (std::size_t r = 0; r < m_rows.size(); ++r) {
        if (m_rows[r] < first || m_rows[r] >= end) {
            continue;
        }
        const auto row = static_cast<Index>(r);
        for (std::size_t k = 0; k < m_sections.size(); ++k) {
            const auto column = static_cast<Index>(2 * k);
            IIRFilter::runSection(m_sections[k], &out(m_rows[r], 0), samples, out.outerStride(), m_state(row, column), m_state(row, column + 1));
        }
    }
    return {};
}

//=============================================================================================================

void FilterStream::reset() noexcept
{
    m_state.setZero();
}

//=============================================================================================================

const FilterStream::Settings& FilterStream::settings() const
{
    return m_settings;
}

//=============================================================================================================

const std::vector<IIRBiquad>& FilterStream::sections() const
{
    return m_sections;
}
