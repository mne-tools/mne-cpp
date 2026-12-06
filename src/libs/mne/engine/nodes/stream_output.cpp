//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of StreamOutput.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stream_output.h"

#include <mne/acq/acquisition_device.h>
#include <mne/acq/sample_convert.h>
#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** The writers of the output streams that nodes write, shared by every node that writes the same stream. */
struct SharedWriters
{
    std::mutex lock;
    std::vector<std::pair<SampleStream, std::weak_ptr<StreamWriter>>> writers;
};

SharedWriters& shared_writers()
{
    static SharedWriters instance;
    return instance;
}

/** @return The writer of @p stream that another node already holds, or a new one; control path. */
StreamExpected<std::shared_ptr<StreamWriter>> shared_writer(const SampleStream& stream)
{
    SharedWriters& shared = shared_writers();
    const std::scoped_lock lock(shared.lock);
    std::erase_if(shared.writers, [](const auto& entry) { return entry.second.expired(); });
    for (const auto& [known, writer] : shared.writers) {
        if (known == stream) {
            return writer.lock();
        }
    }
    auto writer = stream.writer();
    if (!writer) {
        return writer.error();
    }
    auto owned = std::make_shared<StreamWriter>(std::move(*writer));
    shared.writers.emplace_back(stream, owned);
    return owned;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The stream, the shared writer, the silence of the margin, the owned device and the counters. */
struct StreamOutput::Impl
{
    SampleStream stream;
    StreamOutputSettings settings;
    std::shared_ptr<StreamWriter> writer;      /**< Shared with the other nodes that write the stream. */
    std::unique_ptr<AcquisitionDevice> device; /**< Owned when the node was created by URI. */
    std::size_t channels = 0;                  /**< Channels of the stream. */
    std::vector<double> silence;               /**< channels x lead_samples zeros. */
    bool lead = true;                          /**< The next block follows a start or a gap: the margin first. */
    std::atomic<std::uint64_t> written{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> underrun{0};
};

//=============================================================================================================

StreamOutput::StreamOutput(const SampleStream& output, StreamOutputSettings settings)
: m_output(std::make_unique<Impl>())
{
    m_output->stream = output;
    m_output->settings = settings;
}

//=============================================================================================================

StreamOutput::~StreamOutput()
{
    // The writer first: the stream ends with the last node that writes it, then the device closes
    m_output->writer.reset();
    if (m_output->device) {
        m_output->device->close();
    }
}

//=============================================================================================================

SampleStream StreamOutput::stream() const
{
    return m_output->stream;
}

//=============================================================================================================

const StreamOutputSettings& StreamOutput::output_settings() const noexcept
{
    return m_output->settings;
}

//=============================================================================================================

std::uint64_t StreamOutput::written_samples() const noexcept
{
    return m_output->written.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t StreamOutput::dropped_samples() const noexcept
{
    return m_output->dropped.load(std::memory_order_relaxed);
}

//=============================================================================================================

std::uint64_t StreamOutput::underrun_samples() const noexcept
{
    return m_output->underrun.load(std::memory_order_relaxed);
}

//=============================================================================================================

void StreamOutput::own_device(std::unique_ptr<AcquisitionDevice> device)
{
    m_output->device = std::move(device);
}

//=============================================================================================================

EngineExpected<std::shared_ptr<const StreamInfo>> StreamOutput::prepare_output()
{
    Impl& d = *m_output;
    if (!d.stream.isValid() || d.stream.direction() != StreamDirection::Output) {
        return engine_error(EngineErrorCode::Source, std::format("{} needs an output stream", spec().type));
    }
    if (d.settings.lead_samples < 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a margin of {} samples", d.settings.lead_samples));
    }
    if (!d.writer) {
        auto writer = shared_writer(d.stream);
        if (!writer) {
            return engine_error(EngineErrorCode::Source, std::format("cannot write the output stream: {}", writer.error().text()));
        }
        d.writer = std::move(*writer);
    }
    std::shared_ptr<const StreamInfo> info = d.stream.info();
    if (!info || info->channels.empty()) {
        return engine_error(EngineErrorCode::Source, "the output stream has no channels");
    }
    if (d.settings.hold_on_underrun && !info->holdLastDeclared) {
        StreamInfo declared = *info;
        declared.holdLastDeclared = true;
        if (const StreamError error = d.writer->updateInfo(std::move(declared), d.writer->writePosition()); !error.ok()) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("cannot declare the hold on underrun: {}", error.text()));
        }
        info = d.stream.info();
    }
    d.channels = info->channels.size();
    d.silence.assign(d.channels * static_cast<std::size_t>(d.settings.lead_samples), 0.0);
    d.lead = true;
    if (d.device && d.device->state() != DeviceState::Running) {
        if (const StreamError error = d.device->start(); !error.ok()) {
            return engine_error(EngineErrorCode::Source, std::format("cannot start the output device: {}", error.text()));
        }
    }
    return info;
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
bool StreamOutput::append_samples(const double* data, std::size_t samples) noexcept MNE_NONBLOCKING
{
    // StreamWriter calls with a zero timeout never wait; without space the block is dropped rather than played late
    Impl& d = *m_output;
    StreamWriter& out = *d.writer;
    if (d.lead && !d.silence.empty()) {
        const std::size_t lead = d.silence.size() / d.channels;
        if (auto margin = out.beginWrite(lead, std::chrono::nanoseconds(0))) {
            out.commit(encode(StridedMatrixRef<const double>::columnMajor(d.silence.data(), d.channels, lead), *margin) ? margin->sampleCount() : 0);
            d.underrun.fetch_add(margin->underrun(), std::memory_order_relaxed);
            d.lead = false;
        }
    }
    auto view = out.beginWrite(samples, std::chrono::nanoseconds(0));
    if (!view) {
        d.dropped.fetch_add(samples, std::memory_order_relaxed);
        return false;
    }
    const bool encoded = static_cast<bool>(encode(StridedMatrixRef<const double>::columnMajor(data, d.channels, samples), *view));
    out.commit(encoded ? view->sampleCount() : 0);
    d.underrun.fetch_add(view->underrun(), std::memory_order_relaxed);
    d.lead = d.lead || view->underrun() > 0;
    (encoded ? d.written : d.dropped).fetch_add(samples, std::memory_order_relaxed);
    return encoded;
}

//=============================================================================================================

bool StreamOutput::schedule_samples(const double* data, std::size_t samples, std::int32_t event_code) noexcept MNE_NONBLOCKING
{
    Impl& d = *m_output;
    StreamWriter& out = *d.writer;
    const std::uint64_t at = out.earliestWritableSample() + static_cast<std::uint64_t>(d.settings.lead_samples);
    auto view = out.beginWriteAt(at, samples, std::chrono::nanoseconds(0));
    if (!view || view->sampleCount() != samples) {
        d.dropped.fetch_add(samples, std::memory_order_relaxed);
        return false;
    }
    const bool encoded = static_cast<bool>(encode(StridedMatrixRef<const double>::columnMajor(data, d.channels, samples), *view));
    static_cast<void>(out.pushEvent({at, static_cast<std::uint32_t>(samples), event_code}));
    out.commit(samples);
    (encoded ? d.written : d.dropped).fetch_add(samples, std::memory_order_relaxed);
    return encoded;
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
bool StreamOutput::write_state(const double* state) noexcept MNE_NONBLOCKING
{
    // StreamWriter calls with a zero timeout never wait; the encoder writes into the reserved samples
    Impl& d = *m_output;
    StreamWriter& out = *d.writer;
    const std::uint64_t earliest = out.earliestWritableSample();
    const std::uint64_t target = earliest + static_cast<std::uint64_t>(d.settings.lead_samples);
    const std::uint64_t from = std::max(out.writePosition(), earliest);
    if (from > target) {
        return true;
    }
    const auto samples = static_cast<std::size_t>(target - from + 1);
    auto view = out.beginWriteAt(from, samples, std::chrono::nanoseconds(0));
    if (!view || view->sampleCount() != samples) {
        d.dropped.fetch_add(samples, std::memory_order_relaxed);
        return false;
    }
    // A column stride of 0 repeats the one sample of the state
    const StridedMatrixRef<const double> repeated{state, d.channels, samples, 1, 0};
    const bool encoded = static_cast<bool>(encode(repeated, *view));
    out.commit(encoded ? samples : 0);
    d.underrun.fetch_add(view->underrun(), std::memory_order_relaxed);
    (encoded ? d.written : d.dropped).fetch_add(samples, std::memory_order_relaxed);
    return encoded;
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void StreamOutput::restart_output() noexcept
{
    m_output->lead = true;
}

//=============================================================================================================

bool StreamOutput::output_prepared() const noexcept
{
    return m_output->writer != nullptr;
}
