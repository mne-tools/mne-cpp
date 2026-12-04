//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     denormal_flush.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DenormalFlushScope flushes denormal numbers to zero on the calling thread (FTZ/DAZ, FPCR.FZ).
 *
 * A recursive filter whose input goes quiet decays towards zero; once its state falls below the smallest normal
 * double (about 2.2e-308) every operation on it takes a slow path of the processor, often a hundred times slower.
 * On a real-time thread that turns silence into missed deadlines. Flushing denormals to zero replaces such results
 * (and, on x86, such operands) by zero; the error is below 2.2e-308 per operation, far below anything a
 * measurement resolves. The setting belongs to a thread: x86 keeps it in MXCSR (FTZ and DAZ), arm64 in FPCR (FZ).
 * Elsewhere the functions do nothing and report false.
 */

#ifndef BASE_DENORMAL_FLUSH_H
#define BASE_DENORMAL_FLUSH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "realtime.h"
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <xmmintrin.h>
#define MNE_DENORMAL_FLUSH_X86
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#define MNE_DENORMAL_FLUSH_ARM64
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

namespace detail
{

#if defined(MNE_DENORMAL_FLUSH_X86)
inline constexpr std::uint64_t kDenormalFlushBits = 0x8040U; // MXCSR: FTZ (bit 15) and DAZ (bit 6)
#elif defined(MNE_DENORMAL_FLUSH_ARM64)
inline constexpr std::uint64_t kDenormalFlushBits = 1ULL << 24U; // FPCR: FZ
#else
inline constexpr std::uint64_t kDenormalFlushBits = 0;
#endif

/** @return The floating-point control register of the calling thread; 0 where it is not supported. */
inline std::uint64_t read_fp_control() noexcept MNE_NONBLOCKING
{
#if defined(MNE_DENORMAL_FLUSH_X86)
    return _mm_getcsr();
#elif defined(MNE_DENORMAL_FLUSH_ARM64)
    std::uint64_t value = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(value));
    return value;
#else
    return 0;
#endif
}

/** @param[in] value   The new floating-point control register of the calling thread; ignored where not supported. */
inline void write_fp_control(std::uint64_t value) noexcept MNE_NONBLOCKING
{
#if defined(MNE_DENORMAL_FLUSH_X86)
    _mm_setcsr(static_cast<unsigned int>(value));
#elif defined(MNE_DENORMAL_FLUSH_ARM64)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(value));
#else
    static_cast<void>(value);
#endif
}

} // namespace detail

//=============================================================================================================
/**
 * @return Whether the calling thread flushes denormal results to zero; false where the platform has no such mode.
 *
 * @snippet ex_dsp_streaming/main.cpp denormal_flush_usage
 *
 * @since 3.0.0
 */
inline bool denormals_flushed() noexcept MNE_NONBLOCKING
{
    return detail::kDenormalFlushBits != 0 && (detail::read_fp_control() & detail::kDenormalFlushBits) == detail::kDenormalFlushBits;
}

//=============================================================================================================
/**
 * Switches flushing denormals to zero on or off for the calling thread; does nothing where the platform has no
 * such mode. Prefer DenormalFlushScope, which restores the previous mode.
 *
 * @param[in] flush   Flush denormal results (and, on x86, denormal operands) to zero.
 *
 * @return Whether the thread flushed them before.
 *
 * @since 3.0.0
 */
inline bool flush_denormals(bool flush) noexcept MNE_NONBLOCKING
{
    const std::uint64_t control = detail::read_fp_control();
    const bool before = detail::kDenormalFlushBits != 0 && (control & detail::kDenormalFlushBits) == detail::kDenormalFlushBits;
    if (detail::kDenormalFlushBits != 0 && before != flush) {
        detail::write_fp_control(flush ? (control | detail::kDenormalFlushBits) : (control & ~detail::kDenormalFlushBits));
    }
    return before;
}

//=============================================================================================================
/**
 * Sets the denormal mode of the calling thread for its lifetime and restores the previous mode when it ends. The
 * engine holds one on every thread that runs a graph: the thread of BlockExecutor::run() and, while a block runs,
 * the threads of the pool that work on it. Allocates nothing; two reads and at most two writes of a control
 * register.
 *
 * @brief Flushes denormal numbers to zero on the calling thread while it lives.
 *
 * @snippet ex_dsp_streaming/main.cpp denormal_flush_usage
 *
 * @since 3.0.0
 */
class DenormalFlushScope
{
public:
    /**
     * @param[in] flush   The mode while the scope lives: true flushes denormals to zero, false keeps them.
     */
    explicit DenormalFlushScope(bool flush = true) noexcept MNE_NONBLOCKING
    : m_before(flush_denormals(flush))
    {
    }

    /** Restores the mode the thread had before. */
    ~DenormalFlushScope() MNE_NONBLOCKING
    {
        flush_denormals(m_before);
    }

    DenormalFlushScope(const DenormalFlushScope&) = delete;
    DenormalFlushScope& operator=(const DenormalFlushScope&) = delete;
    DenormalFlushScope(DenormalFlushScope&&) = delete;
    DenormalFlushScope& operator=(DenormalFlushScope&&) = delete;

private:
    bool m_before = false;
};

} // namespace mne

#endif // BASE_DENORMAL_FLUSH_H
