//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trigger_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TriggerOutput definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trigger_output.h"

#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <limits>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct TriggerOutput::Impl
{
    Settings settings;         /**< Read by process(); its live parameters change by commits. */
    Settings control;          /**< The settings with the live parameters as set last, for the control side. */
    Index row = 0;             /**< Row that is watched. */
    std::vector<double> pulse; /**< Stream channels x pulse_samples, column-major, all settings.value. */
    double previous = 0.0;     /**< Last sample of the watched row. */
    bool havePrevious = false;
    bool prepared = false;
    std::atomic<std::uint64_t> fired{0};
    std::atomic<std::uint64_t> missed{0};
};

//=============================================================================================================

TriggerOutput::TriggerOutput(const SampleStream& output, Settings settings)
: StreamOutput(output, settings.output)
, m_impl(std::make_unique<Impl>())
{
    m_impl->settings = settings;
    m_impl->control = settings;
}

//=============================================================================================================

TriggerOutput::~TriggerOutput() = default;

//=============================================================================================================

NodeSpec TriggerOutput::spec() const
{
    // A trigger line marks time for devices (recorders, stimulus computers); it reaches no person by itself
    return {.type = "trigger_output",
            .inputs = {"in"},
            .outputs = {},
            .delay = 0,
            .allocation_free = true,
            .model = false,
            .confidence = {},
            .person_output = PersonOutput::None};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> TriggerOutput::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("trigger_output needs one input, got {}", inputs.size()));
    }
    Impl& d = *m_impl;
    const SignalInfo& in = inputs.front();
    if (d.settings.pulse_samples < 1) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a pulse of {} samples is empty", d.settings.pulse_samples));
    }
    Index row = d.settings.channel;
    if (row < 0) {
        row = 0;
        for (Index k = 0; in.info && k < std::min<Index>(in.channels, std::ssize(in.info->chs)); ++k) {
            if (in.info->chs[static_cast<std::size_t>(k)].kind == FIFFV_STIM_CH) {
                row = k;
                break;
            }
        }
    }
    if (row >= in.channels) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("channel {} is not one of {} channels", row, in.channels));
    }
    auto info = prepare_output();
    if (!info) {
        return std::unexpected(info.error());
    }
    const std::size_t outChannels = (*info)->channels.size();
    d.row = row;
    d.pulse.assign(outChannels * static_cast<std::size_t>(d.settings.pulse_samples), d.settings.value);
    d.havePrevious = false;
    d.prepared = true;
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void TriggerOutput::fire() noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    const bool written = schedule_samples(d.pulse.data(), static_cast<std::size_t>(d.settings.pulse_samples), d.settings.event_code);
    (written ? d.fired : d.missed).fetch_add(1, std::memory_order_relaxed);
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

BlockResult TriggerOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (!d.prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || d.row >= inputs.front().channels()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    const BlockView& in = inputs.front();
    const double threshold = d.settings.threshold;
    const Map<const MatrixXd> data = in.data();
    for (Index s = 0; s < in.samples(); ++s) {
        const double value = data(d.row, s);
        if (d.havePrevious && d.previous < threshold && value >= threshold) {
            fire();
        }
        d.previous = value;
        d.havePrevious = true;
    }
    return {};
}

//=============================================================================================================

void TriggerOutput::reset() noexcept
{
    m_impl->havePrevious = false;
}

//=============================================================================================================

const TriggerOutput::Settings& TriggerOutput::settings() const
{
    return m_impl->control;
}

//=============================================================================================================

std::vector<NodeParameterInfo> TriggerOutput::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(2);
    infos.push_back({.id = "threshold",
                     .label = "Threshold",
                     .group = "Trigger",
                     .description = "A pulse fires when the channel rises from below this to at or above it.",
                     .type = NodeParameterType::Double,
                     .step = 0.1,
                     .default_value = 0.5,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "event_code",
                     .label = "Event code",
                     .group = "Trigger",
                     .description = "Code of the event written with each pulse.",
                     .type = NodeParameterType::Int,
                     .minimum = static_cast<double>(std::numeric_limits<std::int32_t>::min()),
                     .maximum = static_cast<double>(std::numeric_limits<std::int32_t>::max()),
                     .step = 1.0,
                     .default_value = std::int64_t{1},
                     .apply = ParameterApply::BlockBoundary});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> TriggerOutput::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> TriggerOutput::parameter(std::string_view id) const
{
    if (id == "threshold") {
        return NodeParameterValue(m_impl->control.threshold);
    }
    if (id == "event_code") {
        return NodeParameterValue(std::int64_t{m_impl->control.event_code});
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("trigger_output has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> TriggerOutput::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    Impl& d = *m_impl;
    if (id == "threshold") {
        d.control.threshold = std::get<double>(value);
        if (!d.prepared) {
            d.settings.threshold = d.control.threshold;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<double>>(d.settings.threshold, d.control.threshold));
    }
    if (id == "event_code") {
        d.control.event_code = static_cast<std::int32_t>(std::get<std::int64_t>(value));
        if (!d.prepared) {
            d.settings.event_code = d.control.event_code;
            return std::unique_ptr<ParameterChange>();
        }
        return std::unique_ptr<ParameterChange>(std::make_unique<ParameterSwap<std::int32_t>>(d.settings.event_code, d.control.event_code));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("trigger_output has no parameter '{}'", id));
}

//=============================================================================================================

std::uint64_t TriggerOutput::fired() const noexcept
{
    return m_impl->fired.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t TriggerOutput::missed() const noexcept
{
    return m_impl->missed.load(std::memory_order_relaxed);
}
