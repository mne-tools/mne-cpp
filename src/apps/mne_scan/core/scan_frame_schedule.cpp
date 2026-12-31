//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_frame_schedule.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Scan's frame deadlines, fail-blank policy and response windows.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_frame_schedule.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool ScanFrameSchedule::armByOperator(Time first, std::chrono::nanoseconds period, std::chrono::nanoseconds maxAge) noexcept
{
    m_frame = {};
    m_next.reset();
    if (first < Time{} || period <= 0ns || maxAge <= 0ns || first > Time::max() - period) {
        return false;
    }
    m_next = first;
    m_period = period;
    m_maxAge = maxAge;
    return true;
}

//=============================================================================================================

ScanFrameSchedule::Status ScanFrameSchedule::classify(Time now, Source source, const Request& request) const noexcept
{
    if (!m_next) {
        return Status::Disarmed;
    }
    if (source == Source::Lost) {
        return Status::Lost;
    }
    if (source == Source::Gap) {
        return Status::Gap;
    }
    if (source == Source::Stale) {
        return Status::Stale;
    }
    if (source == Source::Stopped) {
        return Status::Stopped;
    }
    if (source != Source::Ready || request.event == 0 || request.sample < 0 || request.sample < m_frame.sample) {
        return Status::Invalid;
    }
    if (now < *m_next || *m_next > Time::max() - m_period) {
        return Status::Invalid;
    }
    if (now >= *m_next + m_period) {
        return Status::Missed;
    }
    const auto validTarget = [](Target target) {
        return target == Target::Left || target == Target::Right;
    };
    std::optional<Time> decided;
    if (const auto* gauge = std::get_if<Gauge>(&request.visual)) {
        if (!std::isfinite(gauge->level) || gauge->level < 0 || gauge->level > 1) {
            return Status::Invalid;
        }
        decided = gauge->decided;
    } else if (const auto* cursor = std::get_if<Cursor>(&request.visual)) {
        if (!std::isfinite(cursor->position) || cursor->position < -1 || cursor->position > 1 || (cursor->target && !validTarget(*cursor->target))) {
            return Status::Invalid;
        }
        decided = cursor->decided;
    } else if (const auto* target = std::get_if<Target>(&request.visual)) {
        if (!validTarget(*target)) {
            return Status::Invalid;
        }
    } else if (const auto* cue = std::get_if<Cue>(&request.visual)) {
        if (cue->code == 0) {
            return Status::Invalid;
        }
    } else if (!std::holds_alternative<Rsvp>(request.visual)) {
        return Status::Invalid;
    }
    if (decided) {
        if (*decided < Time{} || *decided > now) {
            return Status::Invalid;
        }
        if (now - *decided > m_maxAge) {
            return Status::Stale;
        }
    }
    if (request.event <= m_frame.event) {
        return Status::Invalid;
    }
    return now == *m_next ? Status::OnTime : Status::Late;
}

//=============================================================================================================

ScanFrameSchedule::Frame ScanFrameSchedule::submit(Time now, Source source, const Request& request) noexcept
{
    const Status status = classify(now, source, request);
    const auto index = m_frame.requested ? m_frame.index + 1 : 0;
    m_frame = {index, m_next, now, request.event, request.sample, status, {}};
    if (status == Status::OnTime || status == Status::Late) {
        m_frame.visual = request.visual;
        *m_next += m_period;
        m_frame.responseEnd = m_next;
        m_responded = false;
    } else {
        m_next.reset();
    }
    return m_frame;
}

//=============================================================================================================

ScanFrameSchedule::Frame ScanFrameSchedule::stop(Time now) noexcept
{
    m_next.reset();
    m_frame = {};
    m_frame.submitted = now;
    m_frame.status = Status::Stopped;
    return m_frame;
}

//=============================================================================================================

std::optional<ScanFrameSchedule::Response> ScanFrameSchedule::captureResponse(Time now, std::uint32_t code, std::int64_t sample) noexcept
{
    if (!m_next || !m_frame.responseEnd || m_responded || code == 0 || sample < m_frame.sample || now < m_frame.submitted || now >= *m_frame.responseEnd) {
        return std::nullopt;
    }
    m_responded = true;
    return Response{m_frame.index, m_frame.event, m_frame.sample, code, sample, now};
}
