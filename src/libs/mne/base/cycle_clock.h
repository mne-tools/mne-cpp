//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     cycle_clock.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CycleClock: the processor's cycle counter as a clock for timing on the real-time path.
 *
 * Reading the cycle counter costs a few nanoseconds and never enters the kernel: rdtsc on x86-64 (the invariant
 * time-stamp counter, the same on every core) and the virtual counter cntvct_el0 on 64-bit ARM. Elsewhere the
 * steady clock stands in. Ticks are converted to time on the control side with ns_per_tick(), which reads the
 * counter's frequency (ARM) or calibrates it once against the steady clock (x86-64, about 20 ms on the first call).
 */

#ifndef BASE_CYCLE_CLOCK_H
#define BASE_CYCLE_CLOCK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "realtime.h"

#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Timestamps on the real-time path from the cycle counter: now() is inline, allocation-free and lock-free, and
 * two readings on one thread give the ticks in between. Readings on different cores are comparable on x86-64 with
 * an invariant time-stamp counter and on 64-bit ARM. Convert ticks to time with to_nanoseconds() on the control
 * side, or with a factor from ns_per_tick() that was read there.
 *
 * @brief The processor's cycle counter as a clock, with its calibration to nanoseconds.
 *
 * @snippet ex_base/main.cpp cycle_clock_usage
 *
 * @since 3.0.0
 */
class BASESHARED_EXPORT CycleClock
{
public:
    //=========================================================================================================
    /**
     * @return The cycle counter: rdtsc on x86-64, cntvct_el0 on 64-bit ARM, else the steady clock in
     *         nanoseconds.
     */
    [[nodiscard]] static std::uint64_t now() noexcept MNE_NONBLOCKING
    {
#if defined(_MSC_VER) && defined(_M_X64)
        return __rdtsc();
#elif defined(__x86_64__)
        return __builtin_ia32_rdtsc();
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
        std::uint64_t ticks = 0;
        asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
        return ticks;
#else
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    }

    /** @return Whether now() reads a hardware counter; false where the steady clock stands in. */
    [[nodiscard]] static constexpr bool hardware() noexcept
    {
#if defined(__x86_64__) || defined(_M_X64) || (defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__)))
        return true;
#else
        return false;
#endif
    }

    //=========================================================================================================
    /**
     * Nanoseconds per tick: the counter frequency the processor reports (ARM), or a calibration against the steady
     * clock made once on the first call (x86-64, blocks about 20 ms). Call it on the control side, before the
     * real-time path needs it.
     *
     * @return Nanoseconds per tick; 1 where the steady clock stands in.
     */
    [[nodiscard]] static double ns_per_tick() noexcept;

    //=========================================================================================================
    /**
     * @param[in] ticks   A difference of two readings of now().
     *
     * @return The ticks as nanoseconds, rounded.
     */
    [[nodiscard]] static std::chrono::nanoseconds to_nanoseconds(std::uint64_t ticks) noexcept;
};

} // namespace mne

#endif // BASE_CYCLE_CLOCK_H
