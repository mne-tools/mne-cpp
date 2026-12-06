//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     headless.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The headless host of MNE Scan: `mne_scan --headless`, the acquisition service (T4.5, D37).
 */

#ifndef MNE_SCAN_HEADLESS_H
#define MNE_SCAN_HEADLESS_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Exit codes of `mne_scan --headless`.
 *
 * @since 3.0.0
 */
enum ScanExitCode : int
{
    ScanExitSuccess = 0, /**< The setup ran to its end, its duration or a stop, and the results were written. */
    ScanExitFailure = 1, /**< The setup does not load or compile, a device does not start, the run failed, or results could not be written. */
    ScanExitUsage = 2,   /**< Wrong command line. */
    ScanExitControl = 3  /**< The control channel or its instance file cannot be opened. */
};

//=============================================================================================================
/**
 * Runs MNE Scan without a window:
 *
 *     mne_scan --headless [<setup.mna|.mnx>] [--setup NAME] [--uri URI] [--duration s] [--record FILE]
 *              [--control [--port N]] [--output DIR] [--json] [--registry-json FILE] [--presets FILE]
 *
 * With a project it loads the setup and runs it until its sources end, --duration seconds have passed, a client
 * stops it (scan.stop, scan.quit) or the process receives SIGINT or SIGTERM; then it writes the published results
 * (evoked responses as <node>-ave.fif, covariances as <node>-cov.fif) into --output. With --control it opens the
 * control channel and writes the instance file; without a project it then starts idle and serves commands until
 * scan.quit or a signal. --json writes progress, events and errors as JSON lines on standard output.
 *
 * @param[in] argc   Argument count.
 * @param[in] argv   Arguments.
 *
 * @return A ScanExitCode.
 *
 * @since 3.0.0
 */
int run_headless(int argc, char* argv[]);

} // namespace mne

#endif // MNE_SCAN_HEADLESS_H
