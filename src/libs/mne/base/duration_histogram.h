//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     duration_histogram.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DurationHistogram: a distribution of durations with percentiles, in fixed memory; DurationSummary.
 *
 * The buckets are log-linear, as in HdrHistogram: exact below 128 ns, then 64 buckets per power of two, so every
 * reported value is within 1/128 of a recorded one, from a nanosecond to centuries, in 30 KiB. Recording is a few
 * instructions and allocates nothing; percentiles walk the buckets.
 */

#ifndef BASE_DURATION_HISTOGRAM_H
#define BASE_DURATION_HISTOGRAM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "realtime.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Count, extremes, mean and the 50th, 99th and 99.9th percentiles of a distribution of durations.
 *
 * @snippet ex_base/main.cpp duration_histogram_usage
 *
 * @since 3.0.0
 */
struct DurationSummary
{
    std::uint64_t count = 0;          /**< Durations recorded; the other fields are 0 without any. */
    std::chrono::nanoseconds min{0};  /**< Shortest. */
    std::chrono::nanoseconds p50{0};  /**< Median. */
    std::chrono::nanoseconds p99{0};  /**< 99th percentile. */
    std::chrono::nanoseconds p999{0}; /**< 99.9th percentile. */
    std::chrono::nanoseconds max{0};  /**< Longest. */
    std::chrono::nanoseconds mean{0}; /**< Mean, rounded. */
};

//=============================================================================================================
/**
 * Records durations into log-linear buckets and reports percentiles within 1/128 of the true value (the middle of
 * the bucket, clamped to the shortest and longest duration recorded). Negative durations count as 0. Not
 * thread-safe: one thread records, or the owner aggregates on the control side.
 *
 * @brief A distribution of durations in fixed memory, with percentiles.
 *
 * @snippet ex_base/main.cpp duration_histogram_usage
 *
 * @since 3.0.0
 */
class BASESHARED_EXPORT DurationHistogram
{
public:
    /** Largest relative difference between a reported percentile and the recorded duration it stands for. */
    static constexpr double kRelativeError = 1.0 / 128.0;

    /** Allocates the buckets; the histogram is empty. */
    DurationHistogram();

    //=========================================================================================================
    /**
     * Records one duration. Allocates nothing.
     *
     * @param[in] duration   The duration; negative counts as 0.
     */
    void record(std::chrono::nanoseconds duration) noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Adds the durations of another histogram.
     *
     * @param[in] other   The histogram to add.
     */
    void merge(const DurationHistogram& other) noexcept;

    /** Forgets every duration. */
    void clear() noexcept;

    /** @return Durations recorded. */
    [[nodiscard]] std::uint64_t count() const noexcept;

    /** @return The shortest duration; 0 when empty. */
    [[nodiscard]] std::chrono::nanoseconds min() const noexcept;

    /** @return The longest duration; 0 when empty. */
    [[nodiscard]] std::chrono::nanoseconds max() const noexcept;

    /** @return The mean, rounded; 0 when empty. */
    [[nodiscard]] std::chrono::nanoseconds mean() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] fraction   The percentile as a fraction, e.g. 0.999 for the 99.9th; clamped to [0, 1].
     *
     * @return The smallest duration that at least @p fraction of the durations do not exceed, within
     *         kRelativeError; 0 when empty.
     */
    [[nodiscard]] std::chrono::nanoseconds percentile(double fraction) const noexcept;

    /** @return Count, extremes, mean, p50, p99 and p99.9. */
    [[nodiscard]] DurationSummary summary() const noexcept;

private:
    std::vector<std::uint64_t> m_counts; /**< Per bucket. */
    std::uint64_t m_count = 0;
    std::int64_t m_min = 0;
    std::int64_t m_max = 0;
    long double m_sum = 0.0L;
};

} // namespace mne

#endif // BASE_DURATION_HISTOGRAM_H
