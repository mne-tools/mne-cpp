//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     device_backend.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    DeviceBackend definitions: stream creation while opening and fatal-error reporting.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "device_backend.h"

#include "detail/device_backend_impl.h"
#include "detail/sample_stream_core.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DeviceBackend::DeviceBackend()
: m_pImpl(std::make_unique<Impl>())
{
}

DeviceBackend::~DeviceBackend() = default;

void DeviceBackend::close()
{
}

StreamExpected<std::vector<ElectrodeImpedance>> DeviceBackend::measureImpedances(std::chrono::milliseconds /*timeout*/)
{
    return StreamErrorCode::NotSupported;
}

//=============================================================================================================

std::vector<DeviceControlInfo> DeviceBackend::controls() const
{
    return {};
}

//=============================================================================================================

StreamExpected<ControlValue> DeviceBackend::readControl(std::size_t /*index*/)
{
    return StreamErrorCode::NotSupported;
}

//=============================================================================================================

StreamError DeviceBackend::writeControl(std::size_t /*index*/, const ControlValue& /*value*/)
{
    return StreamErrorCode::NotSupported;
}

//=============================================================================================================

StreamExpected<ControlValue> DeviceBackend::invokeControl(std::size_t /*index*/, std::span<const ControlValue> /*arguments*/,
                                                          std::chrono::milliseconds /*timeout*/)
{
    return StreamErrorCode::NotSupported;
}

//=============================================================================================================

void DeviceBackend::publishControlEvent(const DeviceControlEvent& event) noexcept
{
    DeviceControlEvent stamped = event;
    if (stamped.hostNs == 0) {
        stamped.hostNs =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    static_cast<void>(m_pImpl->controlEvents.push(stamped));
}

//=============================================================================================================

void DeviceBackend::setOutputClock(const SampleStream& stream, const ClockModel& clock) noexcept MNE_NONBLOCKING
{
    if (stream.m_core && stream.m_core->direction == StreamDirection::Output) {
        stream.m_core->clock.store(clock);
    }
}

//=============================================================================================================

std::span<const SampleStream> DeviceBackend::streams() const noexcept
{
    return m_pImpl->streams;
}

//=============================================================================================================

StreamExpected<StreamWriter*> DeviceBackend::addInputStream(StreamInfo info, const SampleStreamOptions& options)
{
    if (m_pImpl->sealed) {
        return StreamError(StreamErrorCode::InvalidState, "streams can only be added while opening");
    }
    if (info.direction != StreamDirection::Input) {
        return StreamError(StreamErrorCode::WrongDirection, "addInputStream() needs an input stream");
    }
    auto writer = StreamWriter::create(std::move(info), options);
    if (!writer) {
        return writer.error();
    }
    m_pImpl->writers.push_back(std::make_unique<StreamWriter>(std::move(*writer)));
    m_pImpl->streams.push_back(m_pImpl->writers.back()->stream());
    return m_pImpl->writers.back().get();
}

//=============================================================================================================

StreamExpected<StreamReader*> DeviceBackend::addOutputStream(StreamInfo info, const SampleStreamOptions& options, WaitMode wait)
{
    if (m_pImpl->sealed) {
        return StreamError(StreamErrorCode::InvalidState, "streams can only be added while opening");
    }
    if (info.direction != StreamDirection::Output) {
        return StreamError(StreamErrorCode::WrongDirection, "addOutputStream() needs an output stream");
    }
    // The application takes the writer later through SampleStream::writer(), so the core is created without one.
    auto core = detail::SampleStreamCore::create(std::move(info), options);
    if (!core) {
        return core.error();
    }
    SampleStream stream(std::move(*core));
    StreamReaderOptions gating;
    gating.wait = wait;
    gating.gating = true;
    auto reader = stream.reader(StreamReader::ReadMode::Lossless, gating);
    if (!reader) {
        return reader.error();
    }
    m_pImpl->deviceReaders.push_back(std::make_unique<StreamReader>(std::move(*reader)));
    m_pImpl->streams.push_back(std::move(stream));
    return m_pImpl->deviceReaders.back().get();
}

//=============================================================================================================

StreamExpected<OutputCapture*> DeviceBackend::addCapturedOutputStream(StreamInfo info, const SampleStreamOptions& options)
{
    if (m_pImpl->sealed) {
        return StreamError(StreamErrorCode::InvalidState, "streams can only be added while opening");
    }
    auto capture = OutputCapture::create(std::move(info), options);
    if (!capture) {
        return capture.error();
    }
    m_pImpl->captures.push_back(std::make_unique<OutputCapture>(std::move(*capture)));
    OutputCapture* added = m_pImpl->captures.back().get();
    m_pImpl->streams.push_back(added->output());
    m_pImpl->streams.push_back(added->capture());
    return added;
}

//=============================================================================================================

void DeviceBackend::reportError(StreamError error) noexcept
{
    int expected = 0;
    if (m_pImpl->errorState.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
        m_pImpl->error = std::move(error);
        m_pImpl->errorState.store(2, std::memory_order_release);
    }
}
