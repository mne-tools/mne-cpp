//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_commands.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The digitize.* commands on a DigitizeSession: one set of commands for the window of MNE Digitize, agents and
 *           MNE Scan's Digitize step (D50, D59).
 */

#ifndef MNE_DIGITIZE_COMMANDS_H
#define MNE_DIGITIZE_COMMANDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_session.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The commands of MNE Digitize on a session; a change of the digitization reaches the session's history callback
 * (DigitizeSession::set_history()), so the application can undo it:
 *
 * | Id | Does |
 * |---|---|
 * | digitize.connect, digitize.disconnect | Connects a digitizer: "simulated" or a Polhemus Fastrak (polhemus://port) |
 * | digitize.montage, digitize.hpi_coils, digitize.thresholds | The electrodes, the number of coils and the checks (undoable) |
 * | digitize.load | Uses the digitization of a file (-dig.fif, a recording, BIDS) instead of digitizing (undoable) |
 * | digitize.take | Takes the next point(s) (undoable) |
 * | digitize.repeat, digitize.remove, digitize.skip, digitize.clear | Edits points (undoable) |
 * | digitize.verify | Takes a fiducial again to check the head reference sensor (undoable) |
 * | digitize.points, digitize.status, digitize.stylus | The points with their distances; the session in short; the live stylus |
 * | digitize.session | The session for a mirror in another process (MNE Scan's window) |
 * | digitize.surface | Shows the subject's scalp or the scalp of fsaverage |
 * | digitize.save, digitize.save_bids | Writes the digitization as -dig.fif, or into a BIDS dataset |
 * | digitize.simulate | Moves the simulated head or lets its reference sensor slip |
 *
 * @param[in] session   The session; it outlives the commands.
 *
 * @return The entries with their handlers.
 *
 * @since 3.0.0
 */
std::vector<CommandEntry> digitize_commands(DigitizeSession& session);

//=============================================================================================================
/**
 * Adds the digitize.* commands to a registry.
 *
 * @param[in] registry  The registry.
 * @param[in] session   The session; it outlives the registry's entries.
 *
 * @return Nothing, or the registry's error.
 *
 * @since 3.0.0
 */
EngineExpected<void> add_digitize_commands(CommandRegistry& registry, DigitizeSession& session);

//=============================================================================================================
/**
 * @param[in] session   The session.
 *
 * @return Its state in short, the result of digitize.status: digitizer, montage, coils, counts, the next point, whether
 *         the head frame is there and the digitization complete, the warnings.
 *
 * @since 3.0.0
 */
JSONObject digitize_status(const DigitizeSession& session);

} // namespace mne

#endif // MNE_DIGITIZE_COMMANDS_H
