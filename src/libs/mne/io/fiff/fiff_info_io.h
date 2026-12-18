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
 * does in MNE-Python; FIFFStream::read_meas_info() reads it.
 */

#ifndef IO_FIFF_INFO_IO_H
#define IO_FIFF_INFO_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_info.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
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

class FIFFStream;

//=============================================================================================================
/**
 * Reads the measurement info of a FIFF file, as mne.io.read_info: the FIFFB_MEAS_INFO block of its first
 * measurement, without the data.
 *
 * @param[in] path   The FIFF file (raw data, evoked responses, epochs, forward or inverse solution, ...).
 *
 * @return The measurement info, or why it cannot be read: Io if the file cannot be opened, NotFound if it
 *         holds no measurement, Format if the measurement info is damaged.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Info> read_info(const std::filesystem::path& path);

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
IOSHARED_EXPORT void write_meas_info(FIFFStream& stream, const Info& info);

//=============================================================================================================
/**
 * Replaces the bad channels of a FIFF file in place, as MNE-C's mne_mark_bad_channels
 * (mne_add_replace_bad_channel_list): the old list in the bad-channel block of the measurement info is marked free,
 * the new one is appended to the file and linked into that block (a new block before the end of the measurement
 * info if there was none). Every other tag keeps its bytes and position; a directory at the end of the file is
 * dropped, so readers scan the tags.
 *
 * @param[in] path   The FIFF file, smaller than 2 GiB (FIFF tags point to 32-bit positions).
 * @param[in] bads   The bad channels; each must be a channel of the file.
 *
 * @return Nothing, or why the file was not changed: Io, Format (no measurement info), InvalidArgument (an unknown
 *         channel or a file too large).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> replace_bad_channels(const std::filesystem::path& path, const StringList& bads);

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
IOSHARED_EXPORT bool read_meg_eeg_channels(const std::string& name,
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
IOSHARED_EXPORT bool read_bad_channels_file(const std::string& name, StringList& listOut);

} // namespace mne

#endif // IO_FIFF_INFO_IO_H
