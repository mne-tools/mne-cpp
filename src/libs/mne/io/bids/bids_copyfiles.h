//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_copyfiles.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Copying of vendor recordings into a BIDS dataset, as mne_bids.copyfiles.
 */

#ifndef IO_BIDS_COPYFILES_H
#define IO_BIDS_COPYFILES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Copies a MEF3 session into a BIDS dataset as mne_bids.copyfiles.copyfile_mef(src, dest): the .mefd directory with
 * its channel and segment directories and files, the missing parents of @p dest created; the copy is readable and
 * writable by its user and group (files rw-rw----, directories rwxrwx---, the session directory as it was plus
 * rwxrwx---), also when the source is read-only.
 *
 * @param[in] src    The session directory (.mefd).
 * @param[in] dest   Where the copy goes; must not exist.
 *
 * @return Nothing, or why the session cannot be copied (InvalidArgument: no directory or @p dest exists; Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<void> copyfile_mef(const std::filesystem::path& src, const std::filesystem::path& dest);

} // namespace mne

#endif // IO_BIDS_COPYFILES_H
