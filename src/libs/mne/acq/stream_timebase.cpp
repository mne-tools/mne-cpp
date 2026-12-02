//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stream_timebase.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of verify() declared in @ref stream_timebase.h.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stream_timebase.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <limits>

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

mne::StreamExpected<mne::StreamTimebase> mne::verify(const StreamTimebase& target, std::span<const SyncMarker> markers,
                                                     const StreamTimebase& reference, std::uint64_t toleranceTicks,
                                                     std::uint64_t minSpanSamples) noexcept
{
    if (reference.domain == 0 || target.domain != reference.domain || reference.lock != ClockLockState::PhaseLocked ||
        target.lock == ClockLockState::Free) {
        return StreamErrorCode::NotSynchronized;
    }
    const std::size_t needed = target.lock == ClockLockState::Declared ? 2 : 1;
    if (markers.size() < needed) {
        return StreamErrorCode::NotSynchronized;
    }

    std::int64_t lowest = std::numeric_limits<std::int64_t>::max();
    std::int64_t highest = std::numeric_limits<std::int64_t>::min();
    std::uint64_t firstSample = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t lastSample = 0;
    for (const SyncMarker& m : markers) {
        const std::int64_t origin = reference.tickOf(m.referenceSample) + m.subTicks -
            static_cast<std::int64_t>(m.targetSample * target.ticksPerSample);
        lowest = std::min(lowest, origin);
        highest = std::max(highest, origin);
        firstSample = std::min(firstSample, m.targetSample);
        lastSample = std::max(lastSample, m.targetSample);
    }
    if (target.lock == ClockLockState::Declared && lastSample - firstSample < minSpanSamples) {
        return StreamErrorCode::NotSynchronized;
    }
    const auto spread = static_cast<std::uint64_t>(highest - lowest);
    if (spread > toleranceTicks) {
        return StreamErrorCode::NotSynchronized;
    }

    StreamTimebase result = target;
    result.originTick = lowest + static_cast<std::int64_t>(spread / 2);
    result.originUncertaintyTicks = spread;
    result.lock = ClockLockState::PhaseLocked;
    return result;
}
