//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     cycle_clock.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CycleClock definitions: the calibration of the cycle counter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "cycle_clock.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <thread>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
/** @return The frequency of cntvct_el0 in Hz, as the processor reports it. */
std::uint64_t counter_frequency() noexcept
{
    std::uint64_t hz = 0;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    return hz;
}
#endif

/** @return Nanoseconds per tick of the counter, measured against the steady clock over about 20 ms. */
double calibrate() noexcept
{
    if constexpr (!CycleClock::hardware()) {
        return 1.0;
    }
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
    if (const std::uint64_t hz = counter_frequency(); hz > 0) {
        return 1e9 / static_cast<double>(hz);
    }
#endif
    // Bracket each steady-clock reading by two counter readings and keep the tightest pair at both ends
    using Clock = std::chrono::steady_clock;
    const auto sample = [](std::uint64_t& ticks, Clock::time_point& time) {
        std::uint64_t best = ~std::uint64_t{0};
        for (int i = 0; i < 5; ++i) {
            const std::uint64_t before = CycleClock::now();
            const Clock::time_point at = Clock::now();
            const std::uint64_t after = CycleClock::now();
            if (after - before < best) {
                best = after - before;
                ticks = before + (after - before) / 2;
                time = at;
            }
        }
    };
    std::uint64_t ticks0 = 0;
    std::uint64_t ticks1 = 0;
    Clock::time_point time0;
    Clock::time_point time1;
    sample(ticks0, time0);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    sample(ticks1, time1);
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(time1 - time0).count();
    if (ticks1 <= ticks0 || ns <= 0) {
        return 1.0;
    }
    return static_cast<double>(ns) / static_cast<double>(ticks1 - ticks0);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

double CycleClock::ns_per_tick() noexcept
{
    static const double factor = calibrate();
    return factor;
}

//=============================================================================================================

std::chrono::nanoseconds CycleClock::to_nanoseconds(std::uint64_t ticks) noexcept
{
    return std::chrono::nanoseconds(std::llround(static_cast<double>(ticks) * ns_per_tick()));
}
