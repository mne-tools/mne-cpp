//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_frame_correlation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Join headless frame evidence by Scan event sequence, without inferring observations.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_frame_correlation.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{
bool valid_uncertainty(std::optional<double> ns)
{
    return !ns || (std::isfinite(*ns) && *ns >= 0);
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::optional<ScanFrameSchedule::Time> ScanFrameCorrelation::Record::estimatedSampleTime() const noexcept
{
    using Status = ScanFrameSchedule::Status;
    if (!timing.sampleClock || frame.sample < 0 || frame.status == Status::Gap || frame.status == Status::Lost || frame.status == Status::Invalid) {
        return std::nullopt;
    }
    const auto& clock = *timing.sampleClock;
    const double rate = clock.sfreq * clock.rateCorrection;
    if (clock.output || !(clock.sfreq > 0) || !(rate > 0) || !std::isfinite(rate) || !(clock.uncertaintyNs >= 0) || clock.anchorHostNs < 0 || clock.pipelineDelayNs < 0) {
        return std::nullopt;
    }

    // Only the distance from the local anchor is converted to double.
    const auto sample = static_cast<std::uint64_t>(frame.sample);
    const auto distance = sample >= clock.anchorSample ? sample - clock.anchorSample : clock.anchorSample - sample;
    if (distance > (1ULL << 53)) {
        return std::nullopt;
    }
    const double offset = static_cast<double>(distance) * 1e9 / rate * (sample < clock.anchorSample ? -1 : 1);
    if (std::abs(offset) >= 0x1p63) {
        return std::nullopt;
    }
    const auto delta = std::llround(offset);
    const auto anchor = clock.anchorHostNs - clock.pipelineDelayNs;
    if ((anchor > 0 && delta > std::numeric_limits<std::int64_t>::max() - anchor) || delta < -anchor) {
        return std::nullopt;
    }
    return ScanFrameSchedule::Time{std::chrono::nanoseconds{clock.physicalNs(sample)}};
}

//=============================================================================================================

ScanFrameCorrelation::ScanFrameCorrelation(std::size_t capacity)
: m_capacity(capacity)
{
}

//=============================================================================================================

bool ScanFrameCorrelation::add(const ScanEvent& event, const ScanFrameSchedule::Frame& frame, Timing timing)
{
    if (m_pending.size() >= m_capacity || event.sequence <= m_lastEvent || event.sequence != frame.event || !frame.requested ||
        (event.sample != -1 && event.sample != frame.sample) || timing.referenceDomain.empty() || !valid_uncertainty(timing.requestedUncertaintyNs) ||
        !valid_uncertainty(timing.submittedUncertaintyNs)) {
        return false;
    }
    m_pending.emplace(frame.event, Record{frame, std::move(timing)});
    m_lastEvent = frame.event;
    return true;
}

//=============================================================================================================

bool ScanFrameCorrelation::respond(const ScanFrameSchedule::Response& response, std::optional<double> uncertaintyNs)
{
    const auto it = m_pending.find(response.event);
    if (it == m_pending.end() || it->second.response || !valid_uncertainty(uncertaintyNs)) {
        return false;
    }
    Record& record = it->second;
    const auto& frame = record.frame;
    if ((frame.status != ScanFrameSchedule::Status::OnTime && frame.status != ScanFrameSchedule::Status::Late) ||
        !frame.responseEnd || response.captured >= *frame.responseEnd || response.frame != frame.index || response.frame_sample != frame.sample || response.sample < frame.sample || response.code == 0 || response.captured < frame.submitted) {
        return false;
    }
    record.response = response;
    record.responseUncertaintyNs = uncertaintyNs;
    return true;
}

//=============================================================================================================

bool ScanFrameCorrelation::observe(std::uint64_t event, Kind kind, Observation observation)
{
    const auto it = m_pending.find(event);
    if (it == m_pending.end() || observation.domain.empty() || (!observation.time && !observation.streamEvent) || !valid_uncertainty(observation.uncertaintyNs)) {
        return false;
    }
    Record& record = it->second;
    const auto attach = [&](std::optional<Observation>& slot) {
        if (slot) {
            return false;
        }
        slot = std::move(observation);
        return true;
    };
    switch (kind) {
        case Kind::Trigger:
            return attach(record.trigger);
        case Kind::Marker:
            return attach(record.marker);
        case Kind::Presented:
            return attach(record.presented);
        case Kind::Measured:
            return attach(record.measured);
    }
    return false;
}

//=============================================================================================================

std::optional<ScanFrameCorrelation::Record> ScanFrameCorrelation::takeNext()
{
    if (m_pending.empty()) {
        return std::nullopt;
    }
    auto first = m_pending.extract(m_pending.begin());
    return std::move(first.mapped());
}
