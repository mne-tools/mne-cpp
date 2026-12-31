//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_alpha_replay.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Operator-side simulation of one Scan alpha stream, without a renderer or a device.
 */

#ifndef MNE_SCAN_ALPHA_REPLAY_H
#define MNE_SCAN_ALPHA_REPLAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_frame_correlation.h"
#include "scan_frame_schedule.h"
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace mne
{

/** @brief Replay one logged alpha result per scheduled slot, in order. Starts disarmed. @since 3.0.0 */
class ScanAlphaReplay
{
public:
    using Time = ScanFrameSchedule::Time;

    struct Capture
    {
        std::uint64_t event;
        Time captured;
        std::uint32_t code;
        std::int64_t sample;
        std::optional<double> uncertaintyNs{};
    };

    /** Bind one reference stream and its selected EEG channel. @since 3.0.0 */
    ScanAlphaReplay(std::string referenceDomain, std::string channel);

    /** Start a new grid only on explicit operator action. @since 3.0.0 */
    [[nodiscard]] bool armByOperator(Time first, std::chrono::nanoseconds period, std::chrono::nanoseconds maxAge);

    /**
     * event.data is the unmodified alpha result_summary, empty on source loss. Times are recorded host times.
     * Consume blanks too. No record means disarmed or uncorrelatable: clear the gauge, never retain a value.
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<ScanFrameCorrelation::Record> submit(const ScanEvent& event, Time decided, Time submitted, std::optional<Capture> response = {});

private:
    std::string m_referenceDomain;
    std::string m_channel;
    ScanFrameSchedule m_schedule;
    ScanFrameCorrelation m_correlation{1};
    std::int64_t m_lastSample = -1;
    std::int64_t m_lastVersion = 0;
};

/** Map a finite alpha z-score to [0,1], with the frozen baseline mean at the midpoint. @since 3.0.0 */
[[nodiscard]] double scan_alpha_level(double score) noexcept;

/** Offline alpha feedback simulation and timing report, with no access to devices or displays. @since 3.0.0 */
[[nodiscard]] CommandEntry scan_alpha_replay_command();

} // namespace mne

#endif // MNE_SCAN_ALPHA_REPLAY_H
