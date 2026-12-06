//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_event_log.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of ScanEvent and ScanEventLog.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_event_log.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject ScanEvent::to_json() const
{
    return JSONObject{{"sequence", static_cast<std::int64_t>(sequence)},
                      {"time", time},
                      {"kind", kind},
                      {"severity", severity},
                      {"text", text},
                      {"sample", sample},
                      {"data", data}};
}

//=============================================================================================================

ScanEventLog::ScanEventLog(std::size_t capacity)
: m_capacity(std::max<std::size_t>(capacity, 1))
{
}

//=============================================================================================================

std::uint64_t ScanEventLog::append(ScanEvent event)
{
    if (event.time.empty()) {
        event.time = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    }
    Listener listener;
    ScanEvent copy;
    std::uint64_t sequence = 0;
    {
        const std::lock_guard lock(m_mutex);
        sequence = ++m_last;
        event.sequence = sequence;
        m_events.push_back(std::move(event));
        while (m_events.size() > m_capacity) {
            m_events.pop_front();
        }
        listener = m_listener;
        if (listener) {
            copy = m_events.back();
        }
    }
    if (listener) {
        listener(copy);
    }
    return sequence;
}

//=============================================================================================================

std::vector<ScanEvent> ScanEventLog::since(std::uint64_t after, std::size_t limit, std::string_view kind) const
{
    std::vector<ScanEvent> events;
    const std::lock_guard lock(m_mutex);
    for (const ScanEvent& event : m_events) {
        if (event.sequence > after && (kind.empty() || event.kind == kind)) {
            events.push_back(event);
            if (limit != 0 && events.size() >= limit) {
                break;
            }
        }
    }
    return events;
}

//=============================================================================================================

std::uint64_t ScanEventLog::last() const
{
    const std::lock_guard lock(m_mutex);
    return m_last;
}

//=============================================================================================================

void ScanEventLog::set_listener(Listener listener)
{
    const std::lock_guard lock(m_mutex);
    m_listener = std::move(listener);
}
