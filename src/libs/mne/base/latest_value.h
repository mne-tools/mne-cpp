//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     latest_value.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LatestValue, a triple buffer: one real-time writer publishes, readers on other threads take the newest value.
 *
 * A real-time thread that computes a result (an evoked response, a covariance, a head position) must hand it to a
 * user interface or a control channel without waiting for them, and they want only its newest value. A triple
 * buffer does that with three preallocated values: the writer fills its back value and publishes it by one atomic
 * exchange with the middle value; a reader takes the middle value by another exchange if it is newer than the one
 * it holds. Neither side waits for the other, nothing is allocated after construction, and a reader always sees a
 * complete value, never one the writer is filling.
 *
 * The writer is one thread at a time (the thread that runs a node). Readers may be any threads: they share the
 * reader's value and are serialised among themselves by a mutex that the writer never touches, so reading is not
 * real-time safe, writing is.
 *
 * Every value the writer fills must keep the size of the initial value (e.g. an Eigen matrix of the same shape), so
 * the writer never allocates; the initial value is copied into all three slots.
 *
 * @code
 * mne::LatestValue<Eigen::MatrixXd> slot(Eigen::MatrixXd::Zero(channels, samples)); // control path
 * slot.back() = average;                                                             // real-time thread
 * slot.publish();
 * Eigen::MatrixXd newest;                                                             // any other thread
 * const std::uint64_t version = slot.read(newest);                                   // 0 until the first publish()
 * @endcode
 */

#ifndef BASE_LATEST_VALUE_H
#define BASE_LATEST_VALUE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "realtime.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Latest-value slot: a lock-free triple buffer with one real-time writer and readers on any thread.
 *
 * @tparam T   A copyable value; the writer keeps the size of the initial value, so publishing never allocates.
 *
 * @snippet ex_engine_live/main.cpp engine_live_results
 *
 * @since 3.0.0
 */
template<class T>
class LatestValue
{
public:
    //=========================================================================================================
    /**
     * Allocates the three values as copies of @p initial; nothing is published yet.
     *
     * @param[in] initial   The value every slot starts with, with the size the writer keeps.
     */
    explicit LatestValue(const T& initial)
    : m_slots{initial, initial, initial}
    {
    }

    LatestValue(const LatestValue&) = delete;
    LatestValue& operator=(const LatestValue&) = delete;
    LatestValue(LatestValue&&) = delete;
    LatestValue& operator=(LatestValue&&) = delete;
    ~LatestValue() = default;

    //=========================================================================================================
    /**
     * Writer: the value to fill before publish(); it holds an older value, not necessarily the last one published.
     *
     * @return The writer's value.
     */
    [[nodiscard]] T& back() noexcept MNE_NONBLOCKING
    {
        return m_slots[m_back];
    }

    //=========================================================================================================
    /**
     * Writer: publishes the value back() was filled with, tagged with @p tag (e.g. the sample it was computed at);
     * then back() is another slot. One atomic exchange; never waits and never allocates.
     *
     * @param[in] tag   Stored with the value and returned by read().
     */
    void publish(std::uint64_t tag = 0) noexcept MNE_NONBLOCKING
    {
        const std::uint64_t version = m_published.load(std::memory_order_relaxed) + 1;
        m_versions[m_back] = version;
        m_tags[m_back] = tag;
        const std::uint8_t previous = m_middle.exchange(static_cast<std::uint8_t>(m_back | kFresh), std::memory_order_acq_rel);
        m_back = static_cast<std::uint8_t>(previous & kIndex);
        m_published.store(version, std::memory_order_release);
    }

    /** @return Values published so far; any thread. */
    [[nodiscard]] std::uint64_t version() const noexcept MNE_NONBLOCKING
    {
        return m_published.load(std::memory_order_acquire);
    }

    //=========================================================================================================
    /**
     * Reader: copies the newest published value into @p value.
     *
     * @param[out] value   Receives the value; unchanged if nothing was published yet.
     * @param[out] tag     Receives the tag of the value if not null.
     *
     * @return The version of the value (1 for the first publish()), or 0 if nothing was published yet.
     */
    std::uint64_t read(T& value, std::uint64_t* tag = nullptr) const
    {
        std::lock_guard lock(m_readers);
        refresh();
        if (m_versions[m_front] == 0) {
            return 0;
        }
        value = m_slots[m_front];
        if (tag != nullptr) {
            *tag = m_tags[m_front];
        }
        return m_versions[m_front];
    }

    //=========================================================================================================
    /**
     * Reader: calls @p visit with the newest published value without copying it; other readers wait meanwhile,
     * the writer does not.
     *
     * @param[in] visit   Called as visit(const T& value, std::uint64_t version, std::uint64_t tag) if anything was
     *                    published.
     *
     * @return The version visited, or 0 if nothing was published yet.
     */
    template<class Visit>
    std::uint64_t visit(Visit&& visit) const
    {
        std::lock_guard lock(m_readers);
        refresh();
        const std::uint64_t version = m_versions[m_front];
        if (version != 0) {
            std::forward<Visit>(visit)(m_slots[m_front], version, m_tags[m_front]);
        }
        return version;
    }

private:
    static constexpr std::uint8_t kIndex = 0x3U;
    static constexpr std::uint8_t kFresh = 0x4U;

    /** Takes the middle value if the writer published one since; under m_readers. */
    void refresh() const noexcept
    {
        if ((m_middle.load(std::memory_order_acquire) & kFresh) == 0) {
            return;
        }
        const std::uint8_t previous = m_middle.exchange(m_front, std::memory_order_acq_rel);
        m_front = static_cast<std::uint8_t>(previous & kIndex);
    }

    std::array<T, 3> m_slots;                      /**< The three values. */
    std::array<std::uint64_t, 3> m_versions{};     /**< Version of each slot; 0 for never published. */
    std::array<std::uint64_t, 3> m_tags{};         /**< Tag of each slot. */
    std::uint8_t m_back = 0;                       /**< The writer's slot. */
    mutable std::uint8_t m_front = 1;              /**< The readers' slot. */
    mutable std::atomic<std::uint8_t> m_middle{2}; /**< The slot in between, with kFresh if the writer published it. */
    std::atomic<std::uint64_t> m_published{0};     /**< Values published. */
    mutable std::mutex m_readers;                  /**< Serialises the readers; never taken by the writer. */
};

} // namespace mne

#endif // BASE_LATEST_VALUE_H
