//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     running_process.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RunningProcess and running_processes(): the processes of this computer and their executables.
 */

#ifndef BASE_RUNNING_PROCESS_H
#define BASE_RUNNING_PROCESS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A process of this computer and the executable it runs.
 *
 * @since 3.0.0
 */
struct BASESHARED_EXPORT RunningProcess
{
    std::int64_t pid = 0;             /**< Its process id. */
    std::filesystem::path executable; /**< The full path of its executable. */
};

//=============================================================================================================
/**
 * Lists the processes whose executable this user may read (proc_pidpath on macOS, /proc/\<pid\>/exe on Linux,
 * QueryFullProcessImageNameW on Windows), e.g. to tell whether a program of an installed folder runs before the
 * folder is replaced. Processes of other users may be missing.
 *
 * @return The processes; empty in WebAssembly.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT std::vector<RunningProcess> running_processes();

} // namespace mne

#endif // BASE_RUNNING_PROCESS_H
