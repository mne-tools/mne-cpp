//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_exit_code.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The exit codes of the mne_scan executable, of the service (--headless) and of the window alike.
 */

#ifndef MNE_SCAN_EXIT_CODE_H
#define MNE_SCAN_EXIT_CODE_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Exit codes of `mne_scan`, with and without --headless.
 *
 * @since 3.0.0
 */
enum ScanExitCode : int
{
    ScanExitSuccess = 0, /**< The setup ran to its end, its duration or a stop, and the results were written; or the window closed. */
    ScanExitFailure = 1, /**< The setup does not load or compile, a device does not start, the run failed, results could not be written, or the window could not be opened. */
    ScanExitUsage = 2,   /**< Wrong command line, e.g. an unknown option or a window backend that is not built. */
    ScanExitControl = 3  /**< The control channel or its instance file cannot be opened. */
};

} // namespace mne

#endif // MNE_SCAN_EXIT_CODE_H
