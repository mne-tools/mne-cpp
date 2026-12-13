//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tar_archive.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    extract_tar_gz(): unpacks a .tar.gz (or a plain .tar) into a folder, streaming, without leaving it.
 *
 * Reads POSIX ustar archives with pax extended headers (long paths, sizes) and the GNU long-name entries, as
 * Python's tarfile, GNU tar and bsdtar write them: regular files (with their permission bits on POSIX), folders,
 * symbolic links and hard links. An entry whose path is absolute, holds a ".." part, a drive letter or a backslash,
 * a link that points out of the folder, a device or a FIFO, and a header whose checksum does not match are refused:
 * nothing of the archive can land outside the destination.
 */

#ifndef BASE_TAR_ARCHIVE_H
#define BASE_TAR_ARCHIVE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "error.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What extract_tar_gz() unpacked.
 *
 * @since 3.0.0
 */
struct BASESHARED_EXPORT TarExtraction
{
    std::uint64_t files = 0;   /**< Regular files and links written. */
    std::uint64_t folders = 0; /**< Folders created. */
    std::uint64_t bytes = 0;   /**< Bytes of the regular files. */
};

//=============================================================================================================
/**
 * Unpacks a .tar.gz, or a plain .tar, into @p destination (created if needed); an entry that exists is replaced. On
 * an error what was unpacked so far stays: unpack into a fresh folder and remove it on failure.
 *
 * @param[in] archive       The archive.
 * @param[in] destination   The folder to unpack into.
 * @param[in] cancelled     Asked between blocks; true stops with ErrorCode::Cancelled. May be empty.
 *
 * @return What was unpacked, or Io (a file cannot be read or written), Format (damaged data, a refused entry) or
 *         Cancelled.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Expected<TarExtraction> extract_tar_gz(const std::filesystem::path& archive, const std::filesystem::path& destination,
                                                         const std::function<bool()>& cancelled = {});

} // namespace mne

#endif // BASE_TAR_ARCHIVE_H
