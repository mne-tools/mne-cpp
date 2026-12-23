//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_alpha_replay.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Join logged Scan alpha decisions and operator responses on a recorded frame grid.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_alpha_replay.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <utility>

using namespace mne;

//=============================================================================================================

ScanAlphaReplay::ScanAlphaReplay(std::string referenceDomain, std::string channel)
: m_referenceDomain(std::move(referenceDomain))
, m_channel(std::move(channel))
{
}

//=============================================================================================================

bool ScanAlphaReplay::armByOperator(Time first, std::chrono::nanoseconds period, std::chrono::nanoseconds maxAge)
{
    m_lastSample = -1;
    return !m_referenceDomain.empty() && !m_channel.empty() && m_schedule.armByOperator(first, period, maxAge);
}

//=============================================================================================================

std::optional<ScanFrameCorrelation::Record> ScanAlphaReplay::submit(const ScanEvent& event, Time decided, Time submitted, std::optional<Capture> response)
{
    using Source = ScanFrameSchedule::Source;
    if (!m_schedule.nextRequest()) {
        return std::nullopt;
    }
    const auto& result = event.data;
    const auto status = result["status"].to_string();
    const auto& score = result["z_score"];
    const auto& power = result["power_v2"];
    const auto version = result["version"].to_integer();
    const auto hop = result["hop"].to_integer();
    ScanFrameSchedule::Request request{event.sequence, event.sample, {}};
    Source source = Source::Invalid;
    if (result.empty()) {
        source = Source::Lost;
    } else if (status == "stopped") {
        source = Source::Stopped;
    } else if (status == "stale") {
        source = Source::Stale;
    } else if (status == "gap") {
        source = Source::Gap;
    } else if (status == "feedback" && result["name"].to_string() == "alpha" && result["channel"].to_string() == m_channel &&
               result["sample"].is_integer() && event.sample >= 0 && result["sample"].to_integer() == event.sample &&
               result["version"].is_integer() && version > 0 && result["hop"].is_integer() && hop > 0 &&
               power.is_number() && std::isfinite(power.to_double()) && power.to_double() >= 0 && score.is_number() && std::isfinite(score.to_double())) {
        // A repeated latest value is not a new decision. A skipped publication could have been a blank.
        if (version <= m_lastVersion) {
            source = Source::Stale;
        } else if (m_lastSample >= 0 && (version - m_lastVersion != 1 || event.sample - m_lastSample != hop)) {
            source = Source::Gap;
        } else {
            source = Source::Ready;
            request.visual = ScanFrameSchedule::Gauge{std::clamp(0.5 + 0.25 * score.to_double(), 0.0, 1.0), decided};
        }
    }
    const auto frame = m_schedule.submit(submitted, source, request);
    if (!m_correlation.add(event, frame, {m_referenceDomain})) {
        static_cast<void>(m_schedule.stop(submitted));
        return std::nullopt;
    }
    if (m_schedule.nextRequest()) {
        m_lastSample = event.sample;
        m_lastVersion = version;
        if (response && response->event == event.sequence) {
            if (const auto captured = m_schedule.captureResponse(response->captured, response->code, response->sample)) {
                static_cast<void>(m_correlation.respond(*captured));
            }
        }
    }
    return m_correlation.takeNext();
}
