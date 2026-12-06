//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sequence_feedback_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SequenceFeedbackOutput definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sequence_feedback_output.h"
#include "signal_output.h"

#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The settings, the state written per block and the trigger. */
struct SequenceFeedbackOutput::Impl
{
    Settings settings;                      /**< Control side. */
    bool flip = false;                      /**< The stream takes flip-angle requests. */
    std::array<double, 7> state{};          /**< valid, then the flip angle or q1, q2, q3, x, y, z. */
    std::size_t channels = 0;               /**< Channels of the stream. */
    Index inputRows = 0;                    /**< Rows of the input. */
    double flipDeg = 30.0;                  /**< Real-time side. */
    std::uint64_t holdSamples = 0;          /**< Real-time side, in input samples; 0 until reset(). */
    bool correctMotion = true;              /**< Real-time side. */
    double sfreq = 0.0;                     /**< Of the input. */
    double lastLevel = 0.0;                 /**< The trigger row's last value. */
    bool active = false;                    /**< A flip request is in effect. */
    std::uint64_t until = 0;                /**< Input sample at which a held request ends. */
    std::atomic<std::uint64_t> triggers{0}; /**< Triggers that started a request. */
    bool prepared = false;
};

//=============================================================================================================

SequenceFeedbackOutput::SequenceFeedbackOutput(const SampleStream& output, Settings settings)
: StreamOutput(output, settings.output)
, m_impl(std::make_unique<Impl>())
{
    m_impl->settings = settings;
    m_impl->flipDeg = settings.flip_deg;
    m_impl->correctMotion = settings.correct_motion;
}

//=============================================================================================================

SequenceFeedbackOutput::~SequenceFeedbackOutput() = default;

//=============================================================================================================

NodeSpec SequenceFeedbackOutput::spec() const
{
    PersonOutput person = PersonOutput::None;
    if (m_impl->settings.person_output) {
        person = *m_impl->settings.person_output;
    } else if (const std::shared_ptr<const StreamInfo> info = stream().info()) {
        person = person_output_of(*info);
    }
    return {.type = "sequence_feedback_output",
            .inputs = {"in"},
            .outputs = {},
            .delay = 0,
            .allocation_free = true,
            .model = false,
            .confidence = {},
            .person_output = person};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> SequenceFeedbackOutput::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    Impl& d = *m_impl;
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("a sequence feedback output has one input, not {}", inputs.size()));
    }
    if (!stream().isValid() || stream().direction() != StreamDirection::Output) {
        return engine_error(EngineErrorCode::Source, "a sequence feedback output needs an output stream");
    }
    const std::shared_ptr<const StreamInfo> described = stream().info();
    if (!described || described->channels.empty() || described->channels.front().name != "valid") {
        return engine_error(EngineErrorCode::InvalidParameter, "a sequence feedback stream starts with the channel \"valid\"");
    }
    bool transmit = false;
    for (const StreamChannelInfo& channel : described->channels) {
        transmit = transmit || channel.kind == StreamChannelKind::MrTransmit;
    }
    const Index rows = inputs.front().channels;
    if (transmit) {
        if (described->channels.size() != 2) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("a flip-angle stream has 2 channels, not {}", described->channels.size()));
        }
        if (d.settings.trigger_channel >= rows) {
            return engine_error(EngineErrorCode::ShapeMismatch, std::format("trigger row {} of an input of {} rows", d.settings.trigger_channel, rows));
        }
    } else {
        if (described->channels.size() != 7) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("a pose stream has 7 channels, not {}", described->channels.size()));
        }
        for (const int row : d.settings.pose_channels) {
            if (row < 0 || row >= rows) {
                return engine_error(EngineErrorCode::ShapeMismatch, std::format("pose row {} of an input of {} rows", row, rows));
            }
        }
    }
    auto info = prepare_output();
    if (!info) {
        return std::unexpected(info.error());
    }
    d.flip = transmit;
    d.channels = described->channels.size();
    d.inputRows = rows;
    d.sfreq = inputs.front().sfreq;
    d.holdSamples = static_cast<std::uint64_t>(std::llround(std::max(0.0, d.settings.hold) * d.sfreq));
    d.state = {1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    d.lastLevel = 0.0;
    d.active = false;
    d.prepared = true;
    // The first state before the first block, so the device knows the client from its first TR on
    static_cast<void>(write_state(d.state.data()));
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
BlockResult SequenceFeedbackOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    // The view's storage is contiguous and column major: one column per sample
    Impl& d = *m_impl;
    if (!d.prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != d.inputRows) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    const BlockView& in = inputs.front();
    const Index n = in.samples();
    if (n == 0) {
        return {};
    }
    const double* data = in.data().data();
    d.state[0] = 1.0;
    if (d.flip) {
        if (d.settings.trigger_channel >= 0) {
            for (Index s = 0; s < n; ++s) {
                const double level = data[s * d.inputRows + d.settings.trigger_channel];
                const std::uint64_t sample = in.first_sample() + static_cast<std::uint64_t>(s);
                if (level > d.settings.threshold && d.lastLevel <= d.settings.threshold) {
                    d.active = true;
                    d.until = d.holdSamples > 0 ? sample + d.holdSamples : std::numeric_limits<std::uint64_t>::max();
                    d.triggers.fetch_add(1, std::memory_order_relaxed);
                }
                if (d.active && sample >= d.until) {
                    d.active = false;
                }
                d.lastLevel = level;
            }
        }
        d.state[1] = d.active ? d.flipDeg : 0.0;
    } else {
        const double* last = data + (n - 1) * d.inputRows;
        for (std::size_t k = 0; k < 6; ++k) {
            d.state[k + 1] = d.correctMotion ? last[d.settings.pose_channels[k]] : 0.0;
        }
    }
    static_cast<void>(write_state(d.state.data()));
    return {};
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void SequenceFeedbackOutput::reset() noexcept
{
    m_impl->active = false;
    m_impl->lastLevel = 0.0;
}

//=============================================================================================================

std::vector<NodeParameterInfo> SequenceFeedbackOutput::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(3);
    infos.push_back({.id = "flip_deg",
                     .label = "Requested flip angle",
                     .group = "Sequence feedback",
                     .description = "Flip angle requested after a trigger; the device limits it to its transmit limit.",
                     .type = NodeParameterType::Double,
                     .unit = "deg",
                     .minimum = 0.0,
                     .maximum = 180.0,
                     .step = 1.0,
                     .default_value = 30.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "hold",
                     .label = "Hold",
                     .group = "Sequence feedback",
                     .description = "Seconds a flip request lasts after its trigger; 0 keeps it until the node is reset.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = 0.0,
                     .step = 0.1,
                     .default_value = 0.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "correct_motion",
                     .label = "Prospective motion correction",
                     .group = "Sequence feedback",
                     .description = "Send the tracked head pose (on) or the identity pose (off).",
                     .type = NodeParameterType::Bool,
                     .default_value = true,
                     .apply = ParameterApply::Immediate});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> SequenceFeedbackOutput::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> SequenceFeedbackOutput::parameter(std::string_view id) const
{
    const Settings& settings = m_impl->settings;
    if (id == "flip_deg") {
        return NodeParameterValue(settings.flip_deg);
    }
    if (id == "hold") {
        return NodeParameterValue(settings.hold);
    }
    if (id == "correct_motion") {
        return NodeParameterValue(settings.correct_motion);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a sequence feedback output has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> SequenceFeedbackOutput::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    Impl& d = *m_impl;
    if (id == "flip_deg") {
        d.settings.flip_deg = std::get<double>(value);
        if (!d.prepared) {
            d.flipDeg = d.settings.flip_deg;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<double>>(d.flipDeg, d.settings.flip_deg));
    }
    if (id == "hold") {
        d.settings.hold = std::get<double>(value);
        const auto samples = static_cast<std::uint64_t>(std::llround(d.settings.hold * d.sfreq));
        if (!d.prepared) {
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::uint64_t>>(d.holdSamples, samples));
    }
    if (id == "correct_motion") {
        d.settings.correct_motion = std::get<bool>(value);
        if (!d.prepared) {
            d.correctMotion = d.settings.correct_motion;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<bool>>(d.correctMotion, d.settings.correct_motion));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("a sequence feedback output has no parameter '{}'", id));
}

//=============================================================================================================

bool SequenceFeedbackOutput::controls_flip() const noexcept
{
    return m_impl->flip;
}

//=============================================================================================================

std::uint64_t SequenceFeedbackOutput::triggers() const noexcept
{
    return m_impl->triggers.load(std::memory_order_relaxed);
}

//=============================================================================================================

const SequenceFeedbackOutput::Settings& SequenceFeedbackOutput::settings() const noexcept
{
    return m_impl->settings;
}
