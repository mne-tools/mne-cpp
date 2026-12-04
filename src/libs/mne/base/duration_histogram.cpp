//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     duration_histogram.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DurationHistogram definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "duration_histogram.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int kLinearBits = 7;                                         // exact below 2^7 ns
constexpr std::uint64_t kLinear = std::uint64_t{1} << kLinearBits;     // 128 buckets of 1 ns
constexpr std::uint64_t kHalf = kLinear / 2;                           // 64 buckets per power of two above
constexpr std::size_t kBuckets = kLinear + (63 - kLinearBits) * kHalf; // up to 2^63 ns

/** Bucket of @p value. */
constexpr std::size_t bucket_of(std::uint64_t value) noexcept
{
    if (value < kLinear) {
        return static_cast<std::size_t>(value);
    }
    const int shift = std::bit_width(value) - kLinearBits;                // >= 1
    const std::uint64_t mantissa = value >> static_cast<unsigned>(shift); // in [64, 128)
    return static_cast<std::size_t>(kLinear + static_cast<std::uint64_t>(shift - 1) * kHalf + (mantissa - kHalf));
}

/** Middle of bucket @p index. */
constexpr std::uint64_t middle_of(std::size_t index) noexcept
{
    if (index < kLinear) {
        return index;
    }
    const std::uint64_t above = index - kLinear;
    const auto shift = static_cast<unsigned>(above / kHalf + 1);
    const std::uint64_t lower = (kHalf + above % kHalf) << shift;
    return lower + ((std::uint64_t{1} << shift) - 1) / 2;
}

static_assert(bucket_of(127) == 127 && bucket_of(128) == 128 && bucket_of(255) == 191 && bucket_of(256) == 192);
static_assert(middle_of(128) == 128 && middle_of(191) == 254 && middle_of(192) == 257);

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DurationHistogram::DurationHistogram()
: m_counts(kBuckets, 0)
{
}

//=============================================================================================================

void DurationHistogram::record(std::chrono::nanoseconds duration) noexcept MNE_NONBLOCKING
{
    const std::int64_t ns = std::max<std::int64_t>(0, duration.count());
    ++m_counts[bucket_of(static_cast<std::uint64_t>(ns))];
    m_min = m_count == 0 ? ns : std::min(m_min, ns);
    m_max = m_count == 0 ? ns : std::max(m_max, ns);
    m_sum += static_cast<long double>(ns);
    ++m_count;
}

//=============================================================================================================

void DurationHistogram::merge(const DurationHistogram& other) noexcept
{
    if (other.m_count == 0) {
        return;
    }
    for (std::size_t i = 0; i < kBuckets; ++i) {
        m_counts[i] += other.m_counts[i];
    }
    m_min = m_count == 0 ? other.m_min : std::min(m_min, other.m_min);
    m_max = m_count == 0 ? other.m_max : std::max(m_max, other.m_max);
    m_sum += other.m_sum;
    m_count += other.m_count;
}

//=============================================================================================================

void DurationHistogram::clear() noexcept
{
    std::ranges::fill(m_counts, std::uint64_t{0});
    m_count = 0;
    m_min = 0;
    m_max = 0;
    m_sum = 0.0L;
}

//=============================================================================================================

std::uint64_t DurationHistogram::count() const noexcept
{
    return m_count;
}

//=============================================================================================================

std::chrono::nanoseconds DurationHistogram::min() const noexcept
{
    return std::chrono::nanoseconds(m_min);
}

//=============================================================================================================

std::chrono::nanoseconds DurationHistogram::max() const noexcept
{
    return std::chrono::nanoseconds(m_max);
}

//=============================================================================================================

std::chrono::nanoseconds DurationHistogram::mean() const noexcept
{
    if (m_count == 0) {
        return std::chrono::nanoseconds(0);
    }
    return std::chrono::nanoseconds(std::llround(m_sum / static_cast<long double>(m_count)));
}

//=============================================================================================================

std::chrono::nanoseconds DurationHistogram::percentile(double fraction) const noexcept
{
    if (m_count == 0) {
        return std::chrono::nanoseconds(0);
    }
    const double clamped = std::clamp(fraction, 0.0, 1.0);
    const auto rank = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(clamped * static_cast<double>(m_count))));
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < kBuckets; ++i) {
        seen += m_counts[i];
        if (seen >= rank) {
            const auto value = static_cast<std::int64_t>(std::min<std::uint64_t>(middle_of(i), static_cast<std::uint64_t>(m_max)));
            return std::chrono::nanoseconds(std::clamp(value, m_min, m_max));
        }
    }
    return std::chrono::nanoseconds(m_max);
}

//=============================================================================================================

DurationSummary DurationHistogram::summary() const noexcept
{
    DurationSummary summary;
    summary.count = m_count;
    if (m_count == 0) {
        return summary;
    }
    summary.min = min();
    summary.p50 = percentile(0.5);
    summary.p99 = percentile(0.99);
    summary.p999 = percentile(0.999);
    summary.max = max();
    summary.mean = mean();
    return summary;
}
