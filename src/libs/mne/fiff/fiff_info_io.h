//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_info_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Writing the measurement info to FIFF, reading its channels from FIFF files and bad channel lists.
 *
 * The functions read and write the @ref mne::Info of mne_core, as @c mne._fiff.meas_info.write_meas_info
 * does in MNE-Python; FiffStream::read_meas_info() reads it.
 */

#ifndef FIFF_INFO_IO_H
#define FIFF_INFO_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_global.h"
#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class FiffStream;

//=============================================================================================================
/**
 * Writes the measurement info to a FIFF stream: the FIFFB_MEAS block with its FIFFB_MEAS_INFO, as
 * mne._fiff.meas_info.write_meas_info. The FIFFB_MEAS block stays open for the data that follows.
 *
 * @param[in] stream   The stream to write to.
 * @param[in] info     The measurement info.
 *
 * @since 3.0.0
 */
FIFFSHARED_EXPORT void write_meas_info(FiffStream& stream, const Info& info);

//=============================================================================================================
/**
 * Read MEG and EEG channel information from a FIFF file, excluding bad channels.
 *
 * Opens the file, reads measurement info, and splits channels into MEG and EEG
 * lists (in that order), skipping channels in the bads list. EEG channels must
 * pass ChannelInfo::isValidEeg().
 *
 * @param[in]  name    Path to the FIFF measurement file.
 * @param[in]  do_meg  If true, include MEG channels.
 * @param[in]  do_eeg  If true, include EEG channels.
 * @param[in]  bads    List of bad channel names to exclude.
 * @param[out] chsp    Combined list of accepted channels (MEG first, then EEG).
 * @param[out] nmegp   Number of MEG channels in chsp.
 * @param[out] neegp   Number of EEG channels in chsp.
 *
 * @return true on success, false on error.
 *
 * @since 3.0.0
 */
FIFFSHARED_EXPORT bool read_meg_eeg_channels(const std::string& name,
                                             bool do_meg,
                                             bool do_eeg,
                                             const StringList& bads,
                                             std::vector<ChannelInfo>& chsp,
                                             int& nmegp,
                                             int& neegp);

//=============================================================================================================
/**
 * Read bad channel names from a plain text file (one name per line, '#' comments skipped).
 *
 * @param[in]  name    Path to the bad channel file (empty string is a no-op).
 * @param[out] listOut The bad channel names read from the file.
 *
 * @return true on success, false on error.
 *
 * @since 3.0.0
 */
FIFFSHARED_EXPORT bool read_bad_channels_file(const std::string& name, StringList& listOut);

} // namespace mne

#endif // FIFF_INFO_IO_H
