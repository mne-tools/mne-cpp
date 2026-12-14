//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_participants.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The participants.tsv of a BIDS dataset with typed values, as mne_bids.read_participants.
 */

#ifndef IO_BIDS_PARTICIPANTS_H
#define IO_BIDS_PARTICIPANTS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <variant>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * A value of participants.tsv: none for n/a, a number for age, height and weight, a UTC time for acq_time, else (and
 * for what cannot be parsed, such as an age of 89+) the text.
 *
 * @since 3.0.0
 */
using BIDSParticipantValue = std::variant<std::monostate, double, std::chrono::sys_time<std::chrono::microseconds>, std::string>;

//=============================================================================================================
/**
 * A row of participants.tsv: column name to value, the participant_id column included.
 *
 * @since 3.0.0
 */
using BIDSParticipant = std::map<std::string, BIDSParticipantValue, std::less<>>;

//=============================================================================================================
/**
 * Reads a participants.tsv as mne_bids.read_participants(fname): the rows keyed by subject label (participant_id
 * without "sub-"), the first of rows with the same participant_id, the one with "sub-" of a label written with and
 * without it; values typed as BIDSParticipantValue says (an acq_time without time zone is local time, as MNE-BIDS reads
 * it).
 *
 * @param[in] path   The participants.tsv file.
 *
 * @return The participants, or why there are none (Io: the file cannot be read; Format: no participant_id column).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<std::map<std::string, BIDSParticipant, std::less<>>> read_participants(const std::filesystem::path& path);

} // namespace mne

#endif // IO_BIDS_PARTICIPANTS_H
