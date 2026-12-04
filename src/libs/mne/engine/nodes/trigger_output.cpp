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
#include <optional>
#include <utility>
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
    SampleStream stream;
    Settings settings;
    std::optional<StreamWriter> writer;
    Index row = 0; /**< Row that is watched. */
    std::size_t outChannels = 0;
    std::vector<double> pulse; /**< outChannels x pulse_samples, column-major, all settings.value. */
    double previous = 0.0;     /**< Last sample of the watched row. */
    bool havePrevious = false;
    std::atomic<std::uint64_t> fired{0};
    std::atomic<std::uint64_t> missed{0};

    MNE_NONBLOCKING_UNCHECKED_BEGIN
    /** Writes one pulse at the earliest sample the device still takes; StreamWriter calls with a zero timeout never wait. */
    void fire() noexcept MNE_NONBLOCKING
    {
        StreamWriter& out = *writer;
        const auto samples = static_cast<std::size_t>(settings.pulse_samples);
        const std::uint64_t at = out.earliestWritableSample();
        auto view = out.beginWriteAt(at, samples, std::chrono::nanoseconds(0));
        if (!view || view->sampleCount() != samples) {
            missed.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const auto encoded = encode(StridedMatrixRef<const double>::columnMajor(pulse.data(), outChannels, samples), *view);
        static_cast<void>(out.pushEvent({at, static_cast<std::uint32_t>(samples), settings.event_code}));
        out.commit(samples);
        if (encoded) {
            fired.fetch_add(1, std::memory_order_relaxed);
        } else {
            missed.fetch_add(1, std::memory_order_relaxed);
        }
    }
    MNE_NONBLOCKING_UNCHECKED_END
};

//=============================================================================================================

TriggerOutput::TriggerOutput(const SampleStream& output, Settings settings)
: m_impl(std::make_unique<Impl>())
{
    m_impl->stream = output;
    m_impl->settings = settings;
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
    if (!d.writer) {
        if (!d.stream.isValid() || d.stream.direction() != StreamDirection::Output) {
            return engine_error(EngineErrorCode::Source, "trigger_output needs an output stream");
        }
        auto writer = d.stream.writer();
        if (!writer) {
            return engine_error(EngineErrorCode::Source, std::format("cannot write the output stream: {}", writer.error().text()));
        }
        d.writer.emplace(std::move(*writer));
    }
    const auto info = d.stream.info();
    d.outChannels = info ? info->channels.size() : 0;
    if (d.outChannels == 0) {
        return engine_error(EngineErrorCode::Source, "the output stream has no channels");
    }
    d.row = row;
    d.pulse.assign(d.outChannels * static_cast<std::size_t>(d.settings.pulse_samples), d.settings.value);
    d.havePrevious = false;
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult TriggerOutput::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_impl;
    if (!d.writer) {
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
            d.fire();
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
    return m_impl->settings;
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
