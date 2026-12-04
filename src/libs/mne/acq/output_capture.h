//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     output_capture.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    OutputCapture: an output stream whose emitted samples are recorded back as an input stream.
 *
 * The device side of an output stream (its gating reader) plays what the application committed, or the stream's
 * UnderrunFill where it committed nothing in time. An OutputCapture plays the output for the device and records
 * every emitted sample, fill included, into an input stream "<name>_capture" with the same channels, at the same
 * sample index: the index at which the device emitted it. With the timebase of the device's input streams, the
 * capture is a recorded channel like any other, so the latency from an input sample to the output it caused is the
 * difference of two sample indices on one clock (map_sample()). Events pushed to the output (scheduled triggers) are
 * recorded with the samples.
 *
 * A backend creates it while opening with DeviceBackend::addCapturedOutputStream() and calls play() on its device
 * thread once per period, for the samples it emits in that period (a hardware loopback, trigger out wired to
 * trigger in, records the same), and publishes the clock of both streams with setClock(). synthetic://?trigger_out=1
 * and simulated-audio:// are built this way.
 */

#ifndef ACQ_OUTPUT_CAPTURE_H
#define ACQ_OUTPUT_CAPTURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include <mne/base/realtime.h>
#include "sample_stream.h"
#include "stream_error.h"
#include "stream_info.h"
#include "stream_timebase.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What an OutputCapture emitted and recorded.
 *
 * @snippet ex_engine/main.cpp acq_output_capture
 *
 * @since 3.0.0
 */
struct OutputCaptureStats
{
    std::uint64_t played = 0; /**< Samples emitted from what the writer committed. */
    std::uint64_t fill = 0;   /**< Samples emitted as underrun fill. */
    std::uint64_t events = 0; /**< Events emitted and recorded. */
    std::uint64_t lost = 0;   /**< Emitted samples the capture stream could not take because a gating reader held it full; the capture's indices then lag the output's, so read it without gating. */
};

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * The device side of an output stream together with an input stream that records what it emitted. Move-only.
 * play() allocates nothing, takes no lock and never waits.
 *
 * @brief An output stream played for a device and recorded back, sample for sample, as an input stream.
 *
 * @snippet ex_engine/main.cpp acq_output_capture
 *
 * @since 3.0.0
 */
class ACQSHARED_EXPORT OutputCapture
{
public:
    //=========================================================================================================
    /**
     * Creates the output stream, its device reader, and the capture stream: the same channels, format and rate,
     * direction Input, named "<info.name>_capture".
     *
     * @param[in] info      Description of the output stream; direction Output.
     * @param[in] options   Ring options of both streams.
     *
     * @return The capture, or WrongDirection (an input stream), or the error of creating a stream.
     */
    [[nodiscard]] static StreamExpected<OutputCapture> create(StreamInfo info, const SampleStreamOptions& options = {});

    OutputCapture() noexcept;
    ~OutputCapture();
    OutputCapture(OutputCapture&& other) noexcept;
    OutputCapture& operator=(OutputCapture&& other) noexcept;
    OutputCapture(const OutputCapture&) = delete;
    OutputCapture& operator=(const OutputCapture&) = delete;

    /** @return The output stream; the application takes its writer with SampleStream::writer(). */
    [[nodiscard]] SampleStream output() const noexcept;

    /** @return The input stream that records what was emitted. */
    [[nodiscard]] SampleStream capture() const noexcept;

    /** @return The sample index the device emits next, in both streams. */
    [[nodiscard]] std::uint64_t position() const noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Emits the next @p samples samples: what the writer committed in time, then underrun fill (zero, or the last
     * emitted sample with UnderrunFill::HoldLast) for the rest; records them, and the output's events among them,
     * into the capture stream at the same sample indices and commits them. Device thread only.
     *
     * @param[in] samples   Samples to emit, at most the capacity of the rings.
     *
     * @return Success, InvalidParameter (more than the capacity) or InvalidState (an empty capture).
     */
    StreamError play(std::size_t samples) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Publishes the timebase of both streams, normally that of the device's input streams (control path).
     *
     * @param[in] timebase   The timebase.
     */
    void setTimebase(const StreamTimebase& timebase) noexcept;

    //=========================================================================================================
    /**
     * Publishes the clock of the device's output: which sample it emits when. The output stream gets it as an
     * output clock (ClockModel::output true), the capture stream the same mapping as an input clock, since every
     * sample is recorded where it was emitted. The one way a backend publishes the clock of an output stream, whose
     * writer belongs to the application (since 3.0.0 also for the output stream).
     *
     * @param[in] clock   The clock model; ClockModel::output is set per stream.
     */
    void setClock(const ClockModel& clock) noexcept MNE_NONBLOCKING;

    /** Ends the capture stream; its readers drain it and then receive EndOfStream. */
    void finish() noexcept MNE_NONBLOCKING;

    /** @return What was emitted and recorded; thread-safe. */
    [[nodiscard]] OutputCaptureStats stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_OUTPUT_CAPTURE_H
