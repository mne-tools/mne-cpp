//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ubm_replay.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline replay of Analyze's held-out UBM event embeddings.
 */

#ifndef MNE_SCAN_UBM_REPLAY_H
#define MNE_SCAN_UBM_REPLAY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine.h>

namespace mne
{
/** @return The stateless scan.ubm.replay command with its schemas and a synthetic example. @since 3.0.0 */
CommandEntry scan_ubm_replay_command();
} // namespace mne

#endif // MNE_SCAN_UBM_REPLAY_H
