//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acquisition_device.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    AcquisitionDevice: an opened device, file or network endpoint with its input and output streams (control path).
 *
 * Lifecycle: open() -> Opened -> start() -> Running -> stop() -> Stopped -> (start() again) ...
 * -> close() -> Closed. stop() joins the backend threads (output streams emit their underrun fill
 * from then on), close() releases the device, the destructor equals close(). A backend error moves the source to Failed; lastError() names it.
 * Streams and readers obtained from a source stay valid after close() and report EndOfStream.
 */

#ifndef ACQ_ACQUISITION_DEVICE_H
#define ACQ_ACQUISITION_DEVICE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include "device_backend.h"
#include "device_control.h"
#include "stream_error.h"
#include "sample_stream.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * State of a source.
 */
enum class DeviceState : std::uint8_t
{
    Opened = 0,  /**< Device connected and described; streams exist; no data flows. */
    Running = 1, /**< Acquiring. */
    Stopped = 2, /**< Acquisition stopped; can be restarted. */
    Failed = 3,  /**< The backend reported a fatal error; only close() is allowed. */
    Closed = 4   /**< Device released. */
};

//=============================================================================================================
/**
 * Snapshot of a source and its streams (control path, allocates).
 */
struct DeviceStats
{
    DeviceState state = DeviceState::Closed; /**< State at the time of the snapshot. */
    std::vector<SampleStreamStats> streams;  /**< One entry per stream. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * An opened source. Move-only handle that owns its backend.
 *
 * @snippet ex_acq_oddball/main.cpp acq_device_open
 */
class ACQSHARED_EXPORT AcquisitionDevice
{
public:
    //=========================================================================================================
    /**
     * Opens a source through DeviceRegistry, e.g. "synthetic://", "fiff:///data/raw.fif?realtime=1".
     *
     * @param[in] uri   Source URI.
     *
     * @return The opened source, or InvalidUri, UnknownScheme, InvalidParameter, BackendUnavailable, ...
     */
    [[nodiscard]] static StreamExpected<AcquisitionDevice> open(std::string_view uri);

    /**
     * Wraps an already opened backend.
     *
     * @param[in] backend   The backend. @pre backend != nullptr
     */
    explicit AcquisitionDevice(std::unique_ptr<DeviceBackend> backend);

    AcquisitionDevice() noexcept;
    ~AcquisitionDevice(); /**< Equals close(). */
    AcquisitionDevice(AcquisitionDevice&& other) noexcept;
    AcquisitionDevice& operator=(AcquisitionDevice&& other) noexcept;
    AcquisitionDevice(const AcquisitionDevice&) = delete;
    AcquisitionDevice& operator=(const AcquisitionDevice&) = delete;

    /** Starts acquisition and output. @return InvalidState unless Opened or Stopped, or the backend's error. */
    StreamError start();

    /**
     * Stops acquisition and output and joins the backend threads. No-op unless Running.
     *
     * @return The backend's error, or success.
     */
    StreamError stop();

    /** Stops if needed and releases the device. Idempotent. */
    void close();

    /** @return The current state. */
    [[nodiscard]] DeviceState state() const noexcept;

    /** @return All streams of the source. */
    [[nodiscard]] std::span<const SampleStream> streams() const noexcept;

    /**
     * @param[in] index   Stream index; 0 is the primary stream.
     *
     * @return The stream, or an invalid stream if out of range.
     */
    [[nodiscard]] SampleStream stream(std::size_t index = 0) const;

    /**
     * @param[in] name   Stream name.
     *
     * @return The stream, or an invalid stream if there is none.
     */
    [[nodiscard]] SampleStream findStream(std::string_view name) const;

    /** @return Description of the source. */
    [[nodiscard]] DeviceDescription description() const;

    /** @return State and per-stream counters. */
    [[nodiscard]] DeviceStats stats() const;

    //=========================================================================================================
    /**
     * Measures the electrode impedances (control path, allocates). Not while Running: amplifiers inject a
     * test current for it.
     *
     * @param[in] timeout   Maximum duration of the measurement.
     *
     * @return One entry per electrode channel, or InvalidState (Running, Failed, Closed), NotSupported
     *         (the device cannot measure impedances), or the backend's error.
     */
    [[nodiscard]] StreamExpected<std::vector<ElectrodeImpedance>> measureImpedances(
        std::chrono::milliseconds timeout = std::chrono::seconds(10));

    /** @return The last error reported by the backend or a failed transition; success if none. */
    [[nodiscard]] StreamError lastError() const;

    //=========================================================================================================
    /**
     * The parameters, commands and status values the device offers (device_control.h). The list does not change
     * while the device is open; an index into it names a control in DeviceControlEvent::control.
     *
     * @return The controls, empty for a device without any or a closed handle.
     */
    [[nodiscard]] std::span<const DeviceControlInfo> controls() const noexcept;

    /**
     * @param[in] id   Control id, e.g. "gain".
     *
     * @return Its index in controls(), or nothing.
     */
    [[nodiscard]] std::optional<std::size_t> findControl(std::string_view id) const noexcept;

    /**
     * Reads a parameter or status value (control path).
     *
     * @param[in] id   Control id.
     *
     * @return The value, or InvalidParameter (no such parameter or status), InvalidState, NotSupported or the
     *         backend's error.
     */
    [[nodiscard]] StreamExpected<ControlValue> read(std::string_view id);

    /**
     * Sets a parameter (control path). The type, range, options and the states in which it may be set are
     * checked first; an integer is accepted for a number. A parameter that applies to samples takes effect at
     * the next block and reports the first sample in its ValueChanged event.
     *
     * @param[in] id      Control id.
     * @param[in] value   New value.
     *
     * @return Success, or InvalidParameter, InvalidState or the backend's error.
     */
    StreamError write(std::string_view id, const ControlValue& value);

    /**
     * Runs a command (control path) and waits for its result.
     *
     * @param[in] id          Control id.
     * @param[in] arguments   Arguments in the order of DeviceControlInfo::arguments.
     * @param[in] timeout     Longest time to wait for the device.
     *
     * @return The result (std::monostate for a command without one), or InvalidParameter, InvalidState, Timeout
     *         or the backend's error.
     */
    [[nodiscard]] StreamExpected<ControlValue> invoke(std::string_view id, std::span<const ControlValue> arguments = {},
                                                      std::chrono::milliseconds timeout = std::chrono::seconds(10));

    /**
     * Takes the control events published since the last call, oldest first: value changes, status updates,
     * alerts and finished commands. Poll it regularly, e.g. from a user interface's timer; the queue holds 256
     * events and drops newer ones while it is full.
     *
     * @param[out] out   Space for the events.
     *
     * @return The number of events written to @p out.
     */
    std::size_t pollControlEvents(std::span<DeviceControlEvent> out);

    /** @return Control events dropped because nobody took them in time. */
    [[nodiscard]] std::uint64_t droppedControlEvents() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_pImpl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_ACQUISITION_DEVICE_H
