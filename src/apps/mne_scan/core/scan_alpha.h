//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_alpha.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Scan's single-channel EEG alpha feedback sink.
 */

#ifndef MNE_SCAN_ALPHA_H
#define MNE_SCAN_ALPHA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <cstdint>

namespace mne
{
class NodeRegistry;

using ScanAlphaTicks = std::uint64_t (*)() noexcept MNE_NONBLOCKING;

/**
 * Register alpha_feedback in a Scan session. The session owns runEnded for the lifetime of its nodes.
 * The cycle counter expires decisions on a stalled stream; it never determines their sample stamps.
 * @since 3.0.0
 */
void register_scan_alpha(NodeRegistry& nodes, const std::atomic<bool>& runEnded, ScanAlphaTicks ticks = CycleClock::now);

} // namespace mne

#endif // MNE_SCAN_ALPHA_H
