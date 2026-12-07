//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_event_log.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanEvent and ScanEventLog: what happened in a session, for the event strip, agents and the recording.
 *
 * The session writes every marker, alert, parameter change, client change, device and recording step into its event
 * log, each with a sequence number, the time and, where known, the sample of the reference source. Clients read the
 * log from a cursor (the last sequence number they saw), so a client that reconnects misses nothing that is still in
 * the log; the log keeps the newest entries up to its capacity.
 */

#ifndef MNE_SCAN_EVENT_LOG_H
#define MNE_SCAN_EVENT_LOG_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One entry of a session's event log: sequence, time, kind, severity, text, sample and data.
 *
 * @since 3.0.0
 */
struct ScanEvent
{
    std::uint64_t sequence = 0;   /**< Number in the log, from 1 on; set by ScanEventLog::append(). */
    std::string time{};           /**< When it happened, ISO 8601 UTC with milliseconds; set by append() if empty. */
    std::string kind{};           /**< "marker", "trigger", "alert", "parameter", "client", "device", "recording" or "session". */
    std::string severity{"info"}; /**< "info", "low", "medium" or "high" (alarm priorities after IEC 60601-1-8). */
    std::string text{};           /**< What happened, for people. */
    std::int64_t sample = -1;     /**< Sample of the reference source; -1 if not known. */
    JSONObject data{};            /**< Details for programs, e.g. the client and the parameters of a change. */

    /** @return The event as JSON. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * A thread-safe log of the newest events of a session with listeners.
 *
 * @brief Event log of a session: append, read from a cursor, listen.
 *
 * @since 3.0.0
 */
class ScanEventLog
{
public:
    /** Called after an event was appended, on the appending thread, outside the log's lock. */
    using Listener = std::function<void(const ScanEvent& event)>;

    //=========================================================================================================
    /**
     * @param[in] capacity   Events the log keeps; older ones are dropped.
     */
    explicit ScanEventLog(std::size_t capacity = 10000);

    //=========================================================================================================
    /**
     * Appends an event; sets its sequence number and, if empty, its time.
     *
     * @param[in] event   The event.
     *
     * @return Its sequence number.
     */
    std::uint64_t append(ScanEvent event);

    //=========================================================================================================
    /**
     * @param[in] after   Sequence number of the last event the reader has; 0 for all.
     * @param[in] limit   Most events returned; 0 for no limit.
     * @param[in] kind    Only events of this kind; empty for all.
     *
     * @return The events after @p after, oldest first.
     */
    [[nodiscard]] std::vector<ScanEvent> since(std::uint64_t after, std::size_t limit = 0, std::string_view kind = {}) const;

    /** @return Sequence number of the newest event; 0 if there is none. */
    [[nodiscard]] std::uint64_t last() const;

    /** @param[in] listener   Called after every append; replaces the previous one; null for none. */
    void set_listener(Listener listener);

private:
    mutable std::mutex m_mutex;
    std::deque<ScanEvent> m_events;
    std::size_t m_capacity;
    std::uint64_t m_last = 0;
    Listener m_listener;
};

} // namespace mne

#endif // MNE_SCAN_EVENT_LOG_H
