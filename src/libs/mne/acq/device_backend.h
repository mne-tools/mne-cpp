//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     device_backend.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    DeviceBackend: the interface a device, file or network backend implements behind an AcquisitionDevice.
 *
 * Users hold an AcquisitionDevice; backend authors derive from DeviceBackend. While opening, a backend creates
 * its input streams (it gets their writers) and output streams (it gets their gating readers). Between
 * start() and stop() it runs its own acquisition/output thread, interrupt handler or DMA callback.
 * AcquisitionDevice owns the backend and enforces the state machine, so a backend only implements transitions.
 */

#ifndef ACQ_DEVICE_BACKEND_H
#define ACQ_DEVICE_BACKEND_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include "device_control.h"
#include "output_capture.h"
#include "stream_error.h"
#include "stream_reader.h"
#include "sample_stream.h"
#include "stream_info.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

namespace detail
{
struct BackendAccess;
}

//=============================================================================================================
/**
 * What a source is, for display and provenance.
 *
 * @snippet ex_acq_oddball/main.cpp acq_device_open
 */
struct DeviceDescription
{
    std::string backend;        /**< Backend name, e.g. "synthetic", "brainflow". */
    std::string backendVersion; /**< Version of the runtime-loaded library, empty if none. */
    std::string device;         /**< Device model and serial, file path or stream name. */
    std::string uri;            /**< Canonical URI that reopens this source. */
};

//=============================================================================================================
/**
 * Electrode impedance of one channel.
 *
 * @snippet ex_acq_oddball/main.cpp acq_device_open
 */
struct ElectrodeImpedance
{
    std::size_t stream = 0;  /**< Stream index. */
    std::size_t channel = 0; /**< Channel index within the stream. */
    double ohms = 0.0;       /**< Electrode-skin (or -tissue) impedance magnitude in ohm. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * Base class of all backends.
 */
class ACQSHARED_EXPORT DeviceBackend
{
public:
    virtual ~DeviceBackend();
    DeviceBackend(const DeviceBackend&) = delete;
    DeviceBackend& operator=(const DeviceBackend&) = delete;

    /** @return Description of the opened device. */
    [[nodiscard]] virtual DeviceDescription description() const = 0;

    /**
     * Starts acquisition and output. Called in state Opened or Stopped.
     *
     * @return Success, or the error that prevented the start.
     */
    virtual StreamError start() = 0;

    /** Stops and joins every backend thread before returning. Called in state Running. */
    virtual void stop() = 0;

    /** Releases the device. Called once, after stop(). The default does nothing. */
    virtual void close();

    /**
     * Measures electrode impedances. Called in state Opened or Stopped; the default returns NotSupported.
     *
     * @param[in] timeout   Maximum duration of the measurement.
     *
     * @return One entry per measured electrode, or the error.
     */
    [[nodiscard]] virtual StreamExpected<std::vector<ElectrodeImpedance>> measureImpedances(std::chrono::milliseconds timeout);

    //=========================================================================================================
    /**
     * The device's controls. AcquisitionDevice reads them once, when it takes the backend; indices into this list name
     * the controls in the calls below and in DeviceControlEvent::control. The default offers none.
     *
     * @return The parameters, commands and status values of the device.
     */
    [[nodiscard]] virtual std::vector<DeviceControlInfo> controls() const;

    /**
     * Reads a parameter or status value. Control path; AcquisitionDevice serializes the calls. The default returns
     * NotSupported.
     *
     * @param[in] index   Index into controls().
     *
     * @return The value, or the error.
     */
    [[nodiscard]] virtual StreamExpected<ControlValue> readControl(std::size_t index);

    /**
     * Sets a parameter. AcquisitionDevice has checked that it is writable now and that the value has the right type
     * and range. A parameter that applies to samples takes effect at a block boundary and reports the first
     * sample in its ValueChanged event. The default returns NotSupported.
     *
     * @param[in] index   Index into controls().
     * @param[in] value   The new value.
     *
     * @return Success, or the error.
     */
    virtual StreamError writeControl(std::size_t index, const ControlValue& value);

    /**
     * Runs a command. AcquisitionDevice has checked that it may run now and the argument types. The default returns
     * NotSupported.
     *
     * @param[in] index       Index into controls().
     * @param[in] arguments   The arguments, in the order of DeviceControlInfo::arguments.
     * @param[in] timeout     Longest time to wait for the device.
     *
     * @return The result, or the error.
     */
    [[nodiscard]] virtual StreamExpected<ControlValue> invokeControl(std::size_t index, std::span<const ControlValue> arguments,
                                                                     std::chrono::milliseconds timeout);

    /** @return The streams created while opening, in creation order. */
    [[nodiscard]] std::span<const SampleStream> streams() const noexcept;

protected:
    DeviceBackend();

    //=========================================================================================================
    /**
     * Creates an input stream. Only while opening.
     *
     * @param[in] info      Stream description; direction must be Input.
     * @param[in] options   Ring options, e.g. an adopted DMA buffer.
     *
     * @return The writer, owned by the backend base and valid until the backend is destroyed.
     */
    StreamExpected<StreamWriter*> addInputStream(StreamInfo info, const SampleStreamOptions& options = {});

    //=========================================================================================================
    /**
     * Creates an output stream. Only while opening.
     *
     * @param[in] info      Stream description; direction must be Output.
     * @param[in] options   Ring options, e.g. the device's DMA transmit buffer.
     * @param[in] wait      How the device reader waits; device loops usually poll with acquire(0, 0).
     *
     * @return The gating device reader, owned by the backend base and valid until the backend is destroyed.
     */
    StreamExpected<StreamReader*> addOutputStream(StreamInfo info, const SampleStreamOptions& options = {},
                                                  WaitMode wait = WaitMode::Spin);

    //=========================================================================================================
    /**
     * Creates an output stream that is recorded back: the output stream and, after it, the input stream
     * "<name>_capture" with what the device emitted (OutputCapture). Only while opening. The device thread calls
     * OutputCapture::play() for the samples it emits; the backend publishes the timebase of its input streams
     * with OutputCapture::setTimebase(), so the capture maps onto them.
     *
     * @param[in] info      Stream description; direction must be Output.
     * @param[in] options   Ring options of both streams.
     *
     * @return The capture, owned by the backend base and valid until the backend is destroyed.
     *
     * @since 3.0.0
     */
    StreamExpected<OutputCapture*> addCapturedOutputStream(StreamInfo info, const SampleStreamOptions& options = {});

    /**
     * Reports a fatal error from any thread; the device moves to state Failed. Allocation-free.
     *
     * @param[in] error   The error.
     */
    void reportError(StreamError error) noexcept;

    /**
     * Publishes a control event from any thread, the acquisition thread included: lock-free and allocation-free.
     * The event is dropped (and counted) if the device's users have not taken the previous ones.
     *
     * @param[in] event   The event; hostNs is set to now if it is 0.
     */
    void publishControlEvent(const DeviceControlEvent& event) noexcept;

    /**
     * Publishes the clock model of one of the backend's output streams, whose writer belongs to the application:
     * when the device emits which sample. From the device thread as well: lock-free and allocation-free.
     *
     * @param[in] stream   An output stream of this backend.
     * @param[in] clock    The clock model; ClockModel::output should be true.
     *
     * @since 3.0.0
     */
    void setOutputClock(const SampleStream& stream, const ClockModel& clock) noexcept MNE_NONBLOCKING;

private:
    friend struct detail::BackendAccess;
    struct Impl;
    std::unique_ptr<Impl> m_pImpl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_DEVICE_BACKEND_H
