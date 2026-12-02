//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acquisition_device.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    AcquisitionDevice definitions: the life cycle of an opened source around its backend.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acquisition_device.h"

#include "device_registry.h"
#include "detail/device_backend_impl.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <mutex>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE PRIVATE IMPLEMENTATION
//=============================================================================================================

struct AcquisitionDevice::Impl
{
    std::mutex controlMutex; // serializes control calls with start(), stop() and close(); taken before mutex
    mutable std::mutex mutex;
    std::unique_ptr<DeviceBackend> backend;
    std::vector<DeviceControlInfo> controls;
    DeviceState state = DeviceState::Opened;
    bool backendRunning = false; // start() succeeded and stop() has not yet joined the backend threads
    StreamError lastError;

    [[nodiscard]] bool failed() const noexcept
    {
        return backend && detail::BackendAccess::state(*backend).failed();
    }

    [[nodiscard]] DeviceState effectiveState() const noexcept
    {
        return failed() ? DeviceState::Failed : state;
    }

    [[nodiscard]] StreamError error() const
    {
        return failed() ? detail::BackendAccess::state(*backend).error : lastError;
    }

    void stopBackend()
    {
        if (backendRunning) {
            backend->stop();
            backendRunning = false;
        }
    }
};

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return Whether @p value is a valid value of type @p type for @p info (options and range included). */
bool fits(const DeviceControlInfo& info, ControlValueType type, const ControlValue& value)
{
    switch (type) {
        case ControlValueType::None:
            return std::holds_alternative<std::monostate>(value);
        case ControlValueType::Bool:
            return std::holds_alternative<bool>(value);
        case ControlValueType::Int:
            return std::holds_alternative<std::int64_t>(value) &&
                static_cast<double>(std::get<std::int64_t>(value)) >= info.minimum &&
                static_cast<double>(std::get<std::int64_t>(value)) <= info.maximum;
        case ControlValueType::Double: {
            if (!std::holds_alternative<double>(value) && !std::holds_alternative<std::int64_t>(value)) {
                return false;
            }
            const double number = std::holds_alternative<double>(value) ? std::get<double>(value)
                                                                        : static_cast<double>(std::get<std::int64_t>(value));
            return number >= info.minimum && number <= info.maximum; // NaN fails
        }
        case ControlValueType::String:
            return std::holds_alternative<std::string>(value);
        case ControlValueType::Enum:
            return std::holds_alternative<std::string>(value) &&
                std::find(info.options.begin(), info.options.end(), std::get<std::string>(value)) != info.options.end();
    }
    return false;
}

/** @return @p value as the type the control declares (an integer given for a Double becomes a double). */
ControlValue normalized(ControlValueType type, const ControlValue& value)
{
    if (type == ControlValueType::Double && std::holds_alternative<std::int64_t>(value)) {
        return static_cast<double>(std::get<std::int64_t>(value));
    }
    return value;
}

/** @return Whether a control that may run in states @p when may run in @p state. */
bool allowed(std::uint8_t when, DeviceState state)
{
    switch (state) {
        case DeviceState::Opened:
            return (when & ControlWhenOpened) != 0;
        case DeviceState::Running:
            return (when & ControlWhenRunning) != 0;
        case DeviceState::Stopped:
            return (when & ControlWhenStopped) != 0;
        default:
            return false;
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

StreamExpected<AcquisitionDevice> AcquisitionDevice::open(std::string_view uri)
{
    return DeviceRegistry::instance().open(uri);
}

//=============================================================================================================

AcquisitionDevice::AcquisitionDevice(std::unique_ptr<DeviceBackend> backend)
: m_pImpl(std::make_unique<Impl>())
{
    detail::BackendAccess::state(*backend).sealed = true;
    m_pImpl->controls = backend->controls();
    m_pImpl->backend = std::move(backend);
}

AcquisitionDevice::AcquisitionDevice() noexcept = default;

AcquisitionDevice::~AcquisitionDevice()
{
    close();
}

AcquisitionDevice::AcquisitionDevice(AcquisitionDevice&& other) noexcept = default;

AcquisitionDevice& AcquisitionDevice::operator=(AcquisitionDevice&& other) noexcept
{
    if (this != &other) {
        close();
        m_pImpl = std::move(other.m_pImpl);
    }
    return *this;
}

//=============================================================================================================

StreamError AcquisitionDevice::start()
{
    if (!m_pImpl) {
        return StreamErrorCode::InvalidState;
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex); // a control call never sees the state change under it
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    const DeviceState state = m_pImpl->effectiveState();
    if (state != DeviceState::Opened && state != DeviceState::Stopped) {
        return StreamErrorCode::InvalidState;
    }
    StreamError error = m_pImpl->backend->start();
    if (!error.ok()) {
        m_pImpl->lastError = error;
        return error;
    }
    m_pImpl->backendRunning = true;
    m_pImpl->state = DeviceState::Running;
    return {};
}

//=============================================================================================================

StreamExpected<std::vector<ElectrodeImpedance>> AcquisitionDevice::measureImpedances(std::chrono::milliseconds timeout)
{
    if (!m_pImpl) {
        return StreamErrorCode::InvalidState;
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    const DeviceState state = m_pImpl->effectiveState();
    if (state != DeviceState::Opened && state != DeviceState::Stopped) {
        return StreamErrorCode::InvalidState;
    }
    return m_pImpl->backend->measureImpedances(timeout);
}

//=============================================================================================================

StreamError AcquisitionDevice::stop()
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex);
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    m_pImpl->stopBackend();
    if (m_pImpl->state == DeviceState::Running) {
        m_pImpl->state = DeviceState::Stopped;
    }
    return m_pImpl->failed() ? m_pImpl->error() : StreamError();
}

//=============================================================================================================

void AcquisitionDevice::close()
{
    if (!m_pImpl) {
        return;
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex); // no control call is inside the backend
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    if (!m_pImpl->backend) {
        return;
    }
    m_pImpl->stopBackend();
    m_pImpl->lastError = m_pImpl->error();
    m_pImpl->backend->close();
    // Destroying the backend finishes its input streams: readers drain what was committed, then see EndOfStream.
    m_pImpl->backend.reset();
    m_pImpl->state = DeviceState::Closed;
}

//=============================================================================================================

DeviceState AcquisitionDevice::state() const noexcept
{
    if (!m_pImpl) {
        return DeviceState::Closed;
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->effectiveState();
}

//=============================================================================================================

std::span<const SampleStream> AcquisitionDevice::streams() const noexcept
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->backend ? m_pImpl->backend->streams() : std::span<const SampleStream>();
}

//=============================================================================================================

SampleStream AcquisitionDevice::stream(std::size_t index) const
{
    const auto all = streams();
    return index < all.size() ? all[index] : SampleStream();
}

//=============================================================================================================

SampleStream AcquisitionDevice::findStream(std::string_view name) const
{
    for (const SampleStream& stream : streams()) {
        if (stream.info()->name == name) {
            return stream;
        }
    }
    return {};
}

//=============================================================================================================

DeviceDescription AcquisitionDevice::description() const
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->backend ? m_pImpl->backend->description() : DeviceDescription();
}

//=============================================================================================================

DeviceStats AcquisitionDevice::stats() const
{
    DeviceStats out;
    out.state = state();
    for (const SampleStream& stream : streams()) {
        out.streams.push_back(stream.stats());
    }
    return out;
}

//=============================================================================================================

StreamError AcquisitionDevice::lastError() const
{
    if (!m_pImpl) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->error();
}

//=============================================================================================================

std::span<const DeviceControlInfo> AcquisitionDevice::controls() const noexcept
{
    return m_pImpl ? std::span<const DeviceControlInfo>(m_pImpl->controls) : std::span<const DeviceControlInfo>();
}

//=============================================================================================================

std::optional<std::size_t> AcquisitionDevice::findControl(std::string_view id) const noexcept
{
    const auto all = controls();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

StreamExpected<ControlValue> AcquisitionDevice::read(std::string_view id)
{
    const auto index = findControl(id);
    if (!index) {
        return StreamError(StreamErrorCode::InvalidParameter, "no control " + std::string(id));
    }
    if (m_pImpl->controls[*index].kind == DeviceControlKind::Command) {
        return StreamError(StreamErrorCode::InvalidParameter, std::string(id) + " is a command; invoke it");
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex);
    {
        std::lock_guard<std::mutex> lock(m_pImpl->mutex);
        const DeviceState state = m_pImpl->effectiveState();
        if (!m_pImpl->backend || state == DeviceState::Failed) {
            return StreamErrorCode::InvalidState;
        }
    }
    return m_pImpl->backend->readControl(*index);
}

//=============================================================================================================

StreamError AcquisitionDevice::write(std::string_view id, const ControlValue& value)
{
    const auto index = findControl(id);
    if (!index) {
        return {StreamErrorCode::InvalidParameter, "no control " + std::string(id)};
    }
    const DeviceControlInfo& info = m_pImpl->controls[*index];
    if (info.kind != DeviceControlKind::Parameter || !info.writable) {
        return {StreamErrorCode::InvalidParameter, std::string(id) + " cannot be set"};
    }
    if (!fits(info, info.type, value)) {
        return {StreamErrorCode::InvalidParameter, std::string(id) + ": the value has the wrong type or is out of range"};
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex);
    {
        std::lock_guard<std::mutex> lock(m_pImpl->mutex);
        if (!m_pImpl->backend || !allowed(info.when, m_pImpl->effectiveState())) {
            return {StreamErrorCode::InvalidState, std::string(id) + " cannot be set in this state"};
        }
    }
    return m_pImpl->backend->writeControl(*index, normalized(info.type, value));
}

//=============================================================================================================

StreamExpected<ControlValue> AcquisitionDevice::invoke(std::string_view id, std::span<const ControlValue> arguments,
                                                       std::chrono::milliseconds timeout)
{
    const auto index = findControl(id);
    if (!index) {
        return StreamError(StreamErrorCode::InvalidParameter, "no control " + std::string(id));
    }
    const DeviceControlInfo& info = m_pImpl->controls[*index];
    if (info.kind != DeviceControlKind::Command) {
        return StreamError(StreamErrorCode::InvalidParameter, std::string(id) + " is not a command");
    }
    if (arguments.size() != info.arguments.size()) {
        return StreamError(StreamErrorCode::InvalidParameter,
                           std::string(id) + " takes " + std::to_string(info.arguments.size()) + " arguments");
    }
    std::vector<ControlValue> checked;
    checked.reserve(arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (!fits(info, info.arguments[i], arguments[i])) {
            return StreamError(StreamErrorCode::InvalidParameter, std::string(id) + ": argument " + std::to_string(i + 1) + " has the wrong type or is out of range");
        }
        checked.push_back(normalized(info.arguments[i], arguments[i]));
    }
    std::lock_guard<std::mutex> control(m_pImpl->controlMutex);
    {
        std::lock_guard<std::mutex> lock(m_pImpl->mutex);
        if (!m_pImpl->backend || !allowed(info.when, m_pImpl->effectiveState())) {
            return StreamError(StreamErrorCode::InvalidState, std::string(id) + " cannot run in this state");
        }
    }
    return m_pImpl->backend->invokeControl(*index, checked, timeout);
}

//=============================================================================================================

std::size_t AcquisitionDevice::pollControlEvents(std::span<DeviceControlEvent> out)
{
    if (!m_pImpl) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    if (!m_pImpl->backend) {
        return 0;
    }
    auto& queue = detail::BackendAccess::state(*m_pImpl->backend).controlEvents;
    std::size_t n = 0;
    while (n < out.size() && queue.pop(out[n])) {
        ++n;
    }
    return n;
}

//=============================================================================================================

std::uint64_t AcquisitionDevice::droppedControlEvents() const
{
    if (!m_pImpl) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(m_pImpl->mutex);
    return m_pImpl->backend ? detail::BackendAccess::state(*m_pImpl->backend).controlEvents.dropped() : 0;
}
