//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_raw_directory_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Raw FIFF buffer index shared by the calibrated reader and native acquisition replay.
 */

#ifndef IO_FIFF_RAW_DIRECTORY_P_H
#define IO_FIFF_RAW_DIRECTORY_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_raw_dir.h"
#include <mne/base/error.h>
#include <mne/io/io_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <vector>

namespace mne
{
class FIFFStream;
class Info;

namespace detail
{
struct FIFFRawDirectory
{
    std::int32_t firstSample = 0;
    std::int32_t lastSample = -1;
    std::vector<FIFFRawDir> buffers;
};

/**
 * Open the stream and index its buffers without constructing a calibrated segment reader.
 * @param[in,out] stream Stream to open, left open for further metadata reads.
 * @param[out] info Measurement information, including the file name.
 * @param[in] allowMaxShield Accept unprocessed MaxShield recordings.
 * @return The inclusive sample range and ordered buffers, including data skips, or a read error.
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT Expected<FIFFRawDirectory> read_raw_directory(FIFFStream& stream, Info& info, bool allowMaxShield);
} // namespace detail
} // namespace mne

#endif // IO_FIFF_RAW_DIRECTORY_P_H
