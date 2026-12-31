//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_frame_schedule.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Headless frame schedule for visual cues and gauge feedback in Scan.
 */

#ifndef MNE_SCAN_FRAME_SCHEDULE_H
#define MNE_SCAN_FRAME_SCHEDULE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <optional>
#include <variant>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Single-owner, one-slot-at-a-time schedule. No renderer, device or wall clock.
 *
 * All times are host steady-clock nanoseconds (or their recorded replay values), never a swap, presentation
 * or photon onset. Samples belong to one reference source; no sample/time conversion is inferred here.
 * The caller supplies the current source state even on loss, and consumes every result, including blanks.
 *
 * @since 3.0.0
 */
class ScanFrameSchedule
{
public:
    using Time = std::chrono::time_point<std::chrono::steady_clock, std::chrono::nanoseconds>;
    static constexpr PersonOutput person_output = PersonOutput::Sensory;

    enum class Source : std::uint8_t
    {
        Lost,
        Gap,
        Invalid,
        Ready,
        Stale,
        Stopped
    };

    enum class Status : std::uint8_t
    {
        Disarmed,
        OnTime,
        Late,
        Missed,
        Invalid,
        Stale,
        Gap,
        Lost,
        Stopped
    };

    struct Cue
    {
        std::uint32_t code = 0; /**< Nonzero cue identifier, independent of the event sequence. */
    };

    struct Gauge
    {
        double level = 0.0;         /**< Normalized, in [0, 1]. */
        Time decided = Time::min(); /**< When the decision was made, not the time of its source sample. */
    };

    /** Horizontal motor imagery target in participant coordinates. @since 3.0.0 */
    enum class Target : std::uint8_t
    {
        Left,
        Right
    };

    /** Signed horizontal feedback with an optional independent target. @since 3.0.0 */
    struct Cursor
    {
        double position = 0.0; /**< -1 left, 0 centre, +1 right, from the participant's perspective. */
        Time decided = Time::min();
        std::optional<Target> target{};
    };

    /** A scheduled picture or fixation-only interval, distinct from a fault blank. @since 3.0.0 */
    struct Rsvp
    {
        std::optional<std::uint32_t> image; /**< Zero-based stimulus ID; absent between images. */
        bool target = false;                /**< Fixation target, independent of image visibility. */
    };

    using Visual = std::variant<std::monostate, Cue, Gauge, Rsvp, Target, Cursor>; /**< monostate is always blank. */

    struct Request
    {
        std::uint64_t event = 0; /**< Scan event sequence, from 1. */
        std::int64_t sample = -1;
        Visual visual{};
    };

    struct Frame
    {
        std::uint64_t index = 0; /**< Zero-based slot since arming, meaningful with requested. */
        std::optional<Time> requested{};
        Time submitted{}; /**< Host handoff of the result, including a blank in place of a missed visual. */
        std::uint64_t event = 0;
        std::int64_t sample = -1;
        Status status = Status::Disarmed;
        Visual visual{};
        std::optional<Time> responseEnd{}; /**< Exclusive deadline for this slot, absent for blanks. */
    };

    struct Response
    {
        std::uint64_t frame;
        std::uint64_t event;
        std::int64_t frame_sample;
        std::uint32_t code;
        std::int64_t sample;
        Time captured;
    };

    /** Start a new grid with positive period and maximum decision age. Invalid settings disarm. @since 3.0.0 */
    [[nodiscard]] bool armByOperator(Time first, std::chrono::nanoseconds period, std::chrono::nanoseconds maxAge) noexcept;

    /** Host deadline to schedule the next submission against; none while disarmed. @since 3.0.0 */
    [[nodiscard]] std::optional<Time> nextRequest() const noexcept
    {
        return m_next;
    }

    /**
     * Submit the next slot. Lateness within a slot never shifts the grid. A whole period late is a miss:
     * blank and disarm rather than play catch-up. Early submission and any input fault also blank and disarm.
     * @since 3.0.0
     */
    [[nodiscard]] Frame submit(Time now, Source source, const Request& request) noexcept;

    /** Immediately blank, discard the response window and require a new operator arm. @since 3.0.0 */
    [[nodiscard]] Frame stop(Time now) noexcept;

    /** First valid response within the submitted frame's slot, not evidence that it was seen. @since 3.0.0 */
    [[nodiscard]] std::optional<Response> captureResponse(Time now, std::uint32_t code, std::int64_t sample) noexcept;

private:
    [[nodiscard]] Status classify(Time now, Source source, const Request& request) const noexcept;

    std::optional<Time> m_next;
    std::chrono::nanoseconds m_period{};
    std::chrono::nanoseconds m_maxAge{};
    Frame m_frame{};
    bool m_responded = false;
};

} // namespace mne

#endif // MNE_SCAN_FRAME_SCHEDULE_H
