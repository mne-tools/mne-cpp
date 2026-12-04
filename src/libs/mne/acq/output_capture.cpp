//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     output_capture.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    OutputCapture definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "output_capture.h"
#include "sample_format.h"
#include "stream_reader.h"
#include "detail/sample_stream_core.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <optional>
#include <string>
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

/** @return The element of channel @p c at logical sample @p s of a view of one or two parts. */
template<typename View>
auto element_at(const View& view, std::size_t c, std::size_t s) noexcept MNE_NONBLOCKING
{
    const auto& first = view.part(0);
    return s < first.samples ? first.at(c, s) : view.part(1).at(c, s - first.samples);
}

MNE_NONBLOCKING_UNCHECKED_BEGIN

/** The device reader's next samples without waiting: up to @p samples, possibly none. */
std::optional<SampleBlock> take_committed(StreamReader& device, std::size_t samples) noexcept MNE_NONBLOCKING
{
    auto view = device.acquire(0, std::chrono::nanoseconds(0), samples);
    if (!view) {
        return std::nullopt;
    }
    return *view;
}

/** The capture writer's next @p samples without waiting, if there is space. */
std::optional<SampleBlockWriter> reserve_capture(StreamWriter& capture, std::size_t samples) noexcept MNE_NONBLOCKING
{
    auto view = capture.beginWrite(samples, std::chrono::nanoseconds(0));
    if (!view) {
        return std::nullopt;
    }
    return *view;
}

MNE_NONBLOCKING_UNCHECKED_END

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct OutputCapture::Impl
{
    SampleStream output;
    StreamReader device;
    StreamWriter capture;
    UnderrunFill fill = UnderrunFill::Zero;
    std::size_t channels = 0;
    std::size_t elementBytes = 0;
    std::size_t capacity = 0;
    std::vector<std::byte> last;            /**< The last emitted sample of every channel, for HoldLast. */
    std::atomic<std::uint64_t> position{0}; /**< Next sample to emit; written by the device thread. */
    std::atomic<std::uint64_t> played{0};
    std::atomic<std::uint64_t> filled{0};
    std::atomic<std::uint64_t> events{0};
    std::atomic<std::uint64_t> lost{0};

    /** Records @p count samples: from @p source (from its sample @p offset), or the fill where it is null. */
    void record(const SampleBlock* source, std::size_t offset, std::size_t count) noexcept MNE_NONBLOCKING
    {
        std::optional<SampleBlockWriter> view = reserve_capture(capture, count);
        if (source != nullptr) {
            for (std::size_t c = 0; c < channels && count > 0; ++c) {
                std::memcpy(last.data() + c * elementBytes, element_at(*source, c, offset + count - 1), elementBytes);
            }
        }
        if (!view) {
            lost.fetch_add(count, std::memory_order_relaxed);
            return;
        }
        for (std::size_t s = 0; s < count; ++s) {
            for (std::size_t c = 0; c < channels; ++c) {
                const std::byte* from = source != nullptr ? element_at(*source, c, offset + s) : last.data() + c * elementBytes;
                std::memcpy(element_at(*view, c, s), from, elementBytes);
            }
        }
        if (source != nullptr) {
            const auto& emitted = source->events();
            for (std::size_t e = 0; e < emitted.size(); ++e) {
                if (capture.pushEvent(emitted[e]).ok()) {
                    events.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        capture.commit(count);
    }
};

//=============================================================================================================

StreamExpected<OutputCapture> OutputCapture::create(StreamInfo info, const SampleStreamOptions& options)
{
    if (info.direction != StreamDirection::Output) {
        return StreamError(StreamErrorCode::WrongDirection, "an output capture needs an output stream");
    }
    auto core = detail::SampleStreamCore::create(info, options);
    if (!core) {
        return core.error();
    }
    const UnderrunFill fill = info.underrunFill;
    const std::size_t channels = info.channels.size();
    const std::size_t elementBytes = bytes_per_sample(info.format);
    info.direction = StreamDirection::Input; // the capture: the same channels, format and rate
    info.name += "_capture";
    auto writer = StreamWriter::create(std::move(info), options);
    if (!writer) {
        return writer.error();
    }
    SampleStream output(std::move(*core));
    StreamReaderOptions gating;
    gating.gating = true;
    gating.wait = WaitMode::Spin;
    auto reader = output.reader(StreamReader::ReadMode::Lossless, gating);
    if (!reader) {
        return reader.error();
    }
    OutputCapture result;
    result.m_impl = std::make_unique<Impl>();
    Impl& d = *result.m_impl;
    d.output = std::move(output);
    d.device = std::move(*reader);
    d.capture = std::move(*writer);
    d.fill = fill;
    d.channels = channels;
    d.elementBytes = elementBytes;
    d.capacity = d.capture.space();
    d.last.assign(d.channels * d.elementBytes, std::byte{0});
    return result;
}

//=============================================================================================================

OutputCapture::OutputCapture() noexcept = default;

OutputCapture::~OutputCapture() = default;

OutputCapture::OutputCapture(OutputCapture&& other) noexcept = default;

OutputCapture& OutputCapture::operator=(OutputCapture&& other) noexcept = default;

//=============================================================================================================

SampleStream OutputCapture::output() const noexcept
{
    return m_impl ? m_impl->output : SampleStream();
}

//=============================================================================================================

SampleStream OutputCapture::capture() const noexcept
{
    return m_impl ? m_impl->capture.stream() : SampleStream();
}

//=============================================================================================================

std::uint64_t OutputCapture::position() const noexcept MNE_NONBLOCKING
{
    return m_impl ? m_impl->position.load(std::memory_order_acquire) : 0;
}

//=============================================================================================================

StreamError OutputCapture::play(std::size_t samples) noexcept MNE_NONBLOCKING
{
    if (!m_impl) {
        return StreamErrorCode::InvalidState;
    }
    Impl& d = *m_impl;
    if (samples > d.capacity) {
        return StreamErrorCode::InvalidParameter;
    }
    std::size_t remaining = samples;
    while (remaining > 0) {
        std::optional<SampleBlock> view = take_committed(d.device, remaining);
        if (!view) {
            break;
        }
        const std::size_t count = view->sampleCount();
        if (count > 0) {
            d.record(&*view, 0, count);
            d.played.fetch_add(count, std::memory_order_relaxed);
        }
        static_cast<void>(d.device.release(*view));
        if (count == 0) {
            break;
        }
        remaining -= count;
    }
    if (remaining > 0) {
        static_cast<void>(d.device.consumeIdle(remaining));
        if (d.fill == UnderrunFill::Zero) {
            std::ranges::fill(d.last, std::byte{0});
        }
        d.record(nullptr, 0, remaining);
        d.filled.fetch_add(remaining, std::memory_order_relaxed);
    }
    d.position.store(d.position.load(std::memory_order_relaxed) + samples, std::memory_order_release);
    return {};
}

//=============================================================================================================

void OutputCapture::setTimebase(const StreamTimebase& timebase) noexcept
{
    if (m_impl) {
        m_impl->output.setTimebase(timebase);
        m_impl->capture.stream().setTimebase(timebase);
    }
}

//=============================================================================================================

void OutputCapture::setClock(const ClockModel& clock) noexcept MNE_NONBLOCKING
{
    if (m_impl) {
        // One clock for both: sample s is emitted and recorded at the same instant; the output's pipeline delay counts
        // after the emission, the capture's before its recording
        ClockModel emitted = clock;
        emitted.output = true;
        ClockModel recorded = clock;
        recorded.output = false;
        if (m_impl->output.m_core) {
            m_impl->output.m_core->clock.store(emitted);
        }
        m_impl->capture.setClock(recorded);
    }
}

//=============================================================================================================

void OutputCapture::finish() noexcept MNE_NONBLOCKING
{
    if (m_impl) {
        m_impl->capture.finish();
    }
}

//=============================================================================================================

OutputCaptureStats OutputCapture::stats() const noexcept
{
    if (!m_impl) {
        return {};
    }
    const Impl& d = *m_impl;
    return {d.played.load(std::memory_order_relaxed), d.filled.load(std::memory_order_relaxed), d.events.load(std::memory_order_relaxed),
            d.lost.load(std::memory_order_relaxed)};
}
