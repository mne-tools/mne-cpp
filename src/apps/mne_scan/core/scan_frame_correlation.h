//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_frame_correlation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Headless correlation of Scan log events, scheduled frames and external observations.
 */

#ifndef MNE_SCAN_FRAME_CORRELATION_H
#define MNE_SCAN_FRAME_CORRELATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_event_log.h"
#include "scan_frame_schedule.h"
#include <mne/acq/acq.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace mne
{

//=============================================================================================================
/**
 * @brief Single-owner replay window for one ScanEventLog, one scheduled slot per event sequence.
 *
 * Supply frames in log order. Evidence may arrive out of order until takeNext() closes its event. Never
 * match by proximity, code, sample or slot alone: all can repeat after a discontinuity. A full window
 * refuses new frames without evicting pending evidence. Unknown uncertainties are absent, not zero.
 * @since 3.0.0
 */
class ScanFrameCorrelation
{
public:
    enum class Kind : std::uint8_t
    {
        Trigger,
        Marker,
        Presented,
        Measured
    };

    /** An external reading in its original clock domain. A stream event may have only a sample. @since 3.0.0 */
    struct Observation
    {
        std::string domain;
        std::optional<std::chrono::nanoseconds> time{};
        std::optional<double> uncertaintyNs{};
        std::optional<StreamEvent> streamEvent{};
        std::string label{};
    };

    /** Timing supplied with this slot only. The input clock snapshot describes frame.sample, not the display. @since 3.0.0 */
    struct Timing
    {
        std::string referenceDomain;
        std::optional<ClockModel> sampleClock{};
        std::optional<double> requestedUncertaintyNs{};
        std::optional<double> submittedUncertaintyNs{};
    };

    /** Requested, submitted and captured are host steady-clock times, as typed by ScanFrameSchedule. @since 3.0.0 */
    struct Record
    {
        ScanFrameSchedule::Frame frame;
        Timing timing;
        std::optional<ScanFrameSchedule::Response> response{};
        std::optional<double> responseUncertaintyNs{};
        std::optional<Observation> trigger{};
        std::optional<Observation> marker{};
        std::optional<Observation> presented{};
        std::optional<Observation> measured{};

        /** Model estimate in host time, with sampleClock->uncertaintyNs; never an observation. @since 3.0.0 */
        [[nodiscard]] std::optional<ScanFrameSchedule::Time> estimatedSampleTime() const noexcept;
    };

    /** Maximum number of pending log events. @since 3.0.0 */
    explicit ScanFrameCorrelation(std::size_t capacity);
    ScanFrameCorrelation(const ScanFrameCorrelation&) = delete;
    ScanFrameCorrelation& operator=(const ScanFrameCorrelation&) = delete;

    /** Accept a scheduled result, including a blank, if its log identity and reference sample agree. @since 3.0.0 */
    [[nodiscard]] bool add(const ScanEvent& event, const ScanFrameSchedule::Frame& frame, Timing timing);

    /** Attach the first matching captureResponse() result. @since 3.0.0 */
    [[nodiscard]] bool respond(const ScanFrameSchedule::Response& response, std::optional<double> uncertaintyNs = {});

    /** Attach the first valid reading of this kind to a pending event. @since 3.0.0 */
    [[nodiscard]] bool observe(std::uint64_t event, Kind kind, Observation observation);

    /** Deliver the oldest record exactly once, even when some evidence is still missing. @since 3.0.0 */
    [[nodiscard]] std::optional<Record> takeNext();

private:
    std::size_t m_capacity;
    std::uint64_t m_lastEvent = 0;
    std::map<std::uint64_t, Record> m_pending;
};

} // namespace mne

#endif // MNE_SCAN_FRAME_CORRELATION_H
