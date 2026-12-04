//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of SignalOutput.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "signal_output.h"

#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

PersonOutput mne::person_output_of(const StreamInfo& info) noexcept
{
    PersonOutput output = PersonOutput::None;
    for (const StreamChannelInfo& channel : info.channels) {
        switch (channel.kind) {
            case StreamChannelKind::StimCurrent:
            case StreamChannelKind::StimVoltage:
            case StreamChannelKind::MagneticStim:
            case StreamChannelKind::MrTransmit:
            case StreamChannelKind::MrGradient:
                return PersonOutput::Stimulation;
            default:
                if (reaches_person(channel.kind)) {
                    output = PersonOutput::Sensory;
                }
        }
    }
    return output;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The settings, the rows played and one block of the output channels. */
struct SignalOutput::Impl
{
    Settings settings;
    std::vector<int> rows; /**< Input row of each output channel. */
    MatrixXd block;        /**< Output channels by the most samples of a block; channels without a row stay zero. */
    bool prepared = false;
};

//=============================================================================================================

SignalOutput::SignalOutput(const SampleStream& output, Settings settings)
: StreamOutput(output, settings.output)
, m_impl(std::make_unique<Impl>())
{
    m_impl->settings = std::move(settings);
}

//=============================================================================================================

SignalOutput::~SignalOutput() = default;

//=============================================================================================================

NodeSpec SignalOutput::spec() const
{
    PersonOutput person = PersonOutput::None;
    if (m_impl->settings.person_output) {
        person = *m_impl->settings.person_output;
    } else if (const std::shared_ptr<const StreamInfo> info = stream().info()) {
        person = person_output_of(*info);
    }
    return {.type = "signal_output",
            .inputs = {"in"},
            .outputs = {},
            .delay = 0,
            .allocation_free = true,
            .model = false,
            .confidence = {},
            .person_output = person};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> SignalOutput::prepare(std::span<const SignalInfo> inputs, Index max_samples)
{
    Impl& d = *m_impl;
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a signal output has one input, not {}", inputs.size()));
    }
    if (!stream().isValid() || stream().direction() != StreamDirection::Output) {
        return engine_error(EngineErrorCode::Source, "a signal output needs an output stream");
    }
    const std::shared_ptr<const StreamInfo> described = stream().info();
    const auto channels = static_cast<Index>(described ? described->channelCount() : 0);
    const double sfreq = described ? described->sfreq : 0.0;
    if (std::abs(inputs.front().sfreq - sfreq) > 1e-9 * sfreq) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("the input has {} Hz, the output stream {} Hz", inputs.front().sfreq, sfreq));
    }
    std::vector<int> rows = d.settings.channels;
    if (rows.empty()) {
        for (int row = 0; row < std::min<Index>(channels, inputs.front().channels); ++row) {
            rows.push_back(row);
        }
    }
    if (std::ssize(rows) > channels) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} rows for an output of {} channels", rows.size(), channels));
    }
    for (const int row : rows) {
        if (row < 0 || row >= inputs.front().channels) {
            return engine_error(EngineErrorCode::ShapeMismatch, std::format("row {} of an input of {} channels", row, inputs.front().channels));
        }
    }
    auto info = prepare_output();
    if (!info) {
        return std::unexpected(info.error());
    }
    d.rows = std::move(rows);
    d.block = MatrixXd::Zero(channels, std::max<Index>(max_samples, 1));
    d.prepared = true;
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult SignalOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (!d.prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().samples() > d.block.cols()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    const BlockView& in = inputs.front();
    const Index n = in.samples();
    if (n == 0) {
        return {};
    }
    auto out = d.block.leftCols(n);
    for (std::size_t k = 0; k < d.rows.size(); ++k) {
        out.row(static_cast<Index>(k)) = d.settings.gain * in.data().row(d.rows[k]);
    }
    // The block's columns are contiguous: block has exactly the stream's channels as rows
    static_cast<void>(append_samples(d.block.data(), static_cast<std::size_t>(n)));
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void SignalOutput::reset() noexcept
{
    restart_output();
}

//=============================================================================================================

const SignalOutput::Settings& SignalOutput::settings() const
{
    return m_impl->settings;
}
