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
// INCLUDES
//=============================================================================================================

#include <scan_exit_code.h>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Runs MNE Scan without a window:
 *
 *     mne_scan --headless [<setup.mna|.mnx>] [--setup NAME] [--uri URI] [--duration s] [--record FILE]
 *              [--control [--port N] [--grant-agents] [--window]] [--output DIR] [--json] [--registry-json FILE]
 *              [--presets FILE]
 *     mne_scan --headless --ubm-replay REPORT.json --probe PROBE.json [--json]
 *              [--ubm-raw RAW --ubm-model MODEL.onnx [--ubm-stride-samples N]]
 *
 * --ubm-replay scores Analyze's held-out events offline and prints one JSON result without starting a service.
 * With both local paths, it re-encodes the held-out interval instead of reading the saved embeddings.
 *
 * With a project it loads the setup and runs it until its sources end, --duration seconds have passed, a client
 * stops it (scan.stop, scan.quit) or the process receives SIGINT or SIGTERM; then it writes the published results
 * (timestamped evoked responses and covariances) into --output at the end of each run. With --control it opens the
 * control channel and writes the instance file; without a project it then starts idle and serves commands until
 * scan.quit or a signal. --registry-json alone writes the command registry and exits (the MCP gateway lists the
 * service's commands before it runs). --json writes progress, events and errors as JSON lines on standard output.
 *
 * Agents on the control channel observe until the operator grants them to act (D23, D40, D67). --grant-agents is the
 * grant of the operator who starts the service, for this session (ScanSession::Options::agents_act; replays and tests,
 * e.g. scripts/workflows/run_scenarios.py); the administrator's policy and the consent switch still refuse agents, and
 * stimulation still needs a protocol the operator confirms. The MCP gateway never starts it so. --window runs the
 * window without showing it,
 * attached to this service as the operator's window, and the service serves its ui.* commands (ui.inspect,
 * ui.screenshot, ui.invoke, ...) beside its own; with --registry-json they are listed.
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
