//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_ubm_probe.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Analyze commands for supplied embeddings and offline decoding from local EEG or MEG recordings.
 */

#ifndef MNE_ANALYZE_UBM_PROBE_H
#define MNE_ANALYZE_UBM_PROBE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/engine.h>

namespace mne
{
/** @return The stateless analyze.ubm.probe command, including its input and result schemas. @since 3.0.0 */
CommandEntry analyze_ubm_probe_command();

/** @return The offline analyze.ubm.decode command for disjoint spans of one recording. @since 3.0.0 */
CommandEntry analyze_ubm_decode_command();
} // namespace mne

#endif // MNE_ANALYZE_UBM_PROBE_H
